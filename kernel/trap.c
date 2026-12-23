#include "trap.h"
#include "defs.h"
#include "proc.h"

// forward declarations
void kernel_return(uint64_t sp);
void kernel_entry(void);

// Sets up user traps to go to kernel_entry. 
// Called by kernel_main on boot & right before switching back to user mode (in user_entry & handle_user_trap)
void set_user_trap_entry() {
    WRITE_CSR(stvec, TRAMPOLINE + ((uint64_t)kernel_entry - (uint64_t)__trampoline));
}


// Sets CSRs + stvec before we return back to user mode
void prepare_user_return(struct trap_frame *f) {
    disable_interrupts();
    // set the trap handler to point to the user trap handler
    set_user_trap_entry();
    uint64_t s = READ_CSR(sstatus);
    s &= ~SSTATUS_SPP;  
    s |=  SSTATUS_SPIE;
    WRITE_CSR(sstatus, s);
    WRITE_CSR(sepc, f->epc);
}

// Goes to user mode for the very first time when a process is created (called by switch_context).
void user_entry(void) {
    // also make sure to switch to the right user page table
    struct process *running_process = current_proc();
    prepare_user_return(running_process->trapframe);

    uint64_t satp = SATP_SV39 | ((uint64_t)running_process->page_table / PAGE_SIZE);

    // kernel_return's offset inside trampsec applied to the TRAMPOLINE mapping
    uint64_t kern_return = TRAMPOLINE + ((uint64_t)kernel_return - (uint64_t)__trampoline);

    // NOTE: we're jumping to kernel_return here but we can't just call the kernel_return function directly
    // if we do, this function does not have a mapping in any user pt which will cause faults
    // instead, since we know that kernel return is inside of the TRAMPOLINE page, we use that vaddr
    // TRAMPOLINE is mapped in every user pt as well as the kernel's
    ((void (*)(uint64_t))kern_return)(satp);
}

// Handles traps that happen when we're already in kernel mode
void handle_kernel_trap() {
    uint64_t scause = READ_CSR(scause);
    uint64_t stval = READ_CSR(stval);
    uint64_t user_pc = READ_CSR(sepc);
    uint64_t sstatus = READ_CSR(sstatus);

    if (scause == 0x8000000000000005) {
        printf("Kernel Timer Interrupt!\n");
        set_timer_interrupt();
        yield();

        // restore the original registers in case it got clobbered
        // by another trap
        // NOTE: if an interrupt/switch happened while another interrupt
        // was executing, the address that we should resume to shall be stored
        // in sepc (sret uses this register to resume execution at the point where
        // the original program got interrupteds)
        WRITE_CSR(sepc, user_pc);
        WRITE_CSR(stval, stval);
        WRITE_CSR(scause, scause);
        WRITE_CSR(sstatus, sstatus);

        printf("DONE WITH KERNEL TRAP\n");
        return;
    }

    #ifdef SELFTEST
    if (selftest_expect_fault) {
        selftest_expect_fault = 0;
        selftest_fault_scause = scause;
        WRITE_CSR(sepc, user_pc + 4);
        return;
    }
    #endif

    // TODO
    PANIC("unexpected kernel trap scause=%x, stval=%x, sepc=%x\n", scause, stval, user_pc);
}

// Handles traps that happen when we're already in kernel mode.
// Saves all registers on the current kernel stack.
__attribute__((naked))
__attribute__((aligned(4)))
uint64_t prepare_kernel_trap() {
    __asm__ __volatile__(
        "addi sp, sp, -256\n"
        "sd ra, 0(sp)\n"
        "sd gp, 16(sp)\n"
        "sd t0, 32(sp)\n"
        "sd t1, 40(sp)\n"
        "sd t2, 48(sp)\n"
        "sd a0, 72(sp)\n"
        "sd a1, 80(sp)\n"
        "sd a2, 88(sp)\n"
        "sd a3, 96(sp)\n"
        "sd a4, 104(sp)\n"
        "sd a5, 112(sp)\n"
        "sd a6, 120(sp)\n"
        "sd a7, 128(sp)\n"
        "sd t3, 216(sp)\n"
        "sd t4, 224(sp)\n"
        "sd t5, 232(sp)\n"
        "sd t6, 240(sp)\n"

        "call handle_kernel_trap\n"

        // restore registers
        "ld ra, 0(sp)\n"
        "ld gp, 16(sp)\n"
        "ld t0, 32(sp)\n"
        "ld t1, 40(sp)\n"
        "ld t2, 48(sp)\n"
        "ld a0, 72(sp)\n"
        "ld a1, 80(sp)\n"
        "ld a2, 88(sp)\n"
        "ld a3, 96(sp)\n"
        "ld a4, 104(sp)\n"
        "ld a5, 112(sp)\n"
        "ld a6, 120(sp)\n"
        "ld a7, 128(sp)\n"
        "ld t3, 216(sp)\n"
        "ld t4, 224(sp)\n"
        "ld t5, 232(sp)\n"
        "ld t6, 240(sp)\n"

        "addi sp, sp, 256\n"

        // return to whatever we were doing in the kernel
        "sret\n"
    );
}

// Handles user traps into the kernel.
uint64_t handle_user_trap() {
    // since we're now in the kernel, set the trap handler to the kernel's trap handler
    printf("HANDLING USER TRAP\n");
    WRITE_CSR(stvec, (uint64_t)prepare_kernel_trap);

    struct process *running_process = current_proc();

    struct trap_frame *f = running_process->trapframe;

    uint64_t scause = READ_CSR(scause);
    uint64_t stval = READ_CSR(stval);

    // store sepc somewhere safe before it gets clobbered
    f->epc = READ_CSR(sepc);

    // trap is a syscall
    if (scause == 8) {
        printf("A\n");
        // want to return to the next line after the syscall
        f->epc += 4;
        handle_syscall(f);
    } else if (scause == 0x8000000000000005) {
        set_timer_interrupt();
        printf("B\n");
        printf("STARTING EXEC\n");
        
        if (exec("/cat") < 0) {
            PANIC("exec failed");
        }

        // TODO: refactor the scause code to #define
        printf("Timer Interrupt!\n");
        yield();
    } else {
        printf("C\n");

        PANIC("unexpected trap scause=%x, stval=%x, sepc=%x\n", scause, stval, f->epc);
    }

    // go to the nex instruction when we return from trap
    printf("D\n");

    // set the trap handler to point back at the user trap handler + restore CSRs
    prepare_user_return(f);
    
    // store user satp in a0 as we return to the kernel_entry
    printf("DONE WITH TRAPPING\n");
    return SATP_SV39 | ((uint64_t)running_process->page_table / PAGE_SIZE);
}

// The entry point for a trap from user mode.
// stvec points here on start up. Calls handle_user_trap.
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

        // call handle_user_trap (set by create_process)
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

// Prepares return to user mode after kernel_entry & handle_user_trap.
// Restores all user registers & goes back to user mode.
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

// Points stvec to prepare_kernel_trap.
// Called by kernel_main
void init_kernel_entry() {
    // we set this up to point to the kernel's trap handler not the user's trap handler
    // since we're in kernel mode and have yet to enter user mode
    WRITE_CSR(stvec, (uint64_t)prepare_kernel_trap);
    enable_interrupts();

    #ifdef SELFTEST
        run_selftests();
    #endif
}