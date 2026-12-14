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
    p->parent_pid = 0;
    p->state = PROC_UNUSED;
}

// the one live process with this pid, or 0
static struct process *fork_find_pid(int pid) {
    struct process *found = 0;
    for (int i = 0; i < PROCS_MAX; i++) {
        if (processes[i].state != PROC_UNUSED && processes[i].pid == pid) {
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
    TEST_ASSERT(child->state == PROC_RUNNABLE);
    TEST_ASSERT(child->pid > 0 && child->pid != parent->pid);
    TEST_ASSERT(child->parent_pid == parent->pid);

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

// // fork through the syscall path: the parent gets the child's pid in a0
// static void test_sys_fork(void) {
//     struct process *saved_running = running_process;
//     uint64_t before = knumfree();

//     struct process *parent = fork_make_parent();
//     running_process = parent;
//     parent->trapframe->a7 = SYS_fork;

//     uint64_t parent_tf[TF_NWORDS];
//     memcpy(parent_tf, parent->trapframe, sizeof(parent_tf));

//     handle_syscall(parent->trapframe);

//     int pid = (int) parent->trapframe->a0;
//     printf("child pid: %d\n", pid);

//     TEST_ASSERT(pid > 0);
//     TEST_ASSERT(pid != parent->pid);

//     // TODO: the syscall handler doesnt have a way to return values rn
//     // hance this pid is garbage -> gotta change the syscall handler to return the child pid
//     struct process *child = fork_find_pid(pid);
//     TEST_ASSERT(child != 0);
//     TEST_ASSERT(child != parent);
//     TEST_ASSERT(child->state == PROC_RUNNABLE);
//     TEST_ASSERT(child->parent_pid == parent->pid);
//     TEST_ASSERT(child->trapframe->a0 == 0);
//     TEST_ASSERT(child->trapframe->a7 == SYS_fork);
//     TEST_ASSERT(child->trapframe->epc == parent_tf[TF_IDX(epc)]);

//     // a0 is the only parent register the syscall changes
//     uint64_t *pw = TF_WORDS(parent->trapframe);
//     for (uint64_t i = 0; i < TF_NWORDS; i++)
//         TEST_ASSERT(i == TF_IDX(a0) || pw[i] == parent_tf[i]);

//     running_process = saved_running;
//     fork_release(child);
//     fork_release(parent);
//     TEST_ASSERT(knumfree() == before);
// }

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
    TEST_ASSERT(parent->state == PROC_RUNNABLE);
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
    TEST_ASSERT(child->state == PROC_RUNNABLE);
    TEST_ASSERT(child->parent_pid == parent->pid);

    running_process = saved_running;
    fork_release(grandchild);
    fork_release(child);
    fork_release(parent);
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
    // TODO: reinstate this test
    // {"sys_fork", test_sys_fork},
};

void run_selftests(void) {
    size_t n = sizeof(selftests) / sizeof(selftests[0]);

    for (size_t i = 0; i < n; i++) {
        selftest_current = selftests[i].name;
        printf("SELFTEST: RUN  %s\n", selftest_current);
        selftests[i].fn();
        printf("SELFTEST: OK   %s\n", selftest_current);
    }

    printf("%s (%d tests)\n", SELFTEST_PASS_MSG, n);
    qemu_exit_pass();
}
