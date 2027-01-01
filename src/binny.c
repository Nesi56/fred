/* Starts and stops Binny for Fred's page. scripts/binny.sh does the work. It is compiled in, so
 * that it is there wherever fred is, on the Pi as well. */
#include "binny.h"
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

extern const char binny_sh_start[];
#define SAID 8192 /* as much as the page can use of what the script says */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t over = PTHREAD_COND_INITIALIZER;
static EngineConfig there; /* where Binny answers */
static Buf port, host;     /* where Fred's engine does, as the script takes it */
static int running, failed;
static pid_t script;
static long long stop_by; /* it was asked to stop, and is made to at this time */
static char *given;       /* the project whose files it was started with, or NULL */
static Buf said;

void binny_init(const EngineConfig *fred) {
    const char *p = getenv("BINNY_PORT");
    there.engine_host = xstrdup("127.0.0.1"); there.engine_port = xstrdup(p && *p ? p : "8899"); there.engine_key = xstrdup("");
    buf_fmt(&port, "FRED_ENGINE_PORT=%s", fred->engine_port); buf_fmt(&host, "FRED_ENGINE_HOST=%s", fred->engine_host);
}

static int answers(void) {
    char *s = engine_get(&there, "/api/version");
    int yes = s && strstr(s, "\"version\"");
    free(s);
    return yes;
}
static void hear(const char *s, size_t n) {
    pthread_mutex_lock(&lock);
    buf_add(&said, s, n);
    if (said.n > SAID) { size_t cut = said.n - SAID; memmove(said.s, said.s + cut, SAID + 1); said.n = SAID; }
    pthread_mutex_unlock(&lock);
}
/* Starts the script and stays with it until it ends. It has to be one thread: Linux ends the
 * script, as asked, when the thread that started it is gone, which is when Fred is. */
static void *keep(void *folder) {
    char *argv[] = { "env", "BINNY_OPEN=0", port.s, host.s, "bash", "-c", (char *)binny_sh_start, "binny.sh", folder, NULL };
    int fd[2] = { -1, -1 }, st = 0, heard = 1;
    pid_t fred = getpid(), p = pipe2(fd, O_CLOEXEC) ? -1 : fork();
    if (!p) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != fred) _exit(0);
        setsid();
        dup2(open("/dev/null", O_RDONLY), 0); dup2(fd[1], 1); dup2(fd[1], 2);
        signal(SIGPIPE, SIG_DFL);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (fd[1] >= 0) close(fd[1]);
    for (int i = 0; p > 0 && i < 1000 && getpgid(p) != p; i++) usleep(1000); /* until it can be stopped with all it starts */
    pthread_mutex_lock(&lock);
    script = p;
    if (p > 0 && stop_by) kill(-p, SIGTERM);
    pthread_mutex_unlock(&lock);
    while (p > 0) {
        struct pollfd in = { fd[0], POLLIN, 0 };
        if (!heard) usleep(100000);
        else if (poll(&in, 1, 100) > 0) {
            char t[4096];
            ssize_t n = read(fd[0], t, sizeof t);
            if (n > 0) { hear(t, (size_t)n); continue; }
            heard = 0;
        }
        siginfo_t done = { 0 };
        if (waitid(P_PID, (id_t)p, &done, WEXITED | WNOHANG | WNOWAIT) || done.si_pid) break;
        pthread_mutex_lock(&lock);
        int late = stop_by && now_ms() > stop_by;
        pthread_mutex_unlock(&lock);
        if (late) kill(-p, SIGKILL);
    }
    if (p > 0) { kill(-p, SIGKILL); waitpid(p, &st, 0); } /* nothing it started outlives it */
    if (fd[0] >= 0) close(fd[0]);
    free(folder);
    pthread_mutex_lock(&lock);
    failed = p <= 0 || (!stop_by && st); running = 0; script = 0;
    pthread_cond_broadcast(&over);
    pthread_mutex_unlock(&lock);
    return NULL;
}

void binny_stop(void) {
    pthread_mutex_lock(&lock);
    if (running && !stop_by) { stop_by = now_ms() + 5000; if (script > 0) kill(-script, SIGTERM); }
    while (running) pthread_cond_wait(&over, &lock);
    pthread_mutex_unlock(&lock);
}
const char *binny_start(const char *project, const char *folder) {
    const char *why = NULL;
    int up = answers();
    pthread_mutex_lock(&lock);
    int same = running && !stop_by && (!folder || (given && !strcmp(given, project))), theirs = up && !running;
    pthread_mutex_unlock(&lock);
    if (same || (theirs && !folder)) return NULL;
    if (theirs) return "Binny was started in a terminal, and it can only take a folder when it starts. Stop it there with Ctrl+C first.";
    binny_stop();
    pthread_mutex_lock(&lock);
    if (!running) { /* or somebody else was quicker */
        pthread_t t;
        char *f = folder ? xstrdup(folder) : NULL;
        running = 1; failed = 0; script = 0; stop_by = 0; said.n = 0; buf_str(&said, "");
        free(given); given = folder ? xstrdup(project) : NULL;
        if (pthread_create(&t, NULL, keep, f)) { running = 0; free(f); why = "Binny could not be started."; }
        else pthread_detach(t);
    }
    pthread_mutex_unlock(&lock);
    return why;
}

void binny_state(Json *o) {
    int up = answers();
    Buf at = { 0 };
    buf_fmt(&at, "http://127.0.0.1:%s", there.engine_port);
    pthread_mutex_lock(&lock);
    int set = said.s && strstr(said.s, "Binny is at "); /* it answers a moment before it knows Fred */
    json_set_str(o, "state", !running ? up ? "on" : "off" : stop_by ? "stopping" : up && set ? "on" : "starting");
    json_set_str(o, "url", at.s);
    json_set(o, "ours", json_parse(running ? "true" : "false"));
    json_set(o, "failed", json_parse(failed ? "true" : "false"));
    json_set_str(o, "project", running && given ? given : "");
    json_set_str(o, "said", said.s ? said.s : "");
    pthread_mutex_unlock(&lock);
    buf_free(&at);
}
