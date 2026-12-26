#include "types.h"
#include "defs.h"
#include "common.h"
#include "sbi.h"
#include "proc.h"
#include "memlayout.h"

// user application raw binary content & raw binary size (including bss region)
extern char _binary_shell_bin_start[], _binary_shell_bin_size[], _binary_shell_bin_end[];
extern char _binary_cat_bin_start[], _binary_cat_bin_size[], _binary_cat_bin_end[];
extern char _binary_init_bin_start[], _binary_init_bin_size[], _binary_init_bin_end[];


void kernel_main(void) {
    memset(__bss, 0, (size_t) __bss_end - (size_t) __bss);
    kernel_init_mem();
    kernel_enable_paging();

    init_kernel_entry();
    init_supervisor_timer();
    init_idle_proc();

    set_timer_interrupt();
    // create_process(_binary_shell_bin_start, (size_t)_binary_shell_bin_end - (size_t)_binary_shell_bin_start);
    init_proc = create_process(_binary_init_bin_start, (size_t)_binary_init_bin_end - (size_t)_binary_init_bin_start);
    schedule();
    
    PANIC("switched to idle process");
}

__attribute__((section(".text.boot")))
__attribute__((naked))
void boot(void) {
    __asm__ __volatile__ (
        "mv sp, %[stack_top]\n"
        "j kernel_main\n"
        :
        : [stack_top] "r" (__stack_top)
    );
}