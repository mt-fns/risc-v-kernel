#include "sbi.h"

struct sbiret sbi_call(long arg0, long arg1, long arg2, long arg3, long arg4,
                       long arg5, long fid, long eid) {
    register long a0 __asm__("a0") = arg0;
    register long a1 __asm__("a1") = arg1;
    register long a2 __asm__("a2") = arg2;
    register long a3 __asm__("a3") = arg3;
    register long a4 __asm__("a4") = arg4;
    register long a5 __asm__("a5") = arg5;
    register long a6 __asm__("a6") = fid;
    register long a7 __asm__("a7") = eid;

    __asm__ __volatile__("ecall"
                         : "=r"(a0), "=r"(a1)
                         : "r"(a0), "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5),
                           "r"(a6), "r"(a7)
                         : "memory");
    return (struct sbiret){.error = a0, .value = a1};
}


void putchar(char ch) {
    sbi_call(ch, 0, 0, 0, 0, 0, 0, 1);
}

long getchar(void) {
    struct sbiret ret = sbi_call(0, 0, 0, 0, 0, 0, 0, 2);
    return ret.error;
}


// System-level reboot/shutdown. Refer to System Reset Extension (RISC-V Supervisor Binary Interface Specification) 
struct sbiret shutdown(uint32_t reset_type, uint32_t reset_reason) {
    return sbi_call(reset_type, reset_reason, 0, 0, 0, 0, 0, 0x53525354);
}

void qemu_exit_pass(void) {
    *(volatile uint32_t *) QEMU_TEST_ADDR = QEMU_TEST_PASS;
    shutdown(SYS_REST_TYPE_SHUTDOWN, SYS_RESET_REASON_NA);
    while (1) {}
}

void qemu_exit_fail(uint32_t code) {
    *(volatile uint32_t *) QEMU_TEST_ADDR = (code << 16) | QEMU_TEST_FAIL;
    shutdown(SYS_REST_TYPE_SHUTDOWN, SYS_RESET_REASON_FAILURE);
    while (1) {}
}