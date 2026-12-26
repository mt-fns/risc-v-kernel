#include "proc.h"
#include "defs.h"
#include "memlayout.h"
#include "memory.h"
#include "types.h"
#include "vm.h"

extern char _binary_cat_elf_start[], _binary_cat_elf_end[];
extern char _binary_shell_elf_start[], _binary_shell_elf_end[];

// all processes
struct process processes[PROCS_MAX];

// used for yielding
struct process *idle_process;
// first user process, set by kernel_main
struct process *init_proc;
struct process *running_process;

// scheduler process that yield switches to
// we really only need the sp here
struct process scheduler;

// list of embedded elf files for user level programs
struct proc_binary proc_binaries[] = {
    {"/cat", _binary_cat_elf_start, _binary_cat_elf_end},
    {"/shell", _binary_shell_elf_start, _binary_shell_elf_end}
};

__attribute__((naked)) void switch_context(uint64_t *prev_sp,
                                           uint64_t *next_sp) {
    __asm__ __volatile__(
        "addi sp, sp, -13 * 8\n"    // reserve space for 13 8-byte registers on the stack
        "sd ra,  0  * 8(sp)\n"
        "sd s0,  1  * 8(sp)\n"
        "sd s1,  2  * 8(sp)\n"
        "sd s2,  3  * 8(sp)\n"
        "sd s3,  4  * 8(sp)\n"
        "sd s4,  5  * 8(sp)\n"
        "sd s5,  6  * 8(sp)\n"
        "sd s6,  7  * 8(sp)\n"
        "sd s7,  8  * 8(sp)\n"
        "sd s8,  9  * 8(sp)\n"
        "sd s9,  10 * 8(sp)\n"
        "sd s10, 11 * 8(sp)\n"
        "sd s11, 12 * 8(sp)\n"

        "sd sp, (a0)\n"         // save modified stack pointer to the previous process's stack pointer (in the process struct)
        "ld sp, (a1)\n"         // switch actual stack pointer to next_sp here

        "ld ra,  0  * 8(sp)\n"  // set ra to this process's entry function (the ret gets called later on)
        "ld s0,  1  * 8(sp)\n"  
        "ld s1,  2  * 8(sp)\n"
        "ld s2,  3  * 8(sp)\n"
        "ld s3,  4  * 8(sp)\n"
        "ld s4,  5  * 8(sp)\n"
        "ld s5,  6  * 8(sp)\n"
        "ld s6,  7  * 8(sp)\n"
        "ld s7,  8  * 8(sp)\n"
        "ld s8,  9  * 8(sp)\n"
        "ld s9,  10 * 8(sp)\n"
        "ld s10, 11 * 8(sp)\n"
        "ld s11, 12 * 8(sp)\n"
        "addi sp, sp, 13 * 8\n"  // we've popped 13 4-byte registers from the stack
        "ret\n"
    );
}

void yield(void) {
    uint64_t *curr_process_sp = &running_process->sp;
    printf("Currently running proc: %d\n", running_process->pid);
    switch_context(curr_process_sp, &scheduler.sp);
}

pagetable_t create_proc_pt(struct process *p) {
    uint64_t *page_table = (uint64_t *) kalloc();
    if (!page_table)
        PANIC("create process: no memory");

    // map trampoline page
    if (map_pages(page_table, TRAMPOLINE, PAGE_SIZE, (uint64_t)__trampoline, PAGE_R | PAGE_X) < 0)
        PANIC("create process: allocating trampoline frame pt");

    // map trap frame
    if (map_pages(page_table, TRAPFRAME, PAGE_SIZE, (uint64_t)(p->trapframe), PAGE_R | PAGE_W) < 0)
        PANIC("create process: allocating trap frame pt");

    return page_table;
}

// pc here points to the entry point of the process
struct process *create_process(const void *image, size_t image_size) {
    // Find an unused process control structure.
    struct process *proc = NULL;
    int i;
    for (i = 0; i < PROCS_MAX; i++) {
        if (processes[i].state == UNUSED) {
            proc = &processes[i];
            break;
        }
    }

    if (!proc)
        PANIC("create process: no free process slots");

    // Stack callee-saved registers. These register values will be restored in
    // the first context switch in switch_context.
    uint64_t *sp = (uint64_t *) &proc->stack[sizeof(proc->stack)];
    *--sp = 0;                      // s11
    *--sp = 0;                      // s10
    *--sp = 0;                      // s9
    *--sp = 0;                      // s8
    *--sp = 0;                      // s7
    *--sp = 0;                      // s6
    *--sp = 0;                      // s5
    *--sp = 0;                      // s4
    *--sp = 0;                      // s3
    *--sp = 0;                      // s2
    *--sp = 0;                      // s1
    *--sp = 0;                      // s0
    *--sp = (uint64_t) user_entry;          // ra

    uint64_t *page_table = (uint64_t *) kalloc();
    if (!page_table)
        PANIC("create process: no memory");

    // map kernel pages

    // paddr_t paddr = (paddr_t) __kernel_base;
    // size_t size = ((uint64_t) __free_ram_end) - ((uint64_t) __kernel_base);
    // printf("size: %x\n", size);
    // if (map_pages(page_table, paddr, size, paddr, PAGE_R | PAGE_W | PAGE_X) < 0) {
    //     PANIC("kernel map pages");
    // }

    // allocate trap frame & set kernel states
    if ((proc->trapframe = (struct trap_frame *)kalloc()) == 0) {
        PANIC("create process: allocating trap frame");
    }

    proc->trapframe->kernel_satp = read_satp();
    // point to the top (base) of the kernel stack
    proc->trapframe->kernel_sp = (uint64_t)&proc->stack[sizeof(proc->stack)];
    proc->trapframe->user_trap_handler = (uint64_t)handle_user_trap;
    // when we return to user mode via sret for the first time, we'll read 
    // the target address from this register
    proc->trapframe->epc = USER_BASE;

    // map user pages
    uint64_t off;
    for (off = 0; off < image_size; off += PAGE_SIZE) {
        paddr_t page = (paddr_t) kalloc();
        if (!page) 
            PANIC("create process: no memory");
        
        // handle the case where the data to be copied is smaller than the
        // page size
        size_t remaining = image_size - off;
        size_t copy_size = PAGE_SIZE <= remaining ? PAGE_SIZE : remaining;
    
        // Fill and map the page.
        memcpy((void *) page, image + off, copy_size);
        if (!map_page(page_table, USER_BASE + off, page,
                      PAGE_U | PAGE_R | PAGE_W | PAGE_X)) {
            PANIC("create process: user map pages");
        }
    }
    proc->pt_sz = off;

    // map trampoline page
    if (map_pages(page_table, TRAMPOLINE, PAGE_SIZE, (uint64_t)__trampoline, PAGE_R | PAGE_X) < 0) {
        PANIC("create process: allocating trampoline frame pt");
    }

    // map trap frame
    if (map_pages(page_table, TRAPFRAME, PAGE_SIZE, (uint64_t)(proc->trapframe), PAGE_R | PAGE_W) < 0) {
        PANIC("create process: allocating trap frame pt");
    }

    proc->pid = i;

    proc->chan = 0;
    proc->state = RUNNABLE;
    proc->sp = (uint64_t) sp;
    proc->page_table = page_table;
    proc->parent = 0;
    proc->killed = 0;
    
    return proc;
}

struct process *current_proc(void) {
    return running_process;
}

// Initialises running_process to an idle process.
// Called by kernel_main
void init_idle_proc() {
    idle_process = create_process(NULL, 0);
    idle_process->pid = 0;
    running_process = idle_process;
}

// Pick a RUNNABLE process to dispatch
void schedule() {    
    int running_idx = 0;

    for(;;) {
        struct process *runnable_process = idle_process;
        
        running_idx = running_idx >= PROCS_MAX ? (running_idx % PROCS_MAX) : running_idx;

        for (int i = running_idx; i < PROCS_MAX; i++) {
            // note: pid 0 is the idle process which is not runnable
            if (processes[i].state == RUNNABLE && processes[i].pid > 0) {
                running_idx = i;
                runnable_process = &processes[i];
                break;
            }
        }

        if (runnable_process == idle_process) {
            // no proc ready to run from this index forward, we reset the index
            printf("No processes ready\n");
            running_idx = 0;
            continue;
        }

        uint64_t *next_process_sp = &runnable_process->sp;
        printf("Target process id: %d\n", runnable_process->pid);

        running_process = runnable_process;
        switch_context(&scheduler.sp, next_process_sp);
    }
}

void free_process_pagetable(pagetable_t pt, uint64_t size) {
    unmap_pages(pt, TRAMPOLINE, 1, 0);
    unmap_pages(pt, TRAPFRAME, 1, 0);
    free_pages(pt, size);
}

void free_process(struct process *p) {
    if (p->trapframe)
        kfree((void *)p->trapframe);
    if (p->page_table) 
        free_process_pagetable(p->page_table, p->pt_sz);
    p->trapframe = 0;
    p->page_table = 0;
    p->pt_sz = 0;
    p->pid = 0;
    p->chan = 0;
    p->state = UNUSED;
}

// TODO: add proper locking to all the functions below (p lock, wait lock)
int fork() {
    // TODO: a lot of these functions PANIC instead of returning an error code and continuing
    // need to change that so the kernel can keep going if a minor function errors out
    struct process *child_proc = create_process(NULL, 0);

    // TODO: check if this pt_sz is correct
    copy_user_pages(running_process->page_table, child_proc->page_table, running_process->pt_sz);
    child_proc->pt_sz = running_process->pt_sz;

    // TODO: check if sp is set correctly cause we reset it here to the parent's
    // whereas the child sp has not been changed
    *(child_proc->trapframe) = *(running_process->trapframe);
    child_proc->trapframe->kernel_sp = (uint64_t)&child_proc->stack[sizeof(child_proc->stack)];
    child_proc->trapframe->a0 = 0; // return 0 in child proc
    child_proc->parent = running_process;

    child_proc->state = RUNNABLE;
    return child_proc->pid;
}

void prepare_sleep(void* chan) {
    if (chan == 0) {
        return;
    }
    running_process->chan = chan;
}

void sleep() {
    if (running_process->chan != 0) {
        running_process->state = SLEEPING;
        yield();
    }
}


// Reparent p's children to the init proc
void reparent(struct process *p) {
    for (int i = 0; i < PROCS_MAX; i++) {
        if (processes[i].state != UNUSED && processes[i].parent == p) {
            processes[i].parent = init_proc;
            wakeup(init_proc);
        }
    }
}   

void wakeup(void *chan) {
    if (chan == 0) {
        return;
    }

    for (int i = 0; i < PROCS_MAX; i++) {
        if (processes[i].chan == chan) {
            processes[i].chan = 0;

            if (processes[i].state == SLEEPING) {
                processes[i].state = RUNNABLE;
            }
        }
    }
}

int wait() {
    int parent_pid = running_process->pid;
    int found_children = 0;

    for (;;) {
        for (int i = 0; i < PROCS_MAX; i++) {
            struct process *child_proc = &processes[i];

            if (child_proc->parent && child_proc->parent->pid == parent_pid) {
                found_children = 1;
                if (child_proc->state == ZOMBIE) {
                    // TODO: add copyout child exit status
                    int child_pid = child_proc->pid;
                    child_proc->parent = 0;
                    free_process(child_proc);
                    return child_pid;
                }
            }
        }

        if (!found_children) {
            return -1;
        }

        // children are still running
        prepare_sleep(running_process);
        sleep();
    }

    return 0;
}

void exit() {
    // must not exit from idle proc or init proc
    if (running_process == idle_process || running_process == init_proc) {
        PANIC("exit from idle or init");
    }

    reparent(running_process);

    running_process->state = ZOMBIE;

    // TODO: add and set exit status of the process
    printf("WAKING UP PARENT: %d\n", running_process->parent->pid);
    wakeup(running_process->parent);
    yield();
    PANIC("zombie exit");
}

// Search proc_binaries for a binary with name 'path'.
// Return -1 if not found
int find_proc_bin(char *path, struct proc_binary **proc_bin) {
    int n_bins = sizeof(proc_binaries) / sizeof(struct proc_binary);

    for (int i = 0; i < n_bins; i++) {
        if (strcmp(proc_binaries[i].name, path) == 0) {
            *proc_bin = &proc_binaries[i];
            return 0;
        }
    }

    return -1;
}

// Translate ELF permissions to PTE permissions
int flag_to_perms(int flags) {
    int perm = 0;
    if (flags & 0x1)
        perm = PAGE_X;
    if (flags & 0x2)
        perm |= PAGE_W;
    return perm;
}

int loadseg(pagetable_t pt, vaddr_t va, struct proc_binary *bin, uint32_t offset, uint32_t size) {
    uint32_t n;
    uint64_t pa;

    for (uint32_t i = 0; i < size; i += PAGE_SIZE) {
        pa = walkaddr(pt, va + i);
        if (pa == 0)
            PANIC("loadseg: address should exist");

        if (size - i < PAGE_SIZE) {
            n = size - i;
        } else {
            n = PAGE_SIZE;
        }

        memcpy((void *)pa, (bin->start + offset + i),  n);
    }

    return 0;
}

int exec(char *path) {
    struct proc_binary *bin;
    struct elf_header elf;
    struct prog_header ph;

    // TODO: allocate new pt
    pagetable_t proc_pt = 0;
    pagetable_t old_pt = running_process->page_table;
    int res;
    uint64_t sz = USER_BASE;
    uint64_t sp = 0;

    // find and read elf header from the binary of this program
    if ((res = find_proc_bin(path, &bin)) < 0) {
        return res;
    }
    memcpy((void *)&elf, bin->start, sizeof(elf));

    // not an ELF file
    if (elf.magic != ELF_MAGIC) {
        return -1;
    }
    
    if ((proc_pt = create_proc_pt(running_process)) == 0) {
        free_process_pagetable(proc_pt, sz);
        return -1;
    }
    // TODO: check pt allocation here
    for (int i = 0, off = elf.ph_off; i < elf.ph_num; i++, off += sizeof(ph)) {
        // load program header from elf header offset
        memcpy((void *)&ph, (bin->start + off), sizeof(ph));

        if (ph.type != ELF_PROG_LOAD)
            continue;
        if (ph.memsz < ph.filesz) {
            free_process_pagetable(proc_pt, sz);
            return -1;
        }
        if (ph.vaddr + ph.memsz < ph.vaddr) {
            free_process_pagetable(proc_pt, sz);
            return -1;
        }
         
        if (ph.vaddr % PAGE_SIZE != 0) {
            free_process_pagetable(proc_pt, sz);
            return -1;
        }

        uint64_t sz1 = grow_user_pages(proc_pt, sz, ph.vaddr + ph.memsz, flag_to_perms(ph.flags));
        if (sz1 == 0) {
            free_process_pagetable(proc_pt, sz);
            return -1;
        }
        sz = sz1;

        // load segments from the offset in the program header
        if (loadseg(proc_pt, ph.vaddr, bin, ph.off, ph.filesz) < 0) {
            free_process_pagetable(proc_pt, sz);
            return -1;
        }
    }


    // TODO: check pt allocation here
    // allocate proc stack + empty page right below the process's stack 
    // so that it cannot exceed more than what its allocated
    uint64_t oldsz = running_process->pt_sz;
    sz = align_up(sz, PAGE_SIZE);
    uint64_t sz1 = grow_user_pages(proc_pt, sz, sz + (USER_STACK + 1) * PAGE_SIZE, PAGE_W);

    if (sz1 == 0) {
        free_process_pagetable(proc_pt, sz);
        return -1;
    }

    sz = sz1;   
    clear_user_page(proc_pt, sz - (USER_STACK + 1) * PAGE_SIZE);
    sp = sz;
    
    old_pt = running_process->page_table;
    running_process->page_table = proc_pt;
    running_process->pt_sz = sz;

    // set entry point of the new program image when we call sret in kernel return
    running_process->trapframe->epc = elf.entry;
    running_process->trapframe->sp = sp;

    free_process_pagetable(old_pt, oldsz);
    return 0;
}

int getpid() {
    return running_process->pid;
}


// Terminate process PID. Returns 0 or -1 for error    
int kill(int pid) {
    // can't kill the idle process or init process
    if (pid == idle_process->pid || pid == init_proc->pid) {
        return -1;
    }

    for (int i = 0; i < PROCS_MAX; i++) {
        if (processes[i].state != UNUSED && processes[i].pid == pid) {
            if (processes[i].state == SLEEPING) {
                processes[i].state = RUNNABLE;
            }
            processes[i].killed = 1;
            return 0;
        }
    }

    return -1;
}

// Print the slot pid and state of every entry in processes
void print_procs(void) {
    static const char *state_names[] = {
        [UNUSED]   = "UNUSED",
        [USED]     = "USED",
        [SLEEPING] = "SLEEPING",
        [RUNNABLE] = "RUNNABLE",
        [RUNNING]  = "RUNNING",
        [ZOMBIE]   = "ZOMBIE",
    };

    printf("processes\n");
    for (int i = 0; i < PROCS_MAX; i++) {
        struct process *p = &processes[i];
        const char *mark = (p == running_process) ? "*" : " ";

        if (p->state == UNUSED) {
            printf("%s[%d] UNUSED\n", mark, i);
        } else {
            printf("%s[%d] pid=%d %s\n", mark, i, p->pid, state_names[p->state]);
        }
    }
}
