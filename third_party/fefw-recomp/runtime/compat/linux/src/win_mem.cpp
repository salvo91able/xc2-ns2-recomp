// SPDX-License-Identifier: GPL-3.0-or-later
// VirtualAlloc / VirtualQuery / sections / write watch on mmap, memfd and userfaultfd.
//
// Windows keeps a state (free, reserved, committed) and a protection for every page; Linux only has mappings. Every
// reservation made here therefore carries one byte per page. The byte array is itself an anonymous NORESERVE mapping,
// so a 128 GiB reservation costs only the pages of the array that are touched, and nothing here allocates from the heap
// on a path the fault handler can reach (VirtualProtect, VirtualQuery).
#include "win_internal.h"
#include "nxrt_lowmem.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/userfaultfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <vector>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

namespace nxrt::compat {
namespace {

constexpr uintptr_t kPage = 4096;
constexpr uintptr_t kGranularity = 65536;

// page byte: bit 7 committed, bit 6 guard, bit 5 written (fallback write watch), bit 4 watch armed, bits 0-2 protection
constexpr uint8_t kCommitted = 0x80, kGuard = 0x40, kDirty = 0x20, kArmed = 0x10, kProtMask = 0x07;
enum ProtCode : uint8_t { kNoAccess = 0, kR = 1, kRW = 2, kX = 3, kRX = 4, kRWX = 5 };

uint8_t code_of(DWORD p) {
    switch (p & 0xff) {
        case PAGE_READONLY: return kR;
        case PAGE_READWRITE:
        case PAGE_WRITECOPY: return kRW;
        case PAGE_EXECUTE: return kX;
        case PAGE_EXECUTE_READ: return kRX;
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY: return kRWX;
        default: return kNoAccess;
    }
}
DWORD page_of(uint8_t b) {
    static constexpr DWORD t[8] = {PAGE_NOACCESS, PAGE_READONLY, PAGE_READWRITE, PAGE_EXECUTE, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE, PAGE_NOACCESS, PAGE_NOACCESS};
    return t[b & kProtMask] | ((b & kGuard) ? PAGE_GUARD : 0);
}
int prot_bits(uint8_t b) {
    if (!(b & kCommitted) || (b & kGuard)) return PROT_NONE;
    static constexpr int t[8] = {PROT_NONE, PROT_READ, PROT_READ | PROT_WRITE, PROT_EXEC, PROT_READ | PROT_EXEC, PROT_READ | PROT_WRITE | PROT_EXEC, PROT_NONE, PROT_NONE};
    return t[b & kProtMask];
}

struct Region;

struct Section : Object {
    Section() : Object(Kind::Section) {}
    ~Section() override {
        if (fd >= 0) close(fd);
        if (committed) munmap(committed, pages);
    }
    int fd = -1;
    size_t size = 0, pages = 0;
    uint8_t* committed = nullptr;   // one byte per section page
    DWORD protect = PAGE_READWRITE;
    std::vector<Region*> views;     // guarded by g_lock
};

struct Region {
    uintptr_t base = 0;
    size_t size = 0;
    uint8_t* page = nullptr;        // one byte per page
    DWORD alloc_protect = PAGE_NOACCESS;
    Section* section = nullptr;     // a view when set
    size_t section_page = 0;
    uint8_t view_prot = kRW;
    bool watch = false;             // MEM_WRITE_WATCH
    bool uffd = false;              // tracked by userfaultfd (else by protection + fault)
    size_t npages() const { return size / kPage; }
};

// A spin lock, not a mutex: taken from the fault handler too, and never held across anything that can fault.
struct SpinLock {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    void lock() {
        for (int i = 0; f.test_and_set(std::memory_order_acquire); ++i) {
            if (i < 64) __builtin_ia32_pause();
            else sched_yield();
        }
    }
    void unlock() { f.clear(std::memory_order_release); }
};
struct Guard {
    SpinLock& l;
    explicit Guard(SpinLock& s) : l(s) { l.lock(); }
    ~Guard() { l.unlock(); }
};

SpinLock g_lock;
std::map<uintptr_t, Region*>& regions() {
    static auto* m = new std::map<uintptr_t, Region*>();   // never destroyed: faults may arrive during exit
    return *m;
}

uintptr_t round_down(uintptr_t v, uintptr_t a) { return v & ~(a - 1); }
uintptr_t round_up(uintptr_t v, uintptr_t a) { return (v + a - 1) & ~(a - 1); }

uint8_t* map_bytes(size_t n) {
    void* p = mmap(nullptr, n ? n : 1, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
}

// MAP_FIXED over a held window that none of our regions uses; MAP_FIXED_NOREPLACE anywhere else.   g_lock held.
int fixed_flag(uintptr_t base, size_t len) {
    if (!pool_contains(base, len)) return MAP_FIXED_NOREPLACE;
    auto& m = regions();
    auto it = m.lower_bound(base + len);
    if (it != m.begin()) {
        --it;
        if (it->second->base + it->second->size > base) return MAP_FIXED_NOREPLACE;
    }
    return MAP_FIXED;
}

Region* find_region(uintptr_t a) {   // g_lock held
    auto& m = regions();
    auto it = m.upper_bound(a);
    if (it == m.begin()) return nullptr;
    --it;
    Region* r = it->second;
    return a < r->base + r->size ? r : nullptr;
}

// Applies the page bytes [first, first + n) of a region to the host mappings, one mprotect per run.
bool apply(Region* r, size_t first, size_t n) {
    size_t i = first;
    const size_t end = first + n;
    while (i < end) {
        const int p = (r->page[i] & kArmed) ? (prot_bits(r->page[i]) & ~PROT_WRITE) : prot_bits(r->page[i]);
        size_t j = i + 1;
        while (j < end) {
            const int q = (r->page[j] & kArmed) ? (prot_bits(r->page[j]) & ~PROT_WRITE) : prot_bits(r->page[j]);
            if (q != p) break;
            ++j;
        }
        if (mprotect(reinterpret_cast<void*>(r->base + i * kPage), (j - i) * kPage, p) != 0) return false;
        i = j;
    }
    return true;
}

// ---- userfaultfd write protection with PAGEMAP_SCAN: GetWriteWatch's exact semantics, no signals ----------------
struct PmRegion {
    uint64_t start, end, categories;
};
struct PmScanArg {
    uint64_t size, flags, start, end, walk_end, vec, vec_len, max_pages, category_inverted, category_mask, category_anyof_mask, return_mask;
};
#define NXRT_PAGEMAP_SCAN _IOWR('f', 16, PmScanArg)
constexpr uint64_t kPageIsWritten = 1u << 1;   // PAGE_IS_WRITTEN
constexpr uint64_t kPmWpMatching = 1u << 0, kPmCheckWpAsync = 1u << 1;
constexpr uint64_t kUffdWpUnpopulated = 1u << 13, kUffdWpAsync = 1u << 15;

int g_uffd = -1, g_pagemap = -1;

bool uffd_ready() {   // g_lock held
    static int state = 0;
    if (state) return state > 0;
    state = -1;
    const char* off = getenv("NXRT_NO_UFFD");
    if (off && *off && *off != '0') return false;
    int fd = static_cast<int>(syscall(SYS_userfaultfd, O_CLOEXEC | O_NONBLOCK | 1 /*UFFD_USER_MODE_ONLY*/));
    if (fd < 0) return false;
    uffdio_api api{};
    api.api = UFFD_API;
    api.features = kUffdWpAsync | kUffdWpUnpopulated;
    if (ioctl(fd, UFFDIO_API, &api) != 0) {
        close(fd);
        return false;
    }
    g_pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    if (g_pagemap < 0) {
        close(fd);
        return false;
    }
    g_uffd = fd;
    state = 1;
    return true;
}

bool uffd_watch(uintptr_t base, size_t size) {
    uffdio_register reg{};
    reg.range = {base, size};
    reg.mode = UFFDIO_REGISTER_MODE_WP;
    if (ioctl(g_uffd, UFFDIO_REGISTER, &reg) != 0) return false;
    uffdio_writeprotect wp{};
    wp.range = {base, size};
    wp.mode = UFFDIO_WRITEPROTECT_MODE_WP;
    return ioctl(g_uffd, UFFDIO_WRITEPROTECT, &wp) == 0;
}

// Commit [first, first+n) of a view or a private region. g_lock held.
bool commit_locked(Region* r, size_t first, size_t n, uint8_t code, uint8_t guard) {
    if (r->section) {
        Section* s = r->section;
        const size_t sf = r->section_page + first;
        memset(s->committed + sf, 1, n);
        // a commit is visible through every view of the section
        for (Region* v : s->views) {
            if (v == r) continue;
            const size_t lo = std::max(sf, v->section_page);
            const size_t hi = std::min(sf + n, v->section_page + v->npages());
            for (size_t p = lo; p < hi; ++p) {
                const size_t i = p - v->section_page;
                if (!(v->page[i] & kCommitted)) {
                    v->page[i] = static_cast<uint8_t>(kCommitted | v->view_prot);
                    if (!apply(v, i, 1)) return false;
                }
            }
        }
    }
    for (size_t i = first; i < first + n; ++i) {
        r->page[i] = static_cast<uint8_t>(kCommitted | guard | code | (r->page[i] & (kDirty | kArmed)));
    }
    return apply(r, first, n);
}

void* reserve_locked(uintptr_t want, size_t size, bool watch, DWORD protect) {
    uintptr_t base = 0;
    size_t len = 0;
    if (want) {
        base = round_down(want, kGranularity);
        len = round_up(want + size, kPage) - base;
        void* p = mmap(reinterpret_cast<void*>(base), len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | fixed_flag(base, len), -1, 0);
        if (p != reinterpret_cast<void*>(base)) {
            if (p != MAP_FAILED) munmap(p, len);   // a kernel without NOREPLACE treats the address as a hint
            SetLastError(ERROR_INVALID_ADDRESS);
            return nullptr;
        }
    } else {
        len = round_up(size, kPage);
        const size_t over = len + kGranularity;
        void* p = mmap(nullptr, over, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
        const uintptr_t raw = reinterpret_cast<uintptr_t>(p);
        base = round_up(raw, kGranularity);
        if (base > raw) munmap(p, base - raw);
        if (raw + over > base + len) munmap(reinterpret_cast<void*>(base + len), raw + over - (base + len));
    }
    auto* r = new Region();
    r->base = base;
    r->size = len;
    r->alloc_protect = protect;
    r->page = map_bytes(len / kPage);
    if (!r->page) {
        release_range(reinterpret_cast<void*>(base), len);
        delete r;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    if (watch) {
        r->watch = true;
        r->uffd = uffd_ready() && uffd_watch(base, len);
    }
    regions()[base] = r;
    return reinterpret_cast<void*>(base);
}

void drop_region_locked(Region* r) {
    regions().erase(r->base);
    release_range(reinterpret_cast<void*>(r->base), r->size);
    if (r->section) {
        auto& v = r->section->views;
        v.erase(std::remove(v.begin(), v.end(), r), v.end());
    }
    munmap(r->page, r->npages());
}

// ---- what the host maps outside our reservations ------------------------------------------------------------------
struct Vma {
    uintptr_t start = 0, end = 0;
    int prot = 0;
    bool file = false;
};

struct ProcmapQuery {
    uint64_t size, query_flags, query_addr, vma_start, vma_end, vma_flags, vma_page_size, vma_offset, inode;
    uint32_t dev_major, dev_minor, vma_name_size, build_id_size;
    uint64_t vma_name_addr, build_id_addr;
};
#define NXRT_PROCMAP_QUERY _IOWR('f', 17, ProcmapQuery)

// The mapping that covers `a`, else the next one above it. False when there is none.
bool vma_at_or_after(uintptr_t a, Vma* out) {
    static std::atomic<int> maps_fd{-2};
    int fd = maps_fd.load();
    if (fd == -2) {
        int n = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
        int expected = -2;
        if (!maps_fd.compare_exchange_strong(expected, n)) {
            if (n >= 0) close(n);
        }
        fd = maps_fd.load();
    }
    if (fd >= 0) {
        ProcmapQuery q{};
        q.size = sizeof q;
        q.query_flags = 0x10;   // PROCMAP_QUERY_COVERING_OR_NEXT_VMA
        q.query_addr = a;
        if (ioctl(fd, NXRT_PROCMAP_QUERY, &q) == 0) {
            out->start = q.vma_start;
            out->end = q.vma_end;
            out->prot = ((q.vma_flags & 1) ? PROT_READ : 0) | ((q.vma_flags & 2) ? PROT_WRITE : 0) | ((q.vma_flags & 4) ? PROT_EXEC : 0);
            out->file = q.inode != 0;
            return true;
        }
        if (errno == ENOENT) return false;
    }
    FILE* f = fopen("/proc/self/maps", "re");   // kernels before 6.11
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        unsigned long long s, e, off, ino;
        char perm[5], dev[16];
        if (sscanf(line, "%llx-%llx %4s %llx %15s %llu", &s, &e, perm, &off, dev, &ino) != 6) continue;
        if (e <= a) continue;
        out->start = s;
        out->end = e;
        out->prot = (perm[0] == 'r' ? PROT_READ : 0) | (perm[1] == 'w' ? PROT_WRITE : 0) | (perm[2] == 'x' ? PROT_EXEC : 0);
        out->file = ino != 0;
        found = true;
        break;
    }
    fclose(f);
    return found;
}

DWORD page_of_prot(int p) {
    if (p & PROT_EXEC) return (p & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : (p & PROT_READ) ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    if (p & PROT_WRITE) return PAGE_READWRITE;
    if (p & PROT_READ) return PAGE_READONLY;
    return PAGE_NOACCESS;
}

}  // namespace

bool write_watch_fault(uintptr_t addr) {
    Guard g(g_lock);
    Region* r = find_region(addr);
    if (!r) return false;
    const size_t i = (addr - r->base) / kPage;
    uint8_t& b = r->page[i];
    if (!(b & kArmed)) return false;
    if (!(b & kCommitted) || (prot_bits(b) & PROT_WRITE) == 0) return false;   // the guest's own protection: a real fault
    b = static_cast<uint8_t>((b & ~kArmed) | kDirty);
    apply(r, i, 1);
    return true;
}

}  // namespace nxrt::compat

using namespace nxrt::compat;

LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    if (!size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    const uint8_t code = code_of(protect);
    const uint8_t guard = (protect & PAGE_GUARD) ? kGuard : 0;
    Guard g(g_lock);
    if ((type & MEM_RESERVE) || !addr) {
        void* p = reserve_locked(a, size, (type & MEM_WRITE_WATCH) != 0, protect);
        if (!p) return nullptr;
        if (type & MEM_COMMIT) {
            Region* r = find_region(reinterpret_cast<uintptr_t>(p));
            if (!commit_locked(r, 0, r->npages(), code, guard)) {
                drop_region_locked(r);
                delete r;
                SetLastError(ERROR_COMMITMENT_LIMIT);
                return nullptr;
            }
        }
        return p;
    }
    if (type & MEM_COMMIT) {
        const uintptr_t lo = round_down(a, kPage), hi = round_up(a + size, kPage);
        Region* r = find_region(lo);
        if (!r || hi > r->base + r->size) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return nullptr;
        }
        if (!commit_locked(r, (lo - r->base) / kPage, (hi - lo) / kPage, code, guard)) {
            SetLastError(ERROR_COMMITMENT_LIMIT);
            return nullptr;
        }
        return reinterpret_cast<void*>(lo);
    }
    if (type & MEM_RESET) return addr;
    SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
}

BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    Region* dead = nullptr;
    {
        Guard g(g_lock);
        Region* r = find_region(a);
        if (!r || r->section) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        if (type == MEM_RELEASE) {
            if (size != 0 || a != r->base) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            drop_region_locked(r);
            dead = r;
        } else if (type == MEM_DECOMMIT) {
            uintptr_t lo = round_down(a, kPage), hi = round_up(a + size, kPage);
            if (size == 0) {
                if (a != r->base) {
                    SetLastError(ERROR_INVALID_PARAMETER);
                    return FALSE;
                }
                hi = r->base + r->size;
            }
            if (hi > r->base + r->size) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            if (mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_NONE) != 0 || madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_DONTNEED) != 0) {
                set_error_from_errno();
                return FALSE;
            }
            memset(r->page + (lo - r->base) / kPage, 0, (hi - lo) / kPage);
        } else {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
    }
    delete dead;
    return TRUE;
}

BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    const uintptr_t lo = round_down(a, kPage), hi = round_up(a + (size ? size : 1), kPage);
    {
        Guard g(g_lock);
        if (Region* r = find_region(lo)) {
            if (hi > r->base + r->size) {
                SetLastError(ERROR_INVALID_ADDRESS);
                return FALSE;
            }
            const size_t first = (lo - r->base) / kPage, n = (hi - lo) / kPage;
            for (size_t i = first; i < first + n; ++i) {
                if (!(r->page[i] & kCommitted)) {
                    SetLastError(ERROR_INVALID_ADDRESS);
                    return FALSE;
                }
            }
            if (old) *old = page_of(r->page[first]);
            const uint8_t code = code_of(protect);
            const uint8_t guard = (protect & PAGE_GUARD) ? kGuard : 0;
            for (size_t i = first; i < first + n; ++i) r->page[i] = static_cast<uint8_t>(kCommitted | guard | code | (r->page[i] & (kDirty | kArmed)));
            if (!apply(r, first, n)) {
                set_error_from_errno();
                return FALSE;
            }
            return TRUE;
        }
    }
    // memory the host mapped by itself (an image, the heap)
    Vma v;
    if (!vma_at_or_after(lo, &v) || v.start > lo) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    if (old) *old = page_of_prot(v.prot);
    static constexpr int t[8] = {PROT_NONE, PROT_READ, PROT_READ | PROT_WRITE, PROT_EXEC, PROT_READ | PROT_EXEC, PROT_READ | PROT_WRITE | PROT_EXEC, 0, 0};
    if (mprotect(reinterpret_cast<void*>(lo), hi - lo, t[code_of(protect)]) != 0) {
        set_error_from_errno();
        return FALSE;
    }
    return TRUE;
}

SIZE_T VirtualQuery(LPCVOID addr, PMEMORY_BASIC_INFORMATION mbi, SIZE_T len) {
    if (!mbi || len < sizeof *mbi) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    const uintptr_t a = round_down(reinterpret_cast<uintptr_t>(addr), kPage);
    if (a >= 0x7ffffffff000ull) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    memset(mbi, 0, sizeof *mbi);
    mbi->BaseAddress = reinterpret_cast<void*>(a);
    uintptr_t next_region = 0x7ffffffff000ull;
    {
        Guard g(g_lock);
        if (Region* r = find_region(a)) {
            const size_t first = (a - r->base) / kPage;
            const uint8_t key = r->page[first] & (kCommitted | kGuard | kProtMask);
            size_t i = first + 1;
            const size_t n = r->npages();
            // eight pages at a time over long uniform runs
            const uint64_t key8 = 0x0101010101010101ull * key, mask8 = 0x0101010101010101ull * (kCommitted | kGuard | kProtMask);
            while (i + 8 <= n) {
                uint64_t w;
                memcpy(&w, r->page + i, 8);
                if ((w & mask8) != key8) break;
                i += 8;
            }
            while (i < n && (r->page[i] & (kCommitted | kGuard | kProtMask)) == key) ++i;
            mbi->AllocationBase = reinterpret_cast<void*>(r->base);
            mbi->AllocationProtect = r->alloc_protect;
            mbi->RegionSize = (i - first) * kPage;
            mbi->State = (key & kCommitted) ? MEM_COMMIT : MEM_RESERVE;
            mbi->Protect = (key & kCommitted) ? page_of(key) : 0;
            mbi->Type = r->section ? MEM_MAPPED : MEM_PRIVATE;
            return sizeof *mbi;
        }
        auto it = regions().upper_bound(a);
        if (it != regions().end()) next_region = it->first;
    }
    if (const uintptr_t end = pool_end(a)) {   // only our own reservation is there: free
        mbi->RegionSize = std::min<uintptr_t>(end, next_region) - a;
        mbi->State = MEM_FREE;
        mbi->Protect = PAGE_NOACCESS;
        return sizeof *mbi;
    }
    Vma v;
    const bool have = vma_at_or_after(a, &v);
    if (have && v.start <= a) {
        mbi->AllocationBase = reinterpret_cast<void*>(v.start);
        mbi->AllocationProtect = mbi->Protect = page_of_prot(v.prot);
        mbi->RegionSize = std::min(v.end, next_region) - a;
        mbi->State = MEM_COMMIT;
        mbi->Type = v.file ? MEM_IMAGE : MEM_PRIVATE;
    } else {
        mbi->RegionSize = std::min<uintptr_t>(have ? v.start : 0x7ffffffff000ull, next_region) - a;
        mbi->State = MEM_FREE;
        mbi->Protect = PAGE_NOACCESS;
    }
    return sizeof *mbi;
}

BOOL VirtualLock(LPVOID addr, SIZE_T size) { return mlock(addr, size) == 0; }
BOOL VirtualUnlock(LPVOID addr, SIZE_T size) { return munlock(addr, size) == 0; }

UINT GetWriteWatch(DWORD flags, PVOID base, SIZE_T size, PVOID* addresses, ULONG_PTR* count, LPDWORD granularity) {
    const uintptr_t lo = round_down(reinterpret_cast<uintptr_t>(base), kPage);
    const uintptr_t hi = round_up(reinterpret_cast<uintptr_t>(base) + size, kPage);
    const bool reset = (flags & WRITE_WATCH_FLAG_RESET) != 0;
    const ULONG_PTR cap = *count;
    ULONG_PTR got = 0;
    if (granularity) *granularity = kPage;
    bool use_uffd;
    {
        Guard g(g_lock);
        Region* r = find_region(lo);
        if (!r || !r->watch || hi > r->base + r->size) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 1;
        }
        use_uffd = r->uffd;
        if (!use_uffd) {
            for (size_t i = (lo - r->base) / kPage, e = (hi - r->base) / kPage; i < e && got < cap; ++i) {
                if (!(r->page[i] & kDirty)) continue;
                addresses[got++] = reinterpret_cast<void*>(r->base + i * kPage);
                if (reset) {
                    r->page[i] = static_cast<uint8_t>((r->page[i] & ~kDirty) | kArmed);
                    apply(r, i, 1);
                }
            }
        }
    }
    if (use_uffd) {
        uintptr_t at = lo;
        PmRegion vec[256];
        while (at < hi && got < cap) {
            PmScanArg arg{};
            arg.size = sizeof arg;
            arg.flags = kPmCheckWpAsync | (reset ? kPmWpMatching : 0);
            arg.start = at;
            arg.end = hi;
            arg.vec = reinterpret_cast<uint64_t>(vec);
            arg.vec_len = 256;
            arg.max_pages = cap - got;   // only what is reported is reset
            arg.category_mask = kPageIsWritten;
            arg.return_mask = kPageIsWritten;
            const long n = ioctl(g_pagemap, NXRT_PAGEMAP_SCAN, &arg);
            if (n < 0) {
                set_error_from_errno();
                return 1;
            }
            for (long k = 0; k < n && got < cap; ++k) {
                for (uint64_t p = vec[k].start; p < vec[k].end && got < cap; p += kPage) addresses[got++] = reinterpret_cast<void*>(p);
            }
            if (arg.walk_end <= at) break;
            at = arg.walk_end;
        }
    }
    *count = got;
    return 0;
}

UINT ResetWriteWatch(LPVOID base, SIZE_T size) {
    const uintptr_t lo = round_down(reinterpret_cast<uintptr_t>(base), kPage);
    const uintptr_t hi = round_up(reinterpret_cast<uintptr_t>(base) + size, kPage);
    Guard g(g_lock);
    Region* r = find_region(lo);
    if (!r || !r->watch || hi > r->base + r->size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 1;
    }
    if (r->uffd) {
        uffdio_writeprotect wp{};
        wp.range = {lo, hi - lo};
        wp.mode = UFFDIO_WRITEPROTECT_MODE_WP;
        if (ioctl(g_uffd, UFFDIO_WRITEPROTECT, &wp) != 0) {
            set_error_from_errno();
            return 1;
        }
    } else {
        const size_t first = (lo - r->base) / kPage, n = (hi - lo) / kPage;
        for (size_t i = first; i < first + n; ++i) r->page[i] = static_cast<uint8_t>((r->page[i] & ~kDirty) | kArmed);
        apply(r, first, n);
    }
    return 0;
}

HANDLE CreateFileMappingA(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD protect, DWORD sizeHi, DWORD sizeLo, LPCSTR name) {
    if (file != INVALID_HANDLE_VALUE || name) {   // only anonymous, pagefile-backed sections are used
        SetLastError(ERROR_NOT_SUPPORTED);
        return nullptr;
    }
    const size_t size = round_up((static_cast<uint64_t>(sizeHi) << 32) | sizeLo, kPage);
    if (!size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    auto* s = new Section();
    s->fd = static_cast<int>(syscall(SYS_memfd_create, "nxrt-section", MFD_CLOEXEC));
    s->size = size;
    s->pages = size / kPage;
    s->protect = protect & 0xff;
    s->committed = map_bytes(s->pages);
    if (s->fd < 0 || !s->committed || ftruncate(s->fd, static_cast<off_t>(size)) != 0) {
        set_error_from_errno();
        s->release();
        return nullptr;
    }
    if (!(protect & SEC_RESERVE)) memset(s->committed, 1, s->pages);
    return to_handle(s);
}

HANDLE CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES sa, DWORD protect, DWORD sizeHi, DWORD sizeLo, LPCWSTR name) {
    return CreateFileMappingA(file, sa, protect, sizeHi, sizeLo, name ? "named" : nullptr);
}

LPVOID MapViewOfFileEx(HANDLE h, DWORD access, DWORD offHi, DWORD offLo, SIZE_T size, LPVOID base) {
    Section* s = as<Section>(h, Kind::Section);
    if (!s) {
        SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    const uint64_t off = (static_cast<uint64_t>(offHi) << 32) | offLo;
    if (off >= s->size || (off & (kGranularity - 1))) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const size_t len = round_up(size ? size : s->size - off, kPage);
    if (off + len > s->size || (reinterpret_cast<uintptr_t>(base) & (kGranularity - 1))) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const bool exec = (access & FILE_MAP_EXECUTE) != 0;
    const uint8_t code = (access & FILE_MAP_WRITE) ? (exec ? kRWX : kRW) : (exec ? kRX : kR);
    Guard g(g_lock);
    void* p = mmap(base, len, PROT_NONE, MAP_SHARED | MAP_NORESERVE | (base ? fixed_flag(reinterpret_cast<uintptr_t>(base), len) : 0), s->fd, static_cast<off_t>(off));
    if (p == MAP_FAILED || (base && p != base)) {
        if (p != MAP_FAILED) munmap(p, len);
        SetLastError(ERROR_INVALID_ADDRESS);
        return nullptr;
    }
    auto* r = new Region();
    r->base = reinterpret_cast<uintptr_t>(p);
    r->size = len;
    r->alloc_protect = page_of(code);
    r->section = s;
    r->section_page = off / kPage;
    r->view_prot = code;
    r->page = map_bytes(len / kPage);
    if (!r->page) {
        release_range(p, len);
        delete r;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    for (size_t i = 0; i < len / kPage; ++i) {
        if (s->committed[r->section_page + i]) r->page[i] = static_cast<uint8_t>(kCommitted | code);
    }
    apply(r, 0, r->npages());
    s->add_ref();
    s->views.push_back(r);
    regions()[r->base] = r;
    return p;
}

LPVOID MapViewOfFile(HANDLE h, DWORD access, DWORD offHi, DWORD offLo, SIZE_T size) {
    return MapViewOfFileEx(h, access, offHi, offLo, size, nullptr);
}

BOOL UnmapViewOfFile(LPCVOID base) {
    Region* dead = nullptr;
    Section* s = nullptr;
    {
        Guard g(g_lock);
        Region* r = find_region(reinterpret_cast<uintptr_t>(base));
        if (!r || !r->section || r->base != reinterpret_cast<uintptr_t>(base)) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return FALSE;
        }
        s = r->section;
        drop_region_locked(r);
        dead = r;
    }
    delete dead;
    s->release();
    return TRUE;
}

BOOL FlushViewOfFile(LPCVOID, SIZE_T) { return TRUE; }
BOOL FlushInstructionCache(HANDLE, LPCVOID, SIZE_T) { return TRUE; }   // x86-64 keeps them coherent

BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX m) {
    struct sysinfo si{};
    if (sysinfo(&si) != 0) return FALSE;
    uint64_t avail = static_cast<uint64_t>(si.freeram) * si.mem_unit;
    if (FILE* f = fopen("/proc/meminfo", "re")) {
        char line[128];
        unsigned long long kb;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) avail = kb << 10;
        }
        fclose(f);
    }
    const uint64_t total = static_cast<uint64_t>(si.totalram) * si.mem_unit;
    m->ullTotalPhys = total;
    m->ullAvailPhys = avail;
    m->ullTotalPageFile = total + static_cast<uint64_t>(si.totalswap) * si.mem_unit;
    m->ullAvailPageFile = avail + static_cast<uint64_t>(si.freeswap) * si.mem_unit;
    m->ullTotalVirtual = 0x7ffffffff000ull;
    m->ullAvailVirtual = 0x7ffffffff000ull;
    m->ullAvailExtendedVirtual = 0;
    m->dwMemoryLoad = total ? static_cast<DWORD>(100 - avail * 100 / total) : 0;
    return TRUE;
}

void GetSystemInfo(LPSYSTEM_INFO si) {
    memset(si, 0, sizeof *si);
    si->wProcessorArchitecture = 9;   // AMD64
    si->dwPageSize = static_cast<DWORD>(kPage);
    si->lpMinimumApplicationAddress = reinterpret_cast<void*>(kGranularity);
    si->lpMaximumApplicationAddress = reinterpret_cast<void*>(0x7ffffffeffffull);
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    si->dwNumberOfProcessors = static_cast<DWORD>(n > 0 ? n : 1);
    si->dwActiveProcessorMask = si->dwNumberOfProcessors >= 64 ? ~0ull : ((1ull << si->dwNumberOfProcessors) - 1);
    si->dwAllocationGranularity = static_cast<DWORD>(kGranularity);
}

DWORD GetActiveProcessorCount(WORD) {
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return static_cast<DWORD>(n > 0 ? n : 1);
}
