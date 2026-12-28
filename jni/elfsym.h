// find an export of an already loaded library without dlopen (linker namespaces get in the way)
#pragma once
#include <link.h>
#include <string.h>
#include <stdint.h>

struct SymQuery { const char* lib; const char* name; void* out; bool seen; };

static int SymVisit(dl_phdr_info* info, size_t, void* data) {
    SymQuery* q = (SymQuery*)data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, q->lib)) return 0;
    q->seen = true;
    uintptr_t base = info->dlpi_addr;
    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn)*)(base + info->dlpi_phdr[i].p_vaddr);
    if (!dyn) return 0;

    const ElfW(Sym)* symtab = nullptr;
    const char* strtab = nullptr;
    const uint32_t *hash = nullptr, *gnu = nullptr;
    auto abs = [base](uintptr_t p) { return p < base ? base + p : p; };   // bionic leaves offsets, glibc relocates
    for (; dyn->d_tag != DT_NULL; dyn++) {
        if (dyn->d_tag == DT_SYMTAB) symtab = (const ElfW(Sym)*)abs(dyn->d_un.d_ptr);
        if (dyn->d_tag == DT_STRTAB) strtab = (const char*)abs(dyn->d_un.d_ptr);
        if (dyn->d_tag == DT_HASH) hash = (const uint32_t*)abs(dyn->d_un.d_ptr);
        if (dyn->d_tag == DT_GNU_HASH) gnu = (const uint32_t*)abs(dyn->d_un.d_ptr);
    }
    if (!symtab || !strtab) return 0;

    uint32_t count = 0;
    if (hash) count = hash[1];
    else if (gnu) {
        uint32_t nbuckets = gnu[0], first = gnu[1], bloom = gnu[2];
        const uint32_t* buckets = (const uint32_t*)((const ElfW(Addr)*)(gnu + 4) + bloom);
        const uint32_t* chain = buckets + nbuckets;
        uint32_t last = 0;
        for (uint32_t i = 0; i < nbuckets; i++) if (buckets[i] > last) last = buckets[i];
        if (last >= first) { while (!(chain[last - first] & 1)) last++; count = last + 1; }
    }
    for (uint32_t i = 0; i < count; i++)
        if (symtab[i].st_value && !strcmp(strtab + symtab[i].st_name, q->name)) {
            q->out = (void*)(base + symtab[i].st_value);
            return 1;
        }
    return 0;
}
