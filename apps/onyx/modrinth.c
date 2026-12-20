/* Onyx -- mods from Modrinth (api.modrinth.com, its public API): search, install with what a
   mod needs, find newer versions. Only files that fit the instance (its Minecraft version, Fabric)
   are taken, and each is checked against Modrinth's SHA-512 before it goes into mods/.

   Which file is which mod: <instance>/onyx-mods.json (file name -> project, title, version).
   Mods dropped into mods/ by hand show with their file name. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <unistd.h>
#include "onyx.h"

#define API "https://api.modrinth.com/v2"
#define FABRIC_API "P7dR8mSH"                  /* the project "Fabric API" */

/* --- The index of installed mods ------------------------------------------------------------ */
typedef struct { char file[160], project[16], title[80], version[48]; } Known;
static Known known[256];
static int known_n;

static void index_path(const Instance *in, char *out, int max) {
    char d[300];
    instance_dir(in, d, sizeof(d));
    snprintf(out, max, "%s/onyx-mods.json", d);
}

static void index_load(const Instance *in) {
    char p[320], why[100];
    size_t n;
    char *text;
    CJson *root;
    known_n = 0;
    index_path(in, p, sizeof(p));
    if (!(text = c_file_load(p, 1 << 20, &n, 0))) return;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    for (int i = 0; root && i < c_json_count(root) && known_n < 256; i++) {
        const CJson *m = c_json_at(root, i);
        Known *k = &known[known_n++];
        snprintf(k->file, sizeof(k->file), "%s", c_json_key(root, i));
        snprintf(k->project, sizeof(k->project), "%s", c_json_text(c_json_get(m, "project")));
        snprintf(k->title, sizeof(k->title), "%s", c_json_text(c_json_get(m, "title")));
        snprintf(k->version, sizeof(k->version), "%s", c_json_text(c_json_get(m, "version")));
    }
    c_json_free(root);
}

static void index_save(const Instance *in) {
    CBuf b = {0};
    char p[320];
    c_buf_adds(&b, "{\n");
    for (int i = 0; i < known_n; i++) {
        c_buf_adds(&b, "  ");
        c_json_add_text(&b, known[i].file);
        c_buf_adds(&b, ": {\"project\": ");
        c_json_add_text(&b, known[i].project);
        c_buf_adds(&b, ", \"title\": ");
        c_json_add_text(&b, known[i].title);
        c_buf_adds(&b, ", \"version\": ");
        c_json_add_text(&b, known[i].version);
        c_buf_adds(&b, i + 1 < known_n ? "},\n" : "}\n");
    }
    c_buf_adds(&b, "}\n");
    index_path(in, p, sizeof(p));
    c_save_file(p, b.data, b.len);
    c_buf_free(&b);
}

static Known *known_file(const char *file) {
    for (int i = 0; i < known_n; i++) if (!strcmp(known[i].file, file)) return &known[i];
    return 0;
}
static Known *known_project(const char *project) {
    for (int i = 0; i < known_n; i++) if (!strcmp(known[i].project, project)) return &known[i];
    return 0;
}
static void known_forget(const char *file) {
    Known *k = known_file(file);
    if (k) { *k = known[known_n - 1]; known_n--; }
}

/* --- Asking Modrinth --------------------------------------------------------------------------- */
static CJson *ask(const char *url, char *err, int errmax) {
    char why[120];
    size_t n;
    char *text = fetch_now(url, &n, err, errmax);
    CJson *root;
    if (!text) return 0;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root) snprintf(err, errmax, c_tr("Modrinth's answer is broken: %s"), why);
    return root;
}

/* ?a=... with the value escaped */
static void param(CBuf *u, const char *name, const char *value) {
    c_buf_adds(u, strchr(u->data ? u->data : "", '?') ? "&" : "?");
    c_buf_adds(u, name);
    c_buf_addc(u, '=');
    c_url_encode_component(value, u);
}

int mods_search(const Instance *in, const char *query, ModHit *hits, int max, char *err, int errmax) {
    CBuf u = {0};
    char facets[200], lim[8];
    CJson *root;
    const CJson *list;
    int n = 0;
    snprintf(facets, sizeof(facets), "[[\"project_type:mod\"],[\"categories:%s\"],[\"versions:%s\"]]",
             in->fabric ? "fabric" : "minecraft", in->version);
    snprintf(lim, sizeof(lim), "%d", max);
    c_buf_adds(&u, API "/search");
    param(&u, "query", query);
    param(&u, "facets", facets);
    param(&u, "limit", lim);
    if (!query[0]) param(&u, "index", "downloads");         /* nothing typed: the most loved ones */
    root = ask(u.data, err, errmax);
    c_buf_free(&u);
    if (!root) return -1;
    list = c_json_get(root, "hits");
    for (int i = 0; i < c_json_count(list) && n < max; i++) {
        const CJson *h = c_json_at(list, i);
        ModHit *m = &hits[n++];
        memset(m, 0, sizeof(*m));
        snprintf(m->id, sizeof(m->id), "%s", c_json_text(c_json_get(h, "project_id")));
        snprintf(m->slug, sizeof(m->slug), "%s", c_json_text(c_json_get(h, "slug")));
        snprintf(m->title, sizeof(m->title), "%s", c_json_text(c_json_get(h, "title")));
        snprintf(m->author, sizeof(m->author), "%s", c_json_text(c_json_get(h, "author")));
        snprintf(m->description, sizeof(m->description), "%s", c_json_text(c_json_get(h, "description")));
        snprintf(m->icon_url, sizeof(m->icon_url), "%s", c_json_text(c_json_get(h, "icon_url")));
        m->downloads = (long long)c_json_num(c_json_get(h, "downloads"), 0);
    }
    c_json_free(root);
    return n;
}

/* the newest version of a project that fits the instance (a release if there is one) */
static CJson *fitting_versions(const Instance *in, const char *project, char *err, int errmax) {
    CBuf u = {0};
    char loaders[40], games[80];
    CJson *root;
    snprintf(loaders, sizeof(loaders), "[\"%s\"]", in->fabric ? "fabric" : "minecraft");
    snprintf(games, sizeof(games), "[\"%s\"]", in->version);
    c_buf_adds(&u, API "/project/");
    c_url_encode_component(project, &u);
    c_buf_adds(&u, "/version");
    param(&u, "loaders", loaders);
    param(&u, "game_versions", games);
    root = ask(u.data, err, errmax);
    c_buf_free(&u);
    return root;
}

static const CJson *pick(const CJson *versions) {
    for (int i = 0; i < c_json_count(versions); i++)
        if (!strcmp(c_json_text(c_json_get(c_json_at(versions, i), "version_type")), "release")) return c_json_at(versions, i);
    return c_json_at(versions, 0);                       /* (none marked release: the newest) */
}

static const CJson *primary_file(const CJson *version) {
    const CJson *files = c_json_get(version, "files");
    for (int i = 0; i < c_json_count(files); i++)
        if (c_json_num(c_json_get(c_json_at(files, i), "primary"), 0)) return c_json_at(files, i);
    return c_json_at(files, 0);
}

/* the file now, checked (SHA-512), into mods/ */
static int take_file(const Instance *in, const CJson *version, const char *project, const char *title, char *err, int errmax) {
    const CJson *f = primary_file(version);
    const char *name = c_json_text(c_json_get(f, "filename")), *sha = c_json_text(c_json_path(f, "hashes.sha512"));
    char dir[300], path[500];
    size_t n;
    char *data;
    if (!name[0] || strchr(name, '/') || name[0] == '.') { snprintf(err, errmax, "%s", c_tr("Modrinth named no file to load")); return -1; }
    if (!(data = fetch_now(c_json_text(c_json_get(f, "url")), &n, err, errmax))) return -1;
    if (sha[0] && !c_hash_matches(data, n, sha)) {
        snprintf(err, errmax, c_tr("%s came broken (its checksum is wrong)"), name);
        free(data);
        return -1;
    }
    instance_mods_dir(in, dir, sizeof(dir));
    store_make_dirs(dir);
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (c_save_file(path, data, n) < 0) { snprintf(err, errmax, c_tr("%s could not be saved"), name); free(data); return -1; }
    free(data);
    if (!known_file(name) && known_n < 256) {
        Known *k = &known[known_n++];
        snprintf(k->file, sizeof(k->file), "%s", name);
        snprintf(k->project, sizeof(k->project), "%s", project);
        snprintf(k->title, sizeof(k->title), "%s", title);
        snprintf(k->version, sizeof(k->version), "%s", c_json_text(c_json_get(version, "version_number")));
    }
    return 0;
}

static int install(const Instance *in, const char *project, int depth, char *err, int errmax) {
    CJson *versions, *proj;
    const CJson *v, *deps;
    char title[80], id[16], url[200];
    int r = 0;
    if (depth > 6) return 0;
    snprintf(url, sizeof(url), API "/project/%s", project);
    if (!(proj = ask(url, err, errmax))) return -1;
    snprintf(id, sizeof(id), "%s", c_json_text(c_json_get(proj, "id")));
    snprintf(title, sizeof(title), "%s", c_json_text(c_json_get(proj, "title")));
    c_json_free(proj);
    if (known_project(id)) return 0;                     /* there already */
    if (!(versions = fitting_versions(in, id, err, errmax))) return -1;
    v = pick(versions);
    if (v->type != C_JSON_OBJECT) {
        snprintf(err, errmax, c_tr("%s has no version for Minecraft %s with %s"), title, in->version, in->fabric ? "Fabric" : "Minecraft");
        c_json_free(versions);
        return -1;
    }
    if (take_file(in, v, id, title, err, errmax) < 0) { c_json_free(versions); return -1; }
    deps = c_json_get(v, "dependencies");                /* what it needs comes along */
    for (int i = 0; i < c_json_count(deps) && r == 0; i++) {
        const CJson *d = c_json_at(deps, i);
        const char *dp = c_json_text(c_json_get(d, "project_id"));
        if (!strcmp(c_json_text(c_json_get(d, "dependency_type")), "required") && dp[0]) r = install(in, dp, depth + 1, err, errmax);
    }
    c_json_free(versions);
    return r;
}

int mods_install(const Instance *in, const char *project, char *err, int errmax) {
    int r;
    index_load(in);
    r = install(in, project, 0, err, errmax);
    index_save(in);
    return r;
}

int mods_ensure_fabric_api(const Instance *in, char *err, int errmax) {
    index_load(in);
    if (known_project(FABRIC_API)) return 0;
    return mods_install(in, FABRIC_API, err, errmax);
}

/* --- What is in mods/ --------------------------------------------------------------------------- */
static int by_title(const void *a, const void *b) { return strcasecmp(((const ModFile *)a)->title, ((const ModFile *)b)->title); }

int mods_list(const Instance *in, ModFile *list, int max) {
    char dir[300];
    DIR *d;
    struct dirent *e;
    int n = 0;
    index_load(in);
    instance_mods_dir(in, dir, sizeof(dir));
    if (!(d = opendir(dir))) return 0;
    while ((e = readdir(d)) && n < max) {
        size_t l = strlen(e->d_name);
        int on = l > 4 && !strcasecmp(e->d_name + l - 4, ".jar"), off = l > 13 && !strcasecmp(e->d_name + l - 13, ".jar.disabled");
        ModFile *m = &list[n];
        char base[160];
        Known *k;
        if (!on && !off) continue;
        memset(m, 0, sizeof(*m));
        snprintf(m->file, sizeof(m->file), "%s", e->d_name);
        m->enabled = on;
        snprintf(base, sizeof(base), "%.*s", (int)(on ? l : l - 9), e->d_name);       /* the name without ".disabled" */
        if ((k = known_file(base))) {
            snprintf(m->title, sizeof(m->title), "%s", k->title);
            snprintf(m->project, sizeof(m->project), "%s", k->project);
            snprintf(m->version, sizeof(m->version), "%s", k->version);
        } else snprintf(m->title, sizeof(m->title), "%.*s", (int)(on ? l - 4 : l - 13), e->d_name);
        n++;
    }
    closedir(d);
    qsort(list, n, sizeof(ModFile), by_title);
    return n;
}

int mods_toggle(const Instance *in, ModFile *m) {
    char dir[300], from[500], to[500];
    size_t l = strlen(m->file);
    instance_mods_dir(in, dir, sizeof(dir));
    snprintf(from, sizeof(from), "%s/%s", dir, m->file);
    if (m->enabled) snprintf(to, sizeof(to), "%s.disabled", from);
    else snprintf(to, sizeof(to), "%s/%.*s", dir, (int)(l - 9), m->file);
    if (rename(from, to) < 0) return -1;
    snprintf(m->file, sizeof(m->file), "%s", c_path_name(to));
    m->enabled = !m->enabled;
    return 0;
}

int mods_remove(const Instance *in, ModFile *m) {
    char dir[300], p[500], base[160];
    size_t l = strlen(m->file);
    instance_mods_dir(in, dir, sizeof(dir));
    snprintf(p, sizeof(p), "%s/%s", dir, m->file);
    if (unlink(p) < 0) return -1;
    index_load(in);
    snprintf(base, sizeof(base), "%.*s", (int)(m->enabled ? l : l - 9), m->file);
    known_forget(base);
    index_save(in);
    return 0;
}

/* --- Newer versions ------------------------------------------------------------------------------ */
/* the SHA-1 of each mod file -> Modrinth says the newest fitting version of each (one question for all) */
static CJson *newest_for(const Instance *in, ModFile *list, int n, char hashes[][41], char *err, int errmax) {
    char dir[300];
    CBuf body = {0};
    int status = 0, first = 1;
    size_t len;
    char *answer, why[100];
    CJson *root;
    instance_mods_dir(in, dir, sizeof(dir));
    c_buf_adds(&body, "{\"hashes\": [");
    for (int i = 0; i < n; i++) {
        char p[500];
        size_t sz;
        unsigned char h[20];
        char *data;
        snprintf(p, sizeof(p), "%s/%s", dir, list[i].file);
        hashes[i][0] = 0;
        if (!(data = c_file_load(p, 64 << 20, &sz, 0))) continue;
        c_sha1(data, sz, h);
        free(data);
        c_hex(h, 20, hashes[i]);
        if (!first) c_buf_addc(&body, ',');
        c_json_add_text(&body, hashes[i]);
        first = 0;
    }
    c_buf_adds(&body, in->fabric ? "], \"algorithm\": \"sha1\", \"loaders\": [\"fabric\"], \"game_versions\": ["
                                 : "], \"algorithm\": \"sha1\", \"loaders\": [\"minecraft\"], \"game_versions\": [");
    c_json_add_text(&body, in->version);
    c_buf_adds(&body, "]}");
    answer = post_now(API "/version_files/update", body.data, "application/json", 0, &status, &len, err, errmax);
    c_buf_free(&body);
    if (!answer) return 0;
    if (status != 200) { snprintf(err, errmax, c_tr("Modrinth said %d"), status); free(answer); return 0; }
    root = c_json_parse(answer, len, why, sizeof(why));
    free(answer);
    return root;
}

int mods_check_updates(const Instance *in, ModFile *list, int n, char *err, int errmax) {
    char (*hashes)[41] = calloc(n ? n : 1, 41);
    CJson *root;
    int found = 0;
    if (!hashes) return -1;
    root = newest_for(in, list, n, hashes, err, errmax);
    for (int i = 0; root && i < n; i++) {
        const CJson *v = c_json_get(root, hashes[i]);
        const char *sha = c_json_text(c_json_path(primary_file(v), "hashes.sha1"));
        list[i].update = v->type == C_JSON_OBJECT && sha[0] && strcasecmp(sha, hashes[i]);
        found += list[i].update;
    }
    c_json_free(root);
    free(hashes);
    return root ? found : -1;
}

int mods_update_all(const Instance *in, char *err, int errmax) {
    ModFile *list = calloc(256, sizeof(ModFile));
    char (*hashes)[41] = calloc(256, 41);
    CJson *root;
    char dir[300];
    int n, done = 0;
    if (!list || !hashes) { free(list); free(hashes); return -1; }
    n = mods_list(in, list, 256);
    root = newest_for(in, list, n, hashes, err, errmax);
    instance_mods_dir(in, dir, sizeof(dir));
    for (int i = 0; root && i < n; i++) {
        const CJson *v = c_json_get(root, hashes[i]);
        const char *sha = c_json_text(c_json_path(primary_file(v), "hashes.sha1"));
        char old[500], title[80], project[16];
        Known *k;
        if (v->type != C_JSON_OBJECT || !sha[0] || !strcasecmp(sha, hashes[i]) || !list[i].enabled) continue;
        k = known_file(list[i].file);
        snprintf(title, sizeof(title), "%s", k ? k->title : list[i].title);
        snprintf(project, sizeof(project), "%s", c_json_text(c_json_get(v, "project_id")));
        if (take_file(in, v, project, title, err, errmax) < 0) break;
        if (strcmp(c_json_text(c_json_get(primary_file(v), "filename")), list[i].file)) {   /* the old file goes */
            snprintf(old, sizeof(old), "%s/%s", dir, list[i].file);
            unlink(old);
            known_forget(list[i].file);
        }
        done++;
    }
    index_save(in);
    c_json_free(root);
    free(list);
    free(hashes);
    return err[0] ? -1 : done;
}
