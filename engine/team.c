#include "team.h"
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

int team_size = 1;
static void (*job)(void *, int, int);
static void *job_arg;
static _Alignas(64) _Atomic uint64_t next_part; /* upper half: how many parts there are; lower half: the next one */
static _Alignas(64) _Atomic int done;
static _Alignas(64) _Atomic uint32_t round_no;
static _Atomic int asleep;

static void take_parts(int me) { /* a part is only handed out while its round is running, so job and job_arg belong to it */
    for (;;) {
        uint64_t v = atomic_fetch_add(&next_part, 1);
        uint32_t part = (uint32_t)v;
        if (part >= v >> 32) return;
        job(job_arg, (int)part, me);
        atomic_fetch_add_explicit(&done, 1, memory_order_release);
    }
}
static void *worker(void *p) {
    uint32_t seen = 0;
    for (;;) {
        for (int spin = 0; atomic_load_explicit(&round_no, memory_order_acquire) == seen; spin++) {
            if (spin < 4000) { breathe(); continue; } /* a fraction of a millisecond: the next round usually starts sooner */
            atomic_fetch_add(&asleep, 1);
            syscall(SYS_futex, &round_no, FUTEX_WAIT_PRIVATE, seen, NULL, NULL, 0);
            atomic_fetch_sub(&asleep, 1);
        }
        seen = atomic_load(&round_no);
        take_parts((int)(intptr_t)p);
    }
    return NULL;
}
static int cores(void) { /* two threads on one core share its arithmetic, so only real cores count */
    cpu_set_t all;
    int n = 0;
    if (sched_getaffinity(0, sizeof all, &all)) return 4;
    for (int i = 0; i < CPU_SETSIZE; i++) {
        char p[100];
        int first = i;
        if (!CPU_ISSET(i, &all)) continue;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", i);
        FILE *f = fopen(p, "r");
        if (f) { if (fscanf(f, "%d", &first) != 1) first = i; fclose(f); }
        n += first == i || !CPU_ISSET(first, &all);
    }
    return n < 1 ? 1 : n > 64 ? 64 : n;
}
void team_start(int threads) {
    if (threads < 1) threads = cores();
    if (threads > 64) threads = 64;
    for (; team_size < threads; team_size++) {
        pthread_t t;
        if (pthread_create(&t, NULL, worker, (void *)(intptr_t)team_size)) break;
        pthread_detach(t);
    }
}
void team_run(void (*do_part)(void *, int, int), void *arg, int parts) {
    if (parts < 2 || team_size < 2) { for (int i = 0; i < parts; i++) do_part(arg, i, 0); return; }
    job = do_part; job_arg = arg;
    atomic_store(&done, 0);
    atomic_store(&next_part, (uint64_t)parts << 32);
    atomic_fetch_add(&round_no, 1);
    if (atomic_load(&asleep)) syscall(SYS_futex, &round_no, FUTEX_WAKE_PRIVATE, 1 << 20, NULL, NULL, 0);
    take_parts(0);
    for (int spin = 0; atomic_load_explicit(&done, memory_order_acquire) < parts; spin++) if (spin < 20000) breathe(); else sched_yield();
}
