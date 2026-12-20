/* Onyx -- the Fabric mod loader, from Fabric's own service (meta.fabricmc.net):
   which loader fits a Minecraft version, and its profile (main class, libraries, arguments),
   kept as versions/<id>/fabric-<loader>.json next to Mojang's file. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "onyx.h"

#define META "https://meta.fabricmc.net/v2/versions/loader/"

void fabric_queue_libraries(const CJson *profile);     /* game.c */

/* the loaders for this Minecraft version, newest first: the first stable one */
static int newest_loader(const char *mc, char *out, int max, char *err, int errmax) {
    char url[200], why[120];
    size_t n;
    char *text;
    CJson *root;
    snprintf(url, sizeof(url), META "%s", mc);
    if (!(text = fetch_now(url, &n, err, errmax))) return -1;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    out[0] = 0;
    for (int i = 0; root && i < c_json_count(root); i++) {
        const CJson *l = c_json_get(c_json_at(root, i), "loader");
        if (!out[0] || c_json_num(c_json_get(l, "stable"), 0)) {
            snprintf(out, max, "%s", c_json_text(c_json_get(l, "version")));
            if (c_json_num(c_json_get(l, "stable"), 0)) break;
        }
    }
    c_json_free(root);
    if (!out[0]) { snprintf(err, errmax, c_tr("Fabric does not exist for Minecraft %s (yet)"), mc); return -1; }
    return 0;
}

int fabric_supported(const char *mc) {
    char loader[32], err[200];
    return newest_loader(mc, loader, sizeof(loader), err, sizeof(err)) == 0;
}

int fabric_profile(Instance *in, char *err, int max) {
    char path[300], url[300], why[120];
    size_t n;
    char *text;
    CJson *root;
    if (!in->loader[0]) {
        if (newest_loader(in->version, in->loader, sizeof(in->loader), err, max) < 0) return -1;
        store_save_instance(in);
    }
    snprintf(path, sizeof(path), ONYX_DIR "/versions/%s/fabric-%s.json", in->version, in->loader);
    if (!(text = c_file_load(path, 4 << 20, &n, 0))) {
        snprintf(url, sizeof(url), META "%s/%s/profile/json", in->version, in->loader);
        if (!(text = fetch_now(url, &n, err, max))) return -1;
        c_save_file(path, text, n);
    }
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root || !c_json_text(c_json_get(root, "mainClass"))[0]) {
        snprintf(err, max, c_tr("Fabric's file for Minecraft %s is broken"), in->version);
        c_json_free(root);
        return -1;
    }
    fabric_queue_libraries(root);
    c_json_free(root);
    return 0;
}
