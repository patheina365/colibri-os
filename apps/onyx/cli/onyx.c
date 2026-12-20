/* onyx -- Onyx in the Terminal: the same parts as the window (store, download, game, fabric,
   modrinth, account), only without it.

     onyx                          what there is: instances, accounts
     onyx versions [--snapshots]   Mojang's Minecraft versions
     onyx new NAME VERSION [--fabric]
     onyx play NAME                get it ready (downloads) and start it; its messages come here
     onyx install NAME             only get it ready
     onyx delete NAME
     onyx mods NAME                its mods
     onyx mods NAME search TEXT    Modrinth
     onyx mods NAME add SLUG       install (with what it needs)
     onyx mods NAME update         newer versions of all
     onyx mods NAME on|off|remove FILE
     onyx accounts                 who may play
     onyx login                    Microsoft: a code to type at microsoft.com/link
     onyx offline NAME             an offline name (playing alone, testing)
     onyx use NAME                 who plays
     onyx memory NAME MB           memory for the game
     onyx java NAME "ARGS"         more for Java */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/wait.h>
#include "../onyx.h"

static int fail(const char *what) { fprintf(stderr, "onyx: %s\n", what); return 1; }

static Instance *find(const char *name) {
    for (int i = 0; i < instance_count; i++) if (!strcasecmp(instances[i].name, name)) return &instances[i];
    return 0;
}

static int usage(void) {
    printf("onyx -- Minecraft launcher for Colibri (the window: the app Onyx)\n"
           "  onyx                              instances and accounts\n"
           "  onyx versions [--snapshots]       Minecraft versions\n"
           "  onyx new NAME VERSION [--fabric]  a new instance\n"
           "  onyx play NAME                    get it ready and start it\n"
           "  onyx install NAME                 only get it ready\n"
           "  onyx delete NAME\n"
           "  onyx mods NAME [search TEXT | add SLUG | update | on FILE | off FILE | remove FILE]\n"
           "  onyx accounts | login | offline NAME | use NAME\n"
           "  onyx memory NAME MB | java NAME \"ARGS\"\n");
    return 0;
}

static void overview(void) {
    printf("Instances (%s/instances):\n", ONYX_DIR);
    if (!instance_count) printf("  none yet: onyx new \"My World\" 1.21.11 --fabric\n");
    for (int i = 0; i < instance_count; i++)
        printf("  %-28s Minecraft %-10s %s  %d MB\n", instances[i].name, instances[i].version, instances[i].fabric ? "Fabric " : "vanilla", instances[i].memory_mb);
    printf("Accounts:\n");
    if (!account_count) printf("  none yet: onyx login  or  onyx offline NAME\n");
    for (int i = 0; i < account_count; i++)
        printf("  %s %-16s %s\n", i == account_chosen ? "*" : " ", accounts[i].name, accounts[i].microsoft ? "Microsoft" : "offline");
}

static int versions(int snapshots) {
    char err[300];
    if (game_load_versions(err, sizeof(err)) < 0) return fail(err);
    for (int i = 0, n = 0; i < mc_version_count && n < 60; i++)
        if (!strcmp(mc_versions[i].type, "release") || (snapshots && !strcmp(mc_versions[i].type, "snapshot"))) {
            printf("  %-14s %-9s %s\n", mc_versions[i].id, mc_versions[i].type, mc_versions[i].time);
            n++;
        }
    return 0;
}

/* everything the instance needs, with a progress line */
static int prepare(Instance *in) {
    char err[300] = "";
    int need = game_java_needed(in), last = -1;
    if (need > JAVA_MAJOR) {
        fprintf(stderr, "onyx: Minecraft %s needs Java %d; Colibri has Java %d so far\n", in->version, need, JAVA_MAJOR);
        return 1;
    }
    printf("Getting Minecraft %s ready ...\n", in->version);
    if (game_prepare(in, err, sizeof(err)) < 0) return fail(err);
    while (!dl_pump()) {
        long long t = dl_bytes_total(), d = dl_bytes_done();
        int pct = t ? (int)(d * 100 / t) : 0;
        if (pct != last) { printf("\r  %3d %%  %d of %d files  ", pct, dl_done(), dl_total()); fflush(stdout); last = pct; }
        usleep(10000);
    }
    if (dl_total()) printf("\r  100 %%  %d of %d files  \n", dl_done(), dl_total());
    if (dl_error()[0]) return fail(dl_error());
    printf("Ready.\n");
    return 0;
}

static int play(Instance *in) {
    char err[300] = "", args[400], at[420];
    Account *a = account_count ? &accounts[account_chosen] : 0;
    if (!a) return fail("nobody plays yet: onyx login  or  onyx offline NAME");
    if (prepare(in)) return 1;
    if (a->microsoft && ms_refresh(a, err, sizeof(err)) < 0) return fail(err);
    if (game_write_args(in, a->name, a->uuid, a->token, a->microsoft, args, sizeof(args), err, sizeof(err)) < 0) return fail(err);
    in->played = now_seconds();
    store_save_instance(in);
    printf("Starting Minecraft %s as %s ...\n", in->version, a->name);
    fflush(stdout);
    snprintf(at, sizeof(at), "@%s", args);
    {
        const char *const jargv[] = {"java", at};
        CSpawn s = {JAVA_PATH, jargv, 2, 0, 1, 2, 0, 0, 0};   /* our own input and output: its messages come here */
        int pid = c_spawn_ex(&s), st = 0;
        if (pid < 0) return fail("Java could not be started (is the Java runtime installed?)");
        waitpid(pid, &st, 0);
        printf("The game ended.\n");
        return 0;
    }
}

static int mods(Instance *in, int argc, char **argv) {
    char err[300] = "";
    ModFile *list = calloc(256, sizeof(ModFile));
    int n;
    if (!list) return fail("out of memory");
    if (argc >= 2 && !strcmp(argv[0], "search")) {
        ModHit hits[20];
        n = mods_search(in, argv[1], hits, 20, err, sizeof(err));
        if (n < 0) return fail(err);
        for (int i = 0; i < n; i++) printf("  %-24s %-28s %s\n", hits[i].slug, hits[i].title, hits[i].author);
        if (!n) printf("  nothing for Minecraft %s%s\n", in->version, in->fabric ? " with Fabric" : "");
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[0], "add")) {
        if (mods_install(in, argv[1], err, sizeof(err)) < 0) return fail(err);
        printf("Installed %s (with what it needs).\n", argv[1]);
        return 0;
    }
    if (argc >= 1 && !strcmp(argv[0], "update")) {
        n = mods_update_all(in, err, sizeof(err));
        if (n < 0) return fail(err);
        printf("%d mods updated.\n", n);
        return 0;
    }
    n = mods_list(in, list, 256);
    if (argc >= 2 && (!strcmp(argv[0], "on") || !strcmp(argv[0], "off") || !strcmp(argv[0], "remove"))) {
        for (int i = 0; i < n; i++)
            if (!strcasecmp(list[i].file, argv[1]) || !strcasecmp(list[i].title, argv[1])) {
                if (!strcmp(argv[0], "remove")) return mods_remove(in, &list[i]) < 0 ? fail("could not remove it") : 0;
                if (list[i].enabled != !strcmp(argv[0], "on") && mods_toggle(in, &list[i]) < 0) return fail("could not switch it");
                return 0;
            }
        return fail("no such mod (onyx mods NAME shows them)");
    }
    if (n > 0 && mods_check_updates(in, list, n, err, sizeof(err)) < 0) err[0] = 0;   /* (offline: list them anyway) */
    for (int i = 0; i < n; i++)
        printf("  %s %-30s %-16s %s%s\n", list[i].enabled ? "on " : "off", list[i].title, list[i].version, list[i].file,
               list[i].update ? "   (newer: onyx mods NAME update)" : "");
    if (!n) printf("  no mods yet: onyx mods \"%s\" search sodium\n", in->name);
    return 0;
}

static int login(void) {
    DeviceCode dc;
    char err[300] = "";
    int r;
    if (ms_start(&dc, err, sizeof(err)) < 0) return fail(err);
    printf("1. Open %s (on your phone or in the browser)\n2. Type this code: %s\n3. Sign in there. Waiting ...\n", dc.verify_url, dc.user_code);
    fflush(stdout);
    for (;;) {
        sleep(dc.interval > 0 ? dc.interval : 5);
        r = ms_poll(&dc, err, sizeof(err));
        if (r > 0) { printf("Signed in as %s.\n", accounts[account_chosen].name); return 0; }
        if (r < 0) return fail(err);
    }
}

int main(int argc, char **argv) {
    Instance *in = 0;
    c_fetch_identity(ONYX_AGENT, "application/json, */*", 0);
    store_init();
    accounts_load();
    if (argc < 2) { overview(); return 0; }
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) return usage();
    if (!strcmp(argv[1], "versions")) return versions(argc > 2 && !strcmp(argv[2], "--snapshots"));
    if (!strcmp(argv[1], "accounts")) { overview(); return 0; }
    if (!strcmp(argv[1], "login")) return login();
    if (!strcmp(argv[1], "offline") && argc > 2) {
        if (account_add_offline(argv[2]) < 0) return fail("a name has 3 to 16 letters, digits or _");
        printf("%s plays now (offline).\n", argv[2]);
        return 0;
    }
    if (!strcmp(argv[1], "use") && argc > 2) {
        for (int i = 0; i < account_count; i++)
            if (!strcasecmp(accounts[i].name, argv[2])) { account_chosen = i; accounts_save(); return 0; }
        return fail("no such account (onyx accounts)");
    }
    if (!strcmp(argv[1], "new") && argc > 3) {
        Instance n;
        char err[300];
        memset(&n, 0, sizeof(n));
        snprintf(n.name, sizeof(n.name), "%s", argv[2]);
        snprintf(n.version, sizeof(n.version), "%s", argv[3]);
        n.fabric = argc > 4 && !strcmp(argv[4], "--fabric");
        n.played = now_seconds();
        if (game_load_versions(err, sizeof(err)) < 0) return fail(err);
        {
            int known = 0;
            for (int i = 0; i < mc_version_count; i++) if (!strcmp(mc_versions[i].id, n.version)) known = 1;
            if (!known) return fail("no such Minecraft version (onyx versions)");
        }
        if (store_new_instance(&n) < 0) return fail("the instance could not be made");
        printf("Made \"%s\" (Minecraft %s%s). Start it: onyx play \"%s\"\n", n.name, n.version, n.fabric ? ", Fabric" : "", n.name);
        return 0;
    }
    if (argc < 3) return usage();
    if (!(in = find(argv[2]))) return fail("no such instance (onyx shows them)");
    if (!strcmp(argv[1], "play")) return play(in);
    if (!strcmp(argv[1], "install")) return prepare(in);
    if (!strcmp(argv[1], "mods")) return mods(in, argc - 3, argv + 3);
    if (!strcmp(argv[1], "delete")) {
        for (int i = 0; i < instance_count; i++) if (&instances[i] == in) return store_delete_instance(i) < 0 ? fail("could not delete it") : 0;
    }
    if (!strcmp(argv[1], "memory") && argc > 3) { in->memory_mb = atoi(argv[3]); if (in->memory_mb < 512) in->memory_mb = 512; return store_save_instance(in) < 0; }
    if (!strcmp(argv[1], "java") && argc > 3) { snprintf(in->java_args, sizeof(in->java_args), "%s", argv[3]); return store_save_instance(in) < 0; }
    return usage();
}
