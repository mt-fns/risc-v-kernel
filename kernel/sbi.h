#pragma once
#include "defs.h"

// Power off QEMU through the virt machine's sifive_test "finisher" device.
// Unlike the SBI shutdown call (OpenSBI ignores the reset reason, so QEMU
// always exits 0), this sets QEMU's exit status. QEMU-virt only.
#define QEMU_TEST_ADDR 0x100000
#define QEMU_TEST_PASS 0x5555
#define QEMU_TEST_FAIL 0x3333

// system shutdown args
#define SYS_REST_TYPE_SHUTDOWN 0
#define SYS_RESET_REASON_NA 0
#define SYS_RESET_REASON_FAILURE 1

struct sbiret {
    long error;
    long value;
};