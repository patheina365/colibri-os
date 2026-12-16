/* A small heap for driver modules (drivers/nvidia, drivers/acpi).
   Small pieces come from free lists of 32 .. 2048 bytes, carved out of 64 KB
   chunks; big ones get pages of their own. A 16-byte header remembers which.
   Before including, say where the pages come from:
     #define HEAP_PAGES_ALLOC(n)    contiguous pages, zeroed; 0 = none
     #define HEAP_PAGES_FREE(a, n)
     #define HEAP_BAD(p)            a piece came back that was never given out */
#ifndef COLIBRI_DRIVER_HEAP_H
#define COLIBRI_DRIVER_HEAP_H

typedef struct Hdr { unsigned long long pages; unsigned int cls, magic; } Hdr;
typedef struct Free { struct Free *next; } Free;
#define CLASSES 7
#define MAGIC 0xC011B21u
static Free *free_list[CLASSES];
static char *chunk;
static unsigned long long chunk_left;

static void *mem_get(unsigned long long size) {          /* zeroed; 0 = no memory */
    unsigned long long need = size + sizeof(Hdr);
    Hdr *h;
    if (need <= 2048) {
        int c = 0;
        while ((32ull << c) < need) c++;
        if (free_list[c]) {
            h = (Hdr *)free_list[c];
            free_list[c] = free_list[c]->next;
        } else {
            if (chunk_left < (32ull << c)) {
                chunk = (char *)HEAP_PAGES_ALLOC(16);
                if (!chunk) { chunk_left = 0; return 0; }
                chunk_left = 16 * 4096;
            }
            h = (Hdr *)chunk;
            chunk += 32ull << c;
            chunk_left -= 32ull << c;
        }
        memset(h, 0, 32ull << c);
        h->cls = (unsigned int)c;
    } else {
        unsigned long long pages = (need + 4095) / 4096;
        h = (Hdr *)HEAP_PAGES_ALLOC(pages);
        if (!h) return 0;
        h->pages = pages;
        h->cls = 255;
    }
    h->magic = MAGIC;
    return h + 1;
}
static void mem_put(void *p) {
    Hdr *h;
    if (!p) return;
    h = (Hdr *)p - 1;
    if (h->magic != MAGIC) { HEAP_BAD(p); return; }
    h->magic = 0;
    if (h->cls == 255) HEAP_PAGES_FREE(h, h->pages);
    else { Free *f = (Free *)h; f->next = free_list[h->cls]; free_list[h->cls] = f; }
}

#endif
