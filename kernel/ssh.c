/* Colibri OS -- signing in from another computer (SSH): the kernel's part.

   The service itself is a program, /system/bin/sshd (bin/sshd.c). Here: it runs while
   the owner has switched it on (setting system.ssh, off from the start), and the
   code that lets a new computer in.

   Nobody signs in with the PC's password from outside: only with a key. A new computer
   shows its key once, together with a code that Settings shows on this PC's screen.
   The code has 6 digits, lasts 5 minutes, works once and is gone after 3 wrong tries. */
#include "kernel.h"

#define SSHD          "/system/bin/sshd"
#define CODE_MS       (5 * 60 * 1000)
#define CODE_TRIES    3

static int ssh_pid, ssh_tries;
static u64 ssh_started, ssh_code_until;
static char ssh_code[8];

static int ssh_on(void) { return prefs_get_int("system.ssh", 0) != 0; }
int ssh_is_service(int pid) { return pid > 0 && pid == ssh_pid; }

static void ssh_code_gone(void) { ssh_code_until = 0; memset(ssh_code, 0, sizeof(ssh_code)); }

/* from the shell keeper, once a second: start it, stop it */
void ssh_service(void) {
    int runs = ssh_pid > 0 && process_path_is(ssh_pid, SSHD), want = ssh_on() && users_current() >= 0;
    if (ssh_code_until && ticks >= ssh_code_until) ssh_code_gone();
    if (runs && !want) { process_kill(ssh_pid, 0); ssh_pid = 0; return; }
    if (runs || !want || ticks - ssh_started < 5000) return;       /* (it keeps ending: not more than every 5 s) */
    ssh_started = ticks;
    ssh_pid = process_start(SSHD);
}

/* Lines out of the list of computers that may sign in: the one with this key, or (key = 0)
   all of this user. sshd ends their open sessions by itself. */
void ssh_forget(const char *user, const char *key) {
    Node *n = node_find(C_SSH_LIST_FILE);
    int ul = (int)strlen(user), kl = key ? (int)strlen(key) : 0, gone = 0;
    u64 k = 0, size;
    u8 *keep;
    if (!n || !n->size) return;
    size = n->size;
    if (!(keep = (u8 *)pages_alloc((size + PAGE_SIZE - 1) / PAGE_SIZE))) return;
    for (u64 i = 0; i < size; ) {
        const char *line = (const char *)n->data + i;
        u64 l = 0;
        int hit;
        while (i + l < size && line[l] != '\n') l++;
        hit = l > (u64)ul && line[ul] == '\t' && !memcmp(line, user, (u64)ul);
        if (hit && key) {                               /* (a line: see C_SSH_LIST_FILE) */
            u64 at = (u64)ul + 1 + C_SSH_TYPE_LEN;
            hit = kl > 0 && at + (u64)kl <= l && !memcmp(line + at, key, (u64)kl) && (at + (u64)kl == l || line[at + (u64)kl] == ' ');
        }
        if (i + l < size) l++;                          /* with its line end */
        if (hit) gone++;
        else { memcpy(keep + k, line, l); k += l; }
        i += l;
    }
    if (gone) { node_put(C_SSH_LIST_FILE, keep, k); klog("SSH: %d computer%s of %s may no longer sign in", gone, gone == 1 ? "" : "s", user); }
    pages_free((u64)keep, (size + PAGE_SIZE - 1) / PAGE_SIZE);
}

/* SYS_SSH (what: C_SSH_... in sdk/abi.h) */
i64 ssh_syscall(int pid, int what, CSsh *out, const char *code, int sudo) {
    switch (what) {
    case C_SSH_INFO:
        memset(out, 0, sizeof(*out));
        out->on = ssh_on();
        out->running = ssh_pid > 0 && process_path_is(ssh_pid, SSHD);
        if (ssh_code_until > ticks) {
            out->code_seconds = (int)((ssh_code_until - ticks + 999) / 1000);
            memcpy(out->code, ssh_code, sizeof(out->code));
        }
        return 0;
    case C_SSH_ON:
        if (!sudo) return -C_EPERM;
        prefs_set_int("system.ssh", C_PREF_BOOL, 1);
        ssh_started = 0;
        klog("SSH: switched on");
        return 0;
    case C_SSH_OFF:                                         /* switching off is always allowed */
        prefs_set_int("system.ssh", C_PREF_BOOL, 0);
        ssh_code_gone();
        klog("SSH: switched off");
        return 0;
    case C_SSH_NEW_CODE: {
        u64 r;
        if (!sudo) return -C_EPERM;
        do r = random_u64(); while (r >= ~0ull - ~0ull % 1000000);     /* every code equally likely */
        format(ssh_code, sizeof(ssh_code), "%06u", (u32)(r % 1000000));
        ssh_code_until = ticks + CODE_MS;
        ssh_tries = CODE_TRIES;
        return 0;
    }
    case C_SSH_FORGET:                                      /* taking a right away is always allowed */
        ssh_forget(users_name(users_current()), code);
        return 0;
    case C_SSH_CHECK_CODE: {                                /* only the service asks */
        int wrong = 0;
        if (!ssh_is_service(pid)) return -C_EPERM;
        if (ssh_code_until <= ticks) return -C_ENOENT;
        for (int i = 0; i < 7; i++) wrong |= code[i] ^ ssh_code[i];
        if (!wrong) { ssh_code_gone(); return 0; }
        if (--ssh_tries <= 0) { ssh_code_gone(); klog("SSH: %d wrong codes -- the code is gone", CODE_TRIES); }
        return -C_EACCES;
    }
    }
    return -C_EINVAL;
}
