/* Colibri OS -- booting.
   The firmware calls efi_main. Here we only collect what is needed
   later (screen, memory map). Then the firmware says goodbye, and from
   kernel_main on the PC belongs to Colibri alone. */
#include "efi.h"
#include "kernel.h"

static BootInfo boot_info;
static u8 kernel_stack[64 * 1024] __attribute__((aligned(16)));

void switch_stack(void (*f)(BootInfo *), void *stack_top, BootInfo *arg);
__asm__(
    ".globl switch_stack\n"
    "switch_stack:\n"
    "    mov %rcx, %rax\n"
    "    mov %rdx, %rsp\n"
    "    xor %ebp, %ebp\n"
    "    sub $32, %rsp\n"            /* shadow space required by the calling convention */
    "    mov %r8, %rcx\n"
    "    call *%rax\n"
    "1:  cli\n"
    "    hlt\n"
    "    jmp 1b\n");

static void efi_say(EFI_SYSTEM_TABLE *st, const char *s) {
    CHAR16 buf[128];
    int i = 0;
    while (*s && i < 126) {
        if (*s == '\n') buf[i++] = '\r';
        buf[i++] = (u8)*s++;
    }
    buf[i] = 0;
    st->ConOut->OutputString(st->ConOut, buf);
}

/* --- Load everything from \COLIBRI on the stick into memory ------------ */
#define MAX_STICK_FILES 16384       /* (Python alone brings 1,250 files and folders, its packages more) */
static StickFile *stick_files;
static int stick_count;
static u64 stick_bytes, stick_budget;

/* How much may come into memory at the start: half of the free memory. Colibri itself (/system
   without the runtimes, /apps, /drivers) always comes; the rest (runtimes, desktop, documents ...)
   while it fits. What does not fit is listed all the same and read the first time it is opened
   (files.c, node_ready): nothing on the stick is ever left out. */
static void stick_budget_find(EFI_BOOT_SERVICES *bs) {
    UINTN size = 0, key, desc = 0;
    u32 ver;
    EFI_MEMORY_DESCRIPTOR *map = 0;
    u64 free = 0;
    stick_budget = 512ull * 1024 * 1024;                    /* (if the firmware does not say) */
    bs->GetMemoryMap(&size, 0, &key, &desc, &ver);
    size += 4096;
    if (!desc || EFI_ERROR(bs->AllocatePool(EfiLoaderData, size, (void **)&map))) return;
    if (EFI_ERROR(bs->GetMemoryMap(&size, map, &key, &desc, &ver))) return;
    for (UINTN i = 0; i + desc <= size; i += desc) {
        EFI_MEMORY_DESCRIPTOR *e = (EFI_MEMORY_DESCRIPTOR *)((u8 *)map + i);
        if (e->Type == EfiConventionalMemory) free += e->NumberOfPages * 4096;
    }
    if (free) stick_budget = free / 2;
}
static int always_loaded(const char *path);

/* Nvidia's driver (17 MB) and firmware (drivers/nvidia/firmware, about 30-75 MB per chip
   family) stay on the stick at the start: module_file reads them when someone starts the
   driver. Here they only go into the list (StickFile.later), the firmware only when an
   Nvidia card is in the PC, and only the family that card needs. Families by device ID (Nvidia's own rule is by chip, this is close):
   0x1E00-0x21FF Turing (RTX 20, GTX 16) -> tu10x, from 0x2200 Ampere/Ada/Blackwell -> ga10x.
   Older cards are not supported by Nvidia's open driver at all. */
static const char *nv_family;
static int nv_family_visit(int bus, int dev, int fn, u32 id, void *arg) {    /* pci.c: port I/O, works this early too */
    u32 d = id >> 16;
    (void)arg;
    if ((id & 0xFFFF) != PCI_VENDOR_NVIDIA || pci_read(bus, dev, fn, PCI_CLASS) >> 24 != 0x03) return 0;
    if (d >= 0x2200) { nv_family = "ga10x"; return 1; }
    if (d >= 0x1E00 && !nv_family) nv_family = "tu10x";
    return 0;
}
static void nv_family_find(void) { pci_scan(nv_family_visit, 0); }
static int in_folder(const char *path, const char *f) {            /* f in small letters */
    for (int i = 0; f[i]; i++) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != f[i]) return 0;
    }
    return 1;
}

/* A name starting with a dot that is not ours: ".", "..", the Mac's "._x"
   copies and .DS_Store anywhere, and every dot folder at the top of the stick
   (.Spotlight-V100, .fseventsd, .Trashes ...). Other hidden files are Colibri's
   own (the desktop keeps its icon places in /desktop/.layout). */
static int mac_junk(const u16 *name, int depth) {
    static const char ds[] = ".DS_Store";
    int i;
    if (!name[1] || name[1] == '_' || (name[1] == '.' && !name[2]) || depth == 0) return 1;
    for (i = 0; ds[i] && name[i] == (u16)ds[i]; i++) ;
    return !ds[i] && !name[i];
}

/* A file that stays on the stick for now: listed with its size, read when it is first needed (files.c, node_ready) */
static void stick_later(const char *path, int n, u64 size) {
    memcpy(stick_files[stick_count].path, path, n + 1);
    stick_files[stick_count].size = size;
    stick_files[stick_count++].later = 1;
}

static int always_loaded(const char *path) {
    if (in_folder(path, "/system/runtimes/")) return 0;
    if (in_folder(path, "/system/packages/")) return 0;    /* (only read once, by the installer) */
    return in_folder(path, "/system/") || in_folder(path, "/apps/") || in_folder(path, "/drivers/");
}

static void stick_read_dir(EFI_BOOT_SERVICES *bs, EFI_FILE_PROTOCOL *dir, const char *path, int depth) {
    static u8 entry_buf[1024];
    u8 *e = entry_buf;
    for (;;) {
        UINTN sz = sizeof(entry_buf);
        u16 *name;
        char child[256];
        int n = 0, i, lower;
        u64 attr, fsize;
        if (EFI_ERROR(dir->Read(dir, &sz, e)) || sz == 0) break;
        fsize = *(u64 *)(e + 8);
        attr = *(u64 *)(e + 72);
        name = (u16 *)(e + 80);
        if (name[0] == '.' && mac_junk(name, depth)) continue;   /* ., .. and the Mac's own hidden files */
        while (path[n]) { child[n] = path[n]; n++; }
        child[n++] = '/';
        {   /* A name all in capitals (an old 8.3 name like "APPS") becomes lower case, so programs
               need not guess paths; "Brief.txt" keeps its own spelling. Finding a file ignores case anyway. */
            int upper_only = 1;
            for (i = 0; name[i]; i++) if (name[i] >= 'a' && name[i] <= 'z') upper_only = 0;
            lower = upper_only;
        }
        for (i = 0; name[i] && n < 254; i++) {
            u16 c = name[i];
            if (lower && c >= 'A' && c <= 'Z') c += 32;
            if (c < 0x80) child[n++] = c;
            else if (c < 0x800 && n < 253) { child[n++] = 0xC0 | (c >> 6); child[n++] = 0x80 | (c & 63); }
            else child[n++] = '_';
        }
        child[n] = 0;
        if (stick_count >= MAX_STICK_FILES) return;
        if (attr & EFI_FILE_DIRECTORY) {
            EFI_FILE_PROTOCOL *sub;
            if (depth > 16) continue;
            memcpy(stick_files[stick_count].path, child, n + 1);
            stick_files[stick_count++].is_dir = 1;
            if (!EFI_ERROR(dir->Open(dir, &sub, name, 1, 0))) {
                stick_read_dir(bs, sub, child, depth + 1);
                sub->Close(sub);
            }
        } else {
            EFI_FILE_PROTOCOL *f;
            void *buf = 0;
            UINTN got = fsize;
            if (!always_loaded(child) && stick_bytes + fsize > stick_budget) { stick_later(child, n, fsize); continue; }   /* more than fits now: read when opened */
            if (in_folder(child, "/drivers/nvidia/")) {
                if (in_folder(child, "/drivers/nvidia/firmware/") && (!nv_family || !strstr(child, nv_family))) continue;   /* not this PC's card */
                stick_later(child, n, fsize);
                continue;
            }
            if (EFI_ERROR(dir->Open(dir, &f, name, 1, 0))) continue;
            if (fsize) {                                    /* whole pages: programs can share them (mmap) */
                u64 addr = 0;
                UINTN pages = (fsize + 4095) / 4096, at = 0;
                if (EFI_ERROR(((EFI_STATUS (EFIAPI *)(UINTN, UINTN, UINTN, u64 *))bs->AllocatePages)(0, EfiLoaderData, pages, &addr))) {
                    f->Close(f);
                    stick_later(child, n, fsize);           /* no room now: Colibri reads it itself later (never "gone") */
                    boot_info.read_later++;
                    continue;
                }
                buf = (void *)addr;
                while (at < fsize) {                        /* in pieces of 4 MB: some firmware fails one big read
                                                               (a 16 MB file on an NVMe SSD came back empty) */
                    UINTN piece = fsize - at > (4u << 20) ? (4u << 20) : fsize - at;
                    if (EFI_ERROR(f->Read(f, &piece, (u8 *)buf + at)) || !piece) break;
                    at += piece;
                }
                got = at;
                if (got != fsize) {                         /* not all of it: never as a shorter (empty) file --
                                                               Colibri's own drive driver reads it when it is opened */
                    ((EFI_STATUS (EFIAPI *)(u64, UINTN))bs->FreePages)(addr, pages);
                    f->Close(f);
                    stick_later(child, n, fsize);
                    boot_info.read_later++;
                    continue;
                }
                memset((u8 *)buf + got, 0, pages * 4096 - got);    /* nothing old behind the end */
            }
            f->Close(f);
            memcpy(stick_files[stick_count].path, child, n + 1);
            stick_files[stick_count].data = buf;
            stick_files[stick_count].size = got;
            stick_files[stick_count++].is_dir = 0;
            stick_bytes += got;
        }
    }
}

/* --- Which part we were started from (the installer and saving need to know) -- */
static void boot_part_find(EFI_BOOT_SERVICES *bs, EFI_HANDLE dev) {
    EFI_GUID dp_id = {0x09576E91, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
    EFI_DEVICE_PATH *p;
    boot_info.boot_removable = 1;                          /* not said: treat it like the stick, as before */
    if (EFI_ERROR(((EFI_STATUS (EFIAPI *)(EFI_HANDLE, EFI_GUID *, void **))bs->HandleProtocol)(dev, &dp_id, (void **)&p))) return;
    for (int guard = 0; guard < 64 && !(p->Type == 0x7F && p->SubType == 0xFF) && p->Length >= 4; guard++) {
        u8 *raw = (u8 *)p;
        if (p->Type == 3 && (p->SubType == 0x17 || p->SubType == 0x12)) boot_info.boot_removable = 0;   /* NVMe, SATA */
        if (p->Type == 3 && (p->SubType == 5 || p->SubType == 0x0F)) boot_info.boot_removable = 1;      /* USB */
        if (p->Type == 4 && p->SubType == 1 && p->Length >= 42) {                                       /* the part */
            boot_info.boot_start = *(u64 *)(raw + 8);
            if (raw[41] == 2) memcpy(boot_info.boot_guid, raw + 24, 16);
        }
        p = (EFI_DEVICE_PATH *)(raw + p->Length);
    }
}

/* a whole file from the stick (outside \COLIBRI), at most 64 MB */
static void read_whole(EFI_BOOT_SERVICES *bs, EFI_FILE_PROTOCOL *root, CHAR16 *path, u8 **out, u64 *out_size) {
    EFI_GUID info_id = {0x09576E92, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
    static u8 info[512];
    EFI_FILE_PROTOCOL *f;
    if (EFI_ERROR(root->Open(root, &f, path, 1, 0))) return;
    UINTN isz = sizeof(info);
    if (!EFI_ERROR(f->GetInfo(f, &info_id, &isz, info))) {
        UINTN size = *(u64 *)(info + 8);
        void *buf = 0;
        if (size && size < 64ull * 1024 * 1024 && !EFI_ERROR(bs->AllocatePool(EfiLoaderData, size, &buf)) &&
            !EFI_ERROR(f->Read(f, &size, buf))) {
            *out = buf;
            *out_size = size;
        }
    }
    f->Close(f);
}

/* --- A boot entry for Colibri on the SSD -----------------------------------------
   The installer cannot do it: by then the firmware is gone. So it leaves a note,
   \COLIBRI\SYSTEM\BOOTENTRY.TODO, on the stick: "<part number> <first block>
   <blocks> <GPT id as 32 hex digits> [remove-name]". At the next start from the
   stick this adds "Colibri" to the PC's boot menu (second place: what started
   first before still does), takes the named old entry out (e.g. "ubuntu", whose
   part Colibri now uses), deletes the note and restarts once straight into Colibri. */
static EFI_GUID efi_global = {0x8BE4DF61, 0x93CA, 0x11D2, {0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C}};
static void boot_name(CHAR16 *out, int n) {
    static const char hex[] = "0123456789ABCDEF";
    const char *b = "Boot";
    for (int i = 0; i < 4; i++) out[i] = b[i];
    for (int i = 0; i < 4; i++) out[4 + i] = hex[(n >> (12 - 4 * i)) & 15];
    out[8] = 0;
}
static int same_desc(const CHAR16 *a, const char *b) {     /* case does not matter */
    for (; *a && *b; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return 0;
    }
    return !*a && !*b;
}
static u64 parse_num(const char **s) {
    u64 v = 0;
    while (**s == ' ') (*s)++;
    while (**s >= '0' && **s <= '9') v = v * 10 + (u64)(*(*s)++ - '0');
    return v;
}
static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* the note on the stick: read it into text and delete it (once only, whatever happens next). 0 = there is none */
static int boot_note_take(EFI_FILE_PROTOCOL *root, char *text, u64 max) {
    StickFile *todo = 0;
    for (int i = 0; i < stick_count; i++)
        if (!stick_files[i].is_dir && !strcmp(stick_files[i].path, "/system/bootentry.todo")) todo = &stick_files[i];
    if (!todo || !todo->size || todo->size >= max) return 0;
    memcpy(text, todo->data, todo->size);
    text[todo->size] = 0;
    {   /* the note: once only, whatever happens next */
        CHAR16 p[] = {'C','O','L','I','B','R','I','\\','S','Y','S','T','E','M','\\','B','O','O','T','E','N','T','R','Y','.','T','O','D','O',0};
        EFI_FILE_PROTOCOL *f;
        if (!EFI_ERROR(root->Open(root, &f, p, 3, 0))) f->Delete(f);
        todo->size = 0;
    }
    return 1;
}

/* the note's numbers, GPT id and the name of the entry to take out (remove: 32 chars). -1 = unreadable */
static int boot_note_parse(const char *s, u32 *part, u64 *first, u64 *blocks, u8 *guid, char *remove) {
    *part = (u32)parse_num(&s);
    *first = parse_num(&s);
    *blocks = parse_num(&s);
    while (*s == ' ') s++;
    for (int i = 0; i < 16; i++) {
        int hi = hexval(s[2 * i]), lo = hexval(s[2 * i + 1]);
        if (hi < 0 || lo < 0) { format(boot_info.boot_note, sizeof(boot_info.boot_note), "boot entry note unreadable"); return -1; }
        guid[i] = (u8)(hi << 4 | lo);
    }
    s += 32;
    while (*s == ' ') s++;
    for (int i = 0; i < 31 && s[i] >= ' '; i++) { remove[i] = s[i]; remove[i + 1] = 0; }   /* the rest of the line */
    return 0;
}

/* the entry: active, "Colibri", the part (by its GPT id) + \EFI\BOOT\BOOTX64.EFI. -> its size */
static UINTN boot_option_make(u8 *opt, int size, u32 part, u64 first, u64 blocks, const u8 *guid) {
    static const char file[] = "\\EFI\\BOOT\\BOOTX64.EFI";
    static const char desc[] = "Colibri";
    u8 *o = opt;
    int k = 6, fl = (int)sizeof(file), plen = 42 + 4 + 2 * fl + 4;
    memset(opt, 0, size);
    *(u32 *)o = 1;
    *(u16 *)(o + 4) = (u16)plen;
    for (int i = 0; desc[i]; i++, k += 2) *(u16 *)(o + k) = (u16)desc[i];
    k += 2;
    u8 *hd = o + k;
    hd[0] = 4; hd[1] = 1; *(u16 *)(hd + 2) = 42;
    *(u32 *)(hd + 4) = part; *(u64 *)(hd + 8) = first; *(u64 *)(hd + 16) = blocks;
    memcpy(hd + 24, guid, 16); hd[40] = 2; hd[41] = 2;
    u8 *fp = hd + 42;
    fp[0] = 4; fp[1] = 4; *(u16 *)(fp + 2) = (u16)(4 + 2 * fl);
    for (int i = 0; i < fl; i++) *(u16 *)(fp + 4 + 2 * i) = (u16)file[i];
    u8 *end = fp + 4 + 2 * fl;
    end[0] = 0x7F; end[1] = 0xFF; *(u16 *)(end + 2) = 4;
    return (UINTN)(end + 4 - o);
}

/* the number for the entry: an old "Colibri" entry is reused, the named old one goes (out of order too);
   else a free number. -1 = none */
static int boot_slot_find(EFI_RUNTIME_SERVICES *rt, u16 *order, int *n_order, const char *remove) {
    static u8 old[1024];
    CHAR16 name[9];
    u32 attr;
    int slot = -1, removed = 0;
    for (int i = 0; i < *n_order; i++) {
        UINTN osz = sizeof(old);
        boot_name(name, order[i]);
        if (EFI_ERROR(rt->GetVariable(name, &efi_global, &attr, &osz, old)) || osz < 8) continue;
        const CHAR16 *d = (const CHAR16 *)(old + 6);
        if (same_desc(d, "Colibri")) slot = order[i];
        else if (remove[0] && same_desc(d, remove)) {
            rt->SetVariable(name, &efi_global, 0, 0, 0);
            memmove(order + i, order + i + 1, (u64)(*n_order - i - 1) * 2);
            (*n_order)--; i--; removed++;
        }
    }
    for (int n = 0; slot < 0 && n < 0x100; n++) {               /* a free number */
        UINTN osz = sizeof(old);
        boot_name(name, n);
        if (EFI_ERROR(rt->GetVariable(name, &efi_global, &attr, &osz, old)) && osz <= sizeof(old)) slot = n;
    }
    (void)removed;
    return slot;
}

static void boot_entry_todo(EFI_SYSTEM_TABLE *st, EFI_FILE_PROTOCOL *root) {
    EFI_RUNTIME_SERVICES *rt = st->RuntimeServices;
    static u8 opt[512];
    static u16 order[128];
    CHAR16 name[9];
    char text[160], remove[32] = "";
    u32 attr, part;
    u64 first, blocks;
    u8 guid[16];
    UINTN sz, opt_size;
    int n_order = 0, slot;
    if (!boot_note_take(root, text, sizeof(text))) return;
    if (boot_note_parse(text, &part, &first, &blocks, guid, remove) < 0) return;
    opt_size = boot_option_make(opt, (int)sizeof(opt), part, first, blocks, guid);

    sz = sizeof(order);
    CHAR16 bo[] = {'B','o','o','t','O','r','d','e','r',0};
    if (!EFI_ERROR(rt->GetVariable(bo, &efi_global, &attr, &sz, order))) n_order = (int)(sz / 2);
    slot = boot_slot_find(rt, order, &n_order, remove);
    if (slot < 0) { format(boot_info.boot_note, sizeof(boot_info.boot_note), "no free boot entry number"); return; }
    boot_name(name, slot);
    if (EFI_ERROR(rt->SetVariable(name, &efi_global, 7, opt_size, opt))) {
        format(boot_info.boot_note, sizeof(boot_info.boot_note), "the firmware refused the boot entry");
        return;
    }
    int in_order = 0;
    for (int i = 0; i < n_order; i++) if (order[i] == slot) in_order = 1;
    if (!in_order && n_order < 127) {                          /* second place: the old first stays first */
        int at = n_order ? 1 : 0;
        memmove(order + at + 1, order + at, (u64)(n_order - at) * 2);
        order[at] = (u16)slot;
        n_order++;
    }
    rt->SetVariable(bo, &efi_global, 7, (UINTN)n_order * 2, order);
    {
        CHAR16 bn[] = {'B','o','o','t','N','e','x','t',0};
        u16 next = (u16)slot;
        rt->SetVariable(bn, &efi_global, 7, 2, &next);
    }
    efi_say(st, "Colibri is now in the PC's boot menu. Starting it from the SSD ...\n");
    st->BootServices->Stall(2000000);
    rt->ResetSystem(0, 0, 0, 0);                               /* straight into Colibri on the SSD */
}

static void stick_read(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_GUID image_id = {0x5B1B31A1, 0x9562, 0x11d2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
    EFI_GUID fs_id = {0x964E5B22, 0x6459, 0x11d2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
    EFI_LOADED_IMAGE_PROTOCOL *li;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    EFI_FILE_PROTOCOL *root, *colibri;
    CHAR16 name[] = {'C', 'O', 'L', 'I', 'B', 'R', 'I', 0};
    if (EFI_ERROR(bs->AllocatePool(EfiLoaderData, sizeof(StickFile) * MAX_STICK_FILES, (void **)&stick_files))) return;
    memset(stick_files, 0, sizeof(StickFile) * MAX_STICK_FILES);
    if (EFI_ERROR(((EFI_STATUS (EFIAPI *)(EFI_HANDLE, EFI_GUID *, void **))bs->HandleProtocol)(image, &image_id, (void **)&li))) return;
    if (EFI_ERROR(((EFI_STATUS (EFIAPI *)(EFI_HANDLE, EFI_GUID *, void **))bs->HandleProtocol)(li->DeviceHandle, &fs_id, (void **)&fs))) return;
    if (EFI_ERROR(fs->OpenVolume(fs, &root))) return;
    if (EFI_ERROR(root->Open(root, &colibri, name, 1, 0))) { efi_say(st, "Folder \\COLIBRI is missing on the stick.\n"); return; }
    nv_family_find();
    stick_budget_find(bs);
    stick_read_dir(bs, colibri, "", 0);
    colibri->Close(colibri);
    {   /* the rescue copy and the start program itself (both outside \COLIBRI) */
        CHAR16 rp[] = {'E','F','I','\\','B','O','O','T','\\','R','E','S','C','U','E','.','P','A','K',0};
        CHAR16 lp[] = {'E','F','I','\\','B','O','O','T','\\','B','O','O','T','X','6','4','.','E','F','I',0};
        read_whole(bs, root, rp, &boot_info.rescue, &boot_info.rescue_size);
        read_whole(bs, root, lp, &boot_info.loader, &boot_info.loader_size);
    }
    boot_part_find(bs, li->DeviceHandle);
    if (boot_info.boot_removable) boot_entry_todo(st, root);   /* only the stick carries such a note */
    root->Close(root);
    boot_info.files = stick_files;
    boot_info.file_count = stick_count;
}

static int guid_equal(EFI_GUID *a, EFI_GUID *b) { return memcmp(a, b, sizeof(EFI_GUID)) == 0; }

/* Screen mode. Sharp only at the monitor's own ("native") resolution: the
   firmware often leaves a smaller one (e.g. 1920 x 1080 on a 2560 x 1440
   screen) and the monitor stretches it -- slightly blurry. The monitor
   tells its native size in its EDID; take exactly that mode. Without EDID:
   keep the firmware's mode if it is big enough, else the biggest up to 1920 x 1200. */
typedef struct { u32 size; u8 *edid; } EFI_EDID;
static void gop_choose_mode(EFI_BOOT_SERVICES *bs, EFI_GRAPHICS_OUTPUT_PROTOCOL *gop) {
    EFI_GUID active_id = {0xbd8c1056, 0x9f36, 0x44ec, {0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86}};
    EFI_GUID found_id = {0x1c0c34f6, 0xd380, 0x41fa, {0xa0, 0x49, 0x8a, 0xd0, 0x6c, 0x1a, 0x66, 0xaa}};
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *i;
    EFI_EDID *e = 0;
    UINTN sz;
    u32 m, best = gop->Mode->Mode, nw = 0, nh = 0;
    u64 best_area = 0;
    if ((!EFI_ERROR(bs->LocateProtocol(&active_id, 0, (void **)&e)) && e && e->size >= 128 && e->edid) ||
        (!EFI_ERROR(bs->LocateProtocol(&found_id, 0, (void **)&e)) && e && e->size >= 128 && e->edid)) {
        u8 *d = e->edid + 54;                              /* first detailed timing = native */
        if (d[0] | d[1]) {
            nw = d[2] | (u32)(d[4] & 0xF0) << 4;
            nh = d[5] | (u32)(d[7] & 0xF0) << 4;
        }
    }
    if (nw && nh) {
        for (m = 0; m < gop->Mode->MaxMode; m++) {
            if (EFI_ERROR(gop->QueryMode(gop, m, &sz, &i))) continue;
            if (i->PixelFormat <= 1 && i->HorizontalResolution == nw && i->VerticalResolution == nh) {
                boot_info.native = 1;
                if (m != gop->Mode->Mode) gop->SetMode(gop, m);
                return;
            }
        }
    }
    boot_info.edid_w = nw;
    boot_info.edid_h = nh;
    if (gop->Mode->Info->HorizontalResolution >= 1280) return;   /* no better idea: keep what the firmware chose */
    for (m = 0; m < gop->Mode->MaxMode; m++) {
        if (EFI_ERROR(gop->QueryMode(gop, m, &sz, &i))) continue;
        if (i->PixelFormat > 1 || i->HorizontalResolution > 1920 || i->VerticalResolution > 1200) continue;
        if ((u64)i->HorizontalResolution * i->VerticalResolution > best_area) {
            best_area = (u64)i->HorizontalResolution * i->VerticalResolution;
            best = m;
        }
    }
    if (best != gop->Mode->Mode) gop->SetMode(gop, best);
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_GUID gop_id = {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
    EFI_GUID acpi_id = {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = 0;
    UINTN sz = 0, map_key = 0, desc_size = 0, k;
    u32 version = 0;
    int attempt;

    bs->SetWatchdogTimer(0, 0, 0, 0);
    {   /* 4 pages below 1 MB, taken first: the other cores wake up there (smp.c). Later the files of a big start
           (an SSD with many programs) may fill that memory, and then only one core would work. */
        u64 low = 0x9EFFF;
        if (!EFI_ERROR(((EFI_STATUS (EFIAPI *)(UINTN, UINTN, UINTN, u64 *))bs->AllocatePages)(1, EfiLoaderData, 4, &low)) && low >= 0x8000)
            boot_info.low_pages = low;
    }
    efi_say(st, "Colibri OS " VERSION " is starting ...\n");

    if (EFI_ERROR(bs->LocateProtocol(&gop_id, 0, (void **)&gop)) || !gop) {
        efi_say(st, "No graphics output found. Colibri needs a UEFI display.\n");
        for (;;) bs->Stall(1000000);
    }
    gop_choose_mode(bs, gop);
    boot_info.fb_addr = gop->Mode->FrameBufferBase;
    boot_info.fb_size = gop->Mode->FrameBufferSize;
    boot_info.width = gop->Mode->Info->HorizontalResolution;
    boot_info.height = gop->Mode->Info->VerticalResolution;
    boot_info.pitch = gop->Mode->Info->PixelsPerScanLine;
    boot_info.bgr = gop->Mode->Info->PixelFormat == 1;

    for (k = 0; k < st->NumberOfTableEntries; k++)
        if (guid_equal(&st->ConfigurationTable[k].VendorGuid, &acpi_id))
            boot_info.rsdp = (u64)st->ConfigurationTable[k].VendorTable;

    efi_say(st, "Loading Colibri's files ...\n");        /* (from the stick or the SSD: the same words) */
    stick_read(image, st);

    /* Get the memory map and say goodbye to the firmware. This can fail
       the first time if the map has changed in the meantime --
       then simply get it again. */
    bs->GetMemoryMap(&sz, 0, &map_key, &desc_size, &version);
    sz += 16 * desc_size + 8192;
    if (EFI_ERROR(bs->AllocatePool(EfiLoaderData, sz, (void **)&boot_info.mmap))) {
        efi_say(st, "No memory for the memory map.\n");
        for (;;) bs->Stall(1000000);
    }
    for (attempt = 0; attempt < 8; attempt++) {
        UINTN s = sz;
        if (EFI_ERROR(bs->GetMemoryMap(&s, (EFI_MEMORY_DESCRIPTOR *)boot_info.mmap, &map_key, &desc_size, &version)))
            continue;
        boot_info.mmap_size = s;
        boot_info.desc_size = desc_size;
        if (!EFI_ERROR(bs->ExitBootServices(image, map_key))) break;
    }
    if (attempt == 8) {
        efi_say(st, "The firmware does not let Colibri take over.\n");
        for (;;) bs->Stall(1000000);
    }

    /* From here on there is no firmware any more. */
    cli();
    switch_stack(kernel_main, kernel_stack + sizeof(kernel_stack), &boot_info);
    return 0;
}
