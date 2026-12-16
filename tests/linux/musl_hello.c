/* A real Linux program (musl libc, loaded by ld-musl): stdio, malloc,
   threads with mutex + condition variable, thread-local variables, files. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t done = PTHREAD_COND_INITIALIZER;
static int finished;
static __thread int mine;

static void *work(void *arg) {
    mine = (int)(long)arg;
    usleep(1000 * (mine % 5));
    pthread_mutex_lock(&lock);
    finished += mine == (int)(long)arg;
    pthread_cond_signal(&done);
    pthread_mutex_unlock(&lock);
    return arg;
}

int main(int argc, char **argv) {
    pthread_t t[16];
    char exe[256] = {0};
    long sum = 0;
    printf("Hello from Linux (musl) on Colibri! argv[0]=%s\n", argv[0]);
    readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    printf("I am %s, pid %d\n", exe, getpid());
    for (long i = 0; i < 16; i++) pthread_create(&t[i], 0, work, (void *)i);
    pthread_mutex_lock(&lock);
    while (finished < 16) pthread_cond_wait(&done, &lock);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < 16; i++) { void *r; pthread_join(t[i], &r); sum += (long)r; }
    printf("16 threads done, sum %ld (want 120)\n", sum);
    char *big = malloc(50 << 20);
    memset(big, 1, 50 << 20);
    printf("malloc 50 MB: %s\n", big[(50 << 20) - 1] == 1 ? "ok" : "FAIL");
    free(big);
    FILE *f = fopen("/documents/musl.txt", "w");
    if (f) { fprintf(f, "written by musl\n"); fclose(f); }
    f = fopen("/documents/musl.txt", "r");
    char line[64] = {0};
    if (f) { fgets(line, sizeof(line), f); fclose(f); }
    printf("file: %s", line[0] ? line : "FAIL\n");
    printf("%s\n", sum == 120 ? "ALL OK" : "FAILED");
    return 0;
}
