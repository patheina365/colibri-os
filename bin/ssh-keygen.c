/* ssh-keygen -- your own SSH key, and fingerprints.

     ssh-keygen                  make your key: /documents/.ssh/id_ed25519 (secret: never give it away)
                                 and id_ed25519.pub (put that line into the other computer's
                                 ~/.ssh/authorized_keys to sign in there without a password)
     ssh-keygen -f               the same, and replace a key you already have
     ssh-keygen -R HOST          forget the key of a computer you signed in to (it was set up again)
     ssh-keygen -l FILE          the fingerprints of the keys in FILE (a .pub, authorized_keys) */
#include "sshproto.h"

#define MINE     SSH_ID
#define MINE_PUB SSH_ID ".pub"

static int fingerprints(const char *path) {
    FILE *f = fopen(path, "r");
    char line[600], fp[64];
    uint8_t k[32];
    int n = 0;
    if (!f) { fail_missing(path); return 1; }
    while (fgets(line, sizeof(line), f)) {
        char *c = strstr(line, C_SSH_KEY_TYPE);
        if (!c || line[0] == '#' || !ssh_parse_pub_line(c, k)) continue;
        ssh_fingerprint(k, fp);
        {   /* the comment: the third word */
            char *sp = strchr(c + 12, ' ');
            char *nl = sp ? strchr(sp, '\n') : 0;
            if (nl) *nl = 0;
            printf("%s %s\n", fp, sp ? sp + 1 : "");
        }
        n++;
    }
    fclose(f);
    if (!n) { fail("%s: no ssh-ed25519 keys in it", path); return 1; }
    return 0;
}

static int forget(const char *host) {
    FILE *f = fopen(SSH_KNOWN, "r");
    char line[600], name[300], *out;
    size_t n = 0, max;
    struct stat st;
    int gone = 0;
    if (!f || stat(SSH_KNOWN, &st) < 0) { if (f) fclose(f); fail("no computer is known yet"); return 1; }
    max = (size_t)st.st_size + 1;
    if (!(out = malloc(max))) { fclose(f); return 1; }
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        if (sscanf(line, "%299s", name) == 1 && !strcmp(name, host)) { gone++; continue; }
        if (n + l < max) { memcpy(out + n, line, l); n += l; }
    }
    fclose(f);
    if (gone && c_save_file(SSH_KNOWN, out, n) != 0) { fail("could not write %s", SSH_KNOWN); gone = 0; }
    else if (!gone) fail("%s is not known", host);
    else printf("%s is forgotten: the next ssh shows its key and asks again.\n", host);
    free(out);
    return !gone;
}

int main(int argc, char **argv) {
    char me[40] = "colibri", comment[80], fp[64], line[200];
    uint8_t pub[32];
    int force = 0;
    cmd_start(argc, argv);
    if (argc >= 3 && !strcmp(argv[1], "-l")) return fingerprints(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "-R")) return forget(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "-f")) force = 1;
    else if (argc >= 2) { fail("not understood: %s  (ssh-keygen, ssh-keygen -f, -l FILE, -R HOST)", argv[1]); return 2; }
    if (exists(MINE) && !force) { fail("you have a key already (%s). To replace it: ssh-keygen -f", MINE); return 1; }
    c_whoami(me, sizeof(me));
    snprintf(comment, sizeof(comment), "%s@colibri", me);
    if (!ssh_make_secret(MINE, MINE_PUB, comment, pub)) { fail("could not write %s", MINE); return 1; }
    ssh_fingerprint(pub, fp);
    ssh_pub_line(pub, comment, line, sizeof(line));
    printf("Your key is made.\n  secret: %s  (never give it away)\n  public: %s\n  fingerprint: %s\n\n", MINE, MINE_PUB, fp);
    printf("To sign in somewhere with it, add this line to that computer's ~/.ssh/authorized_keys:\n%s\n", line);
    return 0;
}
