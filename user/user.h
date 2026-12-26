#pragma once
#include "common.h"

__attribute__((noreturn)) void exit(void);
void putchar(char ch);
int getchar(void);
void exit(void);
int exec(char *path);
int fork();
int wait();
int getpid();
int kill(int pid);