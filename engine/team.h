/* The threads that share the arithmetic: one for each core. */
#ifndef FRED_TEAM_H
#define FRED_TEAM_H
extern int team_size;
void team_start(int threads); /* 0: one for each core */
/* Runs do_part(arg, part, thread) for every part, on all threads, and returns when all are done. One caller at a time. */
void team_run(void (*do_part)(void *arg, int part, int thread), void *arg, int parts);
static inline void breathe(void) {
#if defined __x86_64__ || defined __i386__
    __builtin_ia32_pause();
#elif defined __aarch64__
    __asm__ volatile("isb");
#endif
}
#endif
