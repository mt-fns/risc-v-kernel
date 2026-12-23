#pragma once
#include "defs.h"
#include "memory.h"
#include "sbi.h"

#define SATP_SV39 (8ULL << 60)

#define PAGE_V    (1 << 0)   // valid bit
#define PAGE_R    (1 << 1)   // readable
#define PAGE_W    (1 << 2)   // writable
#define PAGE_X    (1 << 3)   // executable
#define PAGE_U    (1 << 4)   // user (accessible in user mode)
#define PAGE_G    (1 << 5)   // global (present in every address space)
#define PAGE_A    (1 << 6)   // accessed
#define PAGE_D    (1 << 7)   // dirty

#define PTE2PA(pte)     (((pte) >> 10) << 12)
#define PA2PTE(pa)      (((uint64_t)(pa) >> 12) << 10)
#define PTE_FLAGS(pte)  ((pte) & 0x3FF)