#include "types.h"
#include "defs.h"
#include "common.h"
#include "sbi.h"
#include "memlayout.h"

// user application raw binary content & raw binary size (including bss region)
extern char _binary_shell_bin_start[], _binary_shell_bin_size[], _binary_shell_bin_end[];
extern char _binary_cat_bin_start[], _binary_cat_bin_size[], _binary_cat_bin_end[];

// void proc_a_entry(void) {
//     printf("starting process A\n");
//     while (1) {
//         putchar('A');
//         yield();
//     }
// }

// void proc_b_entry(void) {
//     printf("starting process B\n");
//     while (1) {
//         putchar('B');
//         yield();
//     }
// }

void kernel_main(void) {
    memset(__bss, 0, (size_t) __bss_end - (size_t) __bss);
    kernel_init_mem();
    kernel_enable_paging();

    init_kernel_entry();
    init_supervisor_timer();
    init_proc();

    set_timer_interrupt();

    create_process(_binary_shell_bin_start, (size_t)_binary_shell_bin_end - (size_t)_binary_shell_bin_start);
    create_process(_binary_cat_bin_start, (size_t)_binary_cat_bin_end - (size_t)_binary_cat_bin_start);
    
    yield();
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