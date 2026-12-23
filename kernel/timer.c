#include "timer.h"

// Set timer interrupt to fire in the near future
struct sbiret set_timer_interrupt() {
    uint64_t time;

    // set a timer deadline
    // TODO: change this timer back
    __asm__ __volatile__(
        "rdtime t0\n"
        "li t1, 10000000\n"
        "add %0, t0, t1\n" 
        : "=&r"(time)
        :
        : "t0", "t1"
    );

    return sbi_call(time, 0, 0, 0, 0, 0, 0, 0x54494D45);
}

// Enable timer interrupts in supervsor mode
void init_supervisor_timer() {
    __asm__ __volatile__(
        "li t1, 32\n"
        "csrs sie, t1\n" 
    );
}

// Clear a timer interrupt's pending bit
void clear_timer_interrupt() {
    __asm__ __volatile__ (
        "li t0, 32\n"
        "csrc sip, t0\n"
    );
}