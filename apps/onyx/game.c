/* Onyx -- Mojang's game files, as the official version files describe them:
   the version list, the game (client.jar), its libraries (only what Linux on x86-64 needs),
   the assets (sounds, languages, textures) and the command line to start it.

   https://piston-meta.mojang.com/mc/game/version_manifest_v2.json  the list of versions
   versions/<id>/<id>.json  per version: libraries, arguments, main class, assets, Java version */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "onyx.h"

#define MANIFEST_URL "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
#define ASSET_URL "https://resources.download.minecraft.net/"
#define LIBRARIES ONYX_DIR "/libraries"

McVersion *mc_versions;
int mc_version_count;

/* --- The list of versions ------------------------------------------------------------ */
int game_load_versions(char *err, int max) {
    size_t n;
    char why[120], *text = fetch_now(MANIFEST_URL, &n, err, max);
    CJson *root;
    const CJson *list;
    if (text) c_save_file(ONYX_DIR "/versions/version_manifest_v2.json", text, n);      /* for later without internet */
    else if (!(text = c_file_load(ONYX_DIR "/versions/version_manifest_v2.json", 8 << 20, &n, 0))) return -1;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root) { snprintf(err, max, c_tr("Mojang's list of versions is broken: %s"), why); return -1; }
    list = c_json_get(root, "versions");
    free(mc_versions);
    mc_versions = calloc(c_json_count(list) + 1, sizeof(McVersion));
    mc_version_count = 0;
    for (int i = 0; mc_versions && i < c_json_count(list); i++) {
        const CJson *v = c_json_at(list, i);
        McVersion *m = &mc_versions[mc_version_count];
        snprintf(m->id, sizeof(m->id), "%s", c_json_text(c_json_get(v, "id")));
        snprintf(m->type, sizeof(m->type), "%s", c_json_text(c_json_get(v, "type")));
        snprintf(m->url, sizeof(m->url), "%s", c_json_text(c_json_get(v, "url")));
        snprintf(m->sha1, sizeof(m->sha1), "%s", c_json_text(c_json_get(v, "sha1")));
        snprintf(m->time, sizeof(m->time), "%.10s", c_json_text(c_json_get(v, "releaseTime")));
        if (m->id[0] && m->url[0]) mc_version_count++;
    }
    c_json_free(root);
    return mc_versions ? 0 : -1;
}

static const McVersion *find_version(const char *id) {
    for (int i = 0; i < mc_version_count; i++) if (!strcmp(mc_versions[i].id, id)) return &mc_versions[i];
    return 0;
}

/* --- One version's file ------------------------------------------------------------------- */
static CJson *version_json(const char *id, char *err, int max) {
    char path[300], why[120];
    size_t n;
    char *text;
    CJson *root;
    snprintf(path, sizeof(path), ONYX_DIR "/versions/%s/%s.json", id, id);
    text = c_file_load(path, 16 << 20, &n, 0);
    if (!text) {
        const McVersion *v = find_version(id);
        if (!v) { snprintf(err, max, c_tr("Minecraft %s is not in Mojang's list"), id); return 0; }
        if (!(text = fetch_now(v->url, &n, err, max))) return 0;
        if (v->sha1[0] && !c_hash_matches(text, n, v->sha1)) {
            snprintf(err, max, c_tr("The file of Minecraft %s came broken"), id);
            free(text);
            return 0;
        }
        { char dir[300]; c_path_folder(path, dir, sizeof(dir)); store_make_dirs(dir); }
        c_save_file(path, text, n);
    }
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root) snprintf(err, max, c_tr("The file of Minecraft %s is broken: %s"), id, why);
    return root;
}

int game_java_needed(const Instance *in) {
    char err[200];
    CJson *v = version_json(in->version, err, sizeof(err));
    if (!v && !mc_version_count && game_load_versions(err, sizeof(err)) == 0) v = version_json(in->version, err, sizeof(err));   /* (the list was not read yet) */
    int major = (int)c_json_num(c_json_path(v, "javaVersion.majorVersion"), 0);
    c_json_free(v);
    return major;
}

/* The Java this game runs on: the one Mojang names for its version ("java 17"), asked of Colibri
   (c_runtime_find; with ask, c_runtime_need: when it is missing, Colibri offers to download it).
   -> its program in bin; 0 = not there (why says what is missing) */
int game_java(const Instance *in, int ask, char *bin, int max, char *why, int why_max) {
    char need[32], id[64];
    int major = game_java_needed(in);
    if (major > 0) snprintf(need, sizeof(need), "java %d", major); else snprintf(need, sizeof(need), "java");
    if (!(ask ? c_runtime_need(need, id, sizeof(id)) : c_runtime_find(need, 0, id, sizeof(id)))) {
        if (major > 0) snprintf(why, why_max, c_tr("Minecraft %s needs Java %d, which is not installed."), in->version, major);
        else snprintf(why, why_max, "%s", c_tr("Java is not installed."));
        return 0;
    }
    snprintf(bin, max, "/system/runtimes/%s/bin/java", id);
    return 1;
}

/* --- Rules: "only on Linux", "not on macOS", "only with a demo account" ... ------------------------- */
static int rules_allow(const CJson *rules) {
    int allow;
    if (rules->type != C_JSON_LIST) return 1;              /* no rules: always */
    allow = 0;
    for (int i = 0; i < c_json_count(rules); i++) {
        const CJson *r = c_json_at(rules, i), *os = c_json_get(r, "os");
        int fits = 1;
        if (c_json_get(r, "features")->type != C_JSON_NONE) fits = 0;       /* demo, custom size, quick play: none of ours */
        if (os->type == C_JSON_OBJECT) {
            const char *name = c_json_text(c_json_get(os, "name")), *arch = c_json_text(c_json_get(os, "arch"));
            if (name[0] && strcmp(name, "linux")) fits = 0;
            if (arch[0] && strcmp(arch, "x86_64") && strcmp(arch, "amd64")) fits = 0;
        }
        if (fits) allow = !strcmp(c_json_text(c_json_get(r, "action")), "allow");
    }
    return allow;
}

/* "group:artifact:version[:classifier]" -> "group/path/artifact/version/artifact-version[-classifier].jar" */
static int maven_path(const char *name, char *out, int max) {
    char g[160], a[96], v[64], c[64] = "";
    int k = sscanf(name, "%159[^:]:%95[^:]:%63[^:]:%63s", g, a, v, c);
    if (k < 3) return -1;
    for (char *s = g; *s; s++) if (*s == '.') *s = '/';
    if (k == 4) snprintf(out, max, "%s/%s/%s/%s-%s-%s.jar", g, a, v, a, v, c);
    else snprintf(out, max, "%s/%s/%s/%s-%s.jar", g, a, v, a, v);
    return 0;
}

/* "group:artifact" of a library: two of the same (Mojang's and Fabric's asm) -- the newer wins */
static void lib_key(const char *name, char *out, int max) {
    const char *a = strchr(name, ':'), *b = a ? strchr(a + 1, ':') : 0, *c = b ? strchr(b + 1, ':') : 0;
    if (!b) { snprintf(out, max, "%s", name); return; }
    if (c) snprintf(out, max, "%.*s%s", (int)(b - name), name, c);        /* with its classifier (natives ...) */
    else snprintf(out, max, "%.*s", (int)(b - name), name);
}

/* the libraries of a version file (and of Fabric's after it): queue them, list them for the class path */
typedef struct { char key[160], path[300]; } Lib;
static Lib *libs;
static int lib_n, lib_cap;

static void lib_take(const char *name, const char *path) {
    char key[160];
    lib_key(name, key, sizeof(key));
    for (int i = 0; i < lib_n; i++)
        if (!strcmp(libs[i].key, key)) { snprintf(libs[i].path, sizeof(libs[i].path), "%s", path); return; }   /* the later one wins */
    if (lib_n == lib_cap) {
        int cap = lib_cap ? lib_cap * 2 : 128;
        Lib *n = realloc(libs, cap * sizeof(Lib));
        if (!n) return;
        libs = n;
        lib_cap = cap;
    }
    snprintf(libs[lib_n].key, sizeof(libs[lib_n].key), "%s", key);
    snprintf(libs[lib_n].path, sizeof(libs[lib_n].path), "%s", path);
    lib_n++;
}

static void queue_libraries(const CJson *list, int fabric_style) {
    for (int i = 0; i < c_json_count(list); i++) {
        const CJson *l = c_json_at(list, i), *art = c_json_path(l, "downloads.artifact");
        const char *name = c_json_text(c_json_get(l, "name"));
        char rel[300], path[400], url[600];
        if (!rules_allow(c_json_get(l, "rules"))) continue;
        if (art->type == C_JSON_OBJECT) {                   /* Mojang's: everything written out */
            snprintf(rel, sizeof(rel), "%s", c_json_text(c_json_get(art, "path")));
            if (!rel[0] && maven_path(name, rel, sizeof(rel)) < 0) continue;
            snprintf(path, sizeof(path), LIBRARIES "/%s", rel);
            dl_add(c_json_text(c_json_get(art, "url")), path, c_json_text(c_json_get(art, "sha1")),
                   (long long)c_json_num(c_json_get(art, "size"), 0));
            lib_take(name, path);
        } else if (fabric_style || c_json_get(l, "url")->type == C_JSON_TEXT) {   /* Fabric's: a Maven name and a server */
            const char *base = c_json_text(c_json_get(l, "url"));
            if (maven_path(name, rel, sizeof(rel)) < 0) continue;
            snprintf(path, sizeof(path), LIBRARIES "/%s", rel);
            snprintf(url, sizeof(url), "%s%s%s", base[0] ? base : "https://libraries.minecraft.net/",
                     base[0] && base[strlen(base) - 1] != '/' ? "/" : "", rel);
            dl_add(url, path, c_json_text(c_json_get(l, "sha1")), (long long)c_json_num(c_json_get(l, "size"), 0));
            lib_take(name, path);
        }
        {                                                   /* old style natives: a second file for Linux */
            const char *cls = c_json_text(c_json_path(l, "natives.linux"));
            if (cls[0]) {
                const CJson *nat = c_json_get(c_json_path(l, "downloads.classifiers"), cls);
                if (nat->type == C_JSON_OBJECT) {
                    char nm[200];
                    snprintf(path, sizeof(path), LIBRARIES "/%s", c_json_text(c_json_get(nat, "path")));
                    dl_add(c_json_text(c_json_get(nat, "url")), path, c_json_text(c_json_get(nat, "sha1")),
                           (long long)c_json_num(c_json_get(nat, "size"), 0));
                    snprintf(nm, sizeof(nm), "%s:%s", name, cls);
                    lib_take(nm, path);
                }
            }
        }
    }
}

/* the assets: their index now (it says what else to load), the files themselves queued */
static int queue_assets(const CJson *v, char *err, int max) {
    const CJson *ai = c_json_get(v, "assetIndex");
    const char *id = c_json_text(c_json_get(ai, "id"));
    char path[300], why[120];
    size_t n;
    char *text;
    CJson *index;
    const CJson *objects;
    if (!id[0]) return 0;
    snprintf(path, sizeof(path), ONYX_DIR "/assets/indexes/%s.json", id);
    text = c_file_load(path, 32 << 20, &n, 0);
    if (text && !c_hash_matches(text, n, c_json_text(c_json_get(ai, "sha1")))) { free(text); text = 0; }   /* an old one */
    if (!text) {
        if (!(text = fetch_now(c_json_text(c_json_get(ai, "url")), &n, err, max))) return -1;
        if (!c_hash_matches(text, n, c_json_text(c_json_get(ai, "sha1")))) {
            snprintf(err, max, "%s", c_tr("The list of the game's sounds and pictures came broken"));
            free(text);
            return -1;
        }
        c_save_file(path, text, n);
    }
    index = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!index) { snprintf(err, max, "%s", c_tr("The list of the game's sounds and pictures is broken")); return -1; }
    objects = c_json_get(index, "objects");
    for (int i = 0; i < c_json_count(objects); i++) {
        const CJson *o = c_json_at(objects, i);
        const char *hash = c_json_text(c_json_get(o, "hash"));
        char url[200];
        if (strlen(hash) != 40) continue;
        snprintf(path, sizeof(path), ONYX_DIR "/assets/objects/%.2s/%s", hash, hash);
        snprintf(url, sizeof(url), ASSET_URL "%.2s/%s", hash, hash);
        dl_add(url, path, hash, (long long)c_json_num(c_json_get(o, "size"), 0));
        dl_label_last(c_json_key(objects, i));          /* "minecraft/sounds/music/game/aria_math.ogg", not its checksum */
    }
    c_json_free(index);
    return 0;
}

/* queue everything the instance needs (what is there already is left out) */
int game_prepare(Instance *in, char *err, int max) {
    CJson *v;
    char path[300];
    const CJson *client;
    dl_clear();
    lib_n = 0;
    if (!mc_version_count && game_load_versions(err, max) < 0) return -1;
    if (!(v = version_json(in->version, err, max))) return -1;
    client = c_json_path(v, "downloads.client");
    snprintf(path, sizeof(path), ONYX_DIR "/versions/%s/%s.jar", in->version, in->version);
    dl_add(c_json_text(c_json_get(client, "url")), path, c_json_text(c_json_get(client, "sha1")),
           (long long)c_json_num(c_json_get(client, "size"), 0));
    queue_libraries(c_json_get(v, "libraries"), 0);
    if (queue_assets(v, err, max) < 0) { c_json_free(v); return -1; }
    c_json_free(v);
    if (in->fabric) {
        if (fabric_profile(in, err, max) < 0) return -1;
        if (mods_ensure_fabric_api(in, err, max) < 0) return -1;
    }
    return 0;
}

/* Fabric's file (versions/<id>/fabric-<loader>.json) after Mojang's: its libraries queued too */
static CJson *fabric_json(const Instance *in) {
    char path[300], why[120];
    size_t n;
    char *text;
    CJson *root;
    if (!in->fabric || !in->loader[0]) return 0;
    snprintf(path, sizeof(path), ONYX_DIR "/versions/%s/fabric-%s.json", in->version, in->loader);
    if (!(text = c_file_load(path, 4 << 20, &n, 0))) return 0;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    return root;
}

void fabric_queue_libraries(const CJson *profile) { queue_libraries(c_json_get(profile, "libraries"), 1); }

/* --- The command line ---------------------------------------------------------------------------- */
typedef struct { const char *name; const char *value; } Var;

static void substitute(const char *in, const Var *vars, int nv, char *out, int max) {
    int o = 0;
    while (*in && o < max - 1) {
        if (in[0] == '$' && in[1] == '{') {
            const char *e = strchr(in, '}');
            int found = 0;
            if (e) {
                for (int i = 0; i < nv; i++)
                    if ((int)strlen(vars[i].name) == e - in - 2 && !strncmp(in + 2, vars[i].name, e - in - 2)) {
                        o += snprintf(out + o, max - o, "%s", vars[i].value);
                        if (o >= max) o = max - 1;
                        in = e + 1;
                        found = 1;
                        break;
                    }
            }
            if (found) continue;
        }
        out[o++] = *in++;
    }
    out[o] = 0;
}

/* one argument into the Java @file: in quotes, with \ and " escaped */
static void arg_out(CBuf *b, const char *a) {
    c_buf_addc(b, '"');
    for (; *a; a++) {
        if (*a == '\\' || *a == '"') c_buf_addc(b, '\\');
        c_buf_addc(b, *a == '\n' ? ' ' : *a);
    }
    c_buf_adds(b, "\"\n");
}

/* the arguments of a list ("arguments.game" / "arguments.jvm"): plain texts and {rules, value} */
static void args_from(CBuf *b, const CJson *list, const Var *vars, int nv) {
    char *t = malloc(200000);
    if (!t) return;
    for (int i = 0; i < c_json_count(list); i++) {
        const CJson *a = c_json_at(list, i);
        if (a->type == C_JSON_TEXT) { substitute(a->text, vars, nv, t, 200000); arg_out(b, t); continue; }
        if (a->type != C_JSON_OBJECT || !rules_allow(c_json_get(a, "rules"))) continue;
        {
            const CJson *val = c_json_get(a, "value");
            if (val->type == C_JSON_TEXT) { substitute(val->text, vars, nv, t, 200000); arg_out(b, t); }
            for (int k = 0; val->type == C_JSON_LIST && k < c_json_count(val); k++) {
                substitute(c_json_text(c_json_at(val, k)), vars, nv, t, 200000);
                arg_out(b, t);
            }
        }
    }
    free(t);
}

int game_write_args(const Instance *in, const char *player, const char *uuid, const char *token, int microsoft,
                    char *argfile, int max, char *err, int errmax) {
    CJson *v, *fab;
    CBuf cp = {0}, b = {0};
    char dir[300], natives[300], client[300], mem[48], *words;
    const char *main_class;
    int r;
    if (!(v = version_json(in->version, err, errmax))) return -1;
    fab = fabric_json(in);
    if (in->fabric && !fab) { snprintf(err, errmax, "%s", c_tr("Fabric is not installed for this instance yet")); c_json_free(v); return -1; }
    /* the class path: the libraries in order (Fabric's after Mojang's: the same one twice, the later wins), then the game */
    lib_n = 0;
    dl_clear();
    queue_libraries(c_json_get(v, "libraries"), 0);
    if (fab) fabric_queue_libraries(fab);
    dl_clear();                                             /* (only the list of libraries was wanted) */
    snprintf(client, sizeof(client), ONYX_DIR "/versions/%s/%s.jar", in->version, in->version);
    for (int i = 0; i < lib_n; i++) { c_buf_adds(&cp, libs[i].path); c_buf_addc(&cp, ':'); }
    c_buf_adds(&cp, client);
    instance_dir(in, dir, sizeof(dir));
    snprintf(natives, sizeof(natives), ONYX_DIR "/versions/%s/natives", in->version);
    store_make_dirs(natives);
    {
        const char *index = c_json_text(c_json_path(v, "assetIndex.id"));
        Var vars[] = {
            {"auth_player_name", player}, {"version_name", in->version}, {"game_directory", dir},
            {"assets_root", ONYX_DIR "/assets"}, {"game_assets", ONYX_DIR "/assets"}, {"assets_index_name", index},
            {"auth_uuid", uuid}, {"auth_access_token", token}, {"auth_session", token}, {"clientid", ""},
            {"auth_xuid", ""}, {"user_type", microsoft ? "msa" : "legacy"}, {"version_type", c_json_text(c_json_get(v, "type"))},
            {"user_properties", "{}"}, {"natives_directory", natives}, {"launcher_name", "Onyx"},
            {"launcher_version", ONYX_VERSION}, {"classpath", cp.data}, {"classpath_separator", ":"},
            {"library_directory", LIBRARIES}, {"resolution_width", "1280"}, {"resolution_height", "720"},
        };
        int nv = (int)(sizeof(vars) / sizeof(vars[0]));
        snprintf(mem, sizeof(mem), "-Xmx%dM", in->memory_mb > 256 ? in->memory_mb : 2048);
        arg_out(&b, mem);
        arg_out(&b, "-Dos.name=Linux");                    /* (Colibri runs Linux programs: the game's libraries ask for "Linux") */
        if (in->java_args[0]) {                            /* the person's own, split at spaces */
            char own[200];
            snprintf(own, sizeof(own), "%s", in->java_args);
            for (char *a = strtok(own, " "); a; a = strtok(0, " ")) arg_out(&b, a);
        }
        if (c_json_get(v, "arguments")->type == C_JSON_OBJECT) {
            args_from(&b, c_json_path(v, "arguments.jvm"), vars, nv);
            if (fab) args_from(&b, c_json_path(fab, "arguments.jvm"), vars, nv);
        } else {                                            /* old versions: the usual three */
            char t[400];
            snprintf(t, sizeof(t), "-Djava.library.path=%s", natives);
            arg_out(&b, t);
            arg_out(&b, "-cp");
            arg_out(&b, cp.data);
        }
        main_class = c_json_text(c_json_get(fab ? fab : v, "mainClass"));
        if (!main_class[0]) main_class = c_json_text(c_json_get(v, "mainClass"));
        arg_out(&b, main_class);
        if (c_json_get(v, "arguments")->type == C_JSON_OBJECT) {
            args_from(&b, c_json_path(v, "arguments.game"), vars, nv);
            if (fab) args_from(&b, c_json_path(fab, "arguments.game"), vars, nv);
        } else if ((words = strdup(c_json_text(c_json_get(v, "minecraftArguments"))))) {
            char t[1200];
            for (char *w = strtok(words, " "); w; w = strtok(0, " ")) { substitute(w, vars, nv, t, sizeof(t)); arg_out(&b, t); }
            free(words);
        }
    }
    snprintf(argfile, max, "%s/onyx-start.args", dir);
    r = c_save_file(argfile, b.data, b.len);
    if (r < 0) snprintf(err, errmax, "%s", c_tr("The start file could not be written"));
    c_buf_free(&b);
    c_buf_free(&cp);
    c_json_free(v);
    c_json_free(fab);
    return r < 0 ? -1 : 0;
}
