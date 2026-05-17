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

__attribute__((unused))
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
