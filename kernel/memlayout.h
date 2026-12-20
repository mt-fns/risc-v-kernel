#pragma once
#include "memory.h" // PAGE_SIZE, used by TRAMPOLINE / TRAPFRAME


extern char __kernel_base[];         // start of the kernel image
extern char __trampoline[];          // trampoline page (inside .text)
extern char __etext[];               // end of kernel text
extern char __bss[], __bss_end[];    // .bss bounds
extern char __stack_top[];           // top of the boot stack
extern char __free_ram[], __free_ram_end[]; // physical pages for kalloc

// this is the start address of our user application
#define USER_BASE 0x1000000
// num pages to be allocated for user stack

#define USER_STACK 1
// trap frame and trampoline pages
// taken from xv6
// one beyond the highest possible virtual address.
// MAXVA is actually one bit less than the max allowed by
// Sv39, to avoid having to sign-extend virtual addresses
// that have the high bit set.
#define MAXVA 0x4000000000
#define TRAMPOLINE (MAXVA - PAGE_SIZE)
#define TRAPFRAME (TRAMPOLINE - PAGE_SIZE)
