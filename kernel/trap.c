#include "trap.h"

// forward declarations
void kernel_return(uint64_t sp);


// switch to user mode (set status register + set return pc to the start of user application)
void user_entry(void) {
    // also make sure to switch to the right user page table
    __asm__ __volatile__(
        "csrw sepc, %[sepc]        \n"
        "csrw sstatus, %[sstatus]  \n"
        :
        : [sepc] "r" (USER_BASE),  
        [sstatus] "r" (SSTATUS_SPIE)
    );

    struct process *running_process = current_proc();

    uint64_t satp = SATP_SV39 | ((uint64_t)running_process->page_table / PAGE_SIZE);

    // kernel_return's offset inside trampsec applied to the TRAMPOLINE mapping
    uint64_t kern_return = TRAMPOLINE + ((uint64_t)kernel_return - (uint64_t)__trampoline);

    // note: we're jumping to kernel_return here but we can't just call the kernel_return function directly
    // if we do, this function does not have a mapping in any user pt which will cause faults
    // instead, since we know that kernel return is inside of the TRAMPOLINE page, we use that vaddr
    // TRAMPOLINE is mapped in every user pt as well as the kernel's
    ((void (*)(uint64_t))kern_return)(satp);
}


uint64_t handle_trap() {
    struct process *running_process = current_proc();

    struct trap_frame *f = running_process->trapframe;

    uint64_t scause = READ_CSR(scause);
    uint64_t stval = READ_CSR(stval);

    // TODO: check this
    f->epc = READ_CSR(sepc);


    uint64_t user_pc = READ_CSR(sepc);

    // trap is a syscall
    if (scause == 8) {
        handle_syscall(f);

        // go to the nex instruction when we return from trap
        user_pc += 4;
        WRITE_CSR(sepc, user_pc);
#ifdef SELFTEST
    } else if (selftest_expect_fault) {
        // a selftest caused this on purpose: record it and skip the 4-byte instruction
        selftest_expect_fault = 0;
        selftest_fault_scause = scause;
        WRITE_CSR(sepc, user_pc + 4);
#endif
    } else {
        PANIC("unexpected trap scause=%x, stval=%x, sepc=%x\n", scause, stval, user_pc);
    }

    // store user satp in a0 as we return to the kernel_entry
    return SATP_SV39 | ((uint64_t)running_process->page_table / PAGE_SIZE);
}


__attribute__((naked))
__attribute__((aligned(4)))
__attribute__((section("trampsec")))
void kernel_entry(void) {
    __asm__ __volatile__(
        // store a0 in scratch register so we can save it in the trap frame later
        "csrw sscratch, a0\n"
        "li a0, %[trapframe]\n"

        "sd ra,  8 * 0(a0)\n"
        "sd gp,  8 * 1(a0)\n"
        "sd tp,  8 * 2(a0)\n"
        "sd t0,  8 * 3(a0)\n"
        "sd t1,  8 * 4(a0)\n"
        "sd t2,  8 * 5(a0)\n"
        "sd t3,  8 * 6(a0)\n"
        "sd t4,  8 * 7(a0)\n"
        "sd t5,  8 * 8(a0)\n"
        "sd t6,  8 * 9(a0)\n"
        "sd a1,  8 * 11(a0)\n"
        "sd a2,  8 * 12(a0)\n"
        "sd a3,  8 * 13(a0)\n"
        "sd a4,  8 * 14(a0)\n"
        "sd a5,  8 * 15(a0)\n"
        "sd a6,  8 * 16(a0)\n"
        "sd a7,  8 * 17(a0)\n"
        "sd s0,  8 * 18(a0)\n"
        "sd s1,  8 * 19(a0)\n"
        "sd s2,  8 * 20(a0)\n"
        "sd s3,  8 * 21(a0)\n"
        "sd s4,  8 * 22(a0)\n"
        "sd s5,  8 * 23(a0)\n"
        "sd s6,  8 * 24(a0)\n"
        "sd s7,  8 * 25(a0)\n"
        "sd s8,  8 * 26(a0)\n"
        "sd s9,  8 * 27(a0)\n"
        "sd s10, 8 * 28(a0)\n"
        "sd s11, 8 * 29(a0)\n"
        "sd sp, 8 * 30(a0)\n"

        // store original a0 value passed in by the user
        "csrr t0, sscratch\n"
        "sd t0,  8 * 10(a0)\n"

        // load kernel states from trapframe
        "ld sp, 8 * 31(a0)\n" // kernel sp
        "ld t0, 8 * 32(a0)\n" // load kernel trap address
        "ld t1, 8 * 33(a0)\n"// kernel page table address (satp)
        
        // wait for any previous memory operations to complete, so that
        // they use the user page table
        "sfence.vma zero, zero\n"
        
        // switch to kernel page table
        "csrw satp, t1\n"

        // flush now-stale user entries from the TLB
        "sfence.vma zero, zero\n"

        // call handle trap
        "mv a0, sp\n"
        "jalr t0\n"

        // return to user mode once the trap has been handled
        // note: since handle_trap returns the running page's satp, 
        // a0 should have the user satp here which is passed in kernel_return
        "j kernel_return\n"
        :
        : [trapframe] "i" (TRAPFRAME)
    );
}

__attribute__((naked))
__attribute__((aligned(4)))
__attribute__((section("trampsec")))
void kernel_return(uint64_t satp) {
    __asm__ __volatile__(
        // a0 = user satp
        "fence.i\n"

        // switch to user PT
        "sfence.vma zero, zero\n"
        "csrw satp, a0\n"
        "sfence.vma zero, zero\n"

        "li a0, %[trapframe]\n"

        // restore all but a0 from TRAPFRAME
        "ld ra,  8 * 0(a0)\n"
        "ld gp,  8 * 1(a0)\n"
        "ld tp,  8 * 2(a0)\n"
        "ld t0,  8 * 3(a0)\n"
        "ld t1,  8 * 4(a0)\n"
        "ld t2,  8 * 5(a0)\n"
        "ld t3,  8 * 6(a0)\n"
        "ld t4,  8 * 7(a0)\n"
        "ld t5,  8 * 8(a0)\n"
        "ld t6,  8 * 9(a0)\n"
        "ld a1,  8 * 11(a0)\n"
        "ld a2,  8 * 12(a0)\n"
        "ld a3,  8 * 13(a0)\n"
        "ld a4,  8 * 14(a0)\n"
        "ld a5,  8 * 15(a0)\n"
        "ld a6,  8 * 16(a0)\n"
        "ld a7,  8 * 17(a0)\n"
        "ld s0,  8 * 18(a0)\n"
        "ld s1,  8 * 19(a0)\n"
        "ld s2,  8 * 20(a0)\n"
        "ld s3,  8 * 21(a0)\n"
        "ld s4,  8 * 22(a0)\n"
        "ld s5,  8 * 23(a0)\n"
        "ld s6,  8 * 24(a0)\n"
        "ld s7,  8 * 25(a0)\n"
        "ld s8,  8 * 26(a0)\n"
        "ld s9,  8 * 27(a0)\n"
        "ld s10, 8 * 28(a0)\n"
        "ld s11, 8 * 29(a0)\n"
        "ld sp,  8 * 30(a0)\n"

        // restore user a0
        "ld a0, 8 * 10(a0)\n"

        "sret\n"
        :
        : [trapframe] "i" (TRAPFRAME)
    );
}

// Points the kernel exception point to the kernel_entry function.
// Called by kernel_main
void init_kernel_trap() {
    #ifdef SELFTEST
        WRITE_CSR(stvec, TRAMPOLINE + ((uint64_t)kernel_entry - (uint64_t)__trampoline));
        run_selftests();
    #endif
    WRITE_CSR(stvec, TRAMPOLINE + ((uint64_t)kernel_entry - (uint64_t)__trampoline));
}