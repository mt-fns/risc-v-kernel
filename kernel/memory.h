#pragma once
#include "types.h"
#include "common.h"
#include "defs.h"
#include "spinlock.h"

#define PAGE_SIZE 4096

// Free memory list structure
struct node {
    struct node *next;
};

struct freelist {
    uint64_t nfree;
    struct spinlock listlock;
    struct node *head;
};