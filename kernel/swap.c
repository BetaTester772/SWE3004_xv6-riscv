#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "fs.h"
#include "defs.h"

extern struct page pages[];
extern struct page *page_lru_head;
extern int num_lru_pages;

#define NSWAP_SLOTS (SWAPMAX / (PGSIZE / BSIZE))
static char swap_bitmap[PGSIZE];

struct spinlock lru_lock;

void
swap_init(void) {
    initlock(&lru_lock, "lru");
    page_lru_head = 0;
    num_lru_pages = 0;
    memset(swap_bitmap, 0, sizeof(swap_bitmap));
    for (int i = 0; i < PHYSTOP / PGSIZE; i++) {
        pages[i].next = 0;
        pages[i].prev = 0;
        pages[i].pagetable = 0;
        pages[i].vaddr = 0;
    }
}

void
lru_add(uint64 pa, pagetable_t pt, uint64 va) {
    if (pa < KERNBASE || pa >= PHYSTOP)
        panic("lru_add: pa out of range");
    struct page *pg = &pages[pa / PGSIZE];

    acquire(&lru_lock);
    pg->pagetable = pt;
    pg->vaddr = (char *) va;
    if (page_lru_head == 0) {
        pg->next = pg;
        pg->prev = pg;
        page_lru_head = pg;
    } else {
        struct page *tail = page_lru_head->prev;
        pg->prev = tail;
        pg->next = page_lru_head;
        tail->next = pg;
        page_lru_head->prev = pg;
    }
    num_lru_pages++;
    release(&lru_lock);
}

void
lru_remove(uint64 pa) {
    if (pa < KERNBASE || pa >= PHYSTOP)
        return;
    struct page *pg = &pages[pa / PGSIZE];

    acquire(&lru_lock);
    if (pg->pagetable == 0) {
        release(&lru_lock);
        return;
    }
    if (pg->next == pg) {
        page_lru_head = 0;
    } else {
        pg->prev->next = pg->next;
        pg->next->prev = pg->prev;
        if (page_lru_head == pg)
            page_lru_head = pg->next;
    }
    pg->next = 0;
    pg->prev = 0;
    pg->pagetable = 0;
    pg->vaddr = 0;
    num_lru_pages--;
    release(&lru_lock);
}

static int
swap_alloc_locked(void) {
    for (int i = 0; i < NSWAP_SLOTS; i++) {
        int byte = i / 8;
        int bit = i % 8;
        if ((swap_bitmap[byte] & (1 << bit)) == 0) {
            swap_bitmap[byte] |= (1 << bit);
            return i;
        }
    }
    return -1;
}

static void
swap_free_locked(int slot) {
    if (slot < 0 || slot >= NSWAP_SLOTS)
        panic("swap_free_locked: bad slot");
    int byte = slot / 8;
    int bit = slot % 8;
    if ((swap_bitmap[byte] & (1 << bit)) == 0)
        panic("swap_free_locked: double free");
    swap_bitmap[byte] &= ~(1 << bit);
}

void
swap_free(int slot) {
    acquire(&lru_lock);
    swap_free_locked(slot);
    release(&lru_lock);
}

static struct page *
clock_victim_locked(void) {
    if (page_lru_head == 0)
        return 0;

    int budget = 2 * num_lru_pages;
    struct page *cursor = page_lru_head;

    while (budget-- > 0) {
        pte_t *pte = walk(cursor->pagetable, (uint64) cursor->vaddr, 0);
        if (pte == 0 || (*pte & PTE_V) == 0) {
            cursor = cursor->next;
            continue;
        }
        if (*pte & PTE_A) {
            *pte &= ~PTE_A;
            sfence_vma();
            page_lru_head = cursor->next;
            cursor = page_lru_head;
            continue;
        }
        struct page *victim = cursor;
        if (victim->next == victim) {
            page_lru_head = 0;
        } else {
            victim->prev->next = victim->next;
            victim->next->prev = victim->prev;
            if (page_lru_head == victim)
                page_lru_head = victim->next;
        }
        victim->next = 0;
        victim->prev = 0;
        num_lru_pages--;
        return victim;
    }
    return 0;
}

int
swap_out(void) {
    acquire(&lru_lock);
    struct page *victim = clock_victim_locked();
    if (victim == 0) {
        release(&lru_lock);
        return -1;
    }
    uint64 pa = (uint64) (victim - pages) * PGSIZE;
    pagetable_t pt = victim->pagetable;
    uint64 va = (uint64) victim->vaddr;
    int slot = swap_alloc_locked();
    if (slot < 0) {
        if (page_lru_head == 0) {
            victim->next = victim;
            victim->prev = victim;
            page_lru_head = victim;
        } else {
            struct page *tail = page_lru_head->prev;
            victim->prev = tail;
            victim->next = page_lru_head;
            tail->next = victim;
            page_lru_head->prev = victim;
        }
        num_lru_pages++;
        release(&lru_lock);
        panic("swap_out: swap space exhausted");
    }
    victim->pagetable = 0;
    victim->vaddr = 0;
    release(&lru_lock);

    swapwrite(pa, slot);

    acquire(&lru_lock);
    pte_t *pte = walk(pt, va, 0);
    int flags = PTE_FLAGS(*pte) & ~PTE_V;
    *pte = PA2PTE((uint64) slot << PGSHIFT) | flags;
    sfence_vma();
    release(&lru_lock);

    kfree((void *) pa);
    return 0;
}

int
swap_in(pagetable_t pt, uint64 va) {
    va = PGROUNDDOWN(va);
    pte_t *pte = walk(pt, va, 0);
    if (pte == 0)
        return -1;
    if (*pte == 0 || (*pte & PTE_V) || !(*pte & PTE_U))
        return -1;

    int slot = (int) (PTE2PA(*pte) >> PGSHIFT);
    char *mem = kalloc();
    if (mem == 0)
        return -1;

    swapread((uint64) mem, slot);

    acquire(&lru_lock);
    if (*pte & PTE_V) {
        release(&lru_lock);
        kfree(mem);
        return 0;
    }
    swap_free_locked(slot);
    int flags = PTE_FLAGS(*pte) | PTE_V;
    *pte = PA2PTE((uint64) mem) | flags;
    sfence_vma();
    release(&lru_lock);

    lru_add((uint64) mem, pt, va);
    return 0;
}
