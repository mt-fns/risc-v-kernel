#pragma once
#include "types.h"
#include "common.h"

struct process;
struct trap_frame;
struct spinlock;
struct sbiret;

// sbi.c
struct sbiret sbi_call(long arg0, long arg1, long arg2, long arg3, long arg4,
                       long arg5, long fid, long eid) ;

// memory.c
void kernel_init_mem(void);
uint64_t knumfree(void);
void *kalloc(void);
void kfree(void *pa);

// proc.c
void yield(void);
struct process *create_process(const void *image, size_t image_size);
struct process *current_proc(void);
void init_idle_proc(void);
void schedule();
void copy_user_pages(pagetable_t from, pagetable_t to, size_t size);
int fork();
void prepare_sleep(void* chan);
void sleep();
void wakeup(void *chan);
int exec(char *path);
void exit();
int wait();
void print_procs(void);
int getpid();
int kill(int pid);

// sbi.c
void putchar(char ch);
long getchar(void);
__attribute__((noreturn)) void qemu_exit_pass(void);
__attribute__((noreturn)) void qemu_exit_fail(uint32_t code);

// syscall.c
void handle_syscall(struct trap_frame *f);

// trap.c
void user_entry(void);
uint64_t handle_user_trap(void);
void init_kernel_entry(void);

// vm.c
uint64_t read_satp();
uint64_t walk(pagetable_t pagetable, vaddr_t vaddr, int should_alloc);
uint64_t walkaddr(pagetable_t pagetable, vaddr_t vaddr);
uint64_t map_page(pagetable_t pagetable, vaddr_t vaddr, paddr_t paddr, uint32_t flags);
int map_pages(pagetable_t pagetable, vaddr_t vaddr, uint64_t size, paddr_t paddr, int perm);
void kernel_enable_paging(void);
void unmap_pages(pagetable_t pt, vaddr_t vaddr, uint64_t npages, int should_free);
void free_pages(pagetable_t pt, uint64_t size);
void freewalk(pagetable_t pt);
uint64_t shrink_user_pages(pagetable_t pt, uint64_t oldsz, uint64_t newsz);
uint64_t grow_user_pages(pagetable_t pt, uint64_t oldsz, uint64_t newsz, int perm);
void clear_user_page(pagetable_t pt, vaddr_t va);
void print_pagetable(pagetable_t pt);

// spinlock.c
void init_lock(struct spinlock *lock);
void acquire(struct spinlock *lock);
void release(struct spinlock *lock);

// timer.c
struct sbiret set_timer_interrupt();
void init_supervisor_timer();
void clear_timer_interrupt();

// selftest.c
__attribute__((noreturn)) void run_selftests(void);

static inline void disable_interrupts(void) {
    __asm__ volatile("csrci sstatus, 2" ::: "memory");
}

static inline void enable_interrupts(void) {
    __asm__ volatile("csrsi sstatus, 2" ::: "memory");
}

// The test kernel can't sit in a loop after a panic: fail the run right away.
#ifdef SELFTEST
#define PANIC_HALT() qemu_exit_fail(2)
#else
#define PANIC_HALT() while (1) {}
#endif

#define PANIC(fmt, ...)                                                        \
    do {                                                                       \
        disable_interrupts();                                                  \
        printf("PANIC: %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__);  \
        PANIC_HALT();                                                          \
    } while (0)


#define READ_CSR(reg)                                                          \
    ({                                                                         \
        unsigned long long __tmp;                                                   \
        __asm__ __volatile__("csrr %0, " #reg : "=r"(__tmp));                  \
        __tmp;                                                                 \
    })

#define WRITE_CSR(reg, value)                                                  \
    do {                                                                       \
        uint64_t __tmp = (value);                                              \
        __asm__ __volatile__("csrw " #reg ", %0" ::"r"(__tmp));                \
    } while (0)

// 