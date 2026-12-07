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