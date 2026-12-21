/* Onyx -- Minecraft launcher for Colibri. What the parts share.

   onyx.c      the window: home, instances, mods, accounts, settings, log
   store.c     the Onyx folder, instances (one folder each) and the accounts file
   download.c  many downloads at once, each checked against its checksum
   game.c      Mojang's versions: the game's files, libraries, assets, the command line
   fabric.c    the Fabric mod loader (meta.fabricmc.net)
   modrinth.c  mods: search, install with what they need, updates (api.modrinth.com)
   account.c   Microsoft sign-in with a code (the password never comes here), offline names

   Everything lives in /documents/Onyx (you can see it in Files; mods can be dropped into an
   instance's "mods" folder by hand, too):
     versions/<id>/<id>.json, <id>.jar      the game, as Mojang makes it
     libraries/...                          the Java libraries it needs
     assets/indexes, assets/objects         sounds, languages, textures
     instances/<name>/                      one per instance: its settings (instance.json),
                                            mods/, saves/, config/ ... (the game's own folder)
     accounts.json                          signed-in accounts (tokens, never a password) */
#pragma once
#include <colibri.h>

#define ONYX_DIR "/documents/Onyx"
#define ONYX_VERSION "1.3.1"
#define ONYX_AGENT "Onyx/" ONYX_VERSION " (Colibri OS; Minecraft launcher)"

/* --- Instances --------------------------------------------------------------- */
typedef struct {
    char name[48];                         /* shown name = its folder name */
    char version[48];                      /* Minecraft version, e.g. "1.21.4" */
    int fabric;                            /* 1 = with the Fabric mod loader (+ Fabric API) */
    char loader[32];                       /* Fabric loader version used ("" = not installed yet) */
    int memory_mb;                         /* Java memory for the game */
    long long played;                      /* last start (seconds since 1970), 0 = never */
    char java_args[200];                   /* more for Java, the person's own ("-XX:+UseSerialGC" ...) */
} Instance;

#define MAX_INSTANCES 64
extern Instance instances[MAX_INSTANCES];
extern int instance_count;
void store_init(void);                     /* the folders; reads the instances */
void store_load_instances(void);
int store_save_instance(const Instance *in);
int store_new_instance(Instance *in);      /* makes its folder (a free name); 0 = made */
int store_delete_instance(int i);
void instance_dir(const Instance *in, char *out, int max);
void instance_mods_dir(const Instance *in, char *out, int max);
int store_make_dirs(const char *path);     /* every folder on the way; 0 = there */
int store_safe_name(const char *in, char *out, int max);   /* a name that may be a folder */

/* --- Downloads ------------------------------------------------------------------ */
typedef struct {
    char url[512];
    char path[300];                        /* where it goes */
    char hash[130];                        /* hex: sha1 / sha256 / sha512 (by length), "" = none */
    long long size;                        /* expected bytes (for the progress bar), 0 = unknown */
    char label[80];                        /* what people see while it comes ("" = the file's name) */
} Job;
void dl_clear(void);
void dl_add(const char *url, const char *path, const char *hash, long long size);   /* skipped when the file is there and right */
int dl_pump(void);                         /* go on; 1 = all done (or failed) */
int dl_busy(void);
int dl_total(void);                        /* jobs in this round */
int dl_done(void);
long long dl_bytes_total(void), dl_bytes_done(void);
const char *dl_error(void);                /* "" = fine */
void dl_label_last(const char *label);     /* a readable name for the file just queued (an asset's own name) */
int dl_now(char *out, int max);            /* the biggest file coming right now, how far: 0 = none */
char *fetch_now(const char *url, size_t *n, char *err, int errmax);   /* one small file, waiting (with the window drawn) */
char *post_now(const char *url, const char *body, const char *type, const char *headers, int *status, size_t *n, char *err, int errmax);
extern void (*while_waiting)(void);        /* onyx.c draws the window meanwhile */

/* --- The game ---------------------------------------------------------------------- */
typedef struct { char id[48], type[16], url[300], sha1[48], time[32]; } McVersion;
extern McVersion *mc_versions;
extern int mc_version_count;
int game_load_versions(char *err, int max);                 /* Mojang's list (cached for an hour) */
int game_prepare(Instance *in, char *err, int max);         /* queue every file the instance needs; 0 = ok */
int game_java_needed(const Instance *in);                    /* the Java version the game wants (0 = unknown) */
int game_java(const Instance *in, int ask, char *bin, int max, char *why, int why_max);   /* its Java (asked of Colibri) */
int game_write_args(const Instance *in, const char *player, const char *uuid, const char *token, int microsoft,
                    char *argfile, int max, char *err, int errmax);   /* the command line, as a Java @file */

/* --- Fabric ---------------------------------------------------------------------- */
int fabric_profile(Instance *in, char *err, int max);       /* loader version + its libraries (versions/<id>-fabric.json) */
int fabric_supported(const char *mc_version);               /* 1 = Fabric exists for it (meta) */

/* --- Mods (Modrinth) ---------------------------------------------------------------- */
typedef struct {
    char id[16], slug[64], title[80], author[48], description[200], icon_url[300];
    long long downloads;
} ModHit;
typedef struct {
    char file[160];                        /* in mods/ */
    char title[80], project[16], version[48];
    int enabled;                           /* .jar = on, .jar.disabled = off */
    int update;                            /* 1 = a newer version is there */
} ModFile;
int mods_search(const Instance *in, const char *query, ModHit *hits, int max, char *err, int errmax);
int mods_install(const Instance *in, const char *project, char *err, int errmax);   /* + what it needs */
int mods_list(const Instance *in, ModFile *list, int max);
int mods_check_updates(const Instance *in, ModFile *list, int n, char *err, int errmax);
int mods_update_all(const Instance *in, char *err, int errmax);
int mods_toggle(const Instance *in, ModFile *m);
int mods_remove(const Instance *in, ModFile *m);
int mods_ensure_fabric_api(const Instance *in, char *err, int errmax);

/* --- Accounts -------------------------------------------------------------------------- */
typedef struct {
    int microsoft;                         /* 0 = offline (only for playing alone / testing) */
    char name[32], uuid[40];
    char token[2048];                      /* Minecraft's access token (Microsoft) */
    char refresh[2048];                    /* Microsoft refresh token */
    long long expires;                     /* when the token ends (seconds since 1970) */
} Account;
#define MAX_ACCOUNTS 8
extern Account accounts[MAX_ACCOUNTS];
extern int account_count, account_chosen;
void accounts_load(void);
void accounts_save(void);
int account_add_offline(const char *name);
void account_remove(int i);
/* Microsoft: the person types a code at microsoft.com/link -- this side never sees a password */
typedef struct { char user_code[32], device_code[1024], verify_url[128]; int interval, expires_in; long long started; } DeviceCode;
int ms_client_ready(void);                  /* a client ID is set (an app registered at Microsoft) */
int ms_start(DeviceCode *dc, char *err, int max);
int ms_poll(DeviceCode *dc, char *err, int max);            /* 1 = signed in, 0 = waiting, < 0 = failed */
int ms_refresh(Account *a, char *err, int max);             /* a fresh token before playing */

/* --- Small helpers ------------------------------------------------------------------ */
long long now_seconds(void);
