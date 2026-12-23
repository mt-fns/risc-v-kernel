#include "vm.h"
#include "defs.h"
#include "memlayout.h"
#include "memory.h"
#include "types.h"

// kernel page table
pagetable_t kernel_pagetable;

uint64_t read_satp()
{
  uint64_t x;
  __asm__ __volatile__("csrr %0, satp" : "=r"(x));
  return x;
}

// Taken from Xv6
// Returns the address of the PTE that corresponds to vaddr
// if this PTE has not yet been allocated & should_alloc is set, allocates a PTE for the vaddr
// if should_alloc is not set and PTE has not been allocated, return 0
uint64_t walk(pagetable_t pagetable, vaddr_t vaddr, int should_alloc) {
    uint64_t vpn2 = vaddr >> 30; 
    uint64_t *table2 = (uint64_t *) pagetable; 

    // make first layer if it doesnt exit
    if ((table2[vpn2] & PAGE_V) == 0) {
        if (!should_alloc) return 0;
        uint64_t pt_paddr = (uint64_t) kalloc();
        if (!pt_paddr) {
            return 0;
        }

        // allocate pte for second layer page table
        table2[vpn2] = (PA2PTE(pt_paddr) | PAGE_V);
    }

    uint64_t vpn1 = ((vaddr << 34) >> 34) >> 21;
    uint64_t *table1 = (uint64_t *) PTE2PA(table2[vpn2]);

    if ((table1[vpn1] & PAGE_V) == 0) {
        if (!should_alloc) return 0;
        uint64_t pt_paddr = (uint64_t) kalloc();
        if (!pt_paddr) {
            return 0;
        }

        // allocate pte for third layer page table
        table1[vpn1] = (PA2PTE(pt_paddr) | PAGE_V);
    }

    uint64_t vpn0 = ((vaddr << 43) >> 43) >> 12;
    uint64_t *table0 = (uint64_t *) (uint64_t) PTE2PA(table1[vpn1]);

    return (uint64_t) &table0[vpn0];
}

// Taken from Xv6
// Look up paddr corresponding to vaddr in pagetable
// Returns 0 if not mapped
uint64_t walkaddr(pagetable_t pagetable, vaddr_t vaddr) {
    uint64_t pte_addr = walk(pagetable, vaddr, 0);
    uint64_t pte = *((uint64_t *)pte_addr);


    if (!pte_addr) {
        return 0;
    }
    if ((pte & PAGE_V) == 0) {
        return 0;
    }
    if ((pte & PAGE_V) == 0) {
        return 0;
    }

    paddr_t pa = PTE2PA(pte);
    return pa;
}

// Creates a first and second layer page table entry mapping vaddr to paddr with flags set in the pte.
// note about the page table: we use a 2-layer page table following RISC-V's Sv39 paging mechanism.
// each page table layer contains the same PTE format (refer to guide for format)
// Returns the newly allocated pte addr on success, 0 on failure
uint64_t map_page(pagetable_t pagetable, vaddr_t vaddr, paddr_t paddr, uint32_t flags) {
    if (!is_aligned(vaddr, PAGE_SIZE)) {
        PANIC("unaligned vaddr %x", vaddr);
    }

    if (!is_aligned(paddr, PAGE_SIZE)) {
        PANIC("unaligned paddr %x", paddr);
    }
    
    // allocate 3 layer page table
    uint64_t *pte_addr = (uint64_t *) walk(pagetable, vaddr, 1);

    // walk has failed allocating a PTE
    if (!pte_addr) {
        return 0;
    }

    *pte_addr = PA2PTE(paddr) | flags | PAGE_V;
    return (uint64_t) pte_addr;
}

// Allocates PTEs for a range of virtual addresses to a range of physical addresses
// Returns 0 on success, -1 if a PTE could not be allocated
int map_pages(pagetable_t pagetable, vaddr_t vaddr, uint64_t size, paddr_t paddr, int perm) {
    if (!is_aligned(vaddr, PAGE_SIZE)) {
        PANIC("unaligned vaddr %x", vaddr);
    }

    if (!is_aligned(paddr, PAGE_SIZE)) {
        PANIC("unaligned paddr %x", paddr);
    }

    if (size == 0) {
        PANIC("mappages: size");
    }

    vaddr_t curr_vaddr = vaddr;
    vaddr_t last_vaddr = curr_vaddr + size;
    paddr_t curr_paddr = paddr;

    while (curr_vaddr < last_vaddr) {
        if (!map_page(pagetable, curr_vaddr, curr_paddr, perm)) {
            return -1;
        }
        curr_vaddr += PAGE_SIZE;
        curr_paddr += PAGE_SIZE;   
    }

    return 0;
}

// Unmaps npages number of pages from pt starting from addr 'vaddr'
// Optionally free the physical page as well
void unmap_pages(pagetable_t pt, vaddr_t vaddr, uint64_t npages, int should_free) {
    if (!is_aligned(vaddr, PAGE_SIZE)) {
        PANIC("unmap_pages unaligned vaddr: %x", vaddr);
    }

    for (uint64_t va = vaddr; va < (vaddr + PAGE_SIZE * npages); va += PAGE_SIZE) {
        uint64_t *pte_addr;
        // check if pte exists & is valid
        if ((pte_addr = (uint64_t *) walk(pt, va, 0)) == 0) 
            continue; // pte not found
        if ((*pte_addr & PAGE_V) == 0)
            continue; // physical page not allocated

        if(should_free) {
            paddr_t pa = (paddr_t) PTE2PA(*pte_addr);
            kfree((void *)pa);
        }
        *pte_addr = 0;
    }
}

// Taken from Xv6
// Free page table pages
// The leaf mappings of the page table must already be removed
void freewalk(pagetable_t pt) {
// there are 2^9 = 512 PTEs in a page table.
  for (int i = 0; i < 512; i++) {
    uint64_t pte = pt[i];
    if ((pte & PAGE_V) && (pte & (PAGE_R | PAGE_W | PAGE_X)) == 0) {
      // this PTE points to a lower-level page table.
      uint64_t child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pt[i] = 0;
    } else if (pte & PAGE_V) {
      PANIC("freewalk: leaf");
    }
  }
  kfree((void *)pt);
}

// Free user mem + page table pages
void free_pages(pagetable_t pt, uint64_t size)
{
  if (size > 0)
    unmap_pages(pt, USER_BASE, align_up(size, PAGE_SIZE) / PAGE_SIZE, 1);
  freewalk(pt);
}

// Copies over user pages from one PT to another with the same permissions + vaddr.
// Allocates new physical pages in the 'to' PT with the same contents as the pages mapped in 'from'.
void copy_user_pages(pagetable_t from, pagetable_t to, size_t size) {
    // loop through all user vaddrs
    for (uint64_t off = 0; off < size; off+= PAGE_SIZE) {
        vaddr_t curr_vaddr = USER_BASE + off;
        uint64_t *pte_addr;

        // check if pte exists & is valid
        if ((pte_addr = (uint64_t *) walk(from, curr_vaddr, 0)) == 0) 
            continue; // pte not found
        if ((*pte_addr & PAGE_V) == 0)
            continue; // physical page not allocated
        
        paddr_t pa = (paddr_t) PTE2PA(*pte_addr);
        int flags = PTE_FLAGS(*pte_addr);

        // allocate a new page that will contain the contents of the original page
        paddr_t new_page = (paddr_t) kalloc();
        if (!new_page)
            PANIC("copy_user_pages: unable to allocate copied page");

        memcpy((void *) new_page, (void *) pa, PAGE_SIZE);

        if (!map_page(to, curr_vaddr, new_page, flags))
            PANIC("create process: user map pages");        
    }
}

void kernel_enable_paging() {
    kernel_pagetable = kalloc();
    if (!kernel_pagetable) 
        PANIC("kernel_enable_paging: unable to allocate kernel pt");

    
    paddr_t kernel_base = (paddr_t) __kernel_base;
    paddr_t kernel_text_end = (paddr_t) __etext;
    paddr_t kernel_phys_stop = (paddr_t) __free_ram_end;

    // map kernel text executable and read-only
    if (map_pages(kernel_pagetable, kernel_base, (uint64_t)(kernel_text_end - kernel_base), kernel_base, PAGE_R | PAGE_X) < 0)
        PANIC("kernel_enable_paging: unable to map kernel pages");

    // map rest of kernel pages
    if (map_pages(kernel_pagetable, kernel_text_end, (uint64_t)(kernel_phys_stop - kernel_text_end), kernel_text_end, PAGE_R | PAGE_W) < 0)
        PANIC("kernel_enable_paging: unable to map kernel pages");

    // map trampoline page in kernel
    if (map_pages(kernel_pagetable, TRAMPOLINE, PAGE_SIZE, (uint64_t)__trampoline, PAGE_R | PAGE_X) < 0) {
        PANIC("kernel_enable_paging: unable to map kernel trampoline page");
    }


    // QEMU test device, used by qemu_exit_pass/qemu_exit_fail
    if (map_pages(kernel_pagetable, QEMU_TEST_ADDR, PAGE_SIZE, QEMU_TEST_ADDR, PAGE_R | PAGE_W) < 0)
        PANIC("kernel_enable_paging: unable to map qemu test device");

    __asm__ __volatile__(
        "sfence.vma\n"
        "csrw satp, %[satp]\n"
        "sfence.vma\n"
        :
        : [satp] "r" (SATP_SV39 | ((uint64_t)kernel_pagetable / PAGE_SIZE))
    );
}

// Shrink user pages from 'oldsz' to 'newsz'
// Returns newsz or 0 on failure
uint64_t shrink_user_pages(pagetable_t pt, uint64_t oldsz, uint64_t newsz) {
    if (newsz >= oldsz)
        return oldsz;

    if (align_up(newsz, PAGE_SIZE) < align_up(oldsz, PAGE_SIZE)) {
        int npages = (align_up(oldsz, PAGE_SIZE) - align_up(newsz, PAGE_SIZE)) / PAGE_SIZE;
        unmap_pages(pt, align_up(newsz, PAGE_SIZE), npages, 1);
    }

    return newsz;
}

// Grow user pages from 'oldsz' to 'newsz'
// Returns newsz or 0 on failure
uint64_t grow_user_pages(pagetable_t pt, uint64_t oldsz, uint64_t newsz, int perm) {
    char *mem;
    uint64_t a;

    if (newsz < oldsz) {
        return oldsz;
    }

    oldsz = align_up(oldsz, PAGE_SIZE);
    for (a = oldsz; a < newsz; a += PAGE_SIZE) {
        mem = kalloc();
        if (mem == 0) {
            shrink_user_pages(pt, a, oldsz);
            return 0;
        }
        memset(mem, 0, PAGE_SIZE);
        // TODO: check if we need to add USER_BASE
        if (map_pages(pt, a, PAGE_SIZE, (uint64_t)mem, PAGE_R | PAGE_U | perm) != 0) {
            kfree(mem);
            shrink_user_pages(pt, a, oldsz);
            return 0;
        }
        printf("%x\n", a);
    }

    return newsz;
}

// Clears PTE corresponding to 'va' of its user permission bit
void clear_user_page(pagetable_t pt, vaddr_t va) {
    uint64_t *pte;

    pte = (uint64_t *) walk(pt, va, 0);
    if (pte == 0)
        PANIC("clear_user_page");
    *pte &= ~PAGE_U;
}

// A run of mappings that are contiguous in both vaddr and paddr and share the same flags.
// print_pagetable merges such runs into one line, like QEMU's `info mem`.
struct pt_range {
    uint64_t va;
    uint64_t pa;
    uint64_t size;  // 0 = empty
    uint64_t flags;
};

static void pt_range_flush(struct pt_range *r) {
    if (r->size == 0)
        return;

    char attr[8] = {
        (r->flags & PAGE_R) ? 'r' : '-',
        (r->flags & PAGE_W) ? 'w' : '-',
        (r->flags & PAGE_X) ? 'x' : '-',
        (r->flags & PAGE_U) ? 'u' : '-',
        (r->flags & PAGE_G) ? 'g' : '-',
        (r->flags & PAGE_A) ? 'a' : '-',
        (r->flags & PAGE_D) ? 'd' : '-',
        '\0',
    };
    printf("%x %x %x %s\n", r->va, r->pa, r->size, attr);
    r->size = 0;
}

static void pt_range_add(struct pt_range *r, uint64_t va, uint64_t pa, uint64_t size, uint64_t flags) {
    if (r->size != 0 && va == r->va + r->size && pa == r->pa + r->size && flags == r->flags) {
        r->size += size;
        return;
    }
    pt_range_flush(r);
    r->va = va;
    r->pa = pa;
    r->size = size;
    r->flags = flags;
}

// Visits the 512 PTEs of one page table page. level 2 = root, level 0 = last level.
static void print_pt_level(pagetable_t pt, int level, uint64_t va_base, struct pt_range *r) {
    for (uint64_t i = 0; i < 512; i++) {
        uint64_t pte = pt[i];
        if ((pte & PAGE_V) == 0)
            continue;

        uint64_t va = va_base | (i << (12 + 9 * level));

        if (pte & (PAGE_R | PAGE_W | PAGE_X)) {
            // leaf: a 4 KiB page at level 0, a 2 MiB / 1 GiB superpage at level 1 / 2
            uint64_t canonical_va = va;
            if (canonical_va & (1ULL << 38))  // Sv39 addresses are sign-extended from bit 38
                canonical_va |= ~((1ULL << 39) - 1);
            pt_range_add(r, canonical_va, PTE2PA(pte), 1ULL << (12 + 9 * level), PTE_FLAGS(pte));
        } else if (level > 0) {
            print_pt_level((pagetable_t) PTE2PA(pte), level - 1, va, r);
        } else {
            // valid but not a leaf at the last level: the hardware would raise a page fault
            pt_range_flush(r);
            printf("bad PTE %x at last level for vaddr %x (V set, no R/W/X)\n", pte, va);
        }
    }
}

// Debug: prints every mapping in pt in the same format as QEMU's `monitor info mem`.
void print_pagetable(pagetable_t pt) {
    struct pt_range r = {0};

    printf("vaddr            paddr            size             attr\n");
    printf("---------------- ---------------- ---------------- -------\n");
    print_pt_level(pt, 2, 0, &r);
    pt_range_flush(&r);
}

