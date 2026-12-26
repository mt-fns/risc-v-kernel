#include "common.h"
#include "defs.h"
#include "memory.h"
#include "proc.h"
#include "types.h"


// Copy null terminated string from 'src' vaddr in pt to dst buffer
// Return 0 or -1 on failure
// Taken from xv6
int copyinstr(pagetable_t pt, char *dst, vaddr_t src, uint64_t max) {
    uint64_t n, va0, pa0;
    int got_null = 0;

    while (got_null == 0 && max > 0) {
        va0 = align_down(src, PAGE_SIZE);
        pa0 = walkaddr(pt, va0);
        if (pa0 == 0) {
            return -1;
        }
        n = PAGE_SIZE - (src - va0);
        if (n > max)
        n = max;

        char *p = (char *)(pa0 + (src - va0));
        while (n > 0) {
            if (*p == '\0') {
                *dst = '\0';
                got_null = 1;
                break;
            } else {
                *dst = *p;
            }
            --n;
            --max;
            p++;
            dst++;
        }
        src = va0 + PAGE_SIZE;
    }
    if (got_null) {
        return 0;
    } else {
        return -1;
    }
}

void handle_syscall(struct trap_frame *f) {
    switch (f->a7)
    {
    case SYS_putchar:
        putchar(f->a0);
        break;
    case SYS_getchar:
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
    case SYS_exit: {
            exit();
            PANIC("unreachable");
            break;
        }
    case SYS_fork: {
            struct process *running_process = current_proc();
            running_process->trapframe->a0 = fork();
            break;
        }
    case SYS_wait: {
            // returns the reaped child's pid, or -1 if there are no children
            f->a0 = wait();
            break;
        }
    case SYS_exec: {
            char path[MAXPATH];
            // invalid path
            if (copyinstr(current_proc()->page_table, path, f->a0, MAXPATH) < 0) {
                f->a0 = -1;
                break;
            }
            // exec failed
            if (exec(path) < 0) {
                f->a0 = -1;
            }
            break;
        }
    case SYS_getpid: {
            f->a0 = getpid();
            break;
        }
    case SYS_kill: {
            // returns 0, or -1 if the pid doesn't exist or can't be killed
            f->a0 = kill(f->a0);
            break;
        }
    default:
        PANIC("unexpected syscall number %x\n", f->a3);
        break;
    }
}
