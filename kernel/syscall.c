#include "common.h"
#include "defs.h"
#include "proc.h"

void handle_syscall(struct trap_frame *f) {
    switch (f->a7)
    {
    case SYS_PUTCHAR:
        putchar(f->a0);
        break;
    case SYS_GETCHAR:
        while (1) {
            long ch = getchar();
            if (ch >= 0) {
                f->a0 = ch;
                break;
            }
            // yield to another ready process while waiting for user input
            yield();    
        }
        break;
    case SYS_EXIT: {
            struct process *running_process = current_proc();
            printf("process %d exited\n", running_process->pid);
            // TODO: might need to change this when immplementing wait
            running_process->state = ZOMBIE;
            yield();
            PANIC("unreachable");
            break;
        }
    case SYS_fork: {
            struct process *running_process = current_proc();
            running_process->trapframe->a0 = fork();
            break;
        }
    default:
        PANIC("unexpected syscall number %x\n", f->a3);
        break;
    }
}
