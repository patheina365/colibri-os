/* Colibri OS -- squeezing a program's page when memory gets short (like zram on Linux, the memory
   compression of macOS and Windows).

   1. The packer for one 4 KB page: an LZ kind in the style of LZ4 -- fast, no tables to keep, and the
      unpacker checks every step, so a broken record can never write outside its page.
      A record is a row of pieces: a byte "how many plain bytes (high 4 bits), how long a repeat (low 4
      bits, + 4)", then the plain bytes, then where the repeat starts (2 bytes back from here). 15 in a
      half means "more follows": bytes of 255 and one smaller. The last piece has plain bytes only.
   2. The store (not in the host test): the packed pages, by number. A program's page table keeps the
      number where the page's address was (vm.c, PTE_ZIP); the first touch unpacks it into a fresh page. */

#define ZIP_PAGE 4096
#define ZIP_HASH 4096

static unsigned zip_read32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static int zip_more(unsigned char *d, int o, int cap, int n) {     /* "15 and more": the rest in bytes of 255 */
    for (n -= 15; n >= 255; n -= 255) { if (o >= cap) return -1; d[o++] = 255; }
    if (o >= cap) return -1;
    d[o++] = (unsigned char)n;
    return o;
}

/* One piece: lit plain bytes from s, then (len >= 4) a repeat of len bytes from off back. -> new o, -1 = no room */
static int zip_piece(unsigned char *d, int o, int cap, const unsigned char *s, int lit, int off, int len) {
    int m = len ? len - 4 : 0;
    if (o >= cap) return -1;
    d[o++] = (unsigned char)((lit < 15 ? lit : 15) << 4 | (m < 15 ? m : 15));
    if (lit >= 15 && (o = zip_more(d, o, cap, lit)) < 0) return -1;
    if (o + lit > cap) return -1;
    for (int i = 0; i < lit; i++) d[o++] = s[i];
    if (!len) return o;
    if (o + 2 > cap) return -1;
    d[o++] = (unsigned char)off;
    d[o++] = (unsigned char)(off >> 8);
    if (m >= 15 && (o = zip_more(d, o, cap, m)) < 0) return -1;
    return o;
}

/* Pack one page into d (cap bytes). -> bytes, 0 = it does not get smaller than cap */
static int zip_page(const unsigned char *s, unsigned char *d, int cap) {
    static unsigned short tab[ZIP_HASH];                /* where a 4-byte row was last seen (+1; 0 = never) */
    int i = 0, anchor = 0, o = 0;
    for (int k = 0; k < ZIP_HASH; k++) tab[k] = 0;
    while (i + 4 <= ZIP_PAGE) {
        unsigned seq = zip_read32(s + i), h = (seq * 2654435761u) >> 20;
        int cand = (int)tab[h] - 1;
        tab[h] = (unsigned short)(i + 1);
        if (cand >= 0 && zip_read32(s + cand) == seq) {
            int len = 4;
            while (i + len < ZIP_PAGE && s[cand + len] == s[i + len]) len++;
            if ((o = zip_piece(d, o, cap, s + anchor, i - anchor, i - cand, len)) < 0) return 0;
            i += len;
            anchor = i;
        } else i++;
    }
    if ((o = zip_piece(d, o, cap, s + anchor, ZIP_PAGE - anchor, 0, 0)) < 0) return 0;
    return o < cap ? o : 0;
}

static int zip_count(const unsigned char *s, int n, int *ip, int first) {    /* a half "15 and more" */
    int v = first;
    if (first < 15) return v;
    for (;;) {
        if (*ip >= n) return -1;
        unsigned char b = s[(*ip)++];
        v += b;
        if (b != 255) return v;
        if (v > ZIP_PAGE * 2) return -1;
    }
}

/* Unpack n bytes into one whole page. 1 = fine, 0 = broken (nothing outside d is touched) */
static int unzip_page(const unsigned char *s, int n, unsigned char *d) {
    int ip = 0, op = 0;
    while (ip < n) {
        int t = s[ip++], lit = zip_count(s, n, &ip, t >> 4), off, len;
        if (lit < 0 || ip + lit > n || op + lit > ZIP_PAGE) return 0;
        for (int k = 0; k < lit; k++) d[op++] = s[ip++];
        if (ip == n) break;                             /* the last piece: plain bytes only */
        if (ip + 2 > n) return 0;
        off = s[ip] | s[ip + 1] << 8;
        ip += 2;
        len = zip_count(s, n, &ip, t & 15);
        if (len < 0) return 0;
        len += 4;
        if (off <= 0 || off > op || op + len > ZIP_PAGE) return 0;
        for (int k = 0; k < len; k++, op++) d[op] = d[op - off];     /* (may overlap: a run) */
    }
    return op == ZIP_PAGE;
}

#ifndef ZIP_HOST
/* --- 2. The store ----------------------------------------------------------------------------------- */
typedef struct { u8 *blob; u32 len, next; } ZipSlot;     /* len 0 + blob 0: a page of zeros (nothing kept) */
static ZipSlot *zslots;
static u32 zcap, zfree = ~0u, zused;
static u64 zbytes;                                      /* what the packed pages take now */

/* Keep a page packed. -> its number (+1), 0 = not worth it or no room */
static u64 zip_keep(const u8 *page) {
    static u8 buf[ZIP_PAGE];
    int n = 0, zero = 1;
    u32 idx;
    for (int k = 0; k < ZIP_PAGE; k += 8) if (*(const u64 *)(page + k)) { zero = 0; break; }
    if (!zero && !(n = zip_page(page, buf, ZIP_PAGE * 3 / 4))) return 0;    /* (less than a quarter saved: leave it) */
    if (zfree == ~0u) {                                 /* more numbers */
        u32 ncap = zcap ? zcap * 2 : 4096;
        ZipSlot *ns = (ZipSlot *)pages_alloc((ncap * sizeof(ZipSlot) + PAGE_SIZE - 1) / PAGE_SIZE);
        if (!ns) return 0;
        if (zcap) { memcpy(ns, zslots, zcap * sizeof(ZipSlot)); pages_free((u64)zslots, (zcap * sizeof(ZipSlot) + PAGE_SIZE - 1) / PAGE_SIZE); }
        for (u32 k = zcap; k < ncap; k++) { ns[k].blob = 0; ns[k].len = 0; ns[k].next = k + 1 < ncap ? k + 1 : ~0u; }
        zfree = zcap;
        zslots = ns;
        zcap = ncap;
    }
    idx = zfree;
    if (n) {
        u8 *b = kmalloc((u64)n);
        if (!b) return 0;
        memcpy(b, buf, n);
        zslots[idx].blob = b;
        zbytes += (u64)n;
    } else zslots[idx].blob = 0;
    zslots[idx].len = (u32)n;
    zfree = zslots[idx].next;
    zused++;
    return (u64)idx + 1;
}
/* Unpack number k (from zip_keep) into a page and forget it. 1 = fine */
static int zip_take(u64 k, u8 *page) {
    ZipSlot *z;
    int ok;
    if (!k || k > zcap) return 0;
    z = &zslots[k - 1];
    if (z->blob) ok = unzip_page(z->blob, (int)z->len, page);
    else { memset(page, 0, ZIP_PAGE); ok = 1; }
    if (z->blob) { kfree(z->blob); zbytes -= z->len; }
    z->blob = 0; z->len = 0; z->next = zfree; zfree = (u32)(k - 1); zused--;
    return ok;
}
static void zip_forget(u64 k) {                         /* the program is gone: nothing to unpack */
    static u8 junk[ZIP_PAGE];
    if (k && k <= zcap) zip_take(k, junk);
}
u64 zip_pages(void) { return zused; }
u64 zip_bytes(void) { return zbytes; }
#endif
