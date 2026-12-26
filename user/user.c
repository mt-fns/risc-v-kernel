#include "user.h"

extern char __stack_top[];

int syscall(uint64_t sysno, uint64_t arg0, uint64_t arg1, uint64_t arg2) {
    register int a0 __asm__("a0") = arg0;
    register int a1 __asm__("a1") = arg1;
    register int a2 __asm__("a2") = arg2;
    register int a7 __asm__("a7") = sysno;

    __asm__ __volatile__("ecall"
                         : "=r"(a0)
                         : "r"(a0), "r"(a1), "r"(a2), "r"(a7)
                         : "memory");

    return a0;
}

void putchar(char ch) {
    syscall(SYS_putchar, ch, 0, 0);
}

int getchar(void) {
    return syscall(SYS_getchar, 0, 0, 0);
}

int exec(char *path) {
    return syscall(SYS_exec, (uint64_t) path, 0, 0);
}

int fork() {
    return syscall(SYS_fork, 0, 0, 0);
}

int wait() {
    return syscall(SYS_wait, 0, 0, 0);
}

int getpid() {
    return syscall(SYS_getpid, 0, 0, 0);
}

int kill(int pid) {
    return syscall(SYS_kill, pid, 0, 0);
}

__attribute__((noreturn)) void exit(void) {
syscall(SYS_exit, 0, 0, 0);
    for (;;); // Just in case!
}


__attribute__((section(".text.start")))
__attribute__((naked))
void start(void) {
    __asm__ __volatile__(
        "mv sp, %[stack_top] \n"
        "call main           \n"
        "call exit           \n"
        :: [stack_top] "r" (__stack_top)
    );
}