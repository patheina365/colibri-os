/* services -- the services: programs that run for others (kernel/services.c)

     services                     all of them: when they start, whether they run
     sudo services stop NAME      end it now (an "always" one stays ended until "start")
     sudo services start NAME
     sudo services off NAME       never start it again (until "on") -- not for the system's own
     sudo services on NAME */
#include "common.h"
#include <string.h>

static const char *when(const CService *s, char *t, int max) {
    if (s->start == C_SERVICE_ALWAYS) return c_tr("always");
    if (s->start == C_SERVICE_NEEDED) return c_tr("when needed");
    snprintf(t, (size_t)max, c_tr("on connect (%s)"), s->knock);
    return t;
}

int main(int argc, char **argv) {
    static const char *const verbs[] = {"start", "stop", "off", "on"};
    static const int what[] = {C_SERVICES_START, C_SERVICES_STOP, C_SERVICES_OFF, C_SERVICES_ON};
    cmd_start(argc, argv);
    if (argc < 2) {
        CService s;
        int n = c_service_get(0, &s);
        if (n <= 0) { out(COL_TEXT, "%s", c_tr("No services.")); return 0; }
        out(COL_DIM, "%-14s %-10s %-28s %s", c_tr("service"), c_tr("now"), c_tr("starts"), c_tr("from"));
        for (int i = 0; i < n && c_service_get(i, &s) >= 0; i++) {
            char t[140], state[32];
            const char *st = s.state == C_SERVICE_RUNNING ? c_tr("running") : s.state == C_SERVICE_OFF ? c_tr("off")
                           : s.state == C_SERVICE_FAILED ? c_tr("failed") : c_tr("waiting");
            snprintf(state, sizeof(state), "%s", st);
            out(s.state == C_SERVICE_RUNNING ? COL_GREEN : s.state == C_SERVICE_FAILED ? COL_YELLOW : COL_TEXT,
                "%-14s %-10s %-28s %s", s.name, state, when(&s, t, sizeof(t)), s.dir);
        }
        out(COL_DIM, "%s", c_tr("Change it with: sudo services start / stop / off / on NAME"));
        return 0;
    }
    for (int k = 0; k < 4; k++)
        if (argc == 3 && !strcmp(argv[1], verbs[k])) {
            int r = c_service_set(what[k], argv[2]);
            if (r == -C_EPERM) { fail("%s", c_tr("only with sudo: sudo services ...")); return 1; }
            if (r == -C_EACCES) { fail("%s", c_tr("this one is part of the system: it cannot be stopped or switched off")); return 1; }
            if (r == -C_ENOENT) { fail(c_tr("%s: no such service (see: services)"), argv[2]); return 1; }
            if (r < 0) { fail("%s", why(r)); return 1; }
            out(COL_GREEN, "%s: %s", argv[2], c_tr(k == 0 ? "started" : k == 1 ? "stopped" : k == 2 ? "off (it does not start any more)" : "on again"));
            return 0;
        }
    fail("%s", c_tr("usage: services | sudo services start|stop|off|on NAME"));
    return 2;
}
