// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The program preload_test.sh drives libwocpatch.so's Android Auto cluster
 * map layouts with: it plays aapd against the Cinemo stand-in
 * (aal_cinemo.c) and the glib stand-in (kf_loop.c).
 *
 *   aal dump
 *       prints "core <va> video <va>": its listeners' vtables (slot 0),
 *       from its load address, for the plan's aa-layouts line
 *   aal <run ms> [<at ms>:<step>]...
 *       makes the ICinemoAndroidAuto (CinemoCreateAndroidAuto), hands it
 *       its listeners (SetCallbacks: another, core, video, as aapd's
 *       CinemoAndroidAutoEvents hands its bases at +16 and +48), binds the view
 *       notice socket $WOC_TEST_VIEW, then runs the main loop for <run ms>
 *       with each step at its time: `ready` (the phone sets the cluster
 *       display up), `end` (the session ends), `req=<text>` the file
 *       $WOC_TEST_RUN/aa.request written whole (renamed into place),
 *       `phone=<t b l r t b l r>` the phone taking those margins and
 *       insets on its own, `mkrun` $WOC_TEST_RUN made (and its parents),
 *       `chmodrun` $WOC_TEST_RUN made writable (0775), `sib` 20 files
 *       made beside $WOC_TEST_RUN, `cpu` the CPU time of its threads but
 *       the main one taken (printed last as "cpu <clock ticks>"). Steps
 *       joined by `;` run in that order at one time. With WOC_TEST_NO_LOOP set, no
 *       main loop runs: the steps run at their times from main, which
 *       sleeps in between (aapd with no glib main loop iterated).
 *
 * It prints the Cinemo stand-in's log (each setter's call), then
 * "notice <text>" for each view notice, "listener end <n> ready <n> ui <n>"
 * (aapd's own handlers' calls, which must all still run), "inside <n>"
 * (setters called from inside a listener) and "releases <n>". The margins
 * and insets the session starts at are WOC_TEST_REG ("t b l r t b l r"). */
#define _GNU_SOURCE
#include <link.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "rtti.h"

int CinemoCreateAndroidAuto(void **out);
void test_aal_registered(const uint32_t m[4], const uint32_t c[4]);
void test_aal_ready(void);
void test_aal_phone(const uint32_t m[4], const uint32_t c[4]);
void test_aal_end(void);
const char *test_aal_log(int *in, int *rel);
unsigned g_timeout_add(unsigned ms, int (*func)(void *), void *data);
void test_loop_run(long ms);

static int ends, readies, uis;

/* aapd's CinemoAndroidAutoEvents: its own vtable at +0, the core listener
 * at +16, the video listener at +48 (its bases' vtables, offset-to-top -16
 * and -48), each thunk adjusting this as g++'s do. */
static const struct ti_class events_ti = { TI_CLASS, "N4aapd5utils6cinemo23CinemoAndroidAutoEventsE" };
struct events { void *vt0; void *pad; void *core_vt; void *pad2[3]; void *video_vt; void *pad3[4]; };

static long none(void) { return 0; }
static int on_end(void *self, int reason) { (void)self; (void)reason; __atomic_fetch_add(&ends, 1, __ATOMIC_ACQ_REL); return 0; }
static int on_ready(void *self, uint32_t d) { (void)self; (void)d; __atomic_fetch_add(&readies, 1, __ATOMIC_ACQ_REL); return 0; }
static int on_ui(void *self, uint32_t d, int hm, const void *m, int hc, const void *c, int hs, const void *s, int ht, int theme) {
    (void)self; (void)d; (void)hm; (void)m; (void)hc; (void)c; (void)hs; (void)s; (void)ht; (void)theme;
    __atomic_fetch_add(&uis, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static void *const core_vt[2 + 8] = { (void *)-16, (void *)&events_ti, (void *)none, (void *)none, (void *)none, (void *)none, (void *)none,
                                      (void *)on_end, (void *)none, (void *)none };
static void *const video_vt[2 + 6] = { (void *)-48, (void *)&events_ti, (void *)none, (void *)none, (void *)none, (void *)none,
                                       (void *)on_ready, (void *)on_ui };
static void *const own_vt[2 + 2] = { (void *)0, (void *)&events_ti, (void *)none, (void *)none };

static uintptr_t base;
static int first(struct dl_phdr_info *info, size_t size, void *data) { (void)size; (void)data; base = info->dlpi_addr; return 1; }

struct step { char text[128]; };
static const char *run_dir;
static long cpu_ticks = -1;

/* utime + stime of every thread but the main one, in clock ticks */
static long threads_cpu(void) {
    long all = 0;
    DIR *d = opendir("/proc/self/task");
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.' || atol(e->d_name) == (long)getpid()) continue;
        char path[300], b[1024];
        snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
        if (f) fclose(f);
        b[n] = 0;
        char *c = strrchr(b, ')');
        long ut, st;
        /* after the name: state, then fields 4..13, then utime and stime */
        if (c && sscanf(c + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %ld %ld", &ut, &st) == 2) all += ut + st;
    }
    if (d) closedir(d);
    return all;
}

static int run_one(const struct step *s);
static int run_step(void *data) {
    const struct step *all = data;
    struct step one;
    for (const char *p = all->text, *e; *p; p = *e ? e + 1 : e) {
        e = strchr(p, ';');
        if (!e) e = p + strlen(p);
        snprintf(one.text, sizeof one.text, "%.*s", (int)(e - p), p);
        run_one(&one);
    }
    return 0;
}
static int run_one(const struct step *s) {
    if (strcmp(s->text, "ready") == 0) test_aal_ready();
    else if (strcmp(s->text, "end") == 0) test_aal_end();
    else if (strcmp(s->text, "mkrun") == 0) {   /* with its parents */
        char p[512];
        snprintf(p, sizeof p, "%s", run_dir);
        for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
        mkdir(p, 0755);
    }
    else if (strcmp(s->text, "chmodrun") == 0) chmod(run_dir, 0775);
    else if (strcmp(s->text, "cpu") == 0) cpu_ticks = threads_cpu();
    else if (strcmp(s->text, "sib") == 0) {
        static int made;
        for (int i = 0; i < 20; i++) {
            char p[600];
            snprintf(p, sizeof p, "%s.sib%d", run_dir, made++);
            FILE *f = fopen(p, "w");
            if (f) fclose(f);
        }
    }
    else if (strncmp(s->text, "phone=", 6) == 0) {
        uint32_t v[8];
        if (sscanf(s->text + 6, "%u %u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) == 8) test_aal_phone(v, v + 4);
    }
    else if (strncmp(s->text, "req=", 4) == 0) {
        char path[512], tmp[520];
        snprintf(path, sizeof path, "%s/aa.request", run_dir);
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *f = fopen(tmp, "w");
        if (f) { fprintf(f, "%s\n", s->text + 4); fclose(f); rename(tmp, path); }
    }
    return 0;
}

int main(int argc, char **argv) {
    dl_iterate_phdr(first, NULL);
    if (argc == 2 && strcmp(argv[1], "dump") == 0) {
        printf("core %lx video %lx\n", (unsigned long)((uintptr_t)&core_vt[2] - base), (unsigned long)((uintptr_t)&video_vt[2] - base));
        return 0;
    }
    if (argc < 2) { fprintf(stderr, "usage: aal dump | aal <run ms> [<at ms>:<step>]...\n"); return 2; }
    run_dir = getenv("WOC_TEST_RUN");
    const char *view = getenv("WOC_TEST_VIEW"), *reg = getenv("WOC_TEST_REG");
    uint32_t r[8] = { 0 };
    if (!run_dir || !view || !reg || sscanf(reg, "%u %u %u %u %u %u %u %u", &r[0], &r[1], &r[2], &r[3], &r[4], &r[5], &r[6], &r[7]) != 8) {
        fprintf(stderr, "aal: WOC_TEST_RUN, WOC_TEST_VIEW and WOC_TEST_REG\n");
        return 2;
    }
    test_aal_registered(r, r + 4);
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof a.sun_path, "%s", view);
    unlink(view);
    int vfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (vfd < 0 || bind(vfd, (struct sockaddr *)&a, sizeof a) != 0) { perror("aal: view socket"); return 1; }
    void *aa = NULL;
    if (CinemoCreateAndroidAuto(&aa) != 0 || !aa) { printf("create failed\n"); return 1; }
    struct events *ev = calloc(1, sizeof *ev);
    ev->vt0 = (void *)&own_vt[2];
    ev->core_vt = (void *)&core_vt[2];
    ev->video_vt = (void *)&video_vt[2];
    void *audio = ev;
    /* as aapd's CinemoAndroidAutoEvents does: another base, the core
     * listener, the video listener */
    ((int (*)(void *, void *, void *, void *))(*(void ***)aa)[6])(aa, audio, &ev->core_vt, &ev->video_vt);
    long at = 0, no_loop = getenv("WOC_TEST_NO_LOOP") != NULL;
    for (int i = 2; i < argc; i++) {
        struct step *s = calloc(1, sizeof *s);
        char *colon = strchr(argv[i], ':');
        if (!s || !colon) return 2;
        snprintf(s->text, sizeof s->text, "%s", colon + 1);
        if (!no_loop) { g_timeout_add((unsigned)atol(argv[i]), run_step, s); continue; }
        long t = atol(argv[i]);   /* the steps in order of their times */
        if (t > at) { usleep((useconds_t)(t - at) * 1000); at = t; }
        run_step(s);
    }
    if (!no_loop) test_loop_run(atol(argv[1]));
    else if (atol(argv[1]) > at) usleep((useconds_t)(atol(argv[1]) - at) * 1000);
    int in, rel;
    printf("%s", test_aal_log(&in, &rel));
    char b[256];
    ssize_t n;
    while ((n = recv(vfd, b, sizeof b - 1, 0)) > 0) {
        b[n] = 0;
        char *sp = strrchr(b, ' ');
        if (sp) *sp = 0;   /* the time, which varies */
        printf("notice %s\n", b);
    }
    printf("listener end %d ready %d ui %d\ninside %d\nreleases %d\n", ends, readies, uis, in, rel);
    if (cpu_ticks >= 0) printf("cpu %ld\n", cpu_ticks);
    return 0;
}
