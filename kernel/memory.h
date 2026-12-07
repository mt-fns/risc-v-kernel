#pragma once
#include "types.h"
#include "common.h"
#include "defs.h"

#define PAGE_SIZE 4096

// Free memory list structure
struct node {
    struct node *next;
};

struct freelist {
    uint64_t nfree;
    struct node *head;
};