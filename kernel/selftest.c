#include "selftest.h"
#include "defs.h"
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

static const struct selftest selftests[] = {
    {"trivial", test_trivial},
    {"string", test_string},
    {"alloc_pages", test_alloc_pages},
    {"map_pages", test_map_pages},
    {"copy_user_pages", test_copy_user_pages},
    {"kernel_text_not_writable", test_kernel_text_not_writable},
    {"spinlocks", test_spinlocks},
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
