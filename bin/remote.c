/* remote -- let other computers sign in to this PC (Remote Login), all that Settings can do.

     remote                how it stands: on or off, the line to type there, who may sign in
     sudo remote on        switch it on;   remote off   switch it off (no password needed)
     sudo remote code      a code that lets one new computer in (5 minutes, once)
     remote remove N       computer N of the list may no longer sign in (it is out at once) */
#include "common.h"

#define MANY 64
typedef struct { char key[120], note[120]; } Computer;
static Computer list[MANY];
static char me[40];

/* the computers that may sign in as the one who is signed in here (a line: see C_SSH_LIST_FILE) */
static int computers(void) {
    FILE *f = fopen(C_SSH_LIST_FILE, "r");
    char line[300];
    size_t ml = strlen(me);
    int n = 0;
    if (!f) return 0;
    while (n < MANY && fgets(line, sizeof(line), f)) {
        char *key = line + ml + 1 + C_SSH_TYPE_LEN, *note;
        if (strncmp(line, me, ml) || line[ml] != '\t' || strncmp(line + ml + 1, C_SSH_KEY_TYPE, C_SSH_TYPE_LEN)) continue;
        key[strcspn(key, "\r\n")] = 0;
        if ((note = strchr(key, ' '))) *note++ = 0;
        snprintf(list[n].key, sizeof(list[0].key), "%s", key);
        snprintf(list[n++].note, sizeof(list[0].note), "%s", note ? note : "");
    }
    fclose(f);
    return n;
}

static void line_to_type(char *out, int max) {
    CNetInfo n;
    if (c_net_info(&n) || n.state != 3) snprintf(out, (size_t)max, "(no network right now)");
    else snprintf(out, (size_t)max, strchr(me, ' ') ? "ssh \"%s\"@%s" : "ssh %s@%s", me, c_ip_text(n.ip));
}

static int status(void) {
    CSsh s;
    char t[120], print[80] = "";
    FILE *f;
    int n = computers();
    c_ssh(C_SSH_INFO, &s);
    printf("Other computers may sign in: %s%s%s\n", col(s.on ? C_OK : C_WARN), s.on ? "yes" : "no", col(C_OFF));
    if (!s.on) printf("%sSwitch it on: sudo remote on%s\n", col(C_DIM), col(C_OFF));
    else {
        line_to_type(t, sizeof(t));
        if ((f = fopen(C_SSH_PRINT_FILE, "r"))) { if (fgets(print, sizeof(print), f)) print[strcspn(print, "\r\n")] = 0; fclose(f); }
        printf("There, type:     %s\n", t);
        printf("This PC's key:   %s\n", print[0] ? print : "(being made)");
        if (s.code_seconds > 0) printf("Code:            %.3s %s  (%d:%02d left)\n", s.code, s.code + 3, s.code_seconds / 60, s.code_seconds % 60);
    }
    printf("Computers that may sign in as %s:%s\n", me, n ? "" : " none yet -- sudo remote code adds one");
    for (int i = 0; i < n; i++) printf("  %2d  %s  ...%s\n", i + 1, list[i].note, strlen(list[i].key) > 8 ? list[i].key + strlen(list[i].key) - 8 : list[i].key);
    if (n) printf("%sremote remove 1 takes the first one out.  sudo remote code adds one.%s\n", col(C_DIM), col(C_OFF));
    return 0;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    char t[120];
    CSsh s;
    cmd_start(argc, argv);
    if (c_whoami(me, sizeof(me)) != 0) { fail("nobody is signed in"); return 1; }
    if (!*what || !strcmp(what, "status") || !strcmp(what, "list")) return status();
    if (!strcmp(what, "on") || !strcmp(what, "code")) {
        if (!have_sudo()) { fail("this needs the password -- sudo remote %s", what); return 1; }
        if (!strcmp(what, "on")) {
            if (c_ssh(C_SSH_ON, 0) < 0) { fail("that did not work"); return 1; }
            printf("Switched on. Only computers you add can sign in: sudo remote code\n%sUse it only in networks you trust.%s\n", col(C_DIM), col(C_OFF));
            return 0;
        }
        c_ssh(C_SSH_INFO, &s);
        if (!s.on) { fail("it is off -- first sudo remote on"); return 1; }
        if (c_ssh(C_SSH_NEW_CODE, 0) < 0 || c_ssh(C_SSH_INFO, &s) < 0) { fail("that did not work"); return 1; }
        line_to_type(t, sizeof(t));
        printf("On the other computer, type:  %s\nand this as the password:     %s%.3s %s%s\n", t, col(C_OK), s.code, s.code + 3, col(C_OFF));
        printf("%sGood once, for 5 minutes. Show it only to people you trust.%s\n", col(C_DIM), col(C_OFF));
        return 0;
    }
    if (!strcmp(what, "off")) {
        if (c_ssh(C_SSH_OFF, 0) < 0) { fail("that did not work"); return 1; }
        printf("Switched off. Nobody can sign in from outside.\n");
        return 0;
    }
    if (!strcmp(what, "remove")) {
        int n = computers(), k = argc > 2 ? atoi(argv[2]) : 0;
        if (k < 1 || k > n) { fail(n ? "which one? 1 to %d, see remote" : "no computer may sign in", n); return 1; }
        if (c_ssh_forget(list[k - 1].key) < 0) { fail("that did not work"); return 1; }
        printf("The computer %s may no longer sign in.\n", list[k - 1].note);
        return 0;
    }
    fail("not understood: %s  (remote, sudo remote on, remote off, sudo remote code, remote remove N)", what);
    return 2;
}
