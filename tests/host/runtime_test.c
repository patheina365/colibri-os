/* Runtimes by kind and version (sdk/lib/runtime.c): "java 8", "java>=21", which one is found, which
   one would be downloaded -- on a folder made here instead of /system/runtimes.
   clang -I tests/host tests/host/runtime_test.c && /tmp/runtime */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define RUNTIMES "/tmp/colibri-runtime-test/runtimes"
#define RUNTIME_LIST "/tmp/colibri-runtime-test/runtime-list.txt"
#include "colibri.h"
#include "check.h"

/* what runtime.c asks the rest of the SDK */
const char *c_tr(const char *s) { return s; }
int c_app_program(const char *folder, char *out, int max) { (void)folder; (void)out; (void)max; return 0; }
int c_spawn_ex(const CSpawn *s) { (void)s; return -1; }
int c_runtime_version(const char *id, char *out, int max) {
    char p[300];
    FILE *f;
    int n;
    snprintf(p, sizeof(p), RUNTIMES "/%s/version", id);
    if (!(f = fopen(p, "r"))) return -1;
    n = (int)fread(out, 1, max - 1, f);
    fclose(f);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
    out[n] = 0;
    return n;
}
#include "../../sdk/lib/runtime.c"

static void put(const char *id, const char *family, const char *version) {
    char p[300];
    FILE *f;
    snprintf(p, sizeof(p), RUNTIMES "/%s", id);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), RUNTIMES "/%s/version", id);
    f = fopen(p, "w"); fprintf(f, "%s\n", version); fclose(f);
    if (family) { snprintf(p, sizeof(p), RUNTIMES "/%s/family", id); f = fopen(p, "w"); fprintf(f, "%s\n", family); fclose(f); }
}

int main(void) {
    char id[64], v[40], text[64], fam[40];
    long long bytes = 0;
    FILE *f;
    CHECKS_START();
    system("rm -rf /tmp/colibri-runtime-test && mkdir -p " RUNTIMES);
    must("versions by number", c_version_compare("17.0.2", "8.0.514") > 0 && c_version_compare("21.0.13-3", "21.0.13-2") > 0 &&
                               c_version_compare("3.13.1", "3.13.1") == 0 && c_version_compare("8.0.514-1", "25.0.5-2") < 0);
    put("java-8", "java", "8.0.514-1");
    put("java-21", "java", "21.0.13-3");
    put("java", 0, "17.0.1");                               /* an older single "java": its kind from its name */
    put("python", 0, "3.13.18-4");
    must("kind from its file", c_runtime_family("java-21", fam, sizeof(fam)) == 0 && !strcmp(fam, "java"));
    must("kind from its name", c_runtime_family("java", fam, sizeof(fam)) == 0 && !strcmp(fam, "java"));
    must("java 8", c_runtime_find("java 8", 0, id, sizeof(id)) && !strcmp(id, "java-8"));
    must("java 17 (the old one)", c_runtime_find("java 17", 0, id, sizeof(id)) && !strcmp(id, "java"));
    must("java>=17: the newest", c_runtime_find("java>=17", 0, id, sizeof(id)) && !strcmp(id, "java-21"));
    must("java: the newest", c_runtime_find("java", 0, id, sizeof(id)) && !strcmp(id, "java-21"));
    must("java 25: not there", !c_runtime_find("java 25", 0, id, sizeof(id)));
    must("python>=3", c_runtime_find("python>=3", 0, id, sizeof(id)) && !strcmp(id, "python"));
    must("a kind not there", !c_runtime_find("ruby", 0, id, sizeof(id)));
    must("skip: java 8 rests on java-8 alone", !c_runtime_find("java 8", "java-8", 0, 0));
    must("skip: java>=17 has another", c_runtime_find("java>=17", "java-21", id, sizeof(id)) && !strcmp(id, "java"));
    must("broken needs", !c_runtime_find("java>=", 0, id, sizeof(id)) && !c_runtime_find("", 0, id, sizeof(id)));
    f = fopen(RUNTIME_LIST, "w");
    fprintf(f, "# id kind version bytes\nsource https://example.com/dl\njava-17 java 17.0.21-2 100\njava-21 java 21.0.13-3 200\n"
               "java-25 java 25.0.5-2 300\njava-8 java 8.0.514-1 50\n");
    fclose(f);
    must("offer java 25", c_runtime_offer("java 25", id, sizeof(id), v, sizeof(v), &bytes) && !strcmp(id, "java-25") && bytes == 300);
    must("offer java>=9: the oldest new enough", c_runtime_offer("java>=9", id, sizeof(id), v, sizeof(v), &bytes) && !strcmp(id, "java-17"));
    must("offer java: the newest", c_runtime_offer("java", id, sizeof(id), v, sizeof(v), &bytes) && !strcmp(id, "java-25"));
    must("offer java 11: none", !c_runtime_offer("java 11", id, sizeof(id), v, sizeof(v), &bytes));
    must("source", c_runtime_source(text, sizeof(text)) && !strcmp(text, "https://example.com/dl"));
    c_runtime_need_text("java>=21", text, sizeof(text));
    must("text java>=21", !strcmp(text, "Java 21 or newer"));
    c_runtime_need_text("java 8", text, sizeof(text));
    must("text java 8", !strcmp(text, "Java 8"));
    system("rm -rf /tmp/colibri-runtime-test");
    return checks_done();
}
