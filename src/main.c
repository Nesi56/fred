/* fred: the local web interface, chats and projects. Everything stays on this
 * machine; the only connection it makes is to the engine beside it. */
#include "agent.h"
#include "files.h"
#include "util.h"
#include "voice.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_BODY (64u << 20)
#define MAX_CLIENTS 48

extern const char ui_html_start[], ui_html_end[], ui_css_start[], ui_css_end[], ui_js_start[], ui_js_end[];

static struct {
    char *data, *host, *port, *token; /* token is NULL when only this machine can connect */
    EngineConfig engine;
} cfg;
static int clients;

/* One reply at a time: the engine has one set of weights in one small memory. */
static pthread_mutex_t turn_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int stop_flag;
static pthread_mutex_t ask_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ask_cond = PTHREAD_COND_INITIALIZER;
static char ask_id[33];
static int ask_answer; /* 0 waiting, 1 allow, 2 refuse */
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;

