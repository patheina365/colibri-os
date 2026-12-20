/* Onyx -- the Onyx folder: instances (one folder each, its settings in instance.json). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include "onyx.h"

Instance instances[MAX_INSTANCES];
int instance_count;

long long now_seconds(void) { return (long long)time(0); }

int store_make_dirs(const char *path) {
    char p[400];
    struct stat st;
    snprintf(p, sizeof(p), "%s/x", path);                  /* c_make_folders makes the ones before the last part */
    c_make_folders(p);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

/* letters, digits, space, - _ . ( ) stay; anything else becomes _ ; never "." or ".." */
int store_safe_name(const char *in, char *out, int max) {
    int n = 0;
    while (*in == ' ' || *in == '.') in++;
    for (; *in && n < max - 1; in++) {
        unsigned char c = (unsigned char)*in;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' ||
                 c == '-' || c == '_' || c == '.' || c == '(' || c == ')' || c >= 0x80;
        out[n++] = ok ? (char)c : '_';
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '.')) n--;
    out[n] = 0;
    return n ? 0 : -1;
}

void instance_dir(const Instance *in, char *out, int max) { snprintf(out, max, ONYX_DIR "/instances/%s", in->name); }
void instance_mods_dir(const Instance *in, char *out, int max) { snprintf(out, max, ONYX_DIR "/instances/%s/mods", in->name); }

static int load_one(const char *name, Instance *in) {
    char p[300], why[100];
    size_t n;
    char *text;
    CJson *root;
    snprintf(p, sizeof(p), ONYX_DIR "/instances/%s/instance.json", name);
    if (!(text = c_file_load(p, 1 << 20, &n, 0))) return -1;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root) return -1;
    memset(in, 0, sizeof(*in));
    snprintf(in->name, sizeof(in->name), "%s", name);
    snprintf(in->version, sizeof(in->version), "%s", c_json_text(c_json_get(root, "version")));
    in->fabric = (int)c_json_num(c_json_get(root, "fabric"), 0);
    snprintf(in->loader, sizeof(in->loader), "%s", c_json_text(c_json_get(root, "loader")));
    in->memory_mb = (int)c_json_num(c_json_get(root, "memory_mb"), 2048);
    in->played = (long long)c_json_num(c_json_get(root, "played"), 0);
    snprintf(in->java_args, sizeof(in->java_args), "%s", c_json_text(c_json_get(root, "java_args")));
    c_json_free(root);
    return in->version[0] ? 0 : -1;
}

static int by_played(const void *a, const void *b) {
    const Instance *x = a, *y = b;
    if (x->played != y->played) return x->played > y->played ? -1 : 1;     /* the last played first */
    return strcasecmp(x->name, y->name);
}

void store_load_instances(void) {
    DIR *d = opendir(ONYX_DIR "/instances");
    struct dirent *e;
    instance_count = 0;
    if (!d) return;
    while ((e = readdir(d)) && instance_count < MAX_INSTANCES)
        if (e->d_name[0] != '.' && load_one(e->d_name, &instances[instance_count]) == 0) instance_count++;
    closedir(d);
    qsort(instances, instance_count, sizeof(Instance), by_played);
}

void store_init(void) {
    store_make_dirs(ONYX_DIR "/instances");
    store_make_dirs(ONYX_DIR "/versions");
    store_make_dirs(ONYX_DIR "/libraries");
    store_make_dirs(ONYX_DIR "/assets/indexes");
    store_make_dirs(ONYX_DIR "/assets/objects");
    store_load_instances();
}

int store_save_instance(const Instance *in) {
    CBuf b = {0};
    char p[300], num[64];
    int r;
    c_buf_adds(&b, "{\n  \"version\": ");
    c_json_add_text(&b, in->version);
    snprintf(num, sizeof(num), ",\n  \"fabric\": %d,\n  \"loader\": ", in->fabric ? 1 : 0);
    c_buf_adds(&b, num);
    c_json_add_text(&b, in->loader);
    snprintf(num, sizeof(num), ",\n  \"memory_mb\": %d,\n  \"played\": %lld,\n  \"java_args\": ", in->memory_mb, in->played);
    c_buf_adds(&b, num);
    c_json_add_text(&b, in->java_args);
    c_buf_adds(&b, "\n}\n");
    snprintf(p, sizeof(p), ONYX_DIR "/instances/%s/instance.json", in->name);
    r = c_save_file(p, b.data, b.len);
    c_buf_free(&b);
    return r;
}

/* a new instance: its folder under a free name ("Name", "Name 2" ...) with mods/ inside */
int store_new_instance(Instance *in) {
    char base[48], p[300];
    struct stat st;
    if (store_safe_name(in->name, base, sizeof(base)) < 0) snprintf(base, sizeof(base), "Minecraft %s", in->version);
    snprintf(in->name, sizeof(in->name), "%s", base);
    for (int k = 2; k < 100; k++) {
        snprintf(p, sizeof(p), ONYX_DIR "/instances/%s", in->name);
        if (stat(p, &st) != 0) break;
        snprintf(in->name, sizeof(in->name), "%.40s %d", base, k);
    }
    snprintf(p, sizeof(p), ONYX_DIR "/instances/%s/mods", in->name);
    if (store_make_dirs(p) < 0) return -1;
    if (!in->memory_mb) in->memory_mb = 2048;
    return store_save_instance(in);
}

int store_delete_instance(int i) {
    char p[300];
    if (i < 0 || i >= instance_count) return -1;
    instance_dir(&instances[i], p, sizeof(p));
    if (c_remove_all(p) < 0) return -1;
    memmove(&instances[i], &instances[i + 1], (instance_count - i - 1) * sizeof(Instance));
    instance_count--;
    return 0;
}
