#include "spinlock.h"
#include "trap.h"

// number of locks globally held on this CPU
// since we've yet to introduce multiprocessor support, this is just a global counter
// of all locks held by any process. if this counter is > 0, disable interrupts to prevent deadlocks
uint64_t nlocks_held = 0;
int interrupt_was_enabled = 0;


void init_lock(struct spinlock *lock) {
    lock->locked = 0;
}

void acquire(struct spinlock *lock) {
    int interrupt_status = (READ_CSR(sstatus) & SSTATUS_SIE) != 0;
    disable_interrupts();

    // keep track of the original interrupt status before any locks were held 
    // so we can restore later
    if (nlocks_held == 0) 
        interrupt_was_enabled = interrupt_status;

    nlocks_held++;

    while (__sync_lock_test_and_set(&lock->locked, 1)) {
        while (lock->locked) {}
    }

    // memory barrier to prevent memory reordering in the critical section
    // guarded by this lock
    __sync_synchronize();
}

void release(struct spinlock *lock) {
    __sync_synchronize();
    __sync_lock_release(&lock->locked);

    nlocks_held--;
    // re-enable interrupts once we've released all locks
    if (!nlocks_held && interrupt_was_enabled) 
        enable_interrupts();
}
