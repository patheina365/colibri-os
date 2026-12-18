/* Colibri SDK -- what kind of file is this? The file reader knows (reader/types.c: the table of all types,
   and what the first bytes of a file say); a program asks it. The table comes once, the first time it is
   needed: then lists and icons can go by the ending of a name without asking again. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include "colibri.h"
#include "filetype.h"
#include "read.h"

typedef struct { CFileType t; const char *ends; } Known;
static Known *known;
static int count, asked;
static char *table;                     /* the strings of known[] point into it */
static const CFileType unknown_data = {"data", C_TYPE_DATA, "File"};
static const CFileType unknown_text = {"text", C_TYPE_TEXT, "Text"};
static const CFileType empty_file = {"empty", C_TYPE_TEXT, "Empty file"};

void file_types_use(const char *text, size_t n) {
    char *t = malloc(n + 1);
    int lines = 0;
    Known *k;
    if (!t) return;
    memcpy(t, text, n);
    t[n] = 0;
    for (size_t i = 0; i < n; i++) lines += t[i] == '\n';
    if (!(k = calloc((size_t)lines + 1, sizeof(Known)))) { free(t); return; }
    free(known); free(table);
    known = k; table = t; count = 0;
    for (char *line = t, *next; line && *line; line = next) {
        char *f[4];
        int nf = 0;
        if ((next = strchr(line, '\n'))) *next++ = 0;
        for (char *p = line; nf < 4; nf++) { f[nf] = p; if (!(p = strchr(p, '\t'))) { nf++; break; } *p++ = 0; }
        if (nf < 4 || !f[0][0] || !f[2][0]) continue;
        known[count].t.id = f[0];
        known[count].t.group = atoi(f[1]);
        if (known[count].t.group < 0 || known[count].t.group > C_TYPE_CODE) known[count].t.group = C_TYPE_DATA;
        known[count].t.name = f[2];
        known[count].ends = f[3];
        count++;
    }
    asked = 1;
}

static void load(void) {
    char *t;
    size_t n;
    if (asked) return;
    asked = 1;
    if ((t = read_common("types", 0, 0, 0, &n, 0, 0))) { file_types_use(t, n); free(t); }
}

const CFileType *file_type_by_id(const char *id) {
    load();
    for (int i = 0; i < count; i++) if (!strcmp(known[i].t.id, id)) return &known[i].t;
    return !strcmp(id, "data") ? &unknown_data : !strcmp(id, "text") ? &unknown_text : !strcmp(id, "empty") ? &empty_file : 0;
}

const CFileType *file_type_by_name(const char *name) {
    const char *base = c_path_name(name), *dot = strrchr(base, '.');
    load();
    for (int pass = 0; pass < 2; pass++)                    /* whole names ("CMakeLists.txt") before endings */
        for (int i = 0; i < count; i++)
            for (const char *e = known[i].ends; *e;) {
                size_t l = strcspn(e, " ");
                if (!pass && *e == '=' && strlen(base) == l - 1 && !strncmp(base, e + 1, l - 1)) return &known[i].t;
                if (pass && *e != '=' && dot && strlen(dot + 1) == l && !strncasecmp(dot + 1, e, l)) return &known[i].t;
                e += l;
                while (*e == ' ') e++;
            }
    return 0;
}

const CFileType *c_file_type_of(const char *name, const void *head, size_t n) {
    char *id = read_common("type", head, n, name, 0, 0, 0);
    const CFileType *t = 0;
    if (id) { id[strcspn(id, "\n")] = 0; t = file_type_by_id(id); free(id); }
    if (!t) t = file_type_by_name(name);                    /* (the reader is not there: the ending at least) */
    return t ? t : &unknown_data;
}

const CFileType *c_file_type(const char *path) {
    unsigned char head[4096];
    int fd = open(path, O_RDONLY);
    long n;
    if (fd < 0) return 0;
    n = (long)read(fd, head, sizeof(head));
    close(fd);
    if (n < 0) return 0;                                    /* a folder */
    return c_file_type_of(path, head, (size_t)n);
}

const CFileType *c_file_type_name(const char *name) {
    const CFileType *t = file_type_by_name(name);
    return t ? t : &unknown_data;
}

int c_file_type_list(int i, const CFileType **t, const char **endings) {
    load();
    if (i < 0 || i >= count) return 0;
    *t = &known[i].t;
    *endings = known[i].ends;
    return 1;
}

int c_is_text(const void *data, size_t n) {
    const unsigned char *d = data;
    size_t odd = 0, high = 0, i;
    if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) return 1;   /* UTF-16 */
    for (i = 0; i < n; i++) {
        if (d[i] == 0) return 0;
        if ((d[i] < 32 && d[i] != '\n' && d[i] != '\r' && d[i] != '\t' && d[i] != '\f' && d[i] != 27) || d[i] == 127) odd++;
        else if (d[i] >= 0x80) {                            /* a whole UTF-8 letter, or (old text) a single byte: a bit odd */
            int more = d[i] >= 0xF0 ? 3 : d[i] >= 0xE0 ? 2 : d[i] >= 0xC2 ? 1 : 0, k = 0;
            while (k < more && i + k + 1 < n && (d[i + k + 1] & 0xC0) == 0x80) k++;
            if (more && (k == more || i + k + 1 >= n)) i += k;
            else if (d[i] >= 0xA0) high++;                  /* a letter of Latin 1 */
            else odd++;
        }
    }
    return odd * 20 <= n && high * 4 <= n;                  /* at most 5 % control characters, 25 % such letters */
}

/* the groups: the name in files (views.txt, opens.txt), and for people */
static const struct { const char *id, *name; } groups[] = {
    {"data", "Other files"}, {"image", "Pictures"}, {"vector", "Drawings"}, {"pdf", "PDF documents"}, {"office", "Office documents"},
    {"colibri", "Colibri documents"}, {"model", "3D models"}, {"table", "Tables"}, {"archive", "Archives"}, {"font", "Fonts"}, {"sound", "Sound"},
    {"film", "Films"}, {"program", "Programs"}, {"markdown", "Markdown"}, {"text", "Text"}, {"code", "Program code"}};
#define GROUPS ((int)(sizeof(groups) / sizeof(groups[0])))
const char *c_type_group(int group) { return groups[group >= 0 && group < GROUPS ? group : 0].id; }
const char *c_type_group_name(int group) { return groups[group >= 0 && group < GROUPS ? group : 0].name; }
