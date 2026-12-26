#include "selftest.h"
#include "defs.h"
#include "proc.h"
#include "spinlock.h"

paddr_t alloc_pages(uint32_t n);

// defined in kernel.c (pagetable_t is uint64_t *)
uint64_t walk(uint64_t *pagetable, vaddr_t vaddr, int should_alloc);
uint64_t walkaddr(uint64_t *pagetable, vaddr_t vaddr);
int map_pages(uint64_t *pagetable, vaddr_t vaddr, uint64_t size, paddr_t paddr, int perm);
void copy_user_pages(uint64_t *from, uint64_t *to, size_t size);

const char *selftest_current = "(none)";

volatile int selftest_expect_fault;
volatile uint64_t selftest_fault_scause;

static void test_trivial(void) {
    TEST_ASSERT(1 == 1);
}

static void test_string(void) {
    char buf[16];

    strcpy(buf, "hello");
    TEST_ASSERT(strcmp(buf, "hello") == 0);
    TEST_ASSERT(strcmp("abc", "abd") < 0);
    TEST_ASSERT(strcmp("abd", "abc") > 0);

    memset(buf, 'x', 4);
    TEST_ASSERT(buf[0] == 'x' && buf[3] == 'x' && buf[4] == 'o');

    char dst[6];
    memcpy(dst, "world", 6);
    TEST_ASSERT(strcmp(dst, "world") == 0);
}

static void test_alloc_pages(void) {
    uint64_t before = knumfree();
    paddr_t a = (paddr_t) kalloc();
    paddr_t b = (paddr_t) kalloc();
    paddr_t c = (paddr_t) kalloc();

    TEST_ASSERT(is_aligned(a, PAGE_SIZE));
    TEST_ASSERT(is_aligned(b, PAGE_SIZE));
    TEST_ASSERT(is_aligned(c, PAGE_SIZE));


    uint8_t *p = (uint8_t *) b;

    for (size_t i = 0; i < PAGE_SIZE; i++) {
        TEST_ASSERT(p[i] == 0);
    }

    kfree((void *)a);
    kfree((void *)b);
    kfree((void *)c);

    TEST_ASSERT(knumfree() == before);
}


static void test_map_pages(void) {
    const uint64_t npages = 5;
    const int perm = PAGE_R | PAGE_W;
    const vaddr_t va = 8 * 0x200000 + PAGE_SIZE;
    const paddr_t pa = 0x87654000;

    uint64_t before = knumfree();
    uint64_t *root = (uint64_t *) kalloc();
    TEST_ASSERT(root != 0);

    TEST_ASSERT(map_pages(root, va, npages * PAGE_SIZE, pa, perm) == 0);

    for (uint64_t i = 0; i < npages; i++) {
        vaddr_t v = va + i * PAGE_SIZE;
        paddr_t p = pa + i * PAGE_SIZE;

        TEST_ASSERT(walkaddr(root, v) == p);
        // an offset inside the page resolves to the same physical page
        TEST_ASSERT(walkaddr(root, v + 0x123) == p);

        uint64_t *pte = (uint64_t *) walk(root, v, 0);
        TEST_ASSERT(pte != 0);
        TEST_ASSERT(*pte == (PA2PTE(p) | perm | PAGE_V));
    }

    // neighbours on either side of the range must stay unmapped
    TEST_ASSERT(walkaddr(root, va - PAGE_SIZE) == 0);
    TEST_ASSERT(walkaddr(root, va + npages * PAGE_SIZE) == 0);

    TEST_ASSERT(knumfree() == before - 3);

    uint64_t *l1 = (uint64_t *) PTE2PA(root[va >> 30]);
    uint64_t *l0 = (uint64_t *) PTE2PA(l1[(va >> 21) & 0x1ff]);
    kfree(l0);
    kfree(l1);
    kfree(root);
    TEST_ASSERT(knumfree() == before);
}

// returns 1 if vaddr has a valid leaf PTE in pagetable without allocating anything
static int test_is_mapped(uint64_t *pagetable, vaddr_t vaddr) {
    uint64_t *pte = (uint64_t *) walk(pagetable, vaddr, 0);
    return pte != 0 && (*pte & PAGE_V) != 0;
}

static void test_free_pagetable(uint64_t *pt, int level, int free_leaves) {
    for (int i = 0; i < 512; i++) {
        uint64_t pte = pt[i];
        if ((pte & PAGE_V) == 0)
            continue;
        if (level > 0)
            test_free_pagetable((uint64_t *) PTE2PA(pte), level - 1, free_leaves);
        else if (free_leaves)
            kfree((void *) PTE2PA(pte));
    }
    kfree(pt);
}

static uint8_t test_pattern(uint64_t page, uint64_t byte) {
    return (uint8_t) (page * 37 + byte * 7 + 1);
}

static void test_copy_user_pages(void) {
    const uint64_t npages = 4;
    const uint64_t hole = 2;
    const int perms[5] = {
        PAGE_R | PAGE_W | PAGE_U,
        PAGE_R | PAGE_X | PAGE_U,
        0,
        PAGE_R | PAGE_U,
        PAGE_R | PAGE_W | PAGE_U,
    };

    uint64_t before = knumfree();

    uint64_t *from = (uint64_t *) kalloc();
    uint64_t *to = (uint64_t *) kalloc();
    TEST_ASSERT(from != 0 && to != 0);

    paddr_t src[5] = {0};
    for (uint64_t i = 0; i <= npages; i++) {
        if (i == hole)
            continue;
        src[i] = (paddr_t) kalloc();
        TEST_ASSERT(src[i] != 0);

        uint8_t *p = (uint8_t *) src[i];
        for (uint64_t j = 0; j < PAGE_SIZE; j++)
            p[j] = test_pattern(i, j);

        TEST_ASSERT(map_page(from, USER_BASE + i * PAGE_SIZE, src[i], perms[i]) != 0);
    }

    uint64_t from_ptes[5] = {0};
    for (uint64_t i = 0; i <= npages; i++) {
        if (i != hole)
            from_ptes[i] = *(uint64_t *) walk(from, USER_BASE + i * PAGE_SIZE, 0);
    }

    uint64_t before_copy = knumfree();
    copy_user_pages(from, to, npages * PAGE_SIZE);

    TEST_ASSERT(knumfree() == before_copy - 3 - 2);

    paddr_t dst[5] = {0};
    for (uint64_t i = 0; i < npages; i++) {
        vaddr_t va = USER_BASE + i * PAGE_SIZE;

        if (i == hole) {
            TEST_ASSERT(!test_is_mapped(to, va));
            continue;
        }

        TEST_ASSERT(test_is_mapped(to, va));
        uint64_t to_pte = *(uint64_t *) walk(to, va, 0);
        uint64_t from_pte = *(uint64_t *) walk(from, va, 0);

        TEST_ASSERT(from_pte == from_ptes[i]);

        // same permissions, new physical page
        TEST_ASSERT(PTE_FLAGS(to_pte) == PTE_FLAGS(from_pte));
        TEST_ASSERT(PTE_FLAGS(to_pte) == (uint64_t) (perms[i] | PAGE_V));

        dst[i] = PTE2PA(to_pte);
        TEST_ASSERT(dst[i] != 0);
        TEST_ASSERT(is_aligned(dst[i], PAGE_SIZE));
        TEST_ASSERT(dst[i] != src[i]);
        for (uint64_t k = 0; k < npages; k++)
            TEST_ASSERT(k == i || dst[i] != dst[k]);

        // identical contents
        uint8_t *d = (uint8_t *) dst[i];
        for (uint64_t j = 0; j < PAGE_SIZE; j++)
            TEST_ASSERT(d[j] == test_pattern(i, j));
    }

    // nothing past size is copied
    TEST_ASSERT(!test_is_mapped(to, USER_BASE + npages * PAGE_SIZE));
    TEST_ASSERT(!test_is_mapped(to, USER_BASE - PAGE_SIZE));

    // copies are independent of the originals in both directions
    ((uint8_t *) src[0])[0] ^= 0xff;
    TEST_ASSERT(((uint8_t *) dst[0])[0] == test_pattern(0, 0));
    ((uint8_t *) dst[1])[PAGE_SIZE - 1] ^= 0xff;
    TEST_ASSERT(((uint8_t *) src[1])[PAGE_SIZE - 1] == test_pattern(1, PAGE_SIZE - 1));

    test_free_pagetable(to, 2, 1);
    test_free_pagetable(from, 2, 1);
    TEST_ASSERT(knumfree() == before);
}

static void test_kernel_text_not_writable(void) {
    // kernel_entry swaps sp with sscratch, so the trap needs a stack to land on
    // static uint8_t trap_stack[4096] __attribute__((aligned(16)));
    // WRITE_CSR(sscratch, (uint64_t) &trap_stack[sizeof(trap_stack)]);

    selftest_expect_fault = 1;
    __asm__ __volatile__("sb zero, 0(%0)" :: "r"(__kernel_base) : "memory");

    TEST_ASSERT(selftest_expect_fault == 0);    // the store trapped
    TEST_ASSERT(selftest_fault_scause == 15);   // as a store page fault
}

// defined in spinlock.c
extern uint64_t nlocks_held;

#define SSTATUS_SIE (1 << 1)

static int interrupts_enabled(void) {
    return (READ_CSR(sstatus) & SSTATUS_SIE) != 0;
}

static void test_spinlocks(void) {
    struct spinlock a = {0};
    struct spinlock b = {0};

    uint64_t saved_sstatus = READ_CSR(sstatus);
    uint64_t saved_sie = READ_CSR(sie);
    WRITE_CSR(sie, 0);
    WRITE_CSR(sstatus, saved_sstatus | SSTATUS_SIE);

    TEST_ASSERT(nlocks_held == 0);
    TEST_ASSERT(interrupts_enabled());

    // single lock
    acquire(&a);
    TEST_ASSERT(a.locked == 1);
    TEST_ASSERT(nlocks_held == 1);
    TEST_ASSERT(!interrupts_enabled());

    release(&a);
    TEST_ASSERT(a.locked == 0);
    TEST_ASSERT(nlocks_held == 0);
    TEST_ASSERT(interrupts_enabled());

    // inner release must not turn interrupts back on
    acquire(&a);
    acquire(&b);
    TEST_ASSERT(a.locked == 1 && b.locked == 1);
    TEST_ASSERT(nlocks_held == 2);
    TEST_ASSERT(!interrupts_enabled());

    release(&b);
    TEST_ASSERT(a.locked == 1 && b.locked == 0);
    TEST_ASSERT(nlocks_held == 1);
    TEST_ASSERT(!interrupts_enabled());

    release(&a);
    TEST_ASSERT(a.locked == 0);
    TEST_ASSERT(nlocks_held == 0);
    TEST_ASSERT(interrupts_enabled());

    // freeing the outer lock first still keeps them off
    acquire(&a);
    acquire(&b);
    release(&a);
    TEST_ASSERT(a.locked == 0 && b.locked == 1);
    TEST_ASSERT(nlocks_held == 1);
    TEST_ASSERT(!interrupts_enabled());

    release(&b);
    TEST_ASSERT(b.locked == 0);
    TEST_ASSERT(nlocks_held == 0);
    TEST_ASSERT(interrupts_enabled());

    // a lock is reusable
    int counter = 0;
    for (int i = 0; i < 1000; i++) {
        acquire(&a);
        counter++;
        release(&a);
    }
    TEST_ASSERT(counter == 1000);
    TEST_ASSERT(a.locked == 0);
    TEST_ASSERT(nlocks_held == 0);
    TEST_ASSERT(interrupts_enabled());

    WRITE_CSR(sstatus, saved_sstatus);
    WRITE_CSR(sie, saved_sie);
}

// defined in proc.c
extern struct process processes[];
extern struct process *running_process;
extern struct process *idle_process;

static uint8_t fork_image[2 * PAGE_SIZE + 123];

#define FORK_NPAGES ((sizeof(fork_image) + PAGE_SIZE - 1) / PAGE_SIZE)

// the trap frame viewed as an array of 64-bit words
#define TF_NWORDS   (sizeof(struct trap_frame) / sizeof(uint64_t))
#define TF_IDX(f)   (offsetof(struct trap_frame, f) / sizeof(uint64_t))
#define TF_WORDS(t) ((uint64_t *) (t))

// user registers are every word before kernel_sp + epc
static int tf_is_user_word(uint64_t i) {
    return i < TF_IDX(kernel_sp) || i == TF_IDX(epc);
}

static uint8_t fork_expected_byte(uint64_t addr) {
    // create_process copies the image into zeroed pages
    return addr < sizeof(fork_image) ? fork_image[addr] : 0;
}

// leaf PTE for va, or 0 if va is not mapped (never allocates)
static uint64_t *fork_leaf_pte(uint64_t *pagetable, vaddr_t va) {
    uint64_t *pte = (uint64_t *) walk(pagetable, va, 0);
    if (pte == 0 || (*pte & PAGE_V) == 0)
        return 0;
    return pte;
}

static uint64_t fork_count_owned(uint64_t *pt, int level) {
    uint64_t n = 1;
    for (int i = 0; i < 512; i++) {
        uint64_t pte = pt[i];
        if ((pte & PAGE_V) == 0)
            continue;
        if (level > 0)
            n += fork_count_owned((uint64_t *) PTE2PA(pte), level - 1);
        else if (pte & PAGE_U)
            n++;
    }
    return n;
}

static void fork_free_owned(uint64_t *pt, int level) {
    for (int i = 0; i < 512; i++) {
        uint64_t pte = pt[i];
        if ((pte & PAGE_V) == 0)
            continue;
        if (level > 0)
            fork_free_owned((uint64_t *) PTE2PA(pte), level - 1);
        else if (pte & PAGE_U)
            kfree((void *) PTE2PA(pte));
    }
    kfree(pt);
}

static uint64_t fork_pages_of(struct process *p) {
    return fork_count_owned(p->page_table, 2) + 1;   // + trap frame
}

static void fork_release(struct process *p) {
    fork_free_owned(p->page_table, 2);
    kfree(p->trapframe);
    p->page_table = 0;
    p->trapframe = 0;
    p->pt_sz = 0;
    p->pid = 0;
    p->parent = 0;
    p->state = UNUSED;
}

// the one live process with this pid, or 0
static struct process *fork_find_pid(int pid) {
    struct process *found = 0;
    for (int i = 0; i < PROCS_MAX; i++) {
        if (processes[i].state != UNUSED && processes[i].pid == pid) {
            TEST_ASSERT(found == 0);    // pids are unique
            found = &processes[i];
        }
    }
    return found;
}

static struct process *fork_make_parent(void) {
    for (uint64_t i = 0; i < sizeof(fork_image); i++)
        fork_image[i] = (uint8_t) (i * 13 + (i >> 9) + 5);

    struct process *p = create_process(fork_image, sizeof(fork_image));
    TEST_ASSERT(p != 0);
    TEST_ASSERT(p->pt_sz == FORK_NPAGES * PAGE_SIZE);

    uint64_t *w = TF_WORDS(p->trapframe);
    for (uint64_t i = 0; i < TF_NWORDS; i++) {
        if (tf_is_user_word(i))
            w[i] = 0x5eed000000000000ULL | (i << 8) | 0xa5;
    }
    p->trapframe->epc = USER_BASE + 0x40;
    return p;
}

static void fork_check_child(struct process *parent, struct process *child,
                             const uint64_t *parent_tf) {
    TEST_ASSERT(child != 0 && child != parent);
    TEST_ASSERT(child->state == RUNNABLE);
    TEST_ASSERT(child->pid > 0 && child->pid != parent->pid);
    TEST_ASSERT(child->parent == parent);

    // own page table, same size of address space
    TEST_ASSERT(child->page_table != 0);
    TEST_ASSERT(child->page_table != parent->page_table);
    TEST_ASSERT(child->pt_sz == parent->pt_sz);

    // every user page: same va and flags, new physical page, same bytes
    for (uint64_t off = 0; off < parent->pt_sz; off += PAGE_SIZE) {
        vaddr_t va = USER_BASE + off;
        uint64_t *ppte = fork_leaf_pte(parent->page_table, va);
        uint64_t *cpte = fork_leaf_pte(child->page_table, va);
        TEST_ASSERT(ppte != 0);
        TEST_ASSERT(cpte != 0);
        TEST_ASSERT(PTE_FLAGS(*cpte) == PTE_FLAGS(*ppte));
        TEST_ASSERT(PTE2PA(*cpte) != PTE2PA(*ppte));

        uint8_t *pb = (uint8_t *) PTE2PA(*ppte);
        uint8_t *cb = (uint8_t *) PTE2PA(*cpte);
        for (uint64_t j = 0; j < PAGE_SIZE; j++) {
            TEST_ASSERT(pb[j] == fork_expected_byte(off + j));
            TEST_ASSERT(cb[j] == pb[j]);
        }
    }

    // nothing mapped just outside the user range
    TEST_ASSERT(fork_leaf_pte(child->page_table, USER_BASE - PAGE_SIZE) == 0);
    TEST_ASSERT(fork_leaf_pte(child->page_table, USER_BASE + child->pt_sz) == 0);

    // writes to one copy don't show up in the other, either way round
    uint8_t *pfirst = (uint8_t *) PTE2PA(*fork_leaf_pte(parent->page_table, USER_BASE));
    uint8_t *cfirst = (uint8_t *) PTE2PA(*fork_leaf_pte(child->page_table, USER_BASE));
    pfirst[7] ^= 0xff;
    TEST_ASSERT(cfirst[7] == fork_expected_byte(7));
    pfirst[7] ^= 0xff;
    cfirst[PAGE_SIZE - 1] ^= 0xff;
    TEST_ASSERT(pfirst[PAGE_SIZE - 1] == fork_expected_byte(PAGE_SIZE - 1));
    cfirst[PAGE_SIZE - 1] ^= 0xff;

    // its own trap frame, mapped at TRAPFRAME
    TEST_ASSERT(child->trapframe != 0);
    TEST_ASSERT(child->trapframe != parent->trapframe);

    uint64_t *tf_pte = fork_leaf_pte(child->page_table, TRAPFRAME);
    TEST_ASSERT(tf_pte != 0);
    TEST_ASSERT(PTE2PA(*tf_pte) == (paddr_t) child->trapframe);

    uint64_t *tramp_pte = fork_leaf_pte(child->page_table, TRAMPOLINE);
    TEST_ASSERT(tramp_pte != 0);
    TEST_ASSERT(PTE2PA(*tramp_pte) == (paddr_t) __trampoline);

    // the parent's registers are untouched by fork itself
    uint64_t *pw = TF_WORDS(parent->trapframe);
    for (uint64_t i = 0; i < TF_NWORDS; i++)
        TEST_ASSERT(pw[i] == parent_tf[i]);

    uint64_t *cw = TF_WORDS(child->trapframe);
    for (uint64_t i = 0; i < TF_NWORDS; i++) {
        if (!tf_is_user_word(i))
            continue;
        if (i == TF_IDX(a0))
            TEST_ASSERT(cw[i] == 0);
        else
            TEST_ASSERT(cw[i] == parent_tf[i]);
    }   

    // TODO: check this test
    // kernel state for the child's traps
    // TEST_ASSERT(child->trapframe->kernel_sp ==
    //             (uint64_t) &child->stack[sizeof(child->stack)]);
    TEST_ASSERT(child->trapframe->kernel_satp == parent_tf[TF_IDX(kernel_satp)]);
    TEST_ASSERT(child->trapframe->user_trap_handler == (uint64_t) handle_user_trap);

    // the saved kernel context switch_context resumes from is on that stack too
    TEST_ASSERT(child->sp >= (uint64_t) child->stack);
    TEST_ASSERT(child->sp < (uint64_t) &child->stack[sizeof(child->stack)]);
}

static void test_sys_fork(void) {
    struct process *saved_running = running_process;
    uint64_t before = knumfree();

    struct process *parent = fork_make_parent();
    running_process = parent;
    parent->trapframe->a7 = SYS_fork;

    uint64_t parent_tf[TF_NWORDS];
    memcpy(parent_tf, parent->trapframe, sizeof(parent_tf));

    handle_syscall(parent->trapframe);

    int pid = (int) parent->trapframe->a0;

    TEST_ASSERT(pid > 0);
    TEST_ASSERT(pid != parent->pid);

    // TODO: the syscall handler doesnt have a way to return values rn
    // hance this pid is garbage -> gotta change the syscall handler to return the child pid
    struct process *child = fork_find_pid(pid);
    TEST_ASSERT(child != 0);
    TEST_ASSERT(child != parent);
    TEST_ASSERT(child->state == RUNNABLE);
    TEST_ASSERT(child->parent == parent);
    TEST_ASSERT(child->trapframe->a0 == 0);
    TEST_ASSERT(child->trapframe->a7 == SYS_fork);
    TEST_ASSERT(child->trapframe->epc == parent_tf[TF_IDX(epc)]);

    // a0 is the only parent register the syscall changes
    uint64_t *pw = TF_WORDS(parent->trapframe);
    for (uint64_t i = 0; i < TF_NWORDS; i++)
        TEST_ASSERT(i == TF_IDX(a0) || pw[i] == parent_tf[i]);

    running_process = saved_running;
    fork_release(child);
    fork_release(parent);
    TEST_ASSERT(knumfree() == before);
}

static void test_fork(void) {
    struct process *saved_running = running_process;
    uint64_t before = knumfree();

    struct process *parent = fork_make_parent();
    running_process = parent;

    uint64_t parent_ptes[FORK_NPAGES];
    for (uint64_t i = 0; i < FORK_NPAGES; i++)
        parent_ptes[i] = *fork_leaf_pte(parent->page_table, USER_BASE + i * PAGE_SIZE);

    uint64_t parent_tf[TF_NWORDS];
    memcpy(parent_tf, parent->trapframe, sizeof(parent_tf));

    uint64_t before_fork = knumfree();
    int pid = fork();
    uint64_t used = before_fork - knumfree();

    TEST_ASSERT(pid > 0);
    TEST_ASSERT(pid != parent->pid);
    struct process *child = fork_find_pid(pid);
    TEST_ASSERT(child != 0);
    fork_check_child(parent, child, parent_tf);

    // fork doesn't switch away from the caller or remap the caller's pages
    TEST_ASSERT(running_process == parent);
    TEST_ASSERT(parent->state == RUNNABLE);
    for (uint64_t i = 0; i < FORK_NPAGES; i++)
        TEST_ASSERT(*fork_leaf_pte(parent->page_table, USER_BASE + i * PAGE_SIZE) == parent_ptes[i]);

    // every page fork allocated belongs to the child
    TEST_ASSERT(used == fork_pages_of(child));

    // the child can fork in turn
    running_process = child;
    uint64_t child_tf[TF_NWORDS];
    memcpy(child_tf, child->trapframe, sizeof(child_tf));

    before_fork = knumfree();
    int gpid = fork();
    used = before_fork - knumfree();

    TEST_ASSERT(gpid > 0);
    TEST_ASSERT(gpid != pid && gpid != parent->pid);
    struct process *grandchild = fork_find_pid(gpid);
    TEST_ASSERT(grandchild != 0);
    TEST_ASSERT(grandchild != parent);
    fork_check_child(child, grandchild, child_tf);
    TEST_ASSERT(used == fork_pages_of(grandchild));

    // the first child is still intact after forking again
    TEST_ASSERT(child->state == RUNNABLE);
    TEST_ASSERT(child->parent == parent);

    running_process = saved_running;
    fork_release(grandchild);
    fork_release(child);
    fork_release(parent);
    TEST_ASSERT(knumfree() == before);
}

// ---------------------------------------------------------------------------
// Process lifecycle: sleep / wakeup / exit / wait / exec
//
// These tests act as the scheduler. lc_run() switches into a process's kernel
// context the same way schedule() does, and gets control back when the process
// calls yield() (directly, or through sleep() / exit() / wait()). Each process
// runs a small "body" function on its own kernel stack instead of user_entry,
// and records how far it got in lc_step[] so the test can see where it stopped.
// ---------------------------------------------------------------------------

// defined in proc.c / syscall.c, not exported through defs.h
extern struct process scheduler;
extern struct proc_binary proc_binaries[];
extern char _binary_cat_elf_start[], _binary_cat_elf_end[];
void switch_context(uint64_t *prev_sp, uint64_t *next_sp);
int wait(void);
void exit(void);

// what each body did, indexed by process slot
static volatile int lc_step[PROCS_MAX];
static volatile int lc_ret[PROCS_MAX];
static void *lc_chan[PROCS_MAX];
static volatile int lc_rets[3];

// distinct sleep channels
static int lc_chan_a, lc_chan_b;

static int lc_slot(struct process *p) {
    return (int) (p - processes);
}

// Make p resume in body (instead of user_entry) the next time it is switched
// to. body runs on p's kernel stack and must never return.
static void lc_set_body(struct process *p, void (*body)(void)) {
    uint64_t *sp = (uint64_t *) &p->stack[sizeof(p->stack)];
    for (int i = 0; i < 12; i++)
        *--sp = 0;                  // s11 .. s0
    *--sp = (uint64_t) body;        // ra
    p->sp = (uint64_t) sp;
}

// A RUNNABLE process with no user memory that will run body.
static struct process *lc_spawn(struct process *parent, void (*body)(void), void *chan) {
    struct process *p = create_process(NULL, 0);
    TEST_ASSERT(p != 0);
    p->parent = parent;
    lc_set_body(p, body);

    int s = lc_slot(p);
    lc_step[s] = 0;
    lc_ret[s] = -12345;
    lc_chan[s] = chan;
    return p;
}

// Run p until it switches back to the scheduler, like one pass of schedule().
static void lc_run(struct process *p) {
    struct process *saved = running_process;
    running_process = p;
    switch_context(&scheduler.sp, &p->sp);
    running_process = saved;
}

// Frees a page table the test's own way (not through free_process): every
// page table page and every leaf below TRAPFRAME. The trap frame and the
// trampoline aren't owned by the page table.
static void lc_free_pt(uint64_t *pt, int level, uint64_t va_base) {
    for (uint64_t i = 0; i < 512; i++) {
        uint64_t pte = pt[i];
        if ((pte & PAGE_V) == 0)
            continue;

        uint64_t va = va_base | (i << (12 + 9 * level));
        if (pte & (PAGE_R | PAGE_W | PAGE_X)) {
            if (va < TRAPFRAME)
                kfree((void *) PTE2PA(pte));
        } else {
            lc_free_pt((uint64_t *) PTE2PA(pte), level - 1, va);
        }
    }
    kfree(pt);
}

// Frees whatever p still owns and marks its slot unused.
// Safe on a slot wait() already freed.
static void lc_release(struct process *p) {
    if (p->page_table)
        lc_free_pt(p->page_table, 2, 0);
    if (p->trapframe)
        kfree(p->trapframe);
    p->page_table = 0;
    p->trapframe = 0;
    p->pt_sz = 0;
    p->pid = 0;
    p->chan = 0;
    p->parent = 0;
    p->state = UNUSED;
}

// --- bodies -----------------------------------------------------------------

// counts how many times it has been run
static void lc_body_count(void) {
    int s = lc_slot(running_process);
    for (;;) {
        lc_step[s]++;
        yield();
    }
}

// sleeps on its channel, then records that it resumed
static void lc_body_sleep(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    prepare_sleep(lc_chan[s]);
    sleep();
    lc_step[s] = 2;
    for (;;)
        yield();
}

// prepares to sleep, is switched out before calling sleep() (as a timer tick
// could do), then sleeps
static void lc_body_prepare_yield_sleep(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    prepare_sleep(lc_chan[s]);
    yield();
    sleep();
    lc_step[s] = 2;
    for (;;)
        yield();
}

// exits through the kernel's exit()
static void lc_body_exit(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    exit();
    lc_step[s] = 99;    // exit() must never come back
    for (;;)
        yield();
}

// exits the way user programs do: the SYS_exit syscall
static void lc_body_sys_exit(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    running_process->trapframe->a7 = SYS_exit;
    handle_syscall(running_process->trapframe);
    lc_step[s] = 99;
    for (;;)
        yield();
}

// calls wait() once and records what it returned
static void lc_body_wait(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    lc_ret[s] = wait();
    lc_step[s] = 2;
    for (;;)
        yield();
}

// calls wait() three times and records each result
static void lc_body_wait3(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;
    for (int k = 0; k < 3; k++)
        lc_rets[k] = wait();
    lc_step[s] = 2;
    for (;;)
        yield();
}

// --- harness ----------------------------------------------------------------

// the harness itself: switching in and back out works and is repeatable
static void test_lc_harness(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    struct process *p = lc_spawn(0, lc_body_count, 0);
    int s = lc_slot(p);

    lc_run(p);
    TEST_ASSERT(lc_step[s] == 1);
    TEST_ASSERT(running_process == saved);
    lc_run(p);
    lc_run(p);
    TEST_ASSERT(lc_step[s] == 3);
    TEST_ASSERT(p->state == RUNNABLE);

    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// --- sleep / wakeup -----------------------------------------------------------

static void test_sleep_wakeup(void) {
    uint64_t before = knumfree();

    struct process *p = lc_spawn(0, lc_body_sleep, &lc_chan_a);
    int s = lc_slot(p);

    lc_run(p);
    TEST_ASSERT(lc_step[s] == 1);           // stopped inside sleep()
    TEST_ASSERT(p->state == SLEEPING);
    TEST_ASSERT(p->chan == &lc_chan_a);

    // a different channel leaves it asleep
    wakeup(&lc_chan_b);
    TEST_ASSERT(p->state == SLEEPING);
    TEST_ASSERT(p->chan == &lc_chan_a);

    // its channel makes it runnable, but doesn't run it
    wakeup(&lc_chan_a);
    TEST_ASSERT(p->state == RUNNABLE);
    TEST_ASSERT(p->chan == 0);
    TEST_ASSERT(lc_step[s] == 1);

    // when scheduled again it continues right after sleep()
    lc_run(p);
    TEST_ASSERT(lc_step[s] == 2);
    TEST_ASSERT(p->state == RUNNABLE);

    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

static void test_wakeup_wakes_all_on_chan(void) {
    uint64_t before = knumfree();

    struct process *a1 = lc_spawn(0, lc_body_sleep, &lc_chan_a);
    struct process *a2 = lc_spawn(0, lc_body_sleep, &lc_chan_a);
    struct process *b = lc_spawn(0, lc_body_sleep, &lc_chan_b);
    struct process *idle = lc_spawn(0, lc_body_count, 0);   // never sleeps

    lc_run(a1);
    lc_run(a2);
    lc_run(b);
    TEST_ASSERT(a1->state == SLEEPING && a2->state == SLEEPING && b->state == SLEEPING);

    // a null channel wakes nobody
    wakeup(0);
    TEST_ASSERT(a1->state == SLEEPING && a2->state == SLEEPING && b->state == SLEEPING);
    TEST_ASSERT(idle->state == RUNNABLE && idle->chan == 0);

    wakeup(&lc_chan_a);
    TEST_ASSERT(a1->state == RUNNABLE && a1->chan == 0);
    TEST_ASSERT(a2->state == RUNNABLE && a2->chan == 0);
    TEST_ASSERT(b->state == SLEEPING && b->chan == &lc_chan_b);
    TEST_ASSERT(idle->state == RUNNABLE);

    wakeup(&lc_chan_b);
    TEST_ASSERT(b->state == RUNNABLE && b->chan == 0);

    lc_run(a1);
    lc_run(a2);
    lc_run(b);
    TEST_ASSERT(lc_step[lc_slot(a1)] == 2);
    TEST_ASSERT(lc_step[lc_slot(a2)] == 2);
    TEST_ASSERT(lc_step[lc_slot(b)] == 2);

    lc_release(idle);
    lc_release(b);
    lc_release(a2);
    lc_release(a1);
    TEST_ASSERT(knumfree() == before);
}

// sleep() with no channel prepared returns at once
static void test_sleep_without_chan(void) {
    uint64_t before = knumfree();

    struct process *p = lc_spawn(0, lc_body_sleep, 0);
    lc_run(p);
    TEST_ASSERT(lc_step[lc_slot(p)] == 2);
    TEST_ASSERT(p->state == RUNNABLE);
    TEST_ASSERT(p->chan == 0);

    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// A wakeup that lands between prepare_sleep() and sleep() is not lost.
static void test_no_lost_wakeup(void) {
    uint64_t before = knumfree();

    // woken in the gap: sleep() must not block
    struct process *p = lc_spawn(0, lc_body_prepare_yield_sleep, &lc_chan_a);
    int ps = lc_slot(p);

    lc_run(p);
    TEST_ASSERT(lc_step[ps] == 1);
    TEST_ASSERT(p->state == RUNNABLE);      // prepared, not asleep yet
    TEST_ASSERT(p->chan == &lc_chan_a);

    wakeup(&lc_chan_a);
    TEST_ASSERT(p->state == RUNNABLE);      // wakeup doesn't change a runnable process's state
    TEST_ASSERT(p->chan == 0);

    lc_run(p);
    TEST_ASSERT(lc_step[ps] == 2);
    TEST_ASSERT(p->state == RUNNABLE);

    // not woken in the gap: sleep() blocks as usual
    struct process *q = lc_spawn(0, lc_body_prepare_yield_sleep, &lc_chan_b);
    int qs = lc_slot(q);

    lc_run(q);
    lc_run(q);
    TEST_ASSERT(lc_step[qs] == 1);
    TEST_ASSERT(q->state == SLEEPING);

    wakeup(&lc_chan_b);
    lc_run(q);
    TEST_ASSERT(lc_step[qs] == 2);

    lc_release(q);
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// --- exit ---------------------------------------------------------------------

// static void test_exit_makes_zombie(void) {
//     uint64_t before = knumfree();

//     struct process *parent = lc_spawn(0, lc_body_count, 0);    // not waiting
//     struct process *child = lc_spawn(parent, lc_body_exit, 0);
//     struct process *other = lc_spawn(0, lc_body_sleep, &lc_chan_a);
//     int child_pid = child->pid;

//     lc_run(other);
//     TEST_ASSERT(other->state == SLEEPING);

//     lc_run(child);
//     TEST_ASSERT(lc_step[lc_slot(child)] == 1);     // exit() switched away for good
//     TEST_ASSERT(child->state == ZOMBIE);

//     // reaping is wait()'s job: the zombie keeps its pid and memory
//     TEST_ASSERT(child->pid == child_pid);
//     TEST_ASSERT(child->page_table != 0);
//     TEST_ASSERT(child->trapframe != 0);
//     TEST_ASSERT(child->parent == parent);

//     // nobody else changes state
//     TEST_ASSERT(parent->state == RUNNABLE);
//     TEST_ASSERT(other->state == SLEEPING && other->chan == &lc_chan_a);

//     // a process with no parent can exit too
//     struct process *orphan = lc_spawn(0, lc_body_exit, 0);
//     lc_run(orphan);
//     TEST_ASSERT(orphan->state == ZOMBIE);

//     lc_release(orphan);
//     lc_release(other);
//     lc_release(child);
//     lc_release(parent);
//     TEST_ASSERT(knumfree() == before);
// }

// wait() blocks while the child runs; the child's exit wakes it and it reaps.
static void test_exit_wakes_waiting_parent(void) {
    uint64_t before = knumfree();

    struct process *parent = lc_spawn(0, lc_body_wait, 0);
    struct process *child = lc_spawn(parent, lc_body_exit, 0);
    int ps = lc_slot(parent);
    int child_pid = child->pid;

    lc_run(parent);
    TEST_ASSERT(lc_step[ps] == 1);                 // blocked in wait()
    TEST_ASSERT(parent->state == SLEEPING);

    lc_run(child);
    TEST_ASSERT(child->state == ZOMBIE);
    TEST_ASSERT(parent->state == RUNNABLE);        // exit() woke the parent

    lc_run(parent);
    TEST_ASSERT(lc_step[ps] == 2);                 // wait() returned
    TEST_ASSERT(child->state == UNUSED);           // and reaped the child

    TEST_ASSERT(lc_ret[ps] == child_pid);

    lc_release(child);
    lc_release(parent);
    TEST_ASSERT(knumfree() == before);
}

// The SYS_exit syscall (what user programs call) behaves like exit().
static void test_sys_exit_wakes_waiting_parent(void) {
    uint64_t before = knumfree();

    struct process *parent = lc_spawn(0, lc_body_wait, 0);
    struct process *child = lc_spawn(parent, lc_body_sys_exit, 0);
    printf("TEST PARENT: %d\n", parent->pid);

    int ps = lc_slot(parent);
    int child_pid = child->pid;

    lc_run(parent);
    TEST_ASSERT(parent->state == SLEEPING);

    lc_run(child);
    TEST_ASSERT(lc_step[lc_slot(child)] == 1);
    TEST_ASSERT(child->state == ZOMBIE);
    TEST_ASSERT(parent->state == RUNNABLE);        // woken like exit() does

    lc_run(parent);
    TEST_ASSERT(lc_step[ps] == 2);
    TEST_ASSERT(child->state == UNUSED);
    TEST_ASSERT(lc_ret[ps] == child_pid);

    lc_release(child);
    lc_release(parent);
    TEST_ASSERT(knumfree() == before);
}

// --- wait ---------------------------------------------------------------------

// No children of its own: -1 straight away, without sleeping, and without
// touching anyone else's children.
static void test_wait_no_children(void) {
    uint64_t before = knumfree();

    struct process *p = lc_spawn(0, lc_body_wait, 0);
    struct process *other = lc_spawn(0, lc_body_count, 0);
    struct process *others_child = lc_spawn(other, lc_body_exit, 0);

    lc_run(others_child);
    TEST_ASSERT(others_child->state == ZOMBIE);

    lc_run(p);
    TEST_ASSERT(lc_step[lc_slot(p)] == 2);
    TEST_ASSERT(lc_ret[lc_slot(p)] == -1);
    TEST_ASSERT(p->state == RUNNABLE);
    TEST_ASSERT(others_child->state == ZOMBIE);    // not ours to reap

    lc_release(others_child);
    lc_release(other);
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// A child that already exited is reaped without sleeping, and its memory freed.
static void test_wait_reaps_zombie(void) {
    uint64_t before = knumfree();

    struct process *parent = lc_spawn(0, lc_body_wait, 0);
    struct process *child = lc_spawn(parent, lc_body_exit, 0);
    int ps = lc_slot(parent);
    int child_pid = child->pid;

    lc_run(child);
    TEST_ASSERT(child->state == ZOMBIE);

    lc_run(parent);
    TEST_ASSERT(lc_step[ps] == 2);                 // didn't block
    TEST_ASSERT(parent->state == RUNNABLE);
    TEST_ASSERT(child->state == UNUSED);
    TEST_ASSERT(child->page_table == 0);
    TEST_ASSERT(child->trapframe == 0);

    // everything the child had was freed by wait()
    lc_release(parent);
    TEST_ASSERT(knumfree() == before);

    TEST_ASSERT(lc_ret[ps] == child_pid);
}

// Each wait() reaps one child and returns its pid; then -1.
static void test_wait_reaps_each_child_once(void) {
    uint64_t before = knumfree();

    struct process *parent = lc_spawn(0, lc_body_wait3, 0);
    struct process *c1 = lc_spawn(parent, lc_body_exit, 0);
    struct process *c2 = lc_spawn(parent, lc_body_exit, 0);
    int pid1 = c1->pid;
    int pid2 = c2->pid;

    lc_run(c1);
    lc_run(c2);
    TEST_ASSERT(c1->state == ZOMBIE && c2->state == ZOMBIE);

    lc_run(parent);
    TEST_ASSERT(lc_step[lc_slot(parent)] == 2);
    TEST_ASSERT(c1->state == UNUSED && c2->state == UNUSED);

    lc_release(parent);
    TEST_ASSERT(knumfree() == before);

    TEST_ASSERT((lc_rets[0] == pid1 && lc_rets[1] == pid2) ||
                (lc_rets[0] == pid2 && lc_rets[1] == pid1));
    TEST_ASSERT(lc_rets[2] == -1);
}

// --- getpid / kill --------------------------------------------------------------

// The tests run before init_idle_proc(), so the process table starts out empty.
// Spawn stand-ins for idle and init (pids 0 and 1), which kill() and exit() check
// for, so that the processes a test spawns after this get ordinary pids.
static void lc_reserve_boot(struct process *boot[2]) {
    for (int i = 0; i < 2; i++) {
        boot[i] = lc_spawn(0, lc_body_count, 0);
        TEST_ASSERT(boot[i]->pid == i);
    }
    idle_process = boot[0];
    init_proc = boot[1];
}

static void lc_release_boot(struct process *boot[2]) {
    // later tests reuse these slots for ordinary processes
    idle_process = 0;
    init_proc = 0;
    lc_release(boot[1]);
    lc_release(boot[0]);
}

// Issue a syscall as p, without going through the trap handler. Checks that
// a0 is the only register it changes and returns the new a0.
static int lc_syscall(struct process *p, uint64_t sysno, uint64_t arg0) {
    struct process *saved = running_process;
    running_process = p;
    p->trapframe->a7 = sysno;
    p->trapframe->a0 = arg0;

    uint64_t old[TF_NWORDS];
    memcpy(old, p->trapframe, sizeof(old));
    handle_syscall(p->trapframe);

    uint64_t *w = TF_WORDS(p->trapframe);
    for (uint64_t i = 0; i < TF_NWORDS; i++)
        TEST_ASSERT(i == TF_IDX(a0) || w[i] == old[i]);

    running_process = saved;
    return (int) p->trapframe->a0;
}

// what lc_body_trap passes to handle_user_trap()
#define LC_SCAUSE_ECALL 8
#define LC_SCAUSE_TIMER 0x8000000000000005
static uint64_t lc_scause[PROCS_MAX];

// Takes one trap from "user mode": runs handle_user_trap() with the scause in
// lc_scause[]. Only gets to step 2 if the handler would return to user mode.
static void lc_body_trap(void) {
    int s = lc_slot(running_process);
    lc_step[s] = 1;

    // the handler sets these up for user mode on its way out
    uint64_t stvec = READ_CSR(stvec);
    uint64_t sstatus = READ_CSR(sstatus);
    WRITE_CSR(scause, lc_scause[s]);
    WRITE_CSR(sepc, USER_BASE);
    handle_user_trap();
    WRITE_CSR(stvec, stvec);
    WRITE_CSR(sstatus, sstatus);

    lc_step[s] = 2;
    for (;;)
        yield();
}

// getpid() is the pid of whichever process is running
static void test_getpid(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    struct process *a = lc_spawn(0, lc_body_count, 0);
    struct process *b = lc_spawn(a, lc_body_count, 0);
    TEST_ASSERT(a->pid != b->pid);

    running_process = a;
    TEST_ASSERT(getpid() == a->pid);
    running_process = b;
    TEST_ASSERT(getpid() == b->pid);
    running_process = saved;

    lc_release(b);
    lc_release(a);
    TEST_ASSERT(knumfree() == before);
}

static void test_sys_getpid(void) {
    uint64_t before = knumfree();

    struct process *a = lc_spawn(0, lc_body_count, 0);
    struct process *b = lc_spawn(a, lc_body_count, 0);

    // the garbage argument is ignored
    TEST_ASSERT(lc_syscall(a, SYS_getpid, 0xdead) == a->pid);
    TEST_ASSERT(lc_syscall(b, SYS_getpid, 0xdead) == b->pid);

    lc_release(b);
    lc_release(a);
    TEST_ASSERT(knumfree() == before);
}

// kill() marks only its target, which stays around until it exits by itself
static void test_kill_marks_target(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *target = lc_spawn(boot[1], lc_body_count, 0);
    struct process *other = lc_spawn(boot[1], lc_body_sleep, &lc_chan_a);
    int pid = target->pid;

    lc_run(other);
    TEST_ASSERT(target->killed == 0);

    TEST_ASSERT(kill(pid) == 0);
    TEST_ASSERT(target->killed == 1);
    TEST_ASSERT(target->state == RUNNABLE);
    TEST_ASSERT(target->pid == pid);
    TEST_ASSERT(target->page_table != 0 && target->trapframe != 0);

    // nobody else is marked or woken
    TEST_ASSERT(boot[0]->killed == 0 && boot[1]->killed == 0);
    TEST_ASSERT(other->killed == 0);
    TEST_ASSERT(other->state == SLEEPING && other->chan == &lc_chan_a);

    lc_release(other);
    lc_release(target);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

static void test_kill_bad_pid(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *p = lc_spawn(boot[1], lc_body_count, 0);
    int stale_pid = p->pid;

    // idle and init are protected
    TEST_ASSERT(kill(0) == -1);
    TEST_ASSERT(kill(1) == -1);

    // never existed
    TEST_ASSERT(kill(-1) == -1);
    TEST_ASSERT(kill(12345) == -1);

    TEST_ASSERT(boot[0]->killed == 0 && boot[1]->killed == 0);
    TEST_ASSERT(p->killed == 0);

    // existed, but its slot has been freed
    lc_release(p);
    TEST_ASSERT(kill(stale_pid) == -1);

    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// a sleeping target is made runnable so it gets a chance to exit
static void test_kill_wakes_sleeper(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *p = lc_spawn(boot[1], lc_body_sleep, &lc_chan_a);

    lc_run(p);
    TEST_ASSERT(p->state == SLEEPING);

    TEST_ASSERT(kill(p->pid) == 0);
    TEST_ASSERT(p->killed == 1);
    TEST_ASSERT(p->state == RUNNABLE);

    // it continues right after sleep()
    lc_run(p);
    TEST_ASSERT(lc_step[lc_slot(p)] == 2);

    lc_release(p);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

static void test_sys_kill(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *caller = lc_spawn(boot[1], lc_body_count, 0);
    struct process *target = lc_spawn(boot[1], lc_body_count, 0);

    TEST_ASSERT(lc_syscall(caller, SYS_kill, target->pid) == 0);
    TEST_ASSERT(target->killed == 1);
    TEST_ASSERT(caller->killed == 0);

    TEST_ASSERT(lc_syscall(caller, SYS_kill, 1) == -1);
    TEST_ASSERT(lc_syscall(caller, SYS_kill, 12345) == -1);

    // a process can kill itself
    TEST_ASSERT(lc_syscall(caller, SYS_kill, caller->pid) == 0);
    TEST_ASSERT(caller->killed == 1);

    lc_release(target);
    lc_release(caller);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// A process that kills itself exits instead of returning to user mode; the same
// trap returns normally for a process that isn't killed.
static void test_killed_exits_on_syscall(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *victim = lc_spawn(boot[1], lc_body_trap, 0);
    struct process *survivor = lc_spawn(boot[1], lc_body_trap, 0);

    lc_scause[lc_slot(victim)] = LC_SCAUSE_ECALL;
    victim->trapframe->a7 = SYS_kill;
    victim->trapframe->a0 = victim->pid;
    lc_scause[lc_slot(survivor)] = LC_SCAUSE_ECALL;
    survivor->trapframe->a7 = SYS_getpid;

    lc_run(victim);
    TEST_ASSERT(lc_step[lc_slot(victim)] == 1);
    TEST_ASSERT(victim->state == ZOMBIE);

    lc_run(survivor);
    TEST_ASSERT(lc_step[lc_slot(survivor)] == 2);
    TEST_ASSERT(survivor->state == RUNNABLE);
    TEST_ASSERT((int) survivor->trapframe->a0 == survivor->pid);
    TEST_ASSERT(survivor->trapframe->epc == USER_BASE + 4);     // past the ecall

    lc_release(survivor);
    lc_release(victim);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// A process killed while preempted by the timer exits when it is next
// scheduled, and its waiting parent reaps it.
static void test_killed_exits_after_preempt(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *parent = lc_spawn(boot[1], lc_body_wait, 0);
    struct process *child = lc_spawn(parent, lc_body_trap, 0);
    int ps = lc_slot(parent), cs = lc_slot(child);
    int child_pid = child->pid;
    lc_scause[cs] = LC_SCAUSE_TIMER;

    lc_run(parent);
    TEST_ASSERT(parent->state == SLEEPING);

    lc_run(child);
    TEST_ASSERT(lc_step[cs] == 1);                 // switched out by the timer trap
    TEST_ASSERT(child->state == RUNNABLE);

    TEST_ASSERT(kill(child_pid) == 0);
    TEST_ASSERT(parent->state == SLEEPING);        // not dead yet

    lc_run(child);
    TEST_ASSERT(lc_step[cs] == 1);                 // never got back to user mode
    TEST_ASSERT(child->state == ZOMBIE);
    TEST_ASSERT(parent->state == RUNNABLE);

    lc_run(parent);
    TEST_ASSERT(lc_step[ps] == 2);
    TEST_ASSERT(lc_ret[ps] == child_pid);
    TEST_ASSERT(child->state == UNUSED);
    TEST_ASSERT(kill(child_pid) == -1);

    // the next process to get this slot doesn't inherit the kill
    struct process *reuse = lc_spawn(parent, lc_body_count, 0);
    TEST_ASSERT(reuse == child);
    TEST_ASSERT(reuse->killed == 0);

    lc_release(reuse);
    lc_release(parent);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// --- exit: reparenting ----------------------------------------------------------

// Exiting hands every direct child to init, whatever state it's in, and
// changes nothing else about it.
static void test_exit_reparents_children(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    struct process *parent = lc_spawn(init_proc, lc_body_exit, 0);
    struct process *ready = lc_spawn(parent, lc_body_count, 0);
    struct process *asleep = lc_spawn(parent, lc_body_sleep, &lc_chan_a);
    struct process *zombie = lc_spawn(parent, lc_body_exit, 0);
    struct process *grandchild = lc_spawn(ready, lc_body_count, 0);
    struct process *unrelated = lc_spawn(boot[0], lc_body_count, 0);
    int ready_pid = ready->pid;

    lc_run(asleep);
    lc_run(zombie);
    TEST_ASSERT(asleep->state == SLEEPING);
    TEST_ASSERT(zombie->state == ZOMBIE);
    TEST_ASSERT(zombie->parent == parent);         // its parent hasn't exited yet

    lc_run(parent);
    TEST_ASSERT(parent->state == ZOMBIE);
    TEST_ASSERT(parent->parent == init_proc);

    TEST_ASSERT(ready->parent == init_proc);
    TEST_ASSERT(asleep->parent == init_proc);
    TEST_ASSERT(zombie->parent == init_proc);

    TEST_ASSERT(ready->state == RUNNABLE && ready->pid == ready_pid);
    TEST_ASSERT(asleep->state == SLEEPING && asleep->chan == &lc_chan_a);
    TEST_ASSERT(zombie->state == ZOMBIE);

    // only direct children move
    TEST_ASSERT(grandchild->parent == ready);
    TEST_ASSERT(unrelated->parent == boot[0]);

    lc_release(unrelated);
    lc_release(grandchild);
    lc_release(zombie);
    lc_release(asleep);
    lc_release(ready);
    lc_release(parent);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// A zombie whose parent exits without reaping it is reaped by init. The parent
// isn't init's child here, so only reparenting can wake init.
static void test_init_reaps_orphaned_zombie(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    lc_set_body(init_proc, lc_body_wait);
    int is = lc_slot(init_proc);
    struct process *grandparent = lc_spawn(init_proc, lc_body_count, 0);
    struct process *parent = lc_spawn(grandparent, lc_body_exit, 0);
    struct process *child = lc_spawn(parent, lc_body_exit, 0);
    int child_pid = child->pid;

    lc_run(init_proc);
    TEST_ASSERT(init_proc->state == SLEEPING);

    lc_run(child);
    TEST_ASSERT(child->state == ZOMBIE);
    TEST_ASSERT(init_proc->state == SLEEPING);     // not init's child yet

    lc_run(parent);
    TEST_ASSERT(init_proc->state == RUNNABLE);

    lc_run(init_proc);
    TEST_ASSERT(lc_step[is] == 2);
    TEST_ASSERT(lc_ret[is] == child_pid);
    TEST_ASSERT(child->state == UNUSED);
    TEST_ASSERT(parent->state == ZOMBIE);          // left for its own parent

    lc_release(parent);
    lc_release(grandparent);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// An orphan that is still running wakes and is reaped by init when it exits.
static void test_init_reaps_orphan_after_exit(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    lc_set_body(init_proc, lc_body_wait3);
    struct process *parent = lc_spawn(init_proc, lc_body_exit, 0);
    struct process *child = lc_spawn(parent, lc_body_exit, 0);
    int is = lc_slot(init_proc);
    int parent_pid = parent->pid;
    int child_pid = child->pid;

    lc_run(init_proc);
    TEST_ASSERT(init_proc->state == SLEEPING);

    // init reaps the parent, then waits for the child it inherited
    lc_run(parent);
    lc_run(init_proc);
    TEST_ASSERT(lc_step[is] == 1);
    TEST_ASSERT(lc_rets[0] == parent_pid);
    TEST_ASSERT(parent->state == UNUSED);
    TEST_ASSERT(init_proc->state == SLEEPING);

    lc_run(child);
    TEST_ASSERT(child->state == ZOMBIE);
    TEST_ASSERT(init_proc->state == RUNNABLE);

    lc_run(init_proc);
    TEST_ASSERT(lc_step[is] == 2);
    TEST_ASSERT(lc_rets[1] == child_pid);
    TEST_ASSERT(lc_rets[2] == -1);                 // nothing left
    TEST_ASSERT(child->state == UNUSED);

    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// Inheriting a child that is still running doesn't make init's wait() return,
// and the exiting process still goes to its own waiting parent.
static void test_reparent_running_child(void) {
    uint64_t before = knumfree();

    struct process *boot[2];
    lc_reserve_boot(boot);
    lc_set_body(init_proc, lc_body_wait);
    struct process *grandparent = lc_spawn(init_proc, lc_body_wait, 0);
    struct process *parent = lc_spawn(grandparent, lc_body_exit, 0);
    struct process *child = lc_spawn(parent, lc_body_count, 0);
    int is = lc_slot(init_proc), gs = lc_slot(grandparent);
    int parent_pid = parent->pid;

    lc_run(init_proc);
    lc_run(grandparent);
    TEST_ASSERT(init_proc->state == SLEEPING);
    TEST_ASSERT(grandparent->state == SLEEPING);

    lc_run(parent);
    TEST_ASSERT(child->parent == init_proc);
    TEST_ASSERT(parent->parent == grandparent);

    // init may be woken to look, but has nothing to reap
    lc_run(init_proc);
    TEST_ASSERT(lc_step[is] == 1);
    TEST_ASSERT(init_proc->state == SLEEPING);

    TEST_ASSERT(grandparent->state == RUNNABLE);
    lc_run(grandparent);
    TEST_ASSERT(lc_step[gs] == 2);
    TEST_ASSERT(lc_ret[gs] == parent_pid);
    TEST_ASSERT(parent->state == UNUSED);

    // the orphan carries on running
    lc_run(child);
    TEST_ASSERT(lc_step[lc_slot(child)] == 1);
    TEST_ASSERT(child->state == RUNNABLE);

    lc_release(child);
    lc_release(grandparent);
    lc_release_boot(boot);
    TEST_ASSERT(knumfree() == before);
}

// --- exec ---------------------------------------------------------------------

static uint8_t lc_image[PAGE_SIZE + 77];

// a process running a small made-up image, set as running_process
static struct process *lc_exec_proc(void) {
    for (uint64_t i = 0; i < sizeof(lc_image); i++)
        lc_image[i] = (uint8_t) (i * 7 + 3);

    struct process *p = create_process(lc_image, sizeof(lc_image));
    TEST_ASSERT(p != 0);
    p->trapframe->epc = USER_BASE + 0x10;
    p->trapframe->sp = USER_BASE + 0x800;
    running_process = p;
    return p;
}

struct lc_snapshot {
    uint64_t *page_table;
    size_t pt_sz;
    uint64_t epc;
    uint64_t sp;
};

static struct lc_snapshot lc_snap(struct process *p) {
    struct lc_snapshot s = {p->page_table, p->pt_sz, p->trapframe->epc, p->trapframe->sp};
    return s;
}

// a failed exec leaves the process exactly as it was
static void lc_assert_unchanged(struct process *p, struct lc_snapshot s) {
    TEST_ASSERT(p->page_table == s.page_table);
    TEST_ASSERT(p->pt_sz == s.pt_sz);
    TEST_ASSERT(p->trapframe->epc == s.epc);
    TEST_ASSERT(p->trapframe->sp == s.sp);

    uint64_t *pte = fork_leaf_pte(p->page_table, USER_BASE);
    TEST_ASSERT(pte != 0);
    TEST_ASSERT(((uint8_t *) PTE2PA(*pte))[5] == lc_image[5]);
}

static void test_exec_loads_cat(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    struct process *p = lc_exec_proc();
    uint64_t *old_pt = p->page_table;
    struct trap_frame *tf = p->trapframe;

    TEST_ASSERT(exec("/cat") == 0);

    struct elf_header elf;
    memcpy(&elf, _binary_cat_elf_start, sizeof(elf));
    TEST_ASSERT(elf.magic == ELF_MAGIC);

    TEST_ASSERT(p->page_table != 0);
    TEST_ASSERT(p->page_table != old_pt);
    TEST_ASSERT(p->trapframe == tf);
    TEST_ASSERT(p->trapframe->epc == elf.entry);

    // every loadable segment: mapped for the user, permissions from the ELF
    // flags, file bytes then zeroes (bss)
    uint64_t end = 0;
    int nload = 0;
    for (int i = 0; i < elf.ph_num; i++) {
        struct prog_header ph;
        memcpy(&ph, _binary_cat_elf_start + elf.ph_off + i * sizeof(ph), sizeof(ph));
        if (ph.type != ELF_PROG_LOAD)
            continue;
        nload++;

        for (uint64_t va = ph.vaddr; va < ph.vaddr + ph.memsz; va += PAGE_SIZE) {
            uint64_t *pte = fork_leaf_pte(p->page_table, va);
            TEST_ASSERT(pte != 0);

            uint64_t fl = PTE_FLAGS(*pte);
            TEST_ASSERT(fl & PAGE_U);
            TEST_ASSERT(fl & PAGE_R);
            TEST_ASSERT(!!(fl & PAGE_X) == !!(ph.flags & ELF_PROG_FLAG_EXEC));
            TEST_ASSERT(!!(fl & PAGE_W) == !!(ph.flags & ELF_PROG_FLAG_WRITE));

            uint8_t *page = (uint8_t *) PTE2PA(*pte);
            for (uint64_t j = 0; j < PAGE_SIZE; j++) {
                uint64_t off = va - ph.vaddr + j;
                uint8_t want = off < ph.filesz ? (uint8_t) _binary_cat_elf_start[ph.off + off] : 0;
                TEST_ASSERT(page[j] == want);
            }
        }

        uint64_t seg_end = align_up(ph.vaddr + ph.memsz, PAGE_SIZE);
        if (seg_end > end)
            end = seg_end;
    }
    TEST_ASSERT(nload > 0);

    // guard page right after the image: mapped, but not for the user
    uint64_t *guard = fork_leaf_pte(p->page_table, end);
    TEST_ASSERT(guard != 0);
    TEST_ASSERT((PTE_FLAGS(*guard) & PAGE_U) == 0);

    // then USER_STACK zeroed, user-writable stack pages, sp at the top
    for (uint64_t k = 1; k <= USER_STACK; k++) {
        uint64_t *pte = fork_leaf_pte(p->page_table, end + k * PAGE_SIZE);
        TEST_ASSERT(pte != 0);
        uint64_t fl = PTE_FLAGS(*pte);
        TEST_ASSERT((fl & (PAGE_U | PAGE_R | PAGE_W)) == (PAGE_U | PAGE_R | PAGE_W));
        TEST_ASSERT((fl & PAGE_X) == 0);

        uint8_t *page = (uint8_t *) PTE2PA(*pte);
        for (uint64_t j = 0; j < PAGE_SIZE; j++)
            TEST_ASSERT(page[j] == 0);
    }
    uint64_t top = end + (USER_STACK + 1) * PAGE_SIZE;
    TEST_ASSERT(p->trapframe->sp == top);

    // nothing just outside the image
    TEST_ASSERT(fork_leaf_pte(p->page_table, top) == 0);
    TEST_ASSERT(fork_leaf_pte(p->page_table, USER_BASE - PAGE_SIZE) == 0);

    // trampoline and trap frame are mapped in the new page table, kernel-only
    uint64_t *tramp = fork_leaf_pte(p->page_table, TRAMPOLINE);
    TEST_ASSERT(tramp != 0);
    TEST_ASSERT(PTE2PA(*tramp) == (paddr_t) __trampoline);
    TEST_ASSERT((PTE_FLAGS(*tramp) & PAGE_U) == 0);

    uint64_t *tfpte = fork_leaf_pte(p->page_table, TRAPFRAME);
    TEST_ASSERT(tfpte != 0);
    TEST_ASSERT(PTE2PA(*tfpte) == (paddr_t) p->trapframe);
    TEST_ASSERT((PTE_FLAGS(*tfpte) & PAGE_U) == 0);

    // the old image was freed: after releasing the new one, nothing is left over
    running_process = saved;
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// exec'ing over an exec'd image frees the previous one
static void test_exec_twice_no_leak(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    struct process *p = lc_exec_proc();
    TEST_ASSERT(exec("/cat") == 0);
    uint64_t after_first = knumfree();

    TEST_ASSERT(exec("/cat") == 0);
    TEST_ASSERT(knumfree() == after_first);

    running_process = saved;
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

static void test_exec_unknown_path(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    struct process *p = lc_exec_proc();
    struct lc_snapshot s = lc_snap(p);
    uint64_t free_before = knumfree();

    TEST_ASSERT(exec("/no/such/binary") < 0);
    lc_assert_unchanged(p, s);
    TEST_ASSERT(knumfree() == free_before);

    running_process = saved;
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// Runs exec("/cat") with /cat's bytes temporarily replaced by image.
static int lc_exec_with_image(uint8_t *image, size_t size) {
    struct proc_binary saved_bin = proc_binaries[0];
    TEST_ASSERT(strcmp(saved_bin.name, "/cat") == 0);

    proc_binaries[0].start = (char *) image;
    proc_binaries[0].end = (char *) image + size;
    int res = exec("/cat");
    proc_binaries[0] = saved_bin;
    return res;
}

static void test_exec_bad_magic(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    static uint8_t junk[256];
    memset(junk, 0x5a, sizeof(junk));

    struct process *p = lc_exec_proc();
    struct lc_snapshot s = lc_snap(p);
    uint64_t free_before = knumfree();

    TEST_ASSERT(lc_exec_with_image(junk, sizeof(junk)) < 0);
    lc_assert_unchanged(p, s);
    TEST_ASSERT(knumfree() == free_before);

    running_process = saved;
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

// A segment exec rejects partway through: the process is untouched and
// nothing exec allocated is leaked.
static void test_exec_bad_segment(void) {
    struct process *saved = running_process;
    uint64_t before = knumfree();

    // cat's ELF header and program headers, with the first loadable
    // segment moved off a page boundary
    static uint8_t hdr[PAGE_SIZE];
    struct elf_header elf;
    memcpy(&elf, _binary_cat_elf_start, sizeof(elf));
    uint64_t n = elf.ph_off + elf.ph_num * sizeof(struct prog_header);
    TEST_ASSERT(n <= sizeof(hdr));
    memcpy(hdr, _binary_cat_elf_start, n);

    int patched = 0;
    for (int i = 0; i < elf.ph_num && !patched; i++) {
        struct prog_header ph;
        uint8_t *at = hdr + elf.ph_off + i * sizeof(ph);
        memcpy(&ph, at, sizeof(ph));
        if (ph.type != ELF_PROG_LOAD)
            continue;
        ph.vaddr += 8;
        memcpy(at, &ph, sizeof(ph));
        patched = 1;
    }
    TEST_ASSERT(patched);

    struct process *p = lc_exec_proc();
    struct lc_snapshot s = lc_snap(p);
    uint64_t free_before = knumfree();

    TEST_ASSERT(lc_exec_with_image(hdr, n) < 0);
    lc_assert_unchanged(p, s);
    TEST_ASSERT(knumfree() == free_before);

    running_process = saved;
    lc_release(p);
    TEST_ASSERT(knumfree() == before);
}

static const struct selftest selftests[] = {
    {"trivial", test_trivial},
    {"string", test_string},
    {"alloc_pages", test_alloc_pages},
    {"map_pages", test_map_pages},
    {"copy_user_pages", test_copy_user_pages},
    {"kernel_text_not_writable", test_kernel_text_not_writable},
    {"spinlocks", test_spinlocks},
    {"fork", test_fork},
    {"sys_fork", test_sys_fork},
    {"lc_harness", test_lc_harness},
    {"sleep_wakeup", test_sleep_wakeup},
    {"wakeup_wakes_all_on_chan", test_wakeup_wakes_all_on_chan},
    {"sleep_without_chan", test_sleep_without_chan},
    {"no_lost_wakeup", test_no_lost_wakeup},
    // {"exit_makes_zombie", test_exit_makes_zombie},
    {"exit_wakes_waiting_parent", test_exit_wakes_waiting_parent},
    {"sys_exit_wakes_waiting_parent", test_sys_exit_wakes_waiting_parent},
    {"wait_no_children", test_wait_no_children},
    {"wait_reaps_zombie", test_wait_reaps_zombie},
    {"wait_reaps_each_child_once", test_wait_reaps_each_child_once},
    {"getpid", test_getpid},
    {"sys_getpid", test_sys_getpid},
    {"kill_marks_target", test_kill_marks_target},
    {"kill_bad_pid", test_kill_bad_pid},
    {"kill_wakes_sleeper", test_kill_wakes_sleeper},
    {"sys_kill", test_sys_kill},
    {"killed_exits_on_syscall", test_killed_exits_on_syscall},
    {"killed_exits_after_preempt", test_killed_exits_after_preempt},
    {"exit_reparents_children", test_exit_reparents_children},
    {"init_reaps_orphaned_zombie", test_init_reaps_orphaned_zombie},
    {"init_reaps_orphan_after_exit", test_init_reaps_orphan_after_exit},
    {"reparent_running_child", test_reparent_running_child},
    {"exec_loads_cat", test_exec_loads_cat},
    {"exec_twice_no_leak", test_exec_twice_no_leak},
    {"exec_unknown_path", test_exec_unknown_path},
    {"exec_bad_magic", test_exec_bad_magic},
    {"exec_bad_segment", test_exec_bad_segment},
};

void run_selftests(void) {
    size_t n = sizeof(selftests) / sizeof(selftests[0]);

    for (size_t i = 0; i < n; i++) {
#ifdef SELFTEST_ONLY
        // run a single test: make -B test ONLY=<name>
        if (strcmp(selftests[i].name, SELFTEST_ONLY) != 0)
            continue;
#endif
        selftest_current = selftests[i].name;
        printf("SELFTEST: RUN  %s\n", selftest_current);
        selftests[i].fn();
        printf("SELFTEST: OK   %s\n", selftest_current);
    }

    printf("%s (%d tests)\n", SELFTEST_PASS_MSG, n);
    qemu_exit_pass();
}
