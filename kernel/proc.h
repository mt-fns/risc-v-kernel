#pragma once
#include "defs.h"
#include "memlayout.h"
#include "memory.h"
#include "types.h"
#include "vm.h"
#include "elf.h"

#define PROCS_MAX 8

enum process_state { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

struct proc_binary {
    char *name;
    char *start;
    char *end;
};

struct process {
    // process states
    int pid;
    enum process_state state;
    struct process *parent; // zero if process doesnt have a parent
    void *chan; // channel that this process is waiting on or zero
    vaddr_t sp;          
    uint64_t *page_table;
    size_t pt_sz;  // size of address space in page table
    uint8_t stack[8192]; // kernel stack
    int killed; // used when kill is called on a proc
    struct trap_frame *trapframe;
};

// first user process (pid 1), defined in proc.c
extern struct process *init_proc;

struct trap_frame {
    // stored user registers
    uint64_t ra;
    uint64_t gp;
    uint64_t tp;
    uint64_t t0;
    uint64_t t1;
    uint64_t t2;
    uint64_t t3;
    uint64_t t4;
    uint64_t t5;
    uint64_t t6;
    uint64_t a0;
    uint64_t a1;
    uint64_t a2;
    uint64_t a3;
    uint64_t a4;
    uint64_t a5;
    uint64_t a6;
    uint64_t a7;
    uint64_t s0;
    uint64_t s1;
    uint64_t s2;
    uint64_t s3;
    uint64_t s4;
    uint64_t s5;
    uint64_t s6;
    uint64_t s7;
    uint64_t s8;
    uint64_t s9;
    uint64_t s10;
    uint64_t s11;
    uint64_t sp;
    // kernel states
    uint64_t kernel_sp;
    uint64_t user_trap_handler;
    uint64_t kernel_satp;
    uint64_t epc;
} __attribute__((packed));

