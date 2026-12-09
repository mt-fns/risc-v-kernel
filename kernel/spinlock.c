#include "spinlock.h"

// number of locks globally held on this CPU
// since we've yet to introduce multiprocessor support, this is just a global counter
// of all locks held by any process. if this counter is > 0, disable interrupts to prevent deadlocks
uint64_t nlocks_held = 0;

static inline void disable_interrupts(void) {
    __asm__ volatile("csrci sstatus, 2" ::: "memory");
}

static inline void enable_interrupts(void) {
    __asm__ volatile("csrsi sstatus, 2" ::: "memory");
}

void init_lock(struct spinlock *lock) {
    lock->locked = 0;
}

void acquire(struct spinlock *lock) {
    while (__sync_lock_test_and_set(&lock->locked, 1)) {
        while (lock->locked) {}
    }

    nlocks_held++;
    if (nlocks_held) 
        disable_interrupts();

    // memory barrier to prevent memory reordering in the critical section
    // guarded by this lock
    __sync_synchronize();
}

void release(struct spinlock *lock) {
    __sync_synchronize();
    __sync_lock_release(&lock->locked);

    nlocks_held--;
    // re-enable interrupts once we've released all locks
    if (!nlocks_held) 
        enable_interrupts();
}
