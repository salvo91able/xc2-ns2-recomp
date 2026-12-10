// SPDX-License-Identifier: GPL-3.0-or-later
// HANDLE bookkeeping and the file calls. Paths arrive as UTF-8 or wide; backslashes are accepted as separators.
#include "win_internal.h"

#include <climits>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <string>

namespace nxrt::compat {

HANDLE to_handle(Object* o) { return static_cast<HANDLE>(o); }

Object* from_handle(HANDLE h) {
    const auto v = reinterpret_cast<LONG_PTR>(h);
    if (v == -2) return current_thread_object();
    if (v <= 0xffff) return nullptr;
    auto* o = static_cast<Object*>(h);
    return o->magic == Object::kMagic ? o : nullptr;
}

void set_error_from_errno() {
    DWORD e;
    switch (errno) {
        case 0: e = ERROR_SUCCESS; break;
        case ENOENT: e = ERROR_FILE_NOT_FOUND; break;
        case ENOTDIR: e = ERROR_PATH_NOT_FOUND; break;
        case EACCES:
        case EPERM: e = ERROR_ACCESS_DENIED; break;
        case EEXIST: e = ERROR_ALREADY_EXISTS; break;
        case ENOMEM: e = ERROR_NOT_ENOUGH_MEMORY; break;
        case EBADF: e = ERROR_INVALID_HANDLE; break;
        default: e = ERROR_INVALID_PARAMETER; break;
    }
    SetLastError(e);
}

}  // namespace nxrt::compat

using namespace nxrt::compat;

namespace {

struct FileObject : Object {
    FileObject() : Object(Kind::File) {}
    ~FileObject() override {
        if (fd >= 0) close(fd);
    }
    int fd = -1;
};

std::string narrow(LPCWSTR w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string native(LPCSTR p) {
    std::string s = p ? p : "";
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

FILETIME filetime_of(const timespec& t) {
    const uint64_t v = (static_cast<uint64_t>(t.tv_sec) + 11644473600ull) * 10000000ull + static_cast<uint64_t>(t.tv_nsec) / 100;
    return FILETIME{static_cast<DWORD>(v), static_cast<DWORD>(v >> 32)};
}

DWORD attributes_of(const struct stat& st) {
    DWORD a = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (!(st.st_mode & S_IWUSR)) a |= FILE_ATTRIBUTE_READONLY;
    return a;
}

int fd_of(HANDLE h) {
    FileObject* f = as<FileObject>(h, Kind::File);
    if (!f) {
        SetLastError(ERROR_INVALID_HANDLE);
        return -1;
    }
    return f->fd;
}

}  // namespace

namespace nxrt::compat {
int fd_of_handle(HANDLE h) {
    FileObject* f = as<FileObject>(h, Kind::File);
    return f ? f->fd : -1;
}
}  // namespace nxrt::compat

BOOL CloseHandle(HANDLE h) {
    const auto v = reinterpret_cast<LONG_PTR>(h);
    if (v == -1 || v == -2) return TRUE;   // pseudo handles
    Object* o = from_handle(h);
    if (!o) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    o->release();
    return TRUE;
}

BOOL DuplicateHandle(HANDLE, HANDLE src, HANDLE, HANDLE* dst, DWORD, BOOL, DWORD options) {
    Object* o = from_handle(src);
    if (!o || !dst) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    o->add_ref();
    *dst = to_handle(o);
    if (options & DUPLICATE_CLOSE_SOURCE) CloseHandle(src);
    return TRUE;
}

HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD flags, HANDLE) {
    int of = O_CLOEXEC;
    const bool r = (access & (GENERIC_READ | GENERIC_ALL)) != 0;
    const bool w = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_APPEND_DATA)) != 0;
    of |= (r && w) ? O_RDWR : w ? O_WRONLY : O_RDONLY;
    if (access & FILE_APPEND_DATA) of |= O_APPEND;
    switch (disposition) {
        case CREATE_NEW: of |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: of |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS: of |= O_CREAT; break;
        case TRUNCATE_EXISTING: of |= O_TRUNC; break;
        default: break;
    }
    if (flags & FILE_FLAG_WRITE_THROUGH) of |= O_DSYNC;
    const int fd = open(native(path).c_str(), of, 0644);
    if (fd < 0) {
        set_error_from_errno();
        return INVALID_HANDLE_VALUE;
    }
    struct stat st{};
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        close(fd);
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    if (flags & FILE_FLAG_SEQUENTIAL_SCAN) posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
    if (flags & FILE_FLAG_RANDOM_ACCESS) posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
    auto* f = new FileObject();
    f->fd = fd;
    SetLastError(ERROR_SUCCESS);
    return to_handle(f);
}
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE t) {
    return CreateFileA(narrow(path).c_str(), access, share, sa, disposition, flags, t);
}

BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    if (got) *got = 0;
    const int fd = fd_of(h);
    if (fd < 0) return FALSE;
    off_t at = ov ? static_cast<off_t>((static_cast<uint64_t>(ov->OffsetHigh) << 32) | ov->Offset) : 0;
    DWORD done = 0;
    // The kernel cannot copy into pages we keep protected (write tracking); a bounce buffer lets the fault handler see
    // the write instead of read() failing with EFAULT.
    bool bounce = false;
    static thread_local char tmp[64 * 1024];
    while (done < n) {
        char* dst = static_cast<char*>(buf) + done;
        const size_t len = bounce ? std::min<size_t>(n - done, sizeof tmp) : n - done;
        const ssize_t r = ov ? pread(fd, bounce ? tmp : dst, len, at + done) : read(fd, bounce ? tmp : dst, len);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EFAULT && !bounce) {
                bounce = true;
                continue;
            }
            set_error_from_errno();
            return FALSE;
        }
        if (r == 0) break;
        if (bounce) memcpy(dst, tmp, static_cast<size_t>(r));
        done += static_cast<DWORD>(r);
    }
    if (got) *got = done;
    if (ov && done == 0 && n) {
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }
    return TRUE;
}

BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov) {
    if (put) *put = 0;
    const int fd = fd_of(h);
    if (fd < 0) return FALSE;
    const off_t at = ov ? static_cast<off_t>((static_cast<uint64_t>(ov->OffsetHigh) << 32) | ov->Offset) : 0;
    DWORD done = 0;
    while (done < n) {
        const char* src = static_cast<const char*>(buf) + done;
        const ssize_t r = ov ? pwrite(fd, src, n - done, at + done) : write(fd, src, n - done);
        if (r < 0) {
            if (errno == EINTR) continue;
            set_error_from_errno();
            return FALSE;
        }
        done += static_cast<DWORD>(r);
    }
    if (put) *put = done;
    return TRUE;
}

BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER pos, DWORD method) {
    const int fd = fd_of(h);
    if (fd < 0) return FALSE;
    const off_t r = lseek(fd, dist.QuadPart, method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END);
    if (r < 0) {
        set_error_from_errno();
        return FALSE;
    }
    if (pos) pos->QuadPart = r;
    return TRUE;
}
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size) {
    const int fd = fd_of(h);
    struct stat st{};
    if (fd < 0 || fstat(fd, &st) != 0) return FALSE;
    size->QuadPart = st.st_size;
    return TRUE;
}
BOOL SetEndOfFile(HANDLE h) {
    const int fd = fd_of(h);
    if (fd < 0) return FALSE;
    const off_t at = lseek(fd, 0, SEEK_CUR);
    return at >= 0 && ftruncate(fd, at) == 0;
}
BOOL FlushFileBuffers(HANDLE h) {
    const int fd = fd_of(h);
    return fd >= 0 && fdatasync(fd) == 0;
}

DWORD GetFileAttributesA(LPCSTR path) {
    struct stat st{};
    if (stat(native(path).c_str(), &st) != 0) {
        set_error_from_errno();
        return INVALID_FILE_ATTRIBUTES;
    }
    return attributes_of(st);
}
DWORD GetFileAttributesW(LPCWSTR path) { return GetFileAttributesA(narrow(path).c_str()); }
BOOL SetFileAttributesA(LPCSTR path, DWORD attr) {
    struct stat st{};
    const std::string p = native(path);
    if (stat(p.c_str(), &st) != 0) return FALSE;
    const mode_t m = (attr & FILE_ATTRIBUTE_READONLY) ? (st.st_mode & ~mode_t(0222)) : (st.st_mode | 0200);
    return chmod(p.c_str(), m & 07777) == 0;
}
BOOL SetFileAttributesW(LPCWSTR path, DWORD attr) { return SetFileAttributesA(narrow(path).c_str(), attr); }

BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS, LPVOID data) {
    struct stat st{};
    if (stat(native(path).c_str(), &st) != 0) {
        set_error_from_errno();
        return FALSE;
    }
    auto* d = static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(data);
    d->dwFileAttributes = attributes_of(st);
    d->ftCreationTime = filetime_of(st.st_ctim);
    d->ftLastAccessTime = filetime_of(st.st_atim);
    d->ftLastWriteTime = filetime_of(st.st_mtim);
    d->nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
    d->nFileSizeLow = static_cast<DWORD>(st.st_size);
    return TRUE;
}
BOOL GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID data) { return GetFileAttributesExA(narrow(path).c_str(), level, data); }

BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags) {
    const std::string a = native(from), b = native(to);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && access(b.c_str(), F_OK) == 0) {
        SetLastError(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    if (rename(a.c_str(), b.c_str()) != 0) {
        set_error_from_errno();
        return FALSE;
    }
    return TRUE;
}
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags) { return MoveFileExA(narrow(from).c_str(), narrow(to).c_str(), flags); }

BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL failIfExists) {
    FILE* in = fopen(native(from).c_str(), "rbe");
    if (!in) {
        set_error_from_errno();
        return FALSE;
    }
    FILE* out = fopen(native(to).c_str(), failIfExists ? "wbxe" : "wbe");
    if (!out) {
        set_error_from_errno();
        fclose(in);
        return FALSE;
    }
    char b[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(b, 1, sizeof b, in)) > 0) ok = ok && fwrite(b, 1, n, out) == n;
    fclose(in);
    ok = fclose(out) == 0 && ok;
    return ok;
}
BOOL DeleteFileA(LPCSTR path) {
    if (unlink(native(path).c_str()) == 0) return TRUE;
    set_error_from_errno();
    return FALSE;
}
BOOL DeleteFileW(LPCWSTR path) { return DeleteFileA(narrow(path).c_str()); }
BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES) {
    if (mkdir(native(path).c_str(), 0755) == 0) return TRUE;
    set_error_from_errno();
    return FALSE;
}
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa) { return CreateDirectoryA(narrow(path).c_str(), sa); }

DWORD GetFullPathNameA(LPCSTR path, DWORD n, LPSTR out, LPSTR* filePart) {
    std::string p = native(path);
    if (p.empty() || p[0] != '/') {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) return 0;
        p = std::string(cwd) + "/" + p;
    }
    if (p.size() + 1 > n) return static_cast<DWORD>(p.size() + 1);
    memcpy(out, p.c_str(), p.size() + 1);
    if (filePart) {
        char* s = strrchr(out, '/');
        *filePart = s && s[1] ? s + 1 : nullptr;
    }
    return static_cast<DWORD>(p.size());
}
DWORD GetTempPathA(DWORD n, LPSTR out) {
    const char* t = getenv("TMPDIR");
    std::string p = std::string(t && *t ? t : "/tmp") + "/";
    if (p.size() + 1 > n) return static_cast<DWORD>(p.size() + 1);
    memcpy(out, p.c_str(), p.size() + 1);
    return static_cast<DWORD>(p.size());
}

FILE* _wfopen(const wchar_t* path, const wchar_t* mode) {
    std::string m = narrow(mode);
    m.erase(std::remove(m.begin(), m.end(), 't'), m.end());
    return fopen(native(narrow(path).c_str()).c_str(), m.c_str());
}
