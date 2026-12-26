// Property test driver. A test makes every decision with pt_choose(t, n), and this
// file decides where the answers come from:
//   PT_SEED    random, from a printed seed
//   PT_ALL     every possible combination, one after another
//   PT_REPLAY  a saved list, to repeat a failure
// Each test runs in a child process, so a crash or a hang is just a failure. The
// choices live in shared memory, so the parent can then shrink them by trying
// shorter lists, and print the smallest one that still fails.
#pragma once
#include "base.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PT_MAX 4096
enum { PT_SEED, PT_ALL, PT_REPLAY };

typedef struct {
    u32 mode, max_steps, steps;
    u32 pos, len;
    u32 val[PT_MAX], lim[PT_MAX];
    u64 seed, rng, cases;
} Pt;

typedef void PtFn(Pt *);

static Pt *pt_new(void) {
    Pt *t = mmap(NULL, sizeof *t, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    ASSERT(t != MAP_FAILED);
    return t;
}

static u64 pt_random(u64 *state) { // splitmix64
    u64 z = (*state += 0x9E3779B97F4A7C15u);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
}

// A whole number in [0, n).
static u32 pt_choose(Pt *t, u32 n) {
    ASSERT(n > 0);
    ASSERT(t->pos < PT_MAX);
    u32 i = t->pos++;
    if (t->mode == PT_REPLAY) return i < t->len ? t->val[i] % n : 0;
    if (t->mode == PT_SEED) {
        t->val[i] = (u32)(pt_random(&t->rng) % n);
        t->len = t->pos;
    } else if (i == t->len) {
        t->val[i] = 0;
        t->lim[i] = n;
        t->len++;
    } else {
        ASSERT(t->lim[i] == n); // otherwise the test isn't repeatable
    }
    return t->val[i];
}

// Loop condition for a test's steps.
static bool pt_step(Pt *t) {
    if (t->mode == PT_REPLAY && t->pos >= t->len) return false;
    return t->steps++ < t->max_steps;
}

// Moves to the next combination, like counting. False after the last one.
static bool pt_advance(Pt *t) {
    t->len = t->pos;
    while (t->len > 0 && t->val[t->len - 1] + 1 == t->lim[t->len - 1]) t->len--;
    if (t->len == 0) return false;
    t->val[t->len - 1]++;
    return true;
}

static void pt_die(int sig) { _exit(100 + sig); } // skips macOS's slow crash reports

static void pt_child_setup(unsigned timeout, int err) {
    if (err >= 0) dup2(err, STDERR_FILENO);
    signal(SIGTRAP, pt_die);
    signal(SIGABRT, pt_die);
    signal(SIGALRM, pt_die);
    alarm(timeout);
}

static int pt_wait(pid_t pid) {
    int status = 0;
    ASSERT(waitpid(pid, &status, 0) == pid);
    return status;
}

static bool pt_replay_fails(Pt *t, PtFn *fn, bool quiet) {
    fflush(NULL);
    pid_t pid = fork();
    ASSERT(pid >= 0);
    if (pid == 0) {
        pt_child_setup(5, quiet ? open("/dev/null", O_WRONLY) : -1);
        t->mode = PT_REPLAY;
        t->pos = t->steps = 0;
        t->max_steps = PT_MAX;
        fn(t);
        _exit(0);
    }
    return pt_wait(pid) != 0;
}

static void pt_shrink(Pt *t, PtFn *fn) {
    static u32 best[PT_MAX];
    u32        len = t->len;
    memcpy(best, t->val, len * sizeof *best);
    for (bool better = true; better;) {
        better = false;
        for (u32 cut = 16; cut > 0; cut /= 2) { // drop runs of choices
            for (u32 i = 0; i + cut <= len;) {
                memcpy(t->val, best, i * sizeof *best);
                memcpy(t->val + i, best + i + cut, (len - i - cut) * sizeof *best);
                t->len = len - cut;
                if (!pt_replay_fails(t, fn, true)) { i++; continue; }
                len -= cut;
                memcpy(best, t->val, len * sizeof *best);
                better = true;
            }
        }
        for (u32 i = 0; i < len; i++) { // make the rest smaller
            while (best[i] > 0) {
                memcpy(t->val, best, len * sizeof *best);
                t->len = len;
                t->val[i] = best[i] / 2;
                if (!pt_replay_fails(t, fn, true)) break;
                best[i] /= 2;
                better = true;
            }
        }
    }
    memcpy(t->val, best, len * sizeof *best);
    t->len = len;
}

// Runs one test. In PT_ALL mode `cases` is ignored.
static bool pt_run(const char *name, PtFn *fn, u32 mode, u32 steps, u64 cases, u64 seed) {
    Pt *t = pt_new();
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    fflush(NULL);
    pid_t pid = fork();
    ASSERT(pid >= 0);
    if (pid == 0) {
        pt_child_setup(getenv("PT_FAST") ? 20 : 100, -1);
        t->mode = mode;
        t->max_steps = steps;
        do {
            t->pos = t->steps = 0;
            if (mode == PT_SEED) t->len = 0;
            t->seed = t->rng = seed + t->cases;
            fn(t);
            t->cases++;
        } while (mode == PT_ALL ? pt_advance(t) : t->cases < cases);
        _exit(0);
    }
    int status = pt_wait(pid);
    clock_gettime(CLOCK_MONOTONIC, &b);
    f64 sec = (f64)(b.tv_sec - a.tv_sec) + (f64)(b.tv_nsec - a.tv_nsec) / 1e9;
    if (status == 0) {
        printf("ok    %-28s %9llu cases  %5.1f s\n", name, (unsigned long long)t->cases, sec);
        munmap(t, sizeof *t);
        return true;
    }
    printf("FAIL  %s, case %llu", name, (unsigned long long)t->cases);
    if (mode == PT_SEED) printf(", seed %llu", (unsigned long long)t->seed);
    printf("\n");
    if (getenv("PT_FAST") == NULL) {
        if (mode == PT_ALL) t->len = t->pos;
        if (!pt_replay_fails(t, fn, true)) {
            printf("      it did not fail again when replayed\n");
        } else {
            pt_shrink(t, fn);
            printf("      smallest failure found:\n");
            pt_replay_fails(t, fn, false);
            printf("      replay: PT_REPLAY='%s", name);
            for (u32 i = 0; i < t->len; i++) printf(" %u", t->val[i]);
            printf("' <this program>\n");
        }
    }
    munmap(t, sizeof *t);
    return false;
}

// Passes only if fn crashes and its error output contains `expect`.
// With expect == NULL, passes only if fn does not crash.
static bool pt_crash(const char *name, void (*fn)(void), const char *expect) {
    FILE *f = tmpfile();
    ASSERT(f != NULL);
    fflush(NULL);
    pid_t pid = fork();
    ASSERT(pid >= 0);
    if (pid == 0) {
        pt_child_setup(10, fileno(f));
        fn();
        _exit(0);
    }
    int         status = pt_wait(pid);
    static char text[1 << 16];
    rewind(f);
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f);
    bool ok = expect == NULL ? status == 0 : status != 0 && strstr(text, expect) != NULL;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) printf("      wanted %s, got:\n%.600s\n", expect ? expect : "no crash", text);
    return ok;
}
