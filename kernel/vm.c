/* Colibri OS -- a program's memory (the core, see docs/SYSTEM-LAYER.md).

   A program's memory is a list of regions: "from here to there, may be
   read / written / run". A region only promises memory. The real page is
   taken the first time the program touches it (a page fault that vm_fault
   answers by fetching a fresh, zeroed page). So a program may reserve
   gigabytes (Java does) and pays only for what it uses.

   Every kind of program uses these same functions:
     Colibri apps and Linux programs through mmap / mprotect / munmap,
     Windows programs later through VirtualAlloc / VirtualProtect / VirtualFree.

   Rights of a page in the page table:
     readable  = present + user;  writable = + write;  runnable = no NX bit.
     No rights at all ("guard page"): present, but not for the user, so any
     touch by the program faults and the page itself stays kept. */
#include "kernel.h"

#define VM_R 1                              /* the same bits as Linux PROT_READ/WRITE/EXEC */
#define VM_W 2
#define VM_X 4

typedef struct {
    u64 start, end;
    u32 prot, kind;
    struct CharOpen *chr; u64 off;          /* DEVICE: whose pages, and where in it this region starts */
    FileMem *fm;                            /* FILE: the file's pages (off: where in the file this region starts) */
    int shared;                             /* FILE: MAP_SHARED and writable -- writes go into the file's own pages */
} VmRegion;
static int chardev_lazy(struct CharOpen *c);          /* chardev.c: its pages come when they are touched */
static i64 chardev_map(struct Vm *v, struct CharOpen *c, u64 va, u64 off, u32 prot);
static void chardev_ref(struct CharOpen *c);
enum { VMK_MEMORY, VMK_PROGRAM, VMK_STACK, VMK_HEAP, VMK_DEVICE, VMK_FILE };   /* DEVICE: a driver's pages (chardev mmap);
                                            FILE: a file's own pages, shown read-only, copied at the first write (mmap);
                                            shared (MAP_SHARED + write): written in place, every mapping and read() see it */

typedef struct Vm {
    u64 *pml4;
    VmRegion *r;
    int n, cap;                             /* regions in use, room for this many */
    u64 cap_pages;                          /* size of the r array in pages */
    u64 pages;                              /* pages really taken (for the task manager) */
    u64 brk_base, brk_now;                  /* Linux brk: the heap right after the program */
    u64 limit;                              /* a confined program: at most this many bytes promised (0 = no limit) */
} Vm;

static u64 vm_pte_bits(u32 prot) {
    u64 b = PTE_PRESENT | PTE_OWNED;
    if (prot) b |= PTE_USER;
    if (prot & VM_W) b |= PTE_WRITE;
    if (!(prot & VM_X)) b |= PTE_NX;
    return b;
}

Vm *vm_new(u64 *pml4) {
    Vm *v = (Vm *)page_alloc();
    if (!v) return 0;
    memset(v, 0, PAGE_SIZE);
    v->pml4 = pml4;
    v->cap_pages = 1;
    v->r = (VmRegion *)page_alloc();
    if (!v->r) { pages_free((u64)v, 1); return 0; }
    v->cap = PAGE_SIZE / sizeof(VmRegion);
    return v;
}

/* Only the bookkeeping: the pages themselves go with the page tables (free_address_space) */
void vm_free(Vm *v) {
    if (!v) return;
    for (int i = 0; i < v->n; i++) { chardev_unref(v->r[i].chr); fm_unref(v->r[i].fm); }
    pages_free((u64)v->r, v->cap_pages);
    pages_free((u64)v, 1);
}

static int vm_grow(Vm *v) {
    u64 np = v->cap_pages * 2;
    VmRegion *r = (VmRegion *)pages_alloc(np);
    if (!r) return 0;
    memcpy(r, v->r, v->n * sizeof(VmRegion));
    pages_free((u64)v->r, v->cap_pages);
    v->r = r;
    v->cap_pages = np;
    v->cap = np * PAGE_SIZE / sizeof(VmRegion);
    return 1;
}

/* index of the first region that ends after addr */
static int vm_index(Vm *v, u64 addr) {
    int lo = 0, hi = v->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (v->r[mid].end <= addr) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static VmRegion *vm_find(Vm *v, u64 addr) {
    int i = vm_index(v, addr);
    return i < v->n && v->r[i].start <= addr ? &v->r[i] : 0;
}

static int vm_insert_at(Vm *v, int i, u64 start, u64 end, u32 prot, u32 kind) {
    if (v->n == v->cap && !vm_grow(v)) return 0;
    memmove(&v->r[i + 1], &v->r[i], (v->n - i) * sizeof(VmRegion));
    v->r[i].start = start; v->r[i].end = end; v->r[i].prot = prot; v->r[i].kind = kind;
    v->r[i].chr = 0; v->r[i].off = 0; v->r[i].fm = 0;
    v->n++;
    return 1;
}

/* Cut a region in two at addr (so that a change can cover only part of it) */
static int vm_split(Vm *v, u64 addr) {
    int i = vm_index(v, addr);
    VmRegion *r;
    if (i >= v->n) return 1;
    r = &v->r[i];
    if (r->start >= addr) return 1;
    if (!vm_insert_at(v, i + 1, addr, v->r[i].end, v->r[i].prot, v->r[i].kind)) return 0;
    r = &v->r[i];
    if (r->chr) { r[1].chr = r->chr; r[1].off = r->off + (addr - r->start); chardev_ref(r->chr); }
    if (r->fm) { r[1].fm = r->fm; r[1].off = r->off + (addr - r->start); r->fm->refs++; }
    r->end = addr;
    return 1;
}

/* Is [start, end) completely free? */
static int vm_is_free(Vm *v, u64 start, u64 end) {
    int i = vm_index(v, start);
    return i >= v->n || v->r[i].start >= end;
}

/* Give back the pages of a range (they read as zero when touched again) */
static void vm_drop_pages(Vm *v, u64 start, u64 end) {
    u64 a;
    for (a = start; a < end; a += PAGE_SIZE) {
        u64 *e = pt_entry(v->pml4, a, 0);
        if (!e) { a = (a | 0x1FFFFF); continue; }       /* no page table here: skip the 2 MB it would cover */
        if (!(*e & PTE_PRESENT)) { if (*e & PTE_ZIP) { zip_forget((*e & PTE_ADDR) >> 12); *e = 0; } continue; }
        if (*e & PTE_OWNED) { page_release(*e & PTE_ADDR); if (v->pages) v->pages--; }
        *e = 0;
        __asm__ volatile("invlpg (%0)" ::"r"(a) : "memory");
    }
    if (end > start) smp_tlb_flush(v->pml4, start, end - start);    /* the other cores that run this program */
}

/* This region (it starts at addr) shows a file's pages from off on (the caller gave its reference to it).
   shared: MAP_SHARED and writable -- writes land in the file itself */
void vm_set_file(Vm *v, u64 addr, FileMem *fm, u64 off, int shared) {
    VmRegion *r = vm_find(v, addr);
    if (!r) { fm_unref(fm); return; }
    r->fm = fm;
    r->off = off;
    r->shared = shared;
}

/* msync, munmap of a shared file mapping: what was written through it gets saved like a write() */
void vm_sync(Vm *v, u64 start, u64 len) {
    for (int i = 0; i < v->n; i++) {
        VmRegion *r = &v->r[i];
        if (r->kind == VMK_FILE && r->shared && r->fm && r->fm->node && r->start < start + len && r->end > start) files_changed(r->fm->node);
    }
}

/* This region (it starts at addr) shows the pages of an open device, from off on. It counts as one
   more owner: the program may close the file and keep the memory (like on Linux) */
void vm_set_device(Vm *v, u64 addr, struct CharOpen *chr, u64 off) {
    VmRegion *r = vm_find(v, addr);
    if (!r) return;
    r->chr = chr;
    r->off = off;
    chardev_ref(chr);
}

/* Remove everything in [start, end): regions and their pages */
int vm_release(Vm *v, u64 start, u64 len) {
    u64 end = start + ((len + PAGE_SIZE - 1) & ~0xFFFull);
    int i;
    if (start & 0xFFF) return -C_EINVAL;
    if (!len) return -C_EINVAL;
    if (!vm_split(v, start) || !vm_split(v, end)) return -C_ENOMEM;
    vm_sync(v, start, end - start);
    i = vm_index(v, start);
    while (i < v->n && v->r[i].start < end) {
        struct CharOpen *chr = v->r[i].chr;
        FileMem *fm = v->r[i].fm;
        vm_drop_pages(v, v->r[i].start, v->r[i].end);
        memmove(&v->r[i], &v->r[i + 1], (v->n - i - 1) * sizeof(VmRegion));
        v->n--;
        chardev_unref(chr);                 /* (after its pages left the page table: this may free them) */
        fm_unref(fm);
    }
    return 0;
}

#define VM_LOW   U_PROGRAM                   /* programs may place memory between these */
#define VM_HIGH  U_WINDOWS

/* Promise memory. hint: where the program would like it (0 = anywhere);
   fixed: exactly there, replacing what was there. -> address, or 0 */
u64 vm_reserve(Vm *v, u64 hint, u64 len, u32 prot, int fixed, u32 kind) {
    u64 size = (len + PAGE_SIZE - 1) & ~0xFFFull, a;
    int i;
    if (!size || size > VM_HIGH - VM_LOW) return 0;
    if (v->limit && kind != VMK_DEVICE) {       /* (memory somebody shares with it was counted there) */
        u64 sum = size;
        for (i = 0; i < v->n; i++) if (v->r[i].kind != VMK_DEVICE) sum += v->r[i].end - v->r[i].start;
        if (sum > v->limit) return 0;
    }
    if (fixed) {
        if ((hint & 0xFFF) || hint < VM_LOW || hint + size < hint) return 0;
        if (hint + size > (kind == VMK_STACK ? U_END : VM_HIGH)) return 0;   /* not over the window images */
        if (vm_release(v, hint, size) < 0) return 0;
        a = hint;
    } else if (hint && !(hint & 0xFFF) && hint >= VM_LOW && hint + size <= VM_HIGH && vm_is_free(v, hint, hint + size)) {
        a = hint;
    } else {
        /* first gap from U_MMAP upwards that is big enough (one free page in between as a guard) */
        a = U_MMAP;
        i = vm_index(v, a);
        for (;;) {
            if (i < v->n && v->r[i].start < a + size + PAGE_SIZE) {
                if (v->r[i].end > a) a = v->r[i].end + PAGE_SIZE;
                i++;
                continue;
            }
            break;
        }
        if (a + size > VM_HIGH) return 0;
    }
    if (!vm_insert_at(v, vm_index(v, a), a, a + size, prot, kind)) return 0;
    return a;
}

/* Change the rights of [start, start+len). Every page must belong to a region. */
int vm_protect(Vm *v, u64 start, u64 len, u32 prot) {
    u64 end = start + ((len + PAGE_SIZE - 1) & ~0xFFFull), a, at;
    int i;
    if (start & 0xFFF) return -C_EINVAL;
    for (at = start, i = vm_index(v, start); at < end; i++) {   /* no holes allowed (Linux: ENOMEM) */
        if (i >= v->n || v->r[i].start > at) return -C_ENOMEM;
        at = v->r[i].end;
    }
    if (!vm_split(v, start) || !vm_split(v, end)) return -C_ENOMEM;
    for (i = vm_index(v, start); i < v->n && v->r[i].start < end; i++) v->r[i].prot = prot;
    for (a = start; a < end; a += PAGE_SIZE) {                  /* pages already there get the new rights now */
        u64 *e = pt_entry(v->pml4, a, 0);
        if (!e) { a = (a | 0x1FFFFF); continue; }
        if (!(*e & PTE_PRESENT)) continue;
        *e = (*e & (PTE_ADDR | PTE_OWNED | PTE_COW | PTE_PWT | PTE_PCD)) | (vm_pte_bits(prot) & ~PTE_OWNED);   /* owner + memory type stay */
        if (*e & PTE_COW) *e &= ~PTE_WRITE;                         /* shared with a fork: the first write copies it */
        if (!(*e & PTE_OWNED) && vm_find(v, a) && vm_find(v, a)->kind == VMK_FILE) *e &= ~PTE_WRITE;   /* a file's own page: copied at the first write */
        __asm__ volatile("invlpg (%0)" ::"r"(a) : "memory");
    }
    if (end > start) smp_tlb_flush(v->pml4, start, end - start);    /* the other cores that run this program */
    return 0;
}

/* Linux MADV_DONTNEED / Windows MEM_RESET-like: forget the contents, keep the promise */
int vm_discard(Vm *v, u64 start, u64 len) {
    u64 end = start + ((len + PAGE_SIZE - 1) & ~0xFFFull);
    if (start & 0xFFF) return -C_EINVAL;
    for (int i = vm_index(v, start); i < v->n && v->r[i].start < end; i++) {   /* a driver's pages stay */
        u64 s = v->r[i].start > start ? v->r[i].start : start, e = v->r[i].end < end ? v->r[i].end : end;
        if (v->r[i].kind != VMK_DEVICE) vm_drop_pages(v, s, e);
    }
    return 0;
}

/* A driver's physical page at va (chardev mmap): not owned, so munmap and the
   end of the program leave it alone. cache: CD_CACHE_WB / WC (PAT entry 1) / UC */
int vm_map_phys(Vm *v, u64 va, u64 phys, u32 prot, int cache) {
    u64 *e = pt_entry(v->pml4, va & ~0xFFFull, 1);
    if (!e) return 0;
    *e = (phys & PTE_ADDR) | (vm_pte_bits(prot) & ~PTE_OWNED) |
         (cache == CD_CACHE_WC ? PTE_PWT : cache == CD_CACHE_UC ? PTE_PWT | PTE_PCD : 0);
    return 1;
}

/* A page that was packed while memory was short (memory_squeeze): back into a fresh page. 1 = there, 3 = no memory */
static int vm_unzip(Vm *v, u64 *e, u64 addr) {
    VmRegion *r = vm_find(v, addr);
    u64 p, k = (*e & PTE_ADDR) >> 12;
    if (!(p = page_alloc_user())) return 3;
    if (!(*e & PTE_ZIP) || (*e & PTE_PRESENT)) { pages_free(p, 1); return 1; }   /* (somebody was quicker while it looked for room) */
    if (!zip_take(k, (u8 *)p)) { klog("Memory: a packed page was broken (address %p)", addr); memset((void *)p, 0, PAGE_SIZE); }
    *e = p | vm_pte_bits(r ? r->prot : VM_R | VM_W);
    v->pages++;
    return 1;
}

/* Take the page behind addr now (zeroed), with the region's rights. 1 = there, 0 = no memory left */
static int vm_take(Vm *v, VmRegion *r, u64 addr) {
    u64 *e = pt_entry(v->pml4, addr & ~0xFFFull, 1), p;
    if (!e) return 0;
    if (*e & PTE_PRESENT) return 1;
    if (*e & PTE_ZIP) return vm_unzip(v, e, addr) == 1;
    p = page_alloc_user();                  /* (leaves the kernel's reserve alone) */
    if (!p) return 0;
    memset((void *)p, 0, PAGE_SIZE);
    *e = p | vm_pte_bits(r->prot);
    v->pages++;
    return 1;
}

static int vm_file_page(Vm *v, VmRegion *r, u64 addr);
/* Take every page of a range now (for the loader; Linux MAP_POPULATE) */
int vm_commit(Vm *v, u64 start, u64 len) {
    u64 a;
    for (a = start & ~0xFFFull; a < start + len; a += PAGE_SIZE) {
        VmRegion *r = vm_find(v, a);
        if (!r || (r->kind == VMK_FILE ? vm_file_page(v, r, a) != 1 : !vm_take(v, r, a))) return 0;
    }
    return 1;
}

/* Bytes into a range, whatever its rights (the loader, a mapped file) */
int vm_fill(Vm *v, u64 dst, const u8 *src, u64 n) {
    if (!vm_commit(v, dst, n)) return 0;
    return copy_to_user(v->pml4, dst, src, n);
}

/* A page fault in a program's memory. err: the processor's error code
   (bit 0 page was there, bit 1 write, bit 4 running code).
   1 = repaired (go on), 0 = a real error, 3 = right, but no memory is left (the program waits) */
/* A file's page into the program: the file's own (read-only, shared), or a zero page behind its end */
static int vm_file_page(Vm *v, VmRegion *r, u64 addr) {
    u64 at = r->off + ((addr & ~0xFFFull) - r->start), *e;
    if (at >= ((r->fm->size + PAGE_SIZE - 1) & ~0xFFFull) || at / PAGE_SIZE >= r->fm->pages) return vm_take(v, r, addr) ? 1 : 3;
    if (!(e = pt_entry(v->pml4, addr & ~0xFFFull, 1))) return 3;
    if (*e & PTE_PRESENT) return 1;
    if (*e & PTE_ZIP) return vm_unzip(v, e, addr);           /* (its own copy, packed meanwhile) */
    if (r->fm->node && r->fm->node->paged) {      /* a big file read piece by piece: this piece from the stick (busy: the program waits) */
        u64 p;                                      /* -- as a copy of its own: the file's pieces may go again when memory is short */
        if (!node_load(r->fm->node, at, PAGE_SIZE) || !(p = page_alloc_user())) return 3;
        memcpy((void *)p, r->fm->data + at, PAGE_SIZE);
        *e = p | vm_pte_bits(r->prot);
        v->pages++;
        return 1;
    }
    *e = kva_phys(r->fm->data + at) | ((vm_pte_bits(r->prot) & ~PTE_OWNED) & ~PTE_WRITE);   /* (the files' area: its real page) */
    return 1;
}
/* The first write to a file's page in a private mapping: the program gets its own copy.
   In a shared one it writes into the file's page itself (and the file is saved like after a write()) */
static int vm_file_copy(Vm *v, VmRegion *r, u64 addr) {
    u64 *e = pt_entry(v->pml4, addr & ~0xFFFull, 0), p;
    if (!e || !(*e & PTE_PRESENT) || (*e & PTE_OWNED)) return 0;
    if (r->shared) {
        *e |= PTE_WRITE;
        if (r->fm->node) files_changed(r->fm->node);
        __asm__ volatile("invlpg (%0)" ::"r"(addr & ~0xFFFull) : "memory");
        smp_tlb_flush(v->pml4, addr & ~0xFFFull, PAGE_SIZE);
        return 1;
    }
    if (!(p = page_alloc_user())) return 3;
    memcpy((void *)p, (void *)(*e & PTE_ADDR), PAGE_SIZE);
    *e = p | vm_pte_bits(r->prot);
    v->pages++;
    __asm__ volatile("invlpg (%0)" ::"r"(addr & ~0xFFFull) : "memory");
    smp_tlb_flush(v->pml4, addr & ~0xFFFull, PAGE_SIZE);
    return 1;
}

/* A write to a page a fork shares: the last owner just writes, the others get their own copy.
   1 = done, 3 = no memory, 0 = not such a page */
static int vm_cow_break(Vm *v, u64 addr) {
    u64 *e = pt_entry(v->pml4, addr & ~0xFFFull, 0), p, np;
    if (!e || !(*e & PTE_PRESENT) || !(*e & PTE_COW)) return 0;
    p = *e & PTE_ADDR;
    if (!page_shared(p)) *e = (*e & ~PTE_COW) | PTE_WRITE;
    else {
        if (!(np = page_alloc_user())) return 3;
        memcpy((void *)np, (void *)p, PAGE_SIZE);
        page_release(p);
        *e = np | ((*e & ~PTE_ADDR & ~PTE_COW) | PTE_WRITE | PTE_OWNED);
    }
    __asm__ volatile("invlpg (%0)" ::"r"(addr & ~0xFFFull) : "memory");
    smp_tlb_flush(v->pml4, addr & ~0xFFFull, PAGE_SIZE);
    return 1;
}

/* Bytes into another program's memory through the real pages (a fork's child): pages it shares are copied first */
int vm_poke(Vm *v, u64 dst, const void *src, u64 n) {
    for (u64 a = dst & ~0xFFFull; a < dst + n; a += PAGE_SIZE) {
        VmRegion *r = vm_find(v, a);
        u64 *e = pt_entry(v->pml4, a, 0);
        if (e && !(*e & PTE_PRESENT) && (*e & PTE_ZIP) && vm_unzip(v, e, a) != 1) return 0;
        if (r && (r->prot & VM_W) && vm_cow_break(v, a) == 3) return 0;
    }
    return copy_to_user(v->pml4, dst, src, n);
}

int vm_fault(Vm *v, u64 addr, u64 err) {
    VmRegion *r;
    if (!v || addr < U_PROGRAM || addr >= U_END) return 0;
    {   /* packed while memory was short: unpack it, wherever it was used */
        u64 *e = pt_entry(v->pml4, addr & ~0xFFFull, 0);
        if (e && !(*e & PTE_PRESENT) && (*e & PTE_ZIP)) return vm_unzip(v, e, addr);
    }
    if (err & 1) {                          /* the page is there: the rights said no -- unless it is a page to copy now */
        u64 *e = pt_entry(v->pml4, addr & ~0xFFFull, 0);
        if (e && (*e & PTE_PRESENT) && (*e & PTE_USER) && (!(err & 2) || (*e & PTE_WRITE)) && (!(err & 16) || !(*e & PTE_NX))) {
            __asm__ volatile("invlpg (%0)" ::"r"(addr & ~0xFFFull) : "memory");   /* the entry allows it already: another core changed */
            return 1;                                                                  /* it (mprotect) and this one still had the old one */
        }
        r = vm_find(v, addr);
        if (r && (err & 2) && (r->prot & VM_W)) {
            int c = vm_cow_break(v, addr);
            if (c) return c;
        }
        if (r && r->kind == VMK_FILE && (err & 2) && (r->prot & VM_W)) return vm_file_copy(v, r, addr);
        return 0;
    }
    r = vm_find(v, addr);
    if (!r || !r->prot || (r->kind == VMK_DEVICE && !chardev_lazy(r->chr))) return 0;   /* a driver's pages are mapped at mmap */
    if ((err & 2) && !(r->prot & VM_W)) return 0;
    if ((err & 16) && !(r->prot & VM_X)) return 0;
    if (r->kind == VMK_DEVICE) return chardev_map(v, r->chr, addr & ~0xFFFull, r->off + ((addr & ~0xFFFull) - r->start), r->prot) == 0;
    if (r->kind == VMK_FILE) return vm_file_page(v, r, addr);
    return vm_take(v, r, addr) ? 1 : 3;
}

/* Is the whole range inside regions? (Linux mremap tells "mapped" from "not mapped") */
int vm_covered(Vm *v, u64 start, u64 len) {
    u64 at = start, end = start + len;
    int i = vm_index(v, start);
    for (; at < end; i++) {
        if (i >= v->n || v->r[i].start > at) return 0;
        at = v->r[i].end;
    }
    return 1;
}

/* The regions, for /proc/self/maps and the task manager */
int vm_region(Vm *v, int i, u64 *start, u64 *end, u32 *prot) {
    if (i < 0 || i >= v->n) return 0;
    *start = v->r[i].start; *end = v->r[i].end; *prot = v->r[i].prot;
    return 1;
}

void vm_limit(Vm *v, u64 bytes) { v->limit = bytes; }
u64 vm_pages(Vm *v) { return v ? v->pages : 0; }

/* fork: the whole memory again, for a new program. What a driver owns (DEVICE regions: shared memory, a
   card's memory) stays shared, as MAP_SHARED is on Linux. The program's own pages are shared too, read-only
   for both (PTE_COW): the first write of either side copies that one page (vm_cow_break). So a fork costs
   only its page tables, and a child that starts another program at once (fork + exec) copies nothing.
   0 = no memory left */
Vm *vm_copy(Vm *from, u64 *pml4) {
    Vm *v = vm_new(pml4);
    if (!v) return 0;
    while (v->cap < from->n) if (!vm_grow(v)) { vm_free(v); return 0; }
    memcpy(v->r, from->r, (u64)from->n * sizeof(VmRegion));
    v->n = from->n;
    for (int i = 0; i < v->n; i++) { chardev_ref(v->r[i].chr); if (v->r[i].fm) v->r[i].fm->refs++; }
    v->brk_base = from->brk_base; v->brk_now = from->brk_now; v->limit = from->limit;
    for (int a = 128; a < 256; a++) {                               /* the program half, table by table */
        u64 *pdpt;
        if (!(from->pml4[a] & PTE_PRESENT)) continue;
        pdpt = (u64 *)(from->pml4[a] & PTE_ADDR);
        for (int b = 0; b < 512; b++) {
            u64 *pd;
            if (!(pdpt[b] & PTE_PRESENT)) continue;
            pd = (u64 *)(pdpt[b] & PTE_ADDR);
            for (int c = 0; c < 512; c++) {
                u64 *pt;
                if (!(pd[c] & PTE_PRESENT)) continue;
                pt = (u64 *)(pd[c] & PTE_ADDR);
                for (int d = 0; d < 512; d++) {
                    u64 va = (u64)a << 39 | (u64)b << 30 | (u64)c << 21 | (u64)d << 12, *e, p;
                    VmRegion *r;
                    if (!(pt[d] & PTE_PRESENT) && (pt[d] & PTE_ZIP) && vm_unzip(from, &pt[d], va) != 1) { vm_free(v); return 0; }   /* packed: back first */
                    if (!(pt[d] & PTE_PRESENT)) continue;
                    r = vm_find(from, va);
                    if (!r) continue;                               /* not the program's (a window's picture): not taken along */
                    if (!(e = pt_entry(pml4, va, 1))) { vm_free(v); return 0; }
                    if (r->kind == VMK_DEVICE || !(pt[d] & PTE_OWNED)) { *e = pt[d]; continue; }   /* shared */
                    if (page_share(pt[d] & PTE_ADDR)) {             /* shared until one of them writes */
                        pt[d] = (pt[d] & ~PTE_WRITE) | PTE_COW;
                        *e = pt[d];
                        v->pages++;
                        continue;
                    }
                    if (!(p = page_alloc_user())) { vm_free(v); return 0; }   /* (could not count it: a copy) */
                    memcpy((void *)p, (void *)(pt[d] & PTE_ADDR), PAGE_SIZE);
                    *e = p | (pt[d] & ~PTE_ADDR);
                    v->pages++;
                }
            }
        }
    }
    smp_tlb_flush(from->pml4, 0, 0);        /* the parent's pages are read-only now: here and on every core */
    return v;
}

/* --- Memory is short: pack pages that programs have not touched for a while ---------------------------
   Like a clock hand: a page the processor marked as used (PTE_ACCESSED) loses the mark and stays; one
   without it is packed (zip.c) and its memory given back. The next touch unpacks it (vm_unzip), the
   program notices nothing but a short wait. Pages shared with others (fork, files, drivers, windows)
   stay, and so do programs younger than 2 seconds (the kernel may still be filling them in).
   From the force-quit window's clock at 85 % and when a program finds no room. -> pages given back */
#define SQUEEZE_MAX 512
static struct { u64 *e, phys; Vm *v; } sq[SQUEEZE_MAX];
static int sq_n;

/* One program: from its clock hand on (around once), until want pages are taken. 1 = it gave some */
static int squeeze_one(Process *p, int want) {
    u64 start = p->squeeze_at >= U_PROGRAM && p->squeeze_at < U_END ? p->squeeze_at : U_PROGRAM;
    int took = 0;
    for (int pass = 0; pass < 2; pass++) {
        u64 from = pass ? U_PROGRAM : start, to = pass ? start : U_END;
        for (int a = (int)((from >> 39) & 511); a < 256; a++) {
            u64 *pdpt;
            if (!(p->pml4[a] & PTE_PRESENT)) continue;
            pdpt = (u64 *)(p->pml4[a] & PTE_ADDR);
            for (int b = (u64)a == ((from >> 39) & 511) ? (int)((from >> 30) & 511) : 0; b < 512; b++) {
                u64 *pd, base_b = (u64)a << 39 | (u64)b << 30;
                if (!(pdpt[b] & PTE_PRESENT)) continue;
                pd = (u64 *)(pdpt[b] & PTE_ADDR);
                for (int c = base_b == (from & ~0x3FFFFFFFull) ? (int)((from >> 21) & 511) : 0; c < 512; c++) {
                    u64 *pt, base_c = base_b | (u64)c << 21;
                    if (!(pd[c] & PTE_PRESENT)) continue;
                    pt = (u64 *)(pd[c] & PTE_ADDR);
                    for (int d = base_c == (from & ~0x1FFFFFull) ? (int)((from >> 12) & 511) : 0; d < 512; d++) {
                        u64 e = pt[d], va = base_c | (u64)d << 12;
                        VmRegion *r;
                        if (va >= to) goto next_pass;
                        if ((e & (PTE_PRESENT | PTE_OWNED)) != (PTE_PRESENT | PTE_OWNED) || (e & PTE_COW) || page_shared(e & PTE_ADDR)) continue;
                        if (e & PTE_ACCESSED) { pt[d] = e & ~PTE_ACCESSED; continue; }      /* used lately: next time round maybe */
                        if (!(r = vm_find(p->vm, va)) || r->kind == VMK_DEVICE) continue;
                        pt[d] = e & ~PTE_PRESENT;                                           /* nobody may write it any more ... */
                        sq[sq_n].e = &pt[d]; sq[sq_n].phys = e & PTE_ADDR; sq[sq_n].v = p->vm;
                        sq_n++;
                        took = 1;
                        if (--want <= 0 || sq_n >= SQUEEZE_MAX) { p->squeeze_at = va + PAGE_SIZE; return took; }
                    }
                }
            }
        }
    next_pass:;
    }
    p->squeeze_at = start;
    return took;
}

/* -> pages given back. The biggest program first (it most likely fills the memory), then the others */
u64 memory_squeeze(u64 want) {
    static int hand;
    static u64 *flushed[MAX_PROCS];
    int nf = 0, big = -1;
    u64 freed = 0, most = 0;
    if (want > SQUEEZE_MAX) want = SQUEEZE_MAX;
    if ((freed = files_squeeze(want)) >= want) return freed;     /* first what comes back from the stick anyway */
    want -= freed;
    sq_n = 0;
    for (int k = 0; k < MAX_PROCS; k++) {
        Process *p = &procs[k];
        if (p->state == PS_FREE || p->state == PS_DEAD || p->kernel || !p->vm || p->borrowed || !p->pml4) continue;
        if (ticks - p->start_tick < 2000) continue;
        if (p->vm->pages > most) { most = p->vm->pages; big = k; }
    }
    if (big >= 0 && squeeze_one(&procs[big], (int)want)) flushed[nf++] = procs[big].pml4;
    for (int k = 0; k < MAX_PROCS && (u64)sq_n < want; k++) {
        int i = (hand + k) % MAX_PROCS;
        Process *p = &procs[i];
        if (i == big || p->state == PS_FREE || p->state == PS_DEAD || p->kernel || !p->vm || p->borrowed || !p->pml4) continue;
        if (ticks - p->start_tick < 2000) continue;
        if (squeeze_one(p, (int)want - sq_n) && nf < MAX_PROCS) flushed[nf++] = p->pml4;
    }
    hand = (hand + 1) % MAX_PROCS;
    for (int i = 0; i < nf; i++) smp_tlb_flush(flushed[i], 0, 0);   /* ... on any core: then its last bytes are in memory */
    for (int i = 0; i < sq_n; i++) {
        u64 k = zip_keep((const u8 *)sq[i].phys);
        if (!k) { *sq[i].e |= PTE_PRESENT; continue; }                 /* does not get smaller: it stays as it was */
        *sq[i].e = (k << 12) | PTE_ZIP;
        page_release(sq[i].phys);
        if (sq[i].v->pages) sq[i].v->pages--;
        freed++;
    }
    return freed;
}
