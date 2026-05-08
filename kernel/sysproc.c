#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"

uint64
sys_exit(void) {
    int n;
    argint(0, &n);
    kexit(n);
    return 0; // not reached
}

uint64
sys_getpid(void) {
    return myproc()->pid;
}

uint64
sys_fork(void) {
    return kfork();
}

uint64
sys_wait(void) {
    uint64 p;
    argaddr(0, &p);
    return kwait(p);
}

uint64
sys_sbrk(void) {
    uint64 addr;
    int t;
    int n;

    argint(0, &n);
    argint(1, &t);
    addr = myproc()->sz;

    if (t == SBRK_EAGER || n < 0) {
        if (growproc(n) < 0) {
            return -1;
        }
    } else {
        // Lazily allocate memory for this process: increase its memory
        // size but don't allocate memory. If the processes uses the
        // memory, vmfault() will allocate it.
        if (addr + n < addr)
            return -1;
        if (addr + n > TRAPFRAME)
            return -1;
        myproc()->sz += n;
    }
    return addr;
}

uint64
sys_pause(void) {
    int n;
    uint ticks0;

    argint(0, &n);
    if (n < 0)
        n = 0;
    acquire(&tickslock);
    ticks0 = ticks;
    while (ticks - ticks0 < n) {
        if (killed(myproc())) {
            release(&tickslock);
            return -1;
        }
        sleep(&ticks, &tickslock);
    }
    release(&tickslock);
    return 0;
}

uint64
sys_kill(void) {
    int pid;

    argint(0, &pid);
    return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void) {
    uint xticks;

    acquire(&tickslock);
    xticks = ticks;
    release(&tickslock);
    return xticks;
}

uint64
sys_getnice(void) {
    int pid;
    argint(0, &pid);
    return getnice(pid);
}

uint64
sys_setnice(void) {
    int pid, value;
    argint(0, &pid);
    argint(1, &value);
    return setnice(pid, value);
}

uint64
sys_ps(void) {
    int pid;
    argint(0, &pid);
    ps_print(pid);
    return 0;
}

uint64
sys_meminfo(void) {
    return freemem() * PGSIZE;
}

uint64
sys_freemem(void) {
    return freemem();
}

uint64
sys_mmap(void) {
    uint64 addr;
    int length, prot, flags, fd, offset;

    argaddr(0, &addr);
    argint(1, &length);
    argint(2, &prot);
    argint(3, &flags);
    argint(4, &fd);
    argint(5, &offset);

    if (length <= 0 || (length % PGSIZE) != 0)
        return 0;
    if ((addr % PGSIZE) != 0)
        return 0;
    if (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE))
        return 0;

    uint64 start = MMAPBASE + addr;
    if (start < MMAPBASE)
        return 0;
    if (start + (uint64) length < start)
        return 0;
    if (start + (uint64) length > TRAPFRAME)
        return 0;

    struct proc *p = myproc();
    struct file *f = 0;

    if (flags & MAP_ANONYMOUS) {
        if (fd != -1 || offset != 0)
            return 0;
    } else {
        if (fd < 0 || fd >= NOFILE)
            return 0;
        if (offset < 0)
            return 0;
        f = p->ofile[fd];
        if (f == 0)
            return 0;
        if (f->type != FD_INODE)
            return 0;
        if (!f->readable)
            return 0;
        if ((prot & PROT_WRITE) && !f->writable)
            return 0;
    }

    int slot = -1;
    for (int i = 0; i < NMMAP; i++) {
        if (p->mmap_areas[i].length == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return 0;

    struct mmap_area *m = &p->mmap_areas[slot];
    m->addr = start;
    m->length = length;
    m->offset = offset;
    m->prot = prot;
    m->flags = flags;
    m->p = p;
    m->f = f ? filedup(f) : 0;

    if (flags & MAP_POPULATE) {
        for (uint64 va = start; va < start + (uint64) length; va += PGSIZE) {
            if (mmap_fault(p, va, 0) != 1) {
                kmunmap(p, start);
                return 0;
            }
        }
    }

    return start;
}

uint64
sys_munmap(void) {
    uint64 addr;
    argaddr(0, &addr);
    return kmunmap(myproc(), addr);
}

uint64
sys_waitpid(void) {
    int pid;
    argint(0, &pid);
    return kwaitpid(pid);
}
