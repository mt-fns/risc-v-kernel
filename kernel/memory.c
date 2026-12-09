#include "memory.h"
#include "defs.h"
#include "memlayout.h"

// free kernely memory
struct freelist kmem;

void kfree(void *pa) {
    struct node *freenode;

    if (!is_aligned(pa, PAGE_SIZE) || (char *)pa < __free_ram || (char *)pa >= __free_ram_end) {
        PANIC("kfree");
    }

    acquire(&kmem.listlock);

    // junk fill for catching dangling references
    memset(pa, 1, PAGE_SIZE);

    freenode = (struct node *)pa;
    freenode->next = kmem.head;
    kmem.head = freenode;
    kmem.nfree++;
    release(&kmem.listlock);
}

void freerange(void *pa_start, void *pa_end) {
    char *p;
    p = (char *)align_up(pa_start, PAGE_SIZE);

    for (; p + PAGE_SIZE <= (char *)pa_end; p += PAGE_SIZE) {
        kfree(p);
    }
}

// Allocates a page of memory or return 0 if no pages left in the free list
void *kalloc() {
    acquire(&kmem.listlock);
    if (!kmem.nfree) {
        release(&kmem.listlock);
        return 0;
    }

    struct node *freenode;
    freenode = kmem.head;

    if (freenode) {
        kmem.head = freenode->next;
        // junk filled
        memset((char *)freenode, 0, PAGE_SIZE);
        kmem.nfree--;
        release(&kmem.listlock);
        return (void *)freenode;
    }
    
    release(&kmem.listlock);


    return 0;
}

// Add free memory to freelist structure
void kernel_init_mem() {
    kmem.nfree = 0;
    kmem.head = NULL;
    init_lock(&kmem.listlock);

    freerange(__free_ram, (void *)__free_ram_end);
}


uint64_t knumfree() {
    return kmem.nfree;
}