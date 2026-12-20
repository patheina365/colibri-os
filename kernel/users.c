/* Colibri OS -- users: several people on one PC.

   Every user has a name, a password (or none), rights and folders of their
   own: /users/<name>/documents, /desktop and /downloads. A program always
   opens "/documents" -- the kernel turns that into the folder of whoever is
   signed in (users_translate), so no app has to know about users.

   Rights (C_RIGHT_...):
     sudo   may use sudo: install and delete apps, change the system, manage
            users. Their password is what sudo, the emergency console and
            the reset ask for.
     login  may sign in (off = the account is switched off, its files stay).
   There is always at least one user with both, so the PC can never be
   locked away from everyone.

   Other users' folders: only with sudo (an administrator may look in).

   Stored in /system/users.key: per user the name, the rights and the
   fingerprint of the password (sudo.c) -- never the password itself.
   Older sticks had one password in /system/sudo.key: it becomes the first
   user, and the files in /documents, /desktop, /downloads move into that
   user's folders. */
#include "kernel.h"

#define MAX_USERS 8

typedef struct {
    char name[32];
    u32 rights;
    u32 has_pw;
    u8 pad[8];
    u8 salt[16], fp[32];
} UserRec;                                  /* 96 bytes each in the file */

static UserRec users[MAX_USERS];
static int user_n;
static int cur_user = -1;                   /* signed in; -1 = no users yet (setup) */
static const char *own_folders[] = {"documents", "desktop", "downloads"};

static int u_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int user_same(const char *a, const char *b) {
    while (*a && u_lower(*a) == u_lower(*b)) { a++; b++; }
    return !*a && !*b;
}

static void users_save(void) {
    if (node_put(USERS_FILE, users, (u64)user_n * sizeof(UserRec)) < 0) return;
    fat_save_background();                      /* accounts: on the stick within seconds -- without stopping the PC
                                                   while a big saving runs (fat_flush would wait for it, lock held) */
}

/* /users/<name>/documents ... exist */
static void make_folders(int i) {
    char p[96];
    if (!node_find("/users")) node_create("/users", 1);
    format(p, sizeof(p), "/users/%s", users[i].name);
    if (!node_find(p)) node_create(p, 1);
    for (int k = 0; k < 3; k++) {
        format(p, sizeof(p), "/users/%s/%s", users[i].name, own_folders[k]);
        if (!node_find(p)) node_create(p, 1);
    }
}

/* What is still in the shared /documents, /desktop, /downloads (from before
   there were users, from the setup, or put there by an update of the stick)
   moves into the signed-in user's folder. When the user has it already: an app
   package from the update replaces the user's older one; anything else stays
   where it is (the user's own file is never overwritten). */
static void move_loose_files(void) {
    char to[192];
    if (cur_user < 0) return;
    for (int k = 0; k < 3; k++) {
        char from[32];
        Node *d, *c, *next;
        format(from, sizeof(from), "/%s", own_folders[k]);
        d = node_find(from);
        for (c = d ? d->child : 0; c; c = next) {
            Node *old;
            next = c->next;
            format(to, sizeof(to), "/users/%s/%s/%s", users[cur_user].name, own_folders[k], c->name);
            if ((old = node_find(to))) {
                if (c->is_dir || old->is_dir || !name_ends_with(c->name, ".colibri")) continue;   /* the user's own: leave both */
                node_delete(old);
            }
            node_rename(c, to);
        }
    }
}

static void set_current(int i) {
    cur_user = i;
    if (i < 0) return;
    prefs_set_int("system.last_user", C_PREF_INT, i);
    prefs_set("system.user_name", C_PREF_TEXT, users[i].name, (int)strlen(users[i].name) + 1);
}

static int add_record(const char *name, u32 rights) {
    if (user_n >= MAX_USERS) return -1;
    memset(&users[user_n], 0, sizeof(UserRec));
    format(users[user_n].name, sizeof(users[user_n].name), "%s", name);
    users[user_n].rights = rights;
    return user_n++;
}

static void first_user_name(char *out, int max) {
    int type;
    if (prefs_get("system.user_name", &type, out, max) < 0 || type != C_PREF_TEXT || !out[0]) format(out, max, "Colibri");
    for (char *c = out; *c; c++) if (*c == '/' || *c == '\\' || *c == ':') *c = '_';   /* a folder name */
}

/* After the setup (or on a stick from before users existed): the first user. */
void users_ensure(void) {
    char name[32];
    Node *old;
    if (user_n || !prefs_get_int("system.setup_done", 0)) return;
    first_user_name(name, sizeof(name));
    add_record(name, C_RIGHT_SUDO | C_RIGHT_LOGIN);
    if ((old = node_find(OLD_KEY_FILE)) && old->size == 48) {      /* the old password stays the same */
        memcpy(users[0].salt, old->data, 16);
        memcpy(users[0].fp, old->data + 16, 32);
        users[0].has_pw = 1;
    }
    if (old) node_delete(old);
    users_save();
    make_folders(0);
    set_current(0);
    move_loose_files();
    klog("Users: first user \"%s\" made", name);
}

void users_init(void) {
    Node *n = node_find(USERS_FILE);
    int last;
    user_n = 0;
    if (n && n->size >= sizeof(UserRec)) {
        user_n = (int)(n->size / sizeof(UserRec));
        if (user_n > MAX_USERS) user_n = MAX_USERS;
        memcpy(users, n->data, (u64)user_n * sizeof(UserRec));
        for (int i = 0; i < user_n; i++) users[i].name[31] = 0;
    }
    if (!user_n) {
        Node *old = node_find(OLD_KEY_FILE);
        if (old && old->size == 48 && !prefs_get_int("system.setup_done", 0)) prefs_set_int("system.setup_done", C_PREF_INT, 1);
        users_ensure();
        if (!user_n) return;
    }
    for (int i = 0; i < user_n; i++) make_folders(i);
    last = (int)prefs_get_int("system.last_user", 0);
    if (last < 0 || last >= user_n || !(users[last].rights & C_RIGHT_LOGIN)) last = 0;
    set_current(last);
    move_loose_files();
    klog("Users: %d, signed in: %s", user_n, users[cur_user].name);
}

int users_count(void) { return user_n; }
int users_current(void) { return cur_user; }
const char *users_name(int i) { return i >= 0 && i < user_n ? users[i].name : "nobody"; }
u32 users_rights(int i) { return i >= 0 && i < user_n ? users[i].rights : 0; }
int users_has_pw(int i) { return i >= 0 && i < user_n && users[i].has_pw; }
int users_find(const char *name) {
    for (int i = 0; i < user_n; i++) if (user_same(users[i].name, name)) return i;
    return -1;
}

/* Is there any password that protects sudo? (no = everything is open, like before a password was set) */
int users_sudo_protected(void) {
    for (int i = 0; i < user_n; i++) if ((users[i].rights & C_RIGHT_SUDO) && users[i].has_pw) return 1;
    return 0;
}

static int pw_matches(int i, const char *pw) {
    u8 fp[32];
    if (!users[i].has_pw) return 0;
    pw_fingerprint(users[i].salt, pw, fp);
    return !memcmp(fp, users[i].fp, 32);
}

/* sudo: the password of the signed-in user, if they may use sudo -- or of
   any other user who may (like an administrator typing theirs) */
int users_sudo_password(const char *pw) {
    if (cur_user >= 0 && (users[cur_user].rights & C_RIGHT_SUDO) && pw_matches(cur_user, pw)) return 1;
    for (int i = 0; i < user_n; i++) if (i != cur_user && (users[i].rights & C_RIGHT_SUDO) && pw_matches(i, pw)) return 1;
    return 0;
}

int users_login_password(int i, const char *pw) {
    if (i < 0 || i >= user_n) return 0;
    if (!users[i].has_pw) return 1;
    return pw_matches(i, pw);
}

static void set_pw(int i, const char *pw) {
    if (!pw || !pw[0]) { users[i].has_pw = 0; memset(users[i].fp, 0, 32); users_save(); return; }
    random_bytes(users[i].salt, 16);
    pw_fingerprint(users[i].salt, pw, users[i].fp);
    users[i].has_pw = 1;
    users_save();
    klog("Users: new password for %s", users[i].name);
}

/* the signed-in user's own password (the setup: the first user is made here) */
void users_set_own_password(const char *pw) {
    if (!user_n) {
        char name[32];
        first_user_name(name, sizeof(name));
        add_record(name, C_RIGHT_SUDO | C_RIGHT_LOGIN);
        make_folders(0);
        set_current(0);
        move_loose_files();          /* what lay in /documents before (e.g. apps put on the stick) is theirs now */
    }
    if (cur_user < 0) set_current(0);
    set_pw(cur_user, pw);
}

static int valid_name(const char *n) {
    int l = (int)strlen(n);
    if (l < 1 || l > 24) return 0;
    for (int i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ' '))
            return 0;
    }
    return n[0] != ' ' && n[l - 1] != ' ';
}

/* how many users may sign in and use sudo -- one of them must always stay */
static int keepers(int leave_out) {
    int k = 0;
    for (int i = 0; i < user_n; i++)
        if (i != leave_out && (users[i].rights & (C_RIGHT_SUDO | C_RIGHT_LOGIN)) == (C_RIGHT_SUDO | C_RIGHT_LOGIN)) k++;
    return k;
}

i64 users_add(const char *name, const char *pw, u32 rights) {
    int i;
    users_ensure();
    if (!valid_name(name)) return -C_EINVAL;
    if (users_find(name) >= 0) return -C_EEXIST;
    if (pw && pw[0] && strlen(pw) < 4) return -C_EINVAL;
    if ((i = add_record(name, rights & (C_RIGHT_SUDO | C_RIGHT_LOGIN))) < 0) return -C_ENOSPC;
    make_folders(i);
    if (pw && pw[0]) set_pw(i, pw);
    else users_save();
    klog("Users: %s added (%s)", name, (rights & C_RIGHT_SUDO) ? "may use sudo" : "no sudo");
    return 0;
}

static void remove_tree(Node *d) {
    while (d->child) {
        Node *c = d->child;
        if (c->is_dir) remove_tree(c);
        if (node_delete(c) < 0) return;
    }
}

i64 users_delete(const char *name, int files_too) {
    int i = users_find(name);
    char p[96];
    if (i < 0) return -C_ENOENT;
    if (i == cur_user) return -C_EBUSY;                         /* not the one who is signed in */
    if (!keepers(i)) return -C_EPERM;                           /* the last one who may sign in and use sudo */
    format(p, sizeof(p), "/users/%s", users[i].name);
    if (files_too) {
        Node *d = node_find(p);
        if (d) { remove_tree(d); node_delete(d); }
    }
    ssh_forget(users[i].name, 0);                              /* (a new user of this name starts without them) */
    format(p, sizeof(p), "settings.open.%08x.", crc32(users[i].name, strlen(users[i].name)));
    prefs_forget(p);                                            /* and without the apps they chose (opens.c) */
    klog("Users: %s deleted%s", users[i].name, files_too ? " with all files" : " (files kept)");
    for (int k = i; k < user_n - 1; k++) users[k] = users[k + 1];
    user_n--;
    if (cur_user > i) cur_user--;
    prefs_set_int("system.last_user", C_PREF_INT, cur_user);
    users_save();
    return 0;
}

i64 users_set_rights(const char *name, u32 rights) {
    int i = users_find(name);
    u32 old;
    if (i < 0) return -C_ENOENT;
    old = users[i].rights;
    users[i].rights = rights & (C_RIGHT_SUDO | C_RIGHT_LOGIN);
    if (!keepers(-1)) { users[i].rights = old; return -C_EPERM; }
    if (i == cur_user && !(users[i].rights & C_RIGHT_LOGIN)) { users[i].rights = old; return -C_EBUSY; }
    users_save();
    klog("Users: rights of %s: sudo %s, sign in %s", users[i].name, (rights & C_RIGHT_SUDO) ? "yes" : "no",
         (rights & C_RIGHT_LOGIN) ? "yes" : "no");
    return 0;
}

i64 users_set_password(const char *name, const char *pw) {
    int i = users_find(name);
    if (i < 0) return -C_ENOENT;
    if (pw && pw[0] && strlen(pw) < 4) return -C_EINVAL;
    if (!(pw && pw[0]) && (users[i].rights & C_RIGHT_SUDO) && keepers(-1) <= 1 && users[i].has_pw) return -C_EPERM;  /* the last protecting one */
    set_pw(i, pw);
    return 0;
}

/* "/documents/x" -> "/users/<signed in>/documents/x" (also /desktop, /downloads) */
void users_translate(char *path, int max) {
    char t[400];
    if (cur_user < 0) return;
    for (int k = 0; k < 3; k++) {
        int l = (int)strlen(own_folders[k]);
        if (path[0] == '/' && !memcmp(path + 1, own_folders[k], l) && (path[l + 1] == 0 || path[l + 1] == '/')) {
            format(t, sizeof(t), "/users/%s%s", users[cur_user].name, path);
            format(path, max, "%s", t);
            return;
        }
    }
}

/* Another user's folder: only with sudo. 1 = not allowed */
int users_denied(const char *path, int sudo) {
    char who[32];
    int n = 0;
    if (sudo || cur_user < 0) return 0;
    if (!(path[0] == '/' && u_lower(path[1]) == 'u' && u_lower(path[2]) == 's' && u_lower(path[3]) == 'e' &&
          u_lower(path[4]) == 'r' && u_lower(path[5]) == 's' && path[6] == '/'))
        return 0;
    path += 7;
    while (path[n] && path[n] != '/' && n < 31) { who[n] = path[n]; n++; }
    who[n] = 0;
    return n && !user_same(who, users[cur_user].name);
}

/* SYS_USERS: the list for the Settings and the commands */
i64 users_list(CUser *out, int max) {
    int n = user_n < max ? user_n : max;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(CUser));
        format(out[i].name, sizeof(out[i].name), "%s", users[i].name);
        out[i].rights = users[i].rights;
        out[i].has_password = (int)users[i].has_pw;
        out[i].current = i == cur_user;
    }
    return user_n;
}

/* Signing in as someone else (lock screen): the programs of the one before
   end (their files stay), the desktop starts again with the new user's things. */
void users_switch(int i) {
    if (i < 0 || i >= user_n || i == cur_user) return;
    klog("Users: %s signs out, %s signs in", users_name(cur_user), users[i].name);
    process_kill_all_programs();
    set_current(i);
    fat_flush();
    run_autostart();
}
