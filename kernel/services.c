/* Colibri OS -- services: programs that run for others (the desktop, the taskbar, Wayland, Xwayland ...).

   Each package says itself which service it brings: a file "service.txt" in its folder (an app in /apps,
   a runtime in /system/runtimes, a part of the system in /system/core). Nothing about a service is written
   into the kernel or into another program. The file, one "key: value" a line:

     name:    Xwayland                        what the person sees (Settings > Autostart, "services")
     program: usr/bin/Xwayland                in the package's folder (or a full path); none: the app's program
     args:    :0 -rootless -listenfd {fd}     {fd}: the file numbers of the connections (knock), in order
     start:   always                          when it starts:
                always                          at switch-on (after the setup), and again whenever it ends
                needed                          when a program starts whose package needs this one (needs.txt)
                knock /tmp/.X11-unix/X0         when a program connects to this name (the service is given the
                                                connection to take: programs without a package find it too)
     abstract: yes                            (knock) also the name without a file, as X11 programs try first

   A service that keeps crashing (5 times in 30 s) is given up with a message. The person can switch any
   service that is not part of the system itself off and on (Settings, "sudo services off NAME"):
   the setting "service.<name>.off". */

#define MAX_SERVICES 24
enum { SV_ALWAYS = C_SERVICE_ALWAYS, SV_NEEDED = C_SERVICE_NEEDED, SV_KNOCK = C_SERVICE_KNOCK };

typedef struct {
    char name[32], dir[96], program[160], args[160], knock[100];
    int start, abstract, pid, fails, given_up, seen;
    u64 first_fail, last_start;
    Sock *door[2];                      /* knock: where programs connect while it is not running */
} Service;
static Service services[MAX_SERVICES];
static int service_n;
static u64 services_next_scan;

static int sv_core(const Service *s) { return !memcmp(s->dir, "/system/core/", 13); }
static int sv_off(const Service *s) {
    char key[48];
    format(key, sizeof(key), "service.%s.off", s->name);
    return !sv_core(s) && prefs_get_int(key, 0) != 0;
}
static int sv_running(const Service *s) { return s->pid > 0 && process_path_is(s->pid, s->program); }

/* One service.txt: the values, or 0 when it says too little */
static int sv_read(const char *dir, Service *out) {
    char path[160];
    Node *n;
    u64 i = 0;
    format(path, sizeof(path), "%s/service.txt", dir);
    if (!(n = node_find(path)) || n->is_dir) return 0;
    memset(out, 0, sizeof(*out));
    format(out->dir, sizeof(out->dir), "%s", dir);
    out->start = SV_ALWAYS;
    while (i < n->size) {
        char line[200], *v;
        int k = 0;
        while (i < n->size && n->data[i] != '\n' && k < 199) { if (n->data[i] != '\r') line[k++] = (char)n->data[i]; i++; }
        while (i < n->size && n->data[i] != '\n') i++;
        i++;
        line[k] = 0;
        for (v = line; *v && *v != ':'; v++) ;         /* "key: value" */
        if (line[0] == '#' || !*v) continue;
        *v++ = 0;
        while (*v == ' ') v++;
        if (!strcmp(line, "name")) format(out->name, sizeof(out->name), "%s", v);
        else if (!strcmp(line, "program")) {
            if (v[0] == '/') format(out->program, sizeof(out->program), "%s", v);
            else format(out->program, sizeof(out->program), "%s/%s", dir, v);
        } else if (!strcmp(line, "args")) format(out->args, sizeof(out->args), "%s", v);
        else if (!strcmp(line, "abstract")) out->abstract = v[0] == 'y';
        else if (!strcmp(line, "start")) {
            if (!memcmp(v, "needed", 6)) out->start = SV_NEEDED;
            else if (!memcmp(v, "knock ", 6)) { out->start = SV_KNOCK; format(out->knock, sizeof(out->knock), "%s", v + 6); }
            else out->start = SV_ALWAYS;
        }
    }
    if (!out->program[0] && !app_program(dir, out->program, sizeof(out->program))) return 0;
    if (!out->name[0]) {                                /* (the folder's name) */
        const char *b = dir;
        for (const char *c = dir; *c; c++) if (*c == '/') b = c + 1;
        format(out->name, sizeof(out->name), "%s", b);
    }
    return out->start != SV_KNOCK || out->knock[0];
}

/* Which packages bring a service? (again every few seconds: something may have been installed or removed) */
static void services_scan(void) {
    static const char *const places[] = {"/system/core", "/system/runtimes", "/apps"};
    for (int i = 0; i < service_n; i++) services[i].seen = 0;
    for (int p = 0; p < 3; p++) {
        Node *top = node_find(places[p]);
        for (Node *k = top ? top->child : 0; k; k = k->next) {
            char dir[96];
            Service s;
            int at = -1;
            if (!k->is_dir) continue;
            format(dir, sizeof(dir), "%s/%s", places[p], k->name);
            if (!sv_read(dir, &s)) continue;
            for (int i = 0; i < service_n; i++) if (!strcmp(services[i].dir, dir)) at = i;
            if (at < 0) {
                if (service_n >= MAX_SERVICES) continue;
                at = service_n++;
                services[at] = s;
                klog("Services: %s (%s)", s.name, dir);
            } else {                                    /* known: keep what is running, take the new description */
                s.pid = services[at].pid; s.fails = services[at].fails; s.given_up = services[at].given_up;
                s.first_fail = services[at].first_fail; s.last_start = services[at].last_start;
                s.door[0] = services[at].door[0]; s.door[1] = services[at].door[1];
                services[at] = s;
            }
            services[at].seen = 1;
        }
    }
    for (int i = 0; i < service_n; i++)                 /* its package is gone: the service too */
        if (!services[i].seen) {
            Service *s = &services[i];
            if (sv_running(s)) process_kill(s->pid, 0);
            for (int k = 0; k < 2; k++) sock_unref(s->door[k]);
            klog("Services: %s is gone", s->name);
            services[i--] = services[--service_n];
        }
}

/* Start it now, with its arguments; a knock service gets the connections programs knocked at (3, 4 ...) */
static int sv_start(Service *s) {
    char words[160], fd[2][4];
    const char *argv[16];
    int argc = 0, doors = 0;
    StartSetup setup;
    memset(&setup, 0, sizeof(setup));
    for (int k = 0; k < 2; k++) if (s->door[k]) setup.extra[doors++] = s->door[k];
    argv[argc++] = s->program;
    format(words, sizeof(words), "%s", s->args);
    for (char *w = words; *w && argc < 15; ) {
        char *e = w;
        while (*e && *e != ' ') e++;
        if (*e) *e++ = 0;
        if (*w) {
            argv[argc++] = w;
        }
        while (*e == ' ') e++;
        w = e;
    }
    {
        int next = 0;                                   /* {fd} -> 3, 4 ... in order */
        for (int a = 1; a < argc; a++)
            if (!strcmp(argv[a], "{fd}") && next < doors) {
                format(fd[next], sizeof(fd[next]), "%d", 3 + next);
                argv[a] = fd[next];
                next++;
            }
    }
    s->last_start = ticks;
    s->pid = process_start_args(s->program, argc, argv, doors ? &setup : 0);
    klog("Services: %s started (%d)", s->name, s->pid);
    return s->pid;
}

/* A program starts: the services its package needs (needs.txt names runtimes) start first */
void services_needed(const char *program) {
    char dir[160], path[200];
    Node *n;
    int slash = 0, k = 0;
    for (int i = 0; program[i] && i < 159; i++) if (program[i] == '/') slash = i;
    if (!slash) return;
    memcpy(dir, program, (u64)slash);
    dir[slash] = 0;
    format(path, sizeof(path), "%s/needs.txt", dir);
    if (!(n = node_find(path))) return;
    while ((u64)k < n->size) {
        char id[40], rt[96];
        int l = 0;
        while ((u64)k < n->size && n->data[k] != '\n' && n->data[k] != '\r') { if (l < 39 && n->data[k] != ' ') id[l++] = (char)n->data[k]; k++; }
        k++;
        id[l] = 0;
        if (!l) continue;
        format(rt, sizeof(rt), "/system/runtimes/%s", id);
        for (int i = 0; i < service_n; i++)
            if (services[i].start == SV_NEEDED && !strcmp(services[i].dir, rt) && !sv_running(&services[i]) && !sv_off(&services[i]))
                sv_start(&services[i]);
    }
}

/* From the shell keeper, once a second */
/* The packages Colibri brings along (/system/packages; build.py: "preinstalled"): once after switch-on, when
   the setup is done, the installer puts in what is missing or older (only what Colibri signed) -- the only
   time the kernel gives a program the right to write /system without a password */
/* What Colibri brings along (/system/packages: Firefox, Java ...) is put in by the installer, once:
   right when the setup asks for it (now.prepare_go: it shows its waiting picture meanwhile), or 8 s
   after a start of a PC set up already (a newer Colibri may bring newer ones). The installer tells
   how far it is in now.prepare (0..1000) and ends with now.prepare_end. */
void packages_tick(void) {
    static int done, pid;
    static char program[160];
    Node *d;
    if (done) {                                         /* the installer is gone (ended or crashed): nobody waits for ever */
        if (pid > 0 && !process_path_is(pid, program)) { prefs_set_int("now.prepare_end", C_PREF_BOOL, 1); pid = 0; }
        return;
    }
    if (!prefs_get_int("now.prepare_go", 0) && (ticks < 8000 || !prefs_get_int("system.setup_done", 0))) return;
    done = 1;
    if (!(d = node_find("/system/packages")) || !d->is_dir) { prefs_set_int("now.prepare_end", C_PREF_BOOL, 1); return; }
    {
        const char *argv[3] = {"installer", "--system", "/system/packages"};
        if (app_program("/system/core/installer", program, sizeof(program))) pid = process_start_args(program, 3, argv, 0);
        if (pid > 0) process_allow_sudo(pid, 60 * 60 * 1000);
        else prefs_set_int("now.prepare_end", C_PREF_BOOL, 1);
        klog("Packages: checking what Colibri brings along (%d)", pid);
    }
}

void services_tick(void) {
    packages_tick();
    if (ticks >= services_next_scan) { services_scan(); services_next_scan = ticks + 3000; }
    for (int i = 0; i < service_n; i++) {
        Service *s = &services[i];
        int runs = sv_running(s);
        if (sv_off(s)) { if (runs) { process_kill(s->pid, 0); s->pid = 0; } continue; }
        if (s->start == SV_KNOCK) {
            int knocked = 0;
            if (!s->door[0]) {                          /* the doors: made once, kept */
                char abs[101];
                s->door[0] = sock_listen_name(s->knock, (int)strlen(s->knock));
                abs[0] = 0;
                format(abs + 1, sizeof(abs) - 1, "%s", s->knock);
                if (s->abstract) s->door[1] = sock_listen_name(abs, (int)strlen(s->knock) + 1);
            }
            for (int k = 0; k < 2; k++) knocked |= s->door[k] && sock_waiting(s->door[k]);
            if (!runs && knocked && !s->given_up) {
                if (ticks - s->last_start < 2000) continue;     /* (it ended right away: not every second) */
                sv_start(s);
            }
            continue;
        }
        if (s->start != SV_ALWAYS || runs || s->given_up) continue;
        if (s->pid > 0) {                               /* it was running and is gone */
            if (!s->fails || ticks - s->first_fail > 30000) { s->fails = 0; s->first_fail = ticks; }
            if (++s->fails >= 5) {
                char t[96];
                format(t, sizeof(t), tr("%s keeps crashing -- hold F8 for 5 seconds to repair it"), s->name);
                toast(t);
                klog("%s gave up after 5 crashes", s->program);
                s->given_up = 1;
                continue;
            }
            klog("%s ended, starting it again", s->program);
        }
        sv_start(s);
    }
}

/* SYS_SERVICES: the list (for Settings and the command "services"), and switching one off, on, start, stop */
i64 services_syscall(int what, int index, const char *name, CService *out, int sudo) {
    Service *s = 0;
    if (what == C_SERVICES_GET) {
        if (index < 0 || index >= service_n) return -C_ENOENT;
        s = &services[index];
        memset(out, 0, sizeof(*out));
        format(out->name, sizeof(out->name), "%s", s->name);
        format(out->dir, sizeof(out->dir), "%s", s->dir);
        format(out->knock, sizeof(out->knock), "%s", s->knock);
        out->start = s->start;
        out->pid = sv_running(s) ? s->pid : 0;
        out->state = sv_off(s) ? C_SERVICE_OFF : s->given_up ? C_SERVICE_FAILED : out->pid ? C_SERVICE_RUNNING : C_SERVICE_WAITING;
        out->system = sv_core(s);
        return service_n;
    }
    for (int i = 0; i < service_n; i++) if (lower_eq_n(services[i].name, name, 32) && !name[strlen(services[i].name)]) s = &services[i];
    if (!s) return -C_ENOENT;
    if (!sudo) return -C_EPERM;
    if (sv_core(s) && (what == C_SERVICES_OFF || what == C_SERVICES_STOP)) return -C_EACCES;   /* the desktop, the taskbar ... stay */
    switch (what) {
    case C_SERVICES_OFF:
    case C_SERVICES_ON: {
        char key[48];
        format(key, sizeof(key), "service.%s.off", s->name);
        if (what == C_SERVICES_OFF) prefs_set_int(key, C_PREF_BOOL, 1);
        else { prefs_set(key, 0, 0, 0); s->given_up = 0; s->fails = 0; }
        services_tick();
        return 0;
    }
    case C_SERVICES_START:
        if (sv_off(s)) return -C_EPERM;
        s->given_up = 0; s->fails = 0;
        return sv_running(s) ? 0 : sv_start(s) > 0 ? 0 : -C_ENOENT;
    case C_SERVICES_STOP:
        if (sv_running(s)) process_kill(s->pid, 0);
        s->pid = 0;
        if (s->start == SV_ALWAYS) s->given_up = 1;     /* (else it would be started again at once; "start" brings it back) */
        return 0;
    }
    return -C_EINVAL;
}
