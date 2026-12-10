// SPDX-License-Identifier: GPL-3.0-or-later
#include <nxrt_elf.h>

#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

std::vector<std::pair<uint64_t, std::string>> nxrt_elf_functions(const std::string& path) {
    std::vector<std::pair<uint64_t, std::string>> out;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    struct stat st{};
    void* map = MAP_FAILED;
    if (fstat(fd, &st) == 0 && st.st_size > static_cast<off_t>(sizeof(Elf64_Ehdr)))
        map = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return out;
    const auto* base = static_cast<const char*>(map);
    const size_t size = static_cast<size_t>(st.st_size);
    const auto* eh = reinterpret_cast<const Elf64_Ehdr*>(base);
    const auto fits = [size](uint64_t off, uint64_t len) { return off <= size && len <= size - off; };
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) == 0 && eh->e_ident[EI_CLASS] == ELFCLASS64 &&
        fits(eh->e_phoff, static_cast<uint64_t>(eh->e_phnum) * sizeof(Elf64_Phdr)) &&
        fits(eh->e_shoff, static_cast<uint64_t>(eh->e_shnum) * sizeof(Elf64_Shdr))) {
        uint64_t load = UINT64_MAX;
        const auto* ph = reinterpret_cast<const Elf64_Phdr*>(base + eh->e_phoff);
        for (int i = 0; i < eh->e_phnum; ++i)
            if (ph[i].p_type == PT_LOAD) load = std::min<uint64_t>(load, ph[i].p_vaddr);
        const auto* sh = reinterpret_cast<const Elf64_Shdr*>(base + eh->e_shoff);
        const Elf64_Shdr* table = nullptr;
        for (const uint32_t want : {SHT_SYMTAB, SHT_DYNSYM}) {
            for (int i = 0; i < eh->e_shnum && !table; ++i)
                if (sh[i].sh_type == want) table = &sh[i];
        }
        if (table && table->sh_link < eh->e_shnum && fits(table->sh_offset, table->sh_size)) {
            const Elf64_Shdr& str = sh[table->sh_link];
            if (fits(str.sh_offset, str.sh_size)) {
                const auto* sym = reinterpret_cast<const Elf64_Sym*>(base + table->sh_offset);
                for (size_t i = 0, n = table->sh_size / sizeof(Elf64_Sym); i < n; ++i) {
                    if (ELF64_ST_TYPE(sym[i].st_info) != STT_FUNC || !sym[i].st_value || sym[i].st_name >= str.sh_size) continue;
                    const char* name = base + str.sh_offset + sym[i].st_name;
                    const size_t len = strnlen(name, str.sh_size - sym[i].st_name);
                    if (len && sym[i].st_value >= load) out.emplace_back(sym[i].st_value - load, std::string(name, len));
                }
            }
        }
    }
    munmap(map, size);
    return out;
}
