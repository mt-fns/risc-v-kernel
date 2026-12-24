#include "user.h"

void main(void) {
    // fork and run shell
    int pid, wpid;
    for(;;) {
        printf("init: starting sh\n");
        pid = fork();
        if (pid < 0) {
            printf("init: fork failed\n");
            exit();
        }
        if (pid == 0) {
            exec("/shell");
            printf("init: exec sh failed\n");
            exit();
        }

        for (;;) {
            // this call to wait() returns if the shell exits,
            // or if a parentless process exits
            wpid = wait();
            if (wpid == pid) {
                // the shell exited, restart it
                break;
            } else if (wpid < 0) {
                printf("init: wait returned an error\n");
                exit();
            } else {
                // it was a parentless process, do nothing
            }
        }

    }
}