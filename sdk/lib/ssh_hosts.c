/* Colibri OS SDK -- the computers a person signs in to with ssh, by name: their
   /documents/.ssh/config, the same file and format as on Linux and the Mac. The ssh command
   and the SSH app both use it from here. Other lines in the file stay as they are. */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

int c_ssh_me(char *out, int max) {
    CNetInfo n;
    char me[40];
    int on = c_net_info(&n) == 0 && n.state == 3;
    if (c_whoami(me, sizeof(me)) != 0) snprintf(me, sizeof(me), "NAME");
    snprintf(out, (size_t)max, strchr(me, ' ') ? "\"%s\"@%s" : "%s@%s", me, on ? c_ip_text(n.ip) : "ADDRESS");
    return on;
}

/* "  HostName 10.0.0.2" -> key, value (in place); 0 = nothing there */
static int parts(char *line, char **key, char **value) {
    char *e;
    line[strcspn(line, "\r\n")] = 0;
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#') return 0;
    *key = line;
    while (*line && !strchr(" \t=", *line)) line++;
    e = line;
    while (*line && strchr(" \t=", *line)) line++;
    *e = 0;
    *value = line;
    e = line + strlen(line);
    while (e > line && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
    return **value != 0;
}

int c_ssh_hosts(CSshHost *list, int max) {
    FILE *f = fopen(C_SSH_HOSTS_FILE, "r");
    char line[300], *k, *v;
    int n = 0, in = 0;                                  /* in: inside the part of list[n - 1] */
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!parts(line, &k, &v)) continue;
        if (!strcasecmp(k, "Host") || !strcasecmp(k, "Match")) {
            in = !strcasecmp(k, "Host") && c_ssh_name_ok(v) && n < max;      /* (patterns like * are not a computer) */
            if (!in) continue;
            memset(&list[n], 0, sizeof(list[n]));
            snprintf(list[n].name, sizeof(list[n].name), "%s", v);
            snprintf(list[n].host, sizeof(list[n].host), "%s", v);
            list[n++].port = 22;
        } else if (!in) continue;
        else if (!strcasecmp(k, "HostName")) snprintf(list[n - 1].host, sizeof(list[0].host), "%s", v);
        else if (!strcasecmp(k, "User")) snprintf(list[n - 1].user, sizeof(list[0].user), "%s", v);
        else if (!strcasecmp(k, "Port") && atoi(v) > 0 && atoi(v) < 65536) list[n - 1].port = atoi(v);
    }
    fclose(f);
    return n;
}

int c_ssh_name_ok(const char *name) {
    if (!*name || *name == '-' || strlen(name) >= sizeof(((CSshHost *)0)->name)) return 0;
    for (; *name; name++)
        if (!((*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') || (*name >= '0' && *name <= '9') || strchr("-_.", *name))) return 0;
    return 1;
}

/* the whole file again, without the part of this name; then the new one at the end (or where the old one was) */
static int rewrite(const char *name, const CSshHost *h) {
    FILE *f = fopen(C_SSH_HOSTS_FILE, "r");
    size_t max, n = 0;
    struct stat st;
    char line[300], copy[300], fresh[400] = "", *out, *k, *v;
    int skip = 0, r;
    max = (f && stat(C_SSH_HOSTS_FILE, &st) == 0 ? (size_t)st.st_size : 0) + sizeof(fresh) + 8;
    if (!(out = malloc(max))) { if (f) fclose(f); return -C_ENOMEM; }
    if (h) snprintf(fresh, sizeof(fresh), "Host %s\n    HostName %s\n    User %s\n    Port %d\n", h->name, h->host, h->user, h->port);
    while (f && fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        snprintf(copy, sizeof(copy), "%s", line);
        if (parts(copy, &k, &v) && (!strcasecmp(k, "Host") || !strcasecmp(k, "Match"))) {
            skip = !strcasecmp(k, "Host") && !strcmp(v, name);
            if (skip && fresh[0]) { n += (size_t)snprintf(out + n, max - n, "%s", fresh); fresh[0] = 0; }
        }
        if (skip || n + l + sizeof(fresh) + 2 > max) continue;
        memcpy(out + n, line, l);
        n += l;
    }
    if (f) fclose(f);
    if (fresh[0]) {
        if (n && out[n - 1] != '\n') out[n++] = '\n';
        n += (size_t)snprintf(out + n, max - n, "%s", fresh);
    }
    mkdir("/documents/.ssh", 0700);
    r = c_save_file(C_SSH_HOSTS_FILE, out, n);
    free(out);
    return r;
}

int c_ssh_host_save(const char *old, const CSshHost *h) {
    if (!c_ssh_name_ok(h->name) || !h->host[0] || !h->user[0] || h->port < 1 || h->port > 65535) return -C_EINVAL;
    if (h->host[0] == '-' || h->host[strcspn(h->host, " \t\r\n#\"=")] || h->user[strcspn(h->user, "\r\n\"")]) return -C_EINVAL;
    if (old && strcmp(old, h->name)) { int r = rewrite(old, 0); if (r < 0) return r; }
    return rewrite(h->name, h);
}
int c_ssh_host_delete(const char *name) { return rewrite(name, 0); }
