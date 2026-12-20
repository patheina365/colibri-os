/* Colibri OS -- memory.
   1. Physical memory: a list (bitmap) with one bit per 4 KB page.
      0 = free, 1 = used.
   2. Page tables: Colibri builds its own. For now the kernel sees memory
      exactly as it really is (address = real address).
   3. kmalloc: small pieces for the kernel. */
#include "kernel.h"
#include "efi.h"

static u64 *page_bitmap;
static u64 bitmap_pages;        /* the bitmap covers this many pages */
static u64 total_pages, free_pages;
static u64 search_start;

static void page_mark_used(u64 p) { page_bitmap[p >> 6] |= 1ull << (p & 63); }
static void page_mark_free(u64 p) { page_bitmap[p >> 6] &= ~(1ull << (p & 63)); }
static int page_is_used(u64 p) { return (page_bitmap[p >> 6] >> (p & 63)) & 1; }

static int mem_usable(u32 type, int with_boot) {
    if (type == EfiConventionalMemory) return 1;
    if (with_boot && (type == EfiBootServicesCode || type == EfiBootServicesData)) return 1;
    return 0;
}

#define MMAP_ENTRY(info, i) ((EFI_MEMORY_DESCRIPTOR *)((info)->mmap + (i) * (info)->desc_size))

/* Release the pages of a range; everything below 1 MB stays reserved
   (that space is needed later for waking up further cores). */
static void range_release(u64 start, u64 pages) {
    u64 p;
    for (p = start / PAGE_SIZE; p < start / PAGE_SIZE + pages && p < bitmap_pages; p++) {
        if (p < 256 || !page_is_used(p)) continue;
        page_mark_free(p);
        free_pages++;
    }
}

#define FA_SLOT 64                              /* the files' area: see "The files' area" below */
#define FA_BASE ((u64)FA_SLOT << 39)
static u64 *kpml4;

static u64 *page_table_new(void) {
    u64 a = page_alloc();
    if (!a) panic("No memory for page tables");
    memset((void *)a, 0, PAGE_SIZE);
    return (u64 *)a;
}

#define KP_PRESENT  1ull
#define KP_WRITE    2ull
#define KP_PWT      8ull        /* with the PAT change below: write-combining */
#define KP_HUGE     0x80ull     /* 2 MB page */

/* Map 2 MB pages from addr to addr+size so that virtual = physical */
void map_range(u64 addr, u64 size, int wc) {
    u64 a, end = (addr + size + 0x1FFFFF) & ~0x1FFFFFull;
    for (a = addr & ~0x1FFFFFull; a < end; a += 0x200000) {
        u64 *pdpt, *pd;
        int i4 = (a >> 39) & 511, i3 = (a >> 30) & 511, i2 = (a >> 21) & 511;
        if (!(kpml4[i4] & KP_PRESENT)) kpml4[i4] = (u64)page_table_new() | KP_PRESENT | KP_WRITE;
        pdpt = (u64 *)(kpml4[i4] & ~0xFFFull);
        if (!(pdpt[i3] & KP_PRESENT)) pdpt[i3] = (u64)page_table_new() | KP_PRESENT | KP_WRITE;
        pd = (u64 *)(pdpt[i3] & ~0xFFFull);
        /* wc 1 = write-combining (screen), 2 = no caching at all (device registers) */
        pd[i2] = a | KP_PRESENT | KP_WRITE | KP_HUGE | (wc == 1 ? KP_PWT : wc == 2 ? 0x18ull : 0);
    }
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
}

void memory_init(BootInfo *info) {
    u64 i, n = info->mmap_size / info->desc_size, top = 0, bytes, ram_top = 0;
    EFI_MEMORY_DESCRIPTOR *e;

    /* How far does memory reach? */
    for (i = 0; i < n; i++) {
        e = MMAP_ENTRY(info, i);
        u64 end = e->PhysicalStart + e->NumberOfPages * PAGE_SIZE;
        if (mem_usable(e->Type, 1) && end > top) top = end;
        if (e->Type != EfiMemoryMappedIO && e->Type != EfiMemoryMappedIOPortSpace &&
            e->Type != EfiReservedMemoryType && end > ram_top)
            ram_top = end;
    }
    bitmap_pages = top / PAGE_SIZE;
    bytes = ((bitmap_pages + 63) / 64) * 8;

    /* Room for the bitmap: a free range above 1 MB that is big enough */
    for (i = 0; i < n && !page_bitmap; i++) {
        e = MMAP_ENTRY(info, i);
        if (e->Type == EfiConventionalMemory && e->PhysicalStart >= 0x100000 && e->NumberOfPages * PAGE_SIZE >= bytes)
            page_bitmap = (u64 *)e->PhysicalStart;
    }
    if (!page_bitmap) halt_forever();
    memset(page_bitmap, 0xFF, bytes);

    /* Only release memory that is really free. What the firmware used for
       itself (including its page tables!) is added only once Colibri has
       its own tables. */
    for (i = 0; i < n; i++) {
        e = MMAP_ENTRY(info, i);
        if (mem_usable(e->Type, 1)) total_pages += e->NumberOfPages;
        if (mem_usable(e->Type, 0)) range_release(e->PhysicalStart, e->NumberOfPages);
    }
    for (i = (u64)page_bitmap / PAGE_SIZE; i < ((u64)page_bitmap + bytes + PAGE_SIZE - 1) / PAGE_SIZE; i++)
        if (!page_is_used(i)) { page_mark_used(i); free_pages--; }
    search_start = 256;

    /* Reprogram the PAT: entry 1 (PWT) = write-combining. That makes
       writing to the framebuffer fast. */
    wrmsr(0x277, (rdmsr(0x277) & ~0xFF00ull) | (0x01ull << 8));

    /* Our own page tables: the first 4 GB (devices live there too),
       all of RAM and the screen */
    kpml4 = page_table_new();
    map_range(0, 0x100000000ull, 0);
    if (ram_top > 0x100000000ull) map_range(0x100000000ull, ram_top - 0x100000000ull, 0);
    map_range(info->fb_addr, info->fb_size, 1);

    /* The very first page (address 0) stays unmapped: if the kernel
       accidentally goes through a null pointer, there is an immediate,
       clear error message instead of silent damage. */
    {
        u64 *pd = (u64 *)(((u64 *)(kpml4[0] & ~0xFFFull))[0] & ~0xFFFull);
        u64 *pt = page_table_new();
        for (i = 1; i < 512; i++) pt[i] = i * PAGE_SIZE | KP_PRESENT | KP_WRITE;
        pd[0] = (u64)pt | KP_PRESENT | KP_WRITE;
    }
    kpml4[FA_SLOT] = (u64)page_table_new() | KP_PRESENT | KP_WRITE;   /* the files' area (below): every program's tables share it */
    __asm__ volatile("mov %0, %%cr3" ::"r"(kpml4) : "memory");
}

void memory_release_boot_services(BootInfo *info) {
    u64 i, n = info->mmap_size / info->desc_size;
    for (i = 0; i < n; i++) {
        EFI_MEMORY_DESCRIPTOR *e = MMAP_ENTRY(info, i);
        if (e->Type == EfiBootServicesCode || e->Type == EfiBootServicesData)
            range_release(e->PhysicalStart, e->NumberOfPages);
    }
}

u64 page_alloc(void) { return pages_alloc(1); }

/* n contiguous pages (safe from every core and the drivers' workers: takes the kernel lock) */
/* count pages in a row. Whole words of the map at once where they are all used or all free: a big
   request (the saving's copy of a 150 MB file) looked at each of millions of pages one by one, with the
   kernel lock held -- over half a second in which nothing else ran */
static u64 pages_find(u64 count) {
    u64 p = search_start, run = 0, start = 0;
    while (p < bitmap_pages) {
        u64 w = page_bitmap[p >> 6];
        if (!(p & 63) && p + 64 <= bitmap_pages) {
            if (w == ~0ull) { run = 0; p += 64; continue; }             /* 64 used */
            if (!w && run + 64 < count) { if (!run) start = p; run += 64; p += 64; continue; }   /* 64 free, more needed */
        }
        if (page_is_used(p)) { run = 0; p++; continue; }
        if (run == 0) start = p;
        p++;
        if (++run == count) {
            for (u64 k = start; k < start + count; k++) page_mark_used(k);
            free_pages -= count;
            if (count == 1) search_start = start;
            return start * PAGE_SIZE;
        }
    }
    return 0;
}

u64 pages_alloc(u64 count) {
    u64 f = irq_save(), a = pages_find(count);
    irq_restore(f);
    return a;
}

/* What programs ask for (their pages, their files) leaves a reserve that only the kernel
   may use: when memory is full, Colibri itself keeps working -- the screen, the window
   that lets you end programs, the cleanup after them. */
static u64 reserve_pages;
volatile u64 memory_ran_out;            /* when a program's request last found no room (ms, 0 = never) */
u64 memory_squeeze(u64 want);           /* vm.c: pack pages programs have not touched for a while */
u64 pages_alloc_user(u64 count) {
    u64 f = irq_save(), a = 0;
    if (!reserve_pages) reserve_pages = total_pages / 50 < 2048 ? 2048 : total_pages / 50 > 16384 ? 16384 : total_pages / 50;
    if (free_pages >= count + reserve_pages) a = pages_find(count);
    if (!a && memory_squeeze(count + 511) && free_pages >= count + reserve_pages) a = pages_find(count);   /* packed some: room again */
    if (!a) memory_ran_out = ticks ? ticks : 1;
    irq_restore(f);
    return a;
}
u64 page_alloc_user(void) { return pages_alloc_user(1); }

/* A program's page that fork shares between parent and child until one of them writes (vm.c):
   how many MORE owners it has than the first. Freed only when the last lets go. */
static u16 *page_extra;
static u64 shared_pages;                /* pages with more than one owner */
u64 memory_shared(void) { return shared_pages * PAGE_SIZE; }
int page_share(u64 addr) {
    u64 p = addr / PAGE_SIZE, f;
    int ok = 0;
    if (!page_extra) {
        u64 n = (bitmap_pages * 2 + PAGE_SIZE - 1) / PAGE_SIZE;
        if (!(page_extra = (u16 *)pages_alloc(n))) return 0;
        memset(page_extra, 0, n * PAGE_SIZE);
    }
    f = irq_save();
    if (p < bitmap_pages && page_extra[p] < 65535) { if (!page_extra[p]++) shared_pages++; ok = 1; }
    irq_restore(f);
    return ok;
}
int page_shared(u64 addr) { u64 p = addr / PAGE_SIZE; return page_extra && p < bitmap_pages && page_extra[p]; }
void page_release(u64 addr) {
    u64 p = addr / PAGE_SIZE, f = irq_save();
    if (page_extra && p < bitmap_pages && page_extra[p]) { if (!--page_extra[p]) shared_pages--; irq_restore(f); return; }
    irq_restore(f);
    pages_free(addr, 1);
}
int memory_used_percent(void) { return total_pages ? (int)((total_pages - free_pages) * 100 / total_pages) : 0; }

void pages_free(u64 addr, u64 count) {
    u64 p, f = irq_save();
    for (p = addr / PAGE_SIZE; p < addr / PAGE_SIZE + count; p++) {
        if (!page_is_used(p)) panic("Page freed twice");
        page_mark_free(p);
        free_pages++;
        if (p < search_start) search_start = p;
    }
    irq_restore(f);
}

u64 memory_total(void) { return total_pages * PAGE_SIZE; }
u64 memory_free(void) { return free_pages * PAGE_SIZE; }

/* --- The files' area ---------------------------------------------------------------
   Every file's content lies here: one stretch of addresses for the kernel (so k->data + pos works as
   before), but each page of it anywhere in memory. A file that grows gets pages added, and when the
   stretch behind it is taken, the same pages move to a longer stretch -- nothing is copied and no big
   block in one piece is ever needed (a fragmented memory could not give one). The disk drivers copy
   through buffers of their own, so they read into and write from here like from anywhere else.
   512 GB of addresses (one top-level entry, made at the start, so every program's page tables share
   it). The free stretches are a sorted list. */
#define FA_PAGES (1ull << 27)                   /* 512 GB */
#define FA_MAX_FREE 4096
static struct { u64 at, n; } *fa_free_list;     /* in pages from FA_BASE, sorted */
static int fa_free_n = -1;

int fa_is(const void *p) { return (u64)p >= FA_BASE && (u64)p < FA_BASE + FA_PAGES * PAGE_SIZE; }

static u64 *fa_entry(u64 va, int make) {
    u64 *t = (u64 *)(kpml4[FA_SLOT] & ~0xFFFull);
    for (int level = 2; level > 0; level--) {
        int i = (int)((va >> (12 + 9 * level)) & 511);
        if (!(t[i] & KP_PRESENT)) {
            u64 fresh;
            if (!make || !(fresh = pages_find(1))) return 0;
            memset((void *)fresh, 0, PAGE_SIZE);
            t[i] = fresh | KP_PRESENT | KP_WRITE;
        }
        t = (u64 *)(t[i] & ~0xFFFull);
    }
    return &t[(va >> 12) & 511];
}
/* (with the lock) how much of the files' area has pages now: its tables, walked */
u64 fa_used(void) {
    u64 *pd = (u64 *)(kpml4[FA_SLOT] & ~0xFFFull), n = 0;
    for (int i = 0; i < 512; i++) {
        u64 *pt;
        if (!(pd[i] & KP_PRESENT)) continue;
        pt = (u64 *)(pd[i] & ~0xFFFull);
        for (int j = 0; j < 512; j++) {
            u64 *e;
            if (!(pt[j] & KP_PRESENT)) continue;
            e = (u64 *)(pt[j] & ~0xFFFull);
            for (int k = 0; k < 512; k++) n += (e[k] & KP_PRESENT) != 0;
        }
    }
    return n * PAGE_SIZE;
}
u64 fa_phys(const void *va) { u64 *e = fa_entry((u64)va, 0); return e && (*e & KP_PRESENT) ? (*e & ~0xFFFull) + ((u64)va & 0xFFF) : 0; }
u64 kva_phys(const void *va) { return fa_is(va) ? fa_phys(va) : (u64)va; }     /* the rest of the kernel: address = place */

static void fa_give_range(u64 at, u64 n) {      /* (with the lock) a stretch back to the list, joined with its neighbours */
    int i = 0;
    while (i < fa_free_n && fa_free_list[i].at < at) i++;
    if (i > 0 && fa_free_list[i - 1].at + fa_free_list[i - 1].n == at) { fa_free_list[i - 1].n += n; at = fa_free_list[i - 1].at; n = fa_free_list[i - 1].n; i--; }
    else if (fa_free_n < FA_MAX_FREE) {
        memmove(&fa_free_list[i + 1], &fa_free_list[i], (u64)(fa_free_n - i) * sizeof(fa_free_list[0]));
        fa_free_list[i].at = at; fa_free_list[i].n = n; fa_free_n++;
    } else return;                              /* (the list is full: these addresses stay unused) */
    if (i + 1 < fa_free_n && at + n == fa_free_list[i + 1].at) {
        fa_free_list[i].n += fa_free_list[i + 1].n;
        memmove(&fa_free_list[i + 1], &fa_free_list[i + 2], (u64)(fa_free_n - i - 2) * sizeof(fa_free_list[0]));
        fa_free_n--;
    }
}
static u64 fa_take_range(u64 n) {               /* (with the lock) -> first page, or ~0 */
    if (fa_free_n < 0) {
        if (!(fa_free_list = (void *)pages_find((FA_MAX_FREE * 16 + PAGE_SIZE - 1) / PAGE_SIZE))) return ~0ull;
        fa_free_list[0].at = 0; fa_free_list[0].n = FA_PAGES; fa_free_n = 1;
    }
    for (int i = 0; i < fa_free_n; i++)
        if (fa_free_list[i].n >= n) {
            u64 at = fa_free_list[i].at;
            fa_free_list[i].at += n; fa_free_list[i].n -= n;
            if (!fa_free_list[i].n) { memmove(&fa_free_list[i], &fa_free_list[i + 1], (u64)(fa_free_n - i - 1) * sizeof(fa_free_list[0])); fa_free_n--; }
            return at;
        }
    return ~0ull;
}
static int fa_take_at(u64 at, u64 n) {          /* (with the lock) exactly this stretch, if free */
    for (int i = 0; i < fa_free_n; i++)
        if (fa_free_list[i].at <= at && at + n <= fa_free_list[i].at + fa_free_list[i].n) {
            u64 s = fa_free_list[i].at, e = s + fa_free_list[i].n;
            memmove(&fa_free_list[i], &fa_free_list[i + 1], (u64)(fa_free_n - i - 1) * sizeof(fa_free_list[0]));
            fa_free_n--;
            if (at > s) fa_give_range(s, at - s);
            if (at + n < e) fa_give_range(at + n, e - at - n);
            return 1;
        }
    return 0;
}
/* fresh zeroed pages at pages [from, to) of the stretch at va; user: a program's (leaves the kernel's reserve). 1 = all there */
static int fa_fill(u64 va, u64 from, u64 to, int user) {
    for (u64 k = from; k < to; k++) {
        u64 *e = fa_entry(va + k * PAGE_SIZE, 1), p;
        if (!e || !(p = user ? pages_alloc_user(1) : pages_find(1))) {
            for (u64 j = from; j < k; j++) { u64 *x = fa_entry(va + j * PAGE_SIZE, 0); pages_free(*x & ~0xFFFull, 1); *x = 0; }
            return 0;
        }
        memset((void *)p, 0, PAGE_SIZE);
        *e = p | KP_PRESENT | KP_WRITE | 0x20;      /* (marked used: the clock in fa_take_old leaves a fresh page one round) */
    }
    return 1;
}
/* (with the lock) the pages of [va, va + n pages) leave the table; their real addresses go to out (up to n),
   to be freed only after every core forgot them. -> how many */
static u64 fa_unmap(u64 va, u64 n, u64 *out) {
    u64 c = 0;
    for (u64 k = 0; k < n; k++) {
        u64 *e = fa_entry(va + k * PAGE_SIZE, 0);
        if (e && (*e & KP_PRESENT)) { out[c++] = *e & ~0xFFFull; *e = 0; }
    }
    return c;
}

void fa_drop(u8 *p, u64 from, u64 n);
/* n pages for a file's content, zeroed. 0 = no room */
u8 *fa_alloc(u64 n, int user) {
    u64 f = irq_save(), at, va;
    if (!n) n = 1;
    if ((at = fa_take_range(n)) == ~0ull) { irq_restore(f); return 0; }
    va = FA_BASE + at * PAGE_SIZE;
    if (!fa_fill(va, 0, n, user)) { fa_give_range(at, n); irq_restore(f); return 0; }
    irq_restore(f);
    return (u8 *)va;
}
/* The pages [from, from + n) of a stretch go (from = 0, n = all: the whole of it) */
void fa_free(u8 *p, u64 from, u64 n) {
    fa_drop(p, from, n);
    {
        u64 f = irq_save();
        fa_give_range(((u64)p - FA_BASE) / PAGE_SIZE + from, n);
        irq_restore(f);
    }
}
/* The pages [from, from + n) leave, the addresses stay the file's (a file read piece by piece: they come again) */
void fa_drop(u8 *p, u64 from, u64 n) {
    static u64 batch[512];
    u64 f = irq_save(), va = (u64)p + from * PAGE_SIZE;
    while (n) {
        u64 step = n < 512 ? n : 512, c = fa_unmap(va, step, batch);
        smp_tlb_flush(0, va, step * PAGE_SIZE);   /* (every core forgets them first: the area is in every program's tables) */
        for (u64 i = 0; i < c; i++) pages_free(batch[i], 1);
        va += step * PAGE_SIZE;
        n -= step;
    }
    irq_restore(f);
}
/* Only addresses, no pages yet (a big file read from the stick piece by piece, files.c). 0 = no room */
u8 *fa_reserve(u64 n) {
    u64 f = irq_save(), at = fa_take_range(n ? n : 1);
    irq_restore(f);
    return at == ~0ull ? 0 : (u8 *)(FA_BASE + at * PAGE_SIZE);
}
/* Fresh zeroed pages at [from, to) (they must be missing there). 1 = all there */
int fa_fill_pages(u8 *p, u64 from, u64 to, int user) {
    u64 f = irq_save();
    int r = fa_fill((u64)p, from, to, user);
    irq_restore(f);
    return r;
}
int fa_present(const void *va) { u64 *e = fa_entry((u64)va, 0); return e && (*e & KP_PRESENT); }
/* The clock for pages read from the stick: one used lately loses the mark and stays; one without it leaves
   the table and its real address is returned (to be freed after every core forgot it). 0 = it stays */
u64 fa_take_old(u8 *va) {
    u64 *e = fa_entry((u64)va, 0), p;
    if (!e || !(*e & KP_PRESENT)) return 0;
    if (*e & 0x20) { *e &= ~0x20ull; return 0; }
    p = *e & ~0xFFFull;
    *e = 0;
    return p;
}
/* A file grows from old to n pages: added behind it, or the same pages move to a longer stretch.
   -> where it is now, 0 = no room (then it is as it was) */
u8 *fa_grow(u8 *p, u64 old, u64 n, int user) {
    u64 f = irq_save(), at = ((u64)p - FA_BASE) / PAGE_SIZE, nat, nva;
    if (n <= old) { irq_restore(f); return p; }
    if (fa_take_at(at + old, n - old)) {                                 /* the stretch behind it is free */
        if (!fa_fill((u64)p, old, n, user)) { fa_give_range(at + old, n - old); irq_restore(f); return 0; }
        irq_restore(f);
        return p;
    }
    if ((nat = fa_take_range(n)) == ~0ull) { irq_restore(f); return 0; }
    nva = FA_BASE + nat * PAGE_SIZE;
    if (!fa_fill(nva, old, n, user)) { fa_give_range(nat, n); irq_restore(f); return 0; }
    for (u64 k = 0; k < old; k++) {                                      /* the same pages, at the new place */
        u64 *from = fa_entry((u64)p + k * PAGE_SIZE, 0), *to = fa_entry(nva + k * PAGE_SIZE, 1);
        if (!to) { irq_restore(f); return 0; }                          /* (a page table: practically never) */
        *to = from ? *from : 0;
        if (from) *from = 0;
    }
    smp_tlb_flush(0, (u64)p, old * PAGE_SIZE);
    fa_give_range(at, old);
    irq_restore(f);
    return (u8 *)nva;
}

/* --- kmalloc / kfree ---------------------------------------------------------
   Pieces up to a page come from pages cut into pieces of one size (16, 32 ... 4096 bytes); kfree puts a
   piece back on its size's list and the next kmalloc of that size takes it again. Bigger ones get whole
   pages (kept in a little list, so kfree knows how many). Every piece comes zeroed. 0 = no room: the
   caller says so -- never the crash screen. */
#define K_CLASSES 9                     /* 16 << 0 .. 16 << 8 = 4096 */
#define K_BIG 512
static void *k_free_list[K_CLASSES];
static u8 *k_page_class;                /* per page: 0 = not cut, 1 + class */
static struct { u64 addr, pages; } k_big[K_BIG];

void *kmalloc(u64 size) {
    u64 f;
    int c = 0;
    void *p = 0;
    if (!size) size = 1;
    if (size > 4096) {
        u64 pages = (size + PAGE_SIZE - 1) / PAGE_SIZE, a = pages_alloc(pages);
        if (!a) return 0;
        f = irq_save();
        for (int i = 0; i < K_BIG; i++) if (!k_big[i].addr) { k_big[i].addr = a; k_big[i].pages = pages; break; }
        irq_restore(f);                 /* (the list full: it simply stays -- as all did before) */
        return memset((void *)a, 0, size);
    }
    while ((16ull << c) < size) c++;
    f = irq_save();
    if (!k_page_class) {
        u64 n = (bitmap_pages + PAGE_SIZE - 1) / PAGE_SIZE;
        if ((k_page_class = (u8 *)pages_find(n))) memset(k_page_class, 0, n * PAGE_SIZE);
    }
    if (!k_free_list[c] && k_page_class) {          /* a new page, cut into pieces of this size */
        u64 a = pages_find(1), step = 16ull << c;
        if (a) {
            k_page_class[a / PAGE_SIZE] = (u8)(c + 1);
            for (u64 o = PAGE_SIZE; o >= step; o -= step) { *(void **)(a + o - step) = k_free_list[c]; k_free_list[c] = (void *)(a + o - step); }
        }
    }
    if ((p = k_free_list[c])) k_free_list[c] = *(void **)p;
    irq_restore(f);
    return p ? memset(p, 0, 16ull << c) : 0;
}

void kfree(void *p) {
    u64 a = (u64)p, f;
    int c;
    if (!p) return;
    f = irq_save();
    c = k_page_class && a / PAGE_SIZE < bitmap_pages ? k_page_class[a / PAGE_SIZE] : 0;
    if (c) { *(void **)p = k_free_list[c - 1]; k_free_list[c - 1] = p; irq_restore(f); return; }
    for (int i = 0; i < K_BIG; i++)
        if (k_big[i].addr == a) { u64 n = k_big[i].pages; k_big[i].addr = 0; irq_restore(f); pages_free(a, n); return; }
    irq_restore(f);                     /* not one of ours: left alone */
}

u64 *kernel_pml4(void) { return kpml4; }
