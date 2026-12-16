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
static u64 pages_find(u64 count) {
    u64 p, run = 0, start = 0;
    for (p = search_start; p < bitmap_pages; p++) {
        if (count == 1 && page_bitmap[p >> 6] == ~0ull) { p |= 63; run = 0; continue; }
        if (page_is_used(p)) { run = 0; continue; }
        if (run == 0) start = p;
        if (++run == count) {
            u64 k;
            for (k = start; k < start + count; k++) page_mark_used(k);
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

/* --- kmalloc: simple and safe --------------------------------------------
   Small pieces come from a 64 KB block, big ones get their own pages.
   (Giving memory back comes with the programs.) */
static u8 *kmalloc_block;
static u64 kmalloc_left;

void *kmalloc(u64 size) {
    void *p;
    size = (size + 15) & ~15ull;
    if (size >= 16384) {
        u64 a = pages_alloc((size + PAGE_SIZE - 1) / PAGE_SIZE);
        if (!a) panic("Out of memory");
        return memset((void *)a, 0, size);
    }
    if (size > kmalloc_left) {
        u64 a = pages_alloc(16);
        if (!a) panic("Out of memory");
        kmalloc_block = (u8 *)a;
        kmalloc_left = 16 * PAGE_SIZE;
    }
    p = kmalloc_block;
    kmalloc_block += size;
    kmalloc_left -= size;
    return memset(p, 0, size);
}

u64 *kernel_pml4(void) { return kpml4; }
