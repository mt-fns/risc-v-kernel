#include "spinlock.h"

void acquire(struct spinlock *lock) {
    while (__sync_lock_test_and_set(&lock->locked, 1)) {
        while (lock->locked) {
            __builtin_riscv_pause();
        }
    }
}

void release_lock(struct spinlock *lock) {
    __sync_lock_release(&lock->locked);
}