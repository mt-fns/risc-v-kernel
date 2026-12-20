#include "types.h"

// "\x7FELF" in little endian
#define ELF_MAGIC 0x464C457FU 

// Taken from xv6
struct elf_header {
    uint32_t magic;
    uint8_t elf[12];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t ph_off;
    uint64_t sh_off;
    uint32_t flags;
    uint16_t eh_size;
    uint16_t phent_size;
    uint16_t ph_num;
    uint16_t shent_size;
    uint16_t sh_num;
    uint16_t shstr_idx;
};

struct prog_header {
    uint32_t type;
    uint32_t flags;
    uint64_t off;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
};