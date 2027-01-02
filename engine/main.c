/* fred-engine: runs the model and answers over HTTP, for programs on this computer only. */
#include "model.h"
#include "picture.h"
#include "rooms.h"
#include "team.h"
#include "../src/util.h"
#include "words.h"
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define BATCH 512            /* tokens read at a time. With little memory a large batch pays: an expert is fetched once for all of them */
#define SHARED_BATCH 128     /* while another chat waits for its turn */
#define ALIKE_MOST 24        /* the longest run of tokens looked back for when guessing ahead */
#define MOST_BODY (512u << 20)

enum { THINKING, SAYING, CALLING };
typedef struct Job {
    struct Job *next;
    Json *in;
    int stream, only_measure;
    /* what the connection takes from here */
    pthread_mutex_t lock; pthread_cond_t wake;
    Buf out;
    int over, status;        /* status: of the HTTP answer, 0 until it is known */
    Flag stop;
    /* the engine's part */
    Room *room;
    float *next_word;        /* how likely each token is to follow */
    float *rows;             /* [1 + GUESSES][VOCAB] while guessing ahead, or NULL */
    int foretold, alike;     /* what was foretold for the next token, and how many tokens before it were alike; 0 if nothing was */
    double spent, begun, reading, writing, told; /* seconds */
    int save_at[2], prompt, known, wrote, most, think_most, think_least, from;
    Tokens last; int lasts;  /* what ends a thought that has gone on for long enough, and how much of it is written */
    float heat, sure, least; int among; uint64_t dice;
    const Json *tools; int may_call;
    int state;
    Buf text, thought, half; /* half: bytes of a character that is not complete */
    Buf call; size_t call_at; int calls, call_stage, call_args, call_text, spelt; char call_name[80], call_key[80]; Json *all_calls; /* spelt: 1 in a call that he wrote in letters, 2 after it */
} Job;

static double open_by_now;
static struct { char *name; int port, ctx, eye, think; long pixels; } set = { "Fred", 8080, 1 << 20, 0, 1000, 589824 };
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_wake;
static Job *queue;
static Flag quit;
static Job *reading_job;     /* for the progress shown between two layers */
static int reading_n, reading_from;
static struct { _Atomic long long read, wrote, saved, guessed, stood; _Atomic int jobs;
                double read_per_s, wrote_per_s; } total; /* guessed: tokens put to the model ahead of time; stood: those it agreed with */
static int guess_n = GUESSES; /* how many tokens to guess at once, at most; 0 turns it off */
static int guess_always;     /* also where it does not pay, which only a test wants */

static double seconds(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

/* ---- what goes to the program that asked ---- */
static void send_json(Job *j, Json *o) {
    if (j->stream) {
        pthread_mutex_lock(&j->lock);
        j->status = 200;
        buf_str(&j->out, "data: "); json_write(&j->out, o); buf_str(&j->out, "\n\n");
        pthread_cond_signal(&j->wake);
        pthread_mutex_unlock(&j->lock);
    }
    json_free(o);
}
static Json *used(const Job *j) { /* the tokens of a request, under the names other programs look for */
    Json *u = json_obj(), *d = json_obj();
    json_set_num(u, "prompt_tokens", j->prompt); json_set_num(u, "completion_tokens", j->wrote); json_set_num(u, "total_tokens", j->prompt + j->wrote);
    json_set_num(d, "cached_tokens", j->known); json_set(u, "prompt_tokens_details", d); /* a program with a budget counts only what was new */
    return u;
}
static void send_delta(Job *j, Json *delta, const char *why) {
    Json *o = json_obj(), *a = json_arr(), *c = json_obj();
    json_set_num(c, "index", 0); json_set(c, "delta", delta ? delta : json_obj());
    if (why) json_set_str(c, "finish_reason", why);
    json_push(a, c); json_set(o, "choices", a);
    if (why) {
        Json *t = json_obj();
        json_set(o, "usage", used(j));
        json_set_num(t, "prompt_n", j->prompt - j->known); json_set_num(t, "cache_n", j->known); json_set_num(t, "prompt_ms", j->reading * 1e3);
        json_set_num(t, "prompt_per_second", j->reading > 0 ? (j->prompt - j->known) / j->reading : 0);
        json_set_num(t, "predicted_n", j->wrote); json_set_num(t, "predicted_ms", j->writing * 1e3);
        json_set_num(t, "predicted_per_second", j->writing > 0 ? j->wrote / j->writing : 0);
        json_set(o, "timings", t);
        if (j->reading > 0.05 && (j->prompt - j->known >= BATCH / 4 || total.read_per_s <= 0)) total.read_per_s = (j->prompt - j->known) / j->reading; /* a few words say little about it */
        if (j->writing > 0.05) total.wrote_per_s = j->wrote / j->writing;
    }
    send_json(j, o);
}
static void send_text(Job *j, const char *key, const char *s, size_t n) {
    char *t = xstrndup(s, n);
    Json *d = json_obj();
    json_set_str(d, key, t);
    send_delta(j, d, NULL);
    free(t);
}
static void refuse(Job *j, int status, const char *why) {
    Json *o = json_obj(), *e = json_obj();
    json_set_str(e, "message", why); json_set(o, "error", e);
    pthread_mutex_lock(&j->lock);
    if (!j->status) j->status = status; else buf_str(&j->out, "data: ");
    json_write(&j->out, o); buf_str(&j->out, "\n\n");
    pthread_mutex_unlock(&j->lock);
    json_free(o);
}

/* ---- a chat in the model's own form ---- */
static uint64_t mix_in(uint64_t h, const char *s, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull; return (h ^ h >> 29) * 0x9e3779b97f4a7c15ull; }
static void spaced(Buf *b, const Json *j) { /* JSON as the model saw it in its training: with a space after each comma and colon */
    if (j->type != J_ARR && j->type != J_OBJ) { json_write(b, j); return; }
    buf_str(b, j->type == J_ARR ? "[" : "{");
    for (const Json *c = j->child; c; c = c->next) { if (j->type == J_OBJ) { json_quote(b, c->key); buf_str(b, ": "); } spaced(b, c); if (c->next) buf_str(b, ", "); }
    buf_str(b, j->type == J_ARR ? "]" : "}");
}
/* The bytes of a picture, out of a "data:image/png;base64,..." address. NULL if it is not one. */
static char *picture_bytes(const char *url, size_t *n) {
    static const signed char VAL[256] = {
        ['A'] = 1, ['B'] = 2, ['C'] = 3, ['D'] = 4, ['E'] = 5, ['F'] = 6, ['G'] = 7, ['H'] = 8, ['I'] = 9, ['J'] = 10, ['K'] = 11, ['L'] = 12, ['M'] = 13,
        ['N'] = 14, ['O'] = 15, ['P'] = 16, ['Q'] = 17, ['R'] = 18, ['S'] = 19, ['T'] = 20, ['U'] = 21, ['V'] = 22, ['W'] = 23, ['X'] = 24, ['Y'] = 25, ['Z'] = 26,
        ['a'] = 27, ['b'] = 28, ['c'] = 29, ['d'] = 30, ['e'] = 31, ['f'] = 32, ['g'] = 33, ['h'] = 34, ['i'] = 35, ['j'] = 36, ['k'] = 37, ['l'] = 38, ['m'] = 39,
        ['n'] = 40, ['o'] = 41, ['p'] = 42, ['q'] = 43, ['r'] = 44, ['s'] = 45, ['t'] = 46, ['u'] = 47, ['v'] = 48, ['w'] = 49, ['x'] = 50, ['y'] = 51, ['z'] = 52,
        ['0'] = 53, ['1'] = 54, ['2'] = 55, ['3'] = 56, ['4'] = 57, ['5'] = 58, ['6'] = 59, ['7'] = 60, ['8'] = 61, ['9'] = 62, ['+'] = 63, ['/'] = 64
    };
    const char *at = strstr(url ? url : "", "base64,");
    if (!at) return NULL;
    at += 7;
    size_t len = strlen(at);
    char *out = malloc(len / 4 * 3 + 4);
    if (!out) return NULL;
    unsigned hold = 0;
    int bits = 0;
    *n = 0;
    for (const char *p = at; *p; p++) {
        int v = VAL[(unsigned char)*p];
        if (!v) { if (*p == '=' || strchr(" \t\r\n", *p)) continue; free(out); return NULL; }
        hold = hold << 6 | (unsigned)(v - 1);
        if ((bits += 6) < 8) continue;
        bits -= 8;
        out[(*n)++] = (char)(hold >> bits & 255);
    }
    return out;
}
static const char *picture_url(const Json *part) { /* where a picture part of a message keeps its address */
    const Json *u = json_get(part, "image_url");
    if (u && u->type == J_OBJ) u = json_get(u, "url");
    if (!u) u = json_get(part, "image");
    if (!u) u = json_get(part, "url");
    return u && u->type == J_STR ? u->str : NULL;
}
static void content_text(Buf *b, const Json *m) { /* pictures come later */
    const Json *c = json_get(m, "content");
    if (!c) return;
    if (c->type == J_STR) buf_str(b, c->str);
    else if (c->type == J_ARR) for (const Json *p = c->child; p; p = p->next) buf_str(b, json_str(p, "text", ""));
}
static void trimmed(const Buf *b, const char **s, size_t *n) {
    static const char SPACE[] = " \t\r\n\v\f", HARD[] = "\xc2\xa0"; /* a space that does not break is one too */
    const char *p = b->s ? b->s : "", *e = p + b->n;
    for (int k; p < e && (k = strchr(SPACE, *p) ? 1 : !strncmp(p, HARD, 2) ? 2 : 0); p += k);
    for (int k; p < e && (k = strchr(SPACE, e[-1]) ? 1 : e - p > 1 && !strncmp(e - 2, HARD, 2) ? 2 : 0); e -= k);
    *s = p; *n = (size_t)(e - p);
}
static Json *arguments(const Json *call) { /* as an object, however they were sent */
    const Json *a = json_get(json_get(call, "function"), "arguments");
    Json *o = a && a->type == J_STR ? json_parse(a->str) : a ? json_copy(a) : NULL;
    if (o && o->type != J_OBJ) { json_free(o); o = NULL; }
    return o ? o : json_obj();
}
static uint64_t mark_of(const Json *m) { /* the same for a message that was written here and comes back later */
    const char *role = json_str(m, "role", "user"), *s;
    size_t n;
    Buf b = { 0 };
    content_text(&b, m);
    uint64_t h = mix_in(14695981039346656037ull, role, strlen(role));
    if (!strcmp(role, "assistant")) trimmed(&b, &s, &n); else { s = b.s ? b.s : ""; n = b.n; }
    h = mix_in(h, s, n);
    const Json *parts = json_get(m, "content");
    for (const Json *p = parts && parts->type == J_ARR ? parts->child : NULL; p; p = p->next) { /* a different picture is a different message */
        const char *url = picture_url(p);
        if (url) h = mix_in(h, url, strlen(url));
    }
    buf_free(&b);
    const Json *c = json_get(m, "tool_calls");
    for (c = c ? c->child : NULL; c; c = c->next) {
        Json *a = arguments(c);
        const char *name = json_str(json_get(c, "function"), "name", "");
        json_write(&b, a);
        h = mix_in(mix_in(h, name, strlen(name)), b.s, b.n);
        json_free(a); buf_free(&b);
    }
    return h;
}
/* What is put together from parts is also cut into tokens part by part, as the model's own encoder (encoding_qwen4.py) does
 * it: the end of a file and the line break after it are two tokens, not one. */
static void add_words(Tokens *t, const char *s) { words_add(t, s, strlen(s)); }
static void add_text(Tokens *t, Buf *b) { if (b->n) words_add(t, b->s, b->n); buf_free(b); }
static const char *add_picture(Room *r, Job *j, const char *url);
static void add_message(Room *r, Job *j, const Json *m) {
    Tokens *t = &r->t;
    const char *role = json_str(m, "role", "user"), *s;
    size_t n;
    Buf b = { 0 };
    if (!strcmp(role, "developer")) role = "system";
    token_add(t, TURN_START);
    if (!strcmp(role, "assistant")) {
        words_add(t, "assistant\n", 10);
        token_add(t, THINK_START);
        buf_str(&b, json_str(m, "reasoning_content", "")); trimmed(&b, &s, &n); words_add(t, s, n); buf_free(&b);
        token_add(t, THINK_END);
        content_text(&b, m); trimmed(&b, &s, &n); words_add(t, s, n); buf_free(&b);
        const Json *k = json_get(m, "tool_calls");
        for (k = k ? k->child : NULL; k; k = k->next) {
            Json *a = arguments(k);
            token_add(t, CALL_START);
            buf_fmt(&b, "\n<function=%s>\n", json_str(json_get(k, "function"), "name", ""));
            for (const Json *v = a->child; v; v = v->next) { buf_fmt(&b, "<parameter=%s>\n", v->key); if (v->type == J_STR) buf_str(&b, v->str); else spaced(&b, v); buf_str(&b, "\n</parameter>\n"); }
            buf_str(&b, "</function>\n");
            add_text(t, &b);
            token_add(t, CALL_END);
            json_free(a);
        }
    } else {
        const Json *part = json_get(m, "content");
        add_words(t, role); add_words(t, "\n");
        if (!part || part->type != J_ARR) { content_text(&b, m); add_text(t, &b); }
        else for (const Json *x = part->child; x; x = x->next) { /* text and pictures, each where it was put */
            const char *url = picture_url(x), *why = url ? add_picture(r, j, url) : NULL;
            if (!url) add_words(t, json_str(x, "text", ""));
            else if (why) { buf_fmt(&b, "[a picture could not be read: %s]\n", why); add_text(t, &b); }
        }
        if (!strcmp(role, "tool")) add_words(t, "\n");
    }
    token_add(t, TURN_END);
    words_add(t, "\n", 1);
}
static const char *const EFFORTS[] = { "off", "low", "high", "xhigh" };
static void add_effort(Room *r, int effort) { /* and leaves the message open */
    char line[64];
    snprintf(line, sizeof line, "Reasoning effort is set to %s.", EFFORTS[effort]);
    room_part(r, EFFORT, (uint64_t)effort);
    token_add(&r->t, TURN_START); add_words(&r->t, "system\n"); add_words(&r->t, line);
}
static void add_end(Tokens *t) { token_add(t, TURN_END); add_words(t, "\n"); }
static void add_rules(Room *r, Job *j, const char *tools, const Json *system, uint64_t rules, int effort) { /* tools: one on each line */
    Tokens *t = &r->t;
    room_part(r, RULES, rules);
    add_effort(r, effort);
    if (*tools) {
        add_words(t, "\n\n# Tools\n\nYou may call one or more functions to assist with the user query.\n\nYou are provided with function signatures within <tools></tools> XML tags:\n<tools>\n");
        for (const char *s = tools, *e; (e = strchr(s, '\n')); s = e + 1) { words_add(t, s, (size_t)(e - s)); add_words(t, "\n"); }
        add_words(t, "</tools>\n\nIf you choose to call a function, use exactly this format:\n");
        token_add(t, CALL_START); /* he writes them just as he sees them here */
        add_words(t, "\n<function={function-name}>\n<parameter={parameter-name}>\n{parameter-value}\n</parameter>\n</function>\n");
        token_add(t, CALL_END);
    }
    add_end(t);
    if (system) add_message(r, j, system);
}

/* ---- the next token ---- */
static uint64_t roll(uint64_t *s) { uint64_t z = *s += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
#define CHOICES 256
#define THINK_LEAST 24 /* tokens. Asked to think hard, it sometimes ends the thought before it has begun, and answers wrong */
/* In front of an argument of a call, and behind the last one, there is only one way on. In 5 of 66 calls the small model wrote
 * <html>...</html> there, as in a page, and not <parameter=html>: the page he had worked on for a minute was no argument at all. */
static int goes_on(const char *s, const char *form, const char *w, int n) { /* whether s and w together begin like the form, or are more than it */
    while (*form && *s) if (*form++ != *s++) return 0;
    for (; *form && n; n--) if (*form++ != *w++) return 0;
    return 1;
}
static void keep_to_form(const Job *j, float *o) {
    const char *one = j->call_stage ? "<parameter=" : "<function=", *other = j->call_stage ? "</function>" : one, *s = j->call.s ? j->call.s + j->call_at : "", *w;
    s += strspn(s, " \r\n");
    int a = goes_on(s, one, "", 0), b = goes_on(s, other, "", 0), n;
    for (int i = 0; (a || b) && i < END_TEXT; i++) {
        w = word(i, &n);
        if (!*s) while (n && (*w == ' ' || *w == '\r' || *w == '\n')) w++, n--;
        if (n && !(a && goes_on(s, one, w, n)) && !(b && goes_on(s, other, w, n))) o[i] = -INFINITY;
    }
}
static int choose_from(Job *j, float *o) {
    struct { float p; int t; } c[CHOICES];
    int n = 0, k = j->among > 0 && j->among < CHOICES ? j->among : CHOICES;
    for (int i = END_TEXT; i < VOCAB; i++) if (i != END_TEXT && i != TURN_END && i != THINK_END && i != CALL_END && !(i == CALL_START && j->may_call)) o[i] = -INFINITY;
    int soon = j->state == THINKING && j->wrote < j->think_least, open = j->state == CALLING && j->call_stage < 3;
    if (j->state != THINKING || soon) o[THINK_END] = -INFINITY;
    /* Only its own end ends a call. Behind a long page the small model forgets that it is still writing one: it put up to 66% on
     * beginning the next and up to 20% on ending its turn, and 3 pages of 11 never came to their end. */
    if (soon || open) o[CALL_START] = o[TURN_END] = o[END_TEXT] = -INFINITY;
    if (j->state != CALLING) o[CALL_END] = -INFINITY;
    if (open && j->call_stage < 2) keep_to_form(j, o);
    if (j->heat <= 0) k = 1;
    for (int i = 0; i < VOCAB; i++) {
        if (n == k && o[i] <= c[n - 1].p) continue;
        int a = n < k ? n++ : k - 1;
        for (; a && c[a - 1].p < o[i]; a--) c[a] = c[a - 1];
        c[a].p = o[i]; c[a].t = i;
    }
    if (k == 1) return c[0].t;
    float top = c[0].p, all = 0, sum = 0;
    for (int i = 0; i < n; i++) all += c[i].p = expf((c[i].p - top) / j->heat);
    int m = 0;
    for (; m < n && (m == 0 || (sum < j->sure * all && c[m].p >= j->least)); m++) sum += c[m].p;
    float x = (float)(roll(&j->dice) >> 40) * 0x1p-24f * sum;
    for (int i = 0; i < m; i++) if ((x -= c[i].p) < 0) return c[i].t;
    return c[0].t;
}

/* ---- the answer, taken apart while it is written ---- */
static void call_delta(Job *j, const char *id, const char *name, const char *args, size_t n) {
    Json *d = json_obj(), *a = json_arr(), *c = json_obj(), *f = json_obj();
    char *s = xstrndup(args, n);
    json_set_num(c, "index", j->calls - 1);
    if (id) { json_set_str(c, "id", id); json_set_str(c, "type", "function"); json_set_str(f, "name", name); }
    json_set_str(f, "arguments", s);
    json_set(c, "function", f); json_push(a, c); json_set(d, "tool_calls", a);
    send_delta(j, d, NULL);
    /* the same for the whole message */
    Json *w = j->all_calls->child;
    if (id) { w = json_obj(); json_set_str(w, "id", id); json_set_str(w, "type", "function"); f = json_obj(); json_set_str(f, "name", name); json_set_str(f, "arguments", s); json_set(w, "function", f); json_push(j->all_calls, w); }
    else { while (w->next) w = w->next; f = json_get(w, "function"); Buf b = { 0 }; buf_str(&b, json_str(f, "arguments", "")); buf_str(&b, s); json_set_str(f, "arguments", b.s); buf_free(&b); }
    free(s);
}
static int wants_text(const Job *j, const char *name, const char *key) { /* whether that argument is plain text */
    for (const Json *t = j->tools ? j->tools->child : NULL; t; t = t->next) {
        const Json *f = json_get(t, "function");
        if (!f) f = t;
        if (strcmp(json_str(f, "name", ""), name)) continue;
        const Json *p = json_get(json_get(json_get(f, "parameters"), "properties"), key);
        const char *k = json_str(p, "type", "string");
        return !strcmp(k, "string");
    }
    return 1;
}
/* An argument that is not text but is not written as JSON either: True, yes, None. */
static const char *as_written(const char *t) {
    while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r') t++;
    size_t n = strlen(t);
    while (n && (t[n - 1] == ' ' || t[n - 1] == '\t' || t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
    static const struct { const char *said, *means; } SAME[] = {
        { "true", "true" }, { "yes", "true" }, { "y", "true" }, { "on", "true" },
        { "false", "false" }, { "no", "false" }, { "n", "false" }, { "off", "false" },
        { "null", "null" }, { "none", "null" }, { "nil", "null" }, { "undefined", "null" },
    };
    for (size_t i = 0; i < sizeof SAME / sizeof *SAME; i++)
        if (strlen(SAME[i].said) == n && !strncasecmp(t, SAME[i].said, n)) return SAME[i].means;
    return NULL;
}
static void call_quoted(Job *j, const char *s, size_t n) { /* a piece of a text argument */
    char *t = xstrndup(s, n);
    Buf b = { 0 };
    json_quote(&b, t);
    if (b.n > 2) call_delta(j, NULL, NULL, b.s + 1, b.n - 2);
    buf_free(&b); free(t);
}
static void call_step(Job *j, int last) { /* reads what is new in j->call: <function=name> <parameter=key> value </parameter> ... </function> */
    static const char VALUE_END[] = "\n</parameter>";
    for (;;) {
        if (!j->call.s) return;
        const char *s = j->call.s + j->call_at, *e;
        size_t left = j->call.n - j->call_at;
        if (j->call_stage == 0) {
            const char *f = strstr(s, "<function=");
            if (!f || !(e = strchr(f, '>'))) return;
            snprintf(j->call_name, sizeof j->call_name, "%.*s", (int)(e - f - 10), f + 10);
            char id[48];
            snprintf(id, sizeof id, "call_%d_%llx", j->calls, (unsigned long long)(roll(&j->dice) >> 24));
            j->calls++; j->call_args = 0; j->call_stage = 1;
            call_delta(j, id, j->call_name, "{", 1);
            j->call_at = (size_t)(e + 1 - j->call.s);
        } else if (j->call_stage == 1) {
            const char *p = strstr(s, "<parameter="), *end = strstr(s, "</function>");
            if (end && (!p || end < p)) { call_delta(j, NULL, NULL, "}", 1); j->call_stage = 3; j->call_at = (size_t)(end - j->call.s) + sizeof "</function>" - 1; return; }
            if (!p || !(e = strchr(p, '>')) || (!e[1] && !last)) { if (last) { call_delta(j, NULL, NULL, "}", 1); j->call_stage = 3; } return; }
            snprintf(j->call_key, sizeof j->call_key, "%.*s", (int)(e - p - 11), p + 11);
            j->call_text = wants_text(j, j->call_name, j->call_key);
            Buf b = { 0 };
            if (j->call_args++) buf_str(&b, ",");
            json_quote(&b, j->call_key); buf_str(&b, j->call_text ? ":\"" : ":");
            call_delta(j, NULL, NULL, b.s, b.n);
            buf_free(&b);
            j->call_at = (size_t)(e + 1 + (e[1] == '\n') - j->call.s);
            j->call_stage = 2;
        } else if (j->call_stage == 2) {
            int empty = !strncmp(s, VALUE_END + 1, sizeof VALUE_END - 2); /* it ends where it begins: the line break before this went with the name */
            const char *end = empty ? s : strstr(s, VALUE_END);
            size_t n = end ? (size_t)(end - s) : left;
            if (!end && !last) { /* keep back what may be the beginning of the end */
                if (!j->call_text) return;
                n = left > sizeof VALUE_END ? utf8_cut(s, left - sizeof VALUE_END) : 0;
                if (n) { call_quoted(j, s, n); j->call_at += n; }
                return;
            }
            if (j->call_text) { call_quoted(j, s, n); call_delta(j, NULL, NULL, "\"", 1); }
            else {
                char *t = xstrndup(s, n);
                Json *v = json_parse(t);
                Buf b = { 0 };
                const char *plain = v ? NULL : as_written(t); /* True, yes, None: the model writes them many ways */
                if (v) json_write(&b, v); else if (plain) buf_str(&b, plain); else json_quote(&b, t);
                call_delta(j, NULL, NULL, b.s, b.n);
                buf_free(&b); json_free(v); free(t);
            }
            j->call_at += n + (end ? sizeof VALUE_END - 1 - (size_t)empty : 0);
            j->call_stage = 1;
        } else return;
    }
}
static size_t whole_part(const char *s, size_t n) { /* all but a character at the end that is not complete */
    size_t i = n;
    while (i && n - i < 3 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--;
    if (!i) return n;
    unsigned char c = (unsigned char)s[i - 1];
    size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    return need > 1 && n - i + 1 < need ? i - 1 : n;
}
/* Now and then he spells a call out in letters, instead of with the tokens that are made for it. It is a call all the same if
 * it names a function that he has and is not shown as code. 1: it is one, -1: it may become one. */
static int spelled(const Job *j, const char *s, size_t n) {
    static const char OPEN[] = "<tool_call>", NAME[] = "<function=";
    size_t k = sizeof OPEN - 1;
    char before = j->text.n ? j->text.s[j->text.n - 1] : '\n';
    const char *e;
    if (!strncmp(s, OPEN, n < k ? n : k)) {
        if (before == '`') return 0;
        if (n <= k) n = 0; else for (s += k, n -= k; n && strchr(" \r\n", *s); s++) n--;
    } else if (before != '\n') return 0;
    k = sizeof NAME - 1;
    if (strncmp(s, NAME, n < k ? n : k)) return 0;
    e = n > k ? memchr(s, '>', n) : NULL;
    int is = e || n > 90 ? 0 : -1, code = 0;
    for (const Json *t = e ? j->tools->child : NULL; t && !is; t = t->next) {
        const char *name = json_str(json_get(t, "function") ? json_get(t, "function") : t, "name", "");
        is = strlen(name) == (size_t)(e - s) - k && !strncmp(name, s + k, strlen(name));
    }
    for (const char *p = is ? j->text.s : NULL; p && (p = strstr(p, "```")); p += 3) if (p == j->text.s || p[-1] == '\n') code = !code;
    return code ? 0 : is;
}
static void write_text(Job *j, const char *s, size_t n) { /* sends on what is new, in the right place */
    static const char CLOSE[] = "</tool_call>";
    buf_add(&j->half, s, n);
    size_t whole = whole_part(j->half.s, j->half.n), at = 0; /* at: how much of it has gone on */
    if (!whole) return;
    while (at < whole) {
        const char *p = j->half.s + at;
        size_t left = whole - at, go = left;
        int call = 0;
        if (j->state == CALLING) {
            buf_add(&j->call, p, left); call_step(j, 0);
            at = whole;
            if (j->spelt && j->call_stage == 3) { /* it is complete, and something may follow */
                size_t more = j->call.n - j->call_at;
                at -= more < left ? more : left; j->state = SAYING; j->spelt = 2;
            }
            continue;
        }
        if (j->spelt) { /* the end of one that was spelled out is not part of the answer either */
            size_t k = strspn(p, " \r\n"), m = k < left ? left - k : 0;
            if (m < sizeof CLOSE - 1 && !strncmp(p + k, CLOSE, m)) break;
            if (!strncmp(p + k, CLOSE, sizeof CLOSE - 1)) at += k + sizeof CLOSE - 1;
            j->spelt = 0;
            continue;
        }
        Buf *to = j->state == THINKING ? &j->thought : &j->text;
        if (j->state == SAYING && j->may_call && (*p != '<' || !(call = spelled(j, p, left)))) { /* up to the next place where one may begin */
            const char *next = memchr(p + 1, '<', left - 1);
            if (next) go = (size_t)(next - p);
        }
        if (call < 0) break; /* what follows will tell */
        if (call) { j->state = CALLING; buf_free(&j->call); j->call_at = 0; j->call_stage = 0; j->spelt = 1; continue; }
        buf_add(to, p, go); send_text(j, j->state == THINKING ? "reasoning_content" : "content", p, go);
        at += go;
    }
    memmove(j->half.s, j->half.s + at, j->half.n - at + 1);
    j->half.n -= at;
}
static void write_rest(Job *j) { /* what was kept back turned out to be nothing else */
    size_t n = j->state == SAYING && !j->spelt ? whole_part(j->half.s, j->half.n) : 0;
    if (n) { buf_add(&j->text, j->half.s, n); send_text(j, "content", j->half.s, n); }
    buf_free(&j->half);
}
static void write_out(Job *j, int token) {
    int n;
    const char *s = word(token, &n);
    if (token == THINK_END) { j->state = SAYING; buf_free(&j->half); }
    else if (token == CALL_START) { if (j->state == CALLING) call_step(j, 1); write_rest(j); j->state = CALLING; buf_free(&j->call); j->call_at = 0; j->call_stage = 0; j->spelt = 0; }
    else if (token == CALL_END) { call_step(j, 1); j->state = SAYING; j->spelt = 0; }
    else write_text(j, s, (size_t)n);
}

/* ---- one request ---- */
static void progress(Job *j, double done) {
    double t = seconds();
    if (t - j->told < 0.4 && done < j->prompt) return;
    j->told = t;
    Json *o = json_obj(), *p = json_obj();
    json_set_num(p, "total", j->prompt); json_set_num(p, "cache", j->known); json_set_num(p, "processed", done); json_set_num(p, "time_ms", (t - j->begun) * 1e3);
    json_set(o, "prompt_progress", p);
    send_json(j, o);
}
static void at_layer(int l) { if (reading_job) progress(reading_job, reading_from + (double)reading_n * l / LAYERS); }
static Job *looking;             /* the one whose picture is being looked at */
static double looking_told;
static void at_eye(int done, int all) {
    double t = seconds();
    if (!looking || (t - looking_told < 0.4 && done < all)) return;
    looking_told = t;
    Json *o = json_obj(), *p = json_obj();
    json_set_num(p, "total", all); json_set_num(p, "processed", done); json_set_num(p, "picture", 1);
    json_set_num(p, "time_ms", (t - looking->begun) * 1e3);
    json_set(o, "prompt_progress", p);
    send_json(looking, o);
}
/* Looks at one picture and puts its tokens into the chat. NULL if all is well, else why not. */
static const char *add_picture(Room *r, Job *j, const char *url) {
    size_t n = 0;
    if (!j) { for (long i = 0; i < set.pixels / 1024; i++) token_add(&r->t, PICTURE); return NULL; } /* only counting: about that many */
    char *bytes = picture_bytes(url, &n);
    const char *why = "a picture was sent in a form Fred does not know";
    if (!bytes) return why;
    int w = 0, h = 0, rows = 0, wide = 0, high = 0;
    uint8_t *rgb = picture_read(bytes, n, &w, &h, &why);
    free(bytes);
    if (!rgb) return why;
    looking = j;
    looking_told = 0;
    eye_progress = at_eye;
    float *vec = eye_look(rgb, w, h, set.pixels, &rows, &wide, &high, &why);
    eye_progress = NULL;
    looking = NULL;
    free(rgb);
    if (!vec) return why;
    token_add(&r->t, PICTURE_START);
    room_picture(r, r->t.n, rows, wide, high, vec);
    for (int i = 0; i < rows; i++) token_add(&r->t, PICTURE);
    token_add(&r->t, PICTURE_END);
    return NULL;
}

/* What a request is about, as the rooms know it. */
typedef struct { const char *name; const Json *system, *first; Buf tools; uint64_t rules, *marks; int n, effort, think; } Wish;
static int understand(Job *j, Wish *w) { /* 0 if there are no messages */
    const Json *in = j->in, *ms = json_get(in, "messages"), *m = ms && ms->type == J_ARR ? ms->child : NULL;
    const char *want = json_str(in, "reasoning_effort", "");
    memset(w, 0, sizeof *w);
    if (!m) return 0;
    w->name = json_str(in, "chat", "");
    const Json *k = json_get(json_get(in, "chat_template_kwargs"), "enable_thinking");
    /* A program that does not say how long he may think was made for faster machines than this
     * one. It gets what Fred's own page calls "Briefly": left alone, he can think for minutes. */
    int unsaid = !*want && !json_get(in, "thinking_budget");
    w->think = unsaid ? set.think : (int)json_num(in, "thinking_budget", 0);
    w->effort = !strcmp(want, "off") || !strcmp(want, "none") || (k && !k->num) ? 0 : unsaid || !strcmp(want, "low") || !strcmp(want, "minimal") ? 1 : !strcmp(want, "xhigh") ? 3 : 2;
    if (!strcmp(json_str(m, "role", ""), "system")) { w->system = m; m = m->next; }
    w->first = m;
    j->tools = json_get(in, "tools");
    if (j->tools && (j->tools->type != J_ARR || !j->tools->child)) j->tools = NULL;
    j->may_call = j->tools && strcmp(json_str(in, "tool_choice", ""), "none");
    if (j->tools) {
        Buf *b = &w->tools;
        for (const Json *t = j->tools->child; t; t = t->next) { if (json_get(t, "function")) spaced(b, t); else { buf_str(b, "{\"type\": \"function\", \"function\": "); spaced(b, t); buf_str(b, "}"); } buf_str(b, "\n"); }
    } else buf_add(&w->tools, "", 0);
    w->rules = mix_in(w->system ? mark_of(w->system) : 1, w->tools.s, w->tools.n);
    for (const Json *x = m; x; x = x->next) { w->marks = xrealloc(w->marks, sizeof *w->marks * (size_t)(w->n + 1)); w->marks[w->n++] = mark_of(x); }
    return 1;
}
static void forget(Wish *w) { free(w->marks); buf_free(&w->tools); }
/* Says how many tokens of these messages it would have to read, and reads none. */
static void measure(Job *j) {
    Wish w;
    Room r = { 0 };
    int known, have, upto;
    uint64_t old;
    if (!understand(j, &w)) { refuse(j, 400, "There are no messages."); return; }
    const Room *best = room_best(w.name, w.rules, w.marks, w.n, &known, &have, &upto);
    const Json *m = w.first;
    for (int i = 0; i < known; i++) m = m->next;
    if (!best || !room_kind(best, RULES, &old) || old != w.rules) add_rules(&r, NULL, w.tools.s, w.system, w.rules, w.effort);
    for (; m; m = m->next) add_message(&r, NULL, m);
    Json *o = json_obj();
    json_set_num(o, "read", upto - have + r.t.n); json_set_num(o, "known", have); json_set_num(o, "per_second", total.read_per_s);
    pthread_mutex_lock(&j->lock); j->status = 200; json_write(&j->out, o); pthread_mutex_unlock(&j->lock);
    json_free(o); free(r.t.t); free(r.part); forget(&w);
}

static int begin(Job *j) { /* 1: it has a room, 0: that chat is still busy, -1: refused */
    const Json *in = j->in;
    const char *name = json_str(in, "chat", "");
    Wish w;
    int known = 0;
    uint64_t old;
    for (int i = 0; *name && i < rooms_n; i++) if (rooms[i].busy && !strcmp(rooms[i].name, name)) return 0;
    if (!understand(j, &w)) { refuse(j, 400, "There are no messages."); return -1; }
    const Json *m = w.first;
    Room *r = room_for(name, w.rules, w.marks, w.n, &known);
    if (!r) { refuse(j, 507, "There is not enough free space on the disk for this chat."); forget(&w); return -1; }
    r->busy = 1; r->used_at = now_s();
    rooms_tidy(r);
    j->room = r; j->save_at[0] = j->save_at[1] = -1;
    int has = r->t.n;
    if (!room_kind(r, RULES, &old) || old != w.rules) {
        add_rules(r, j, w.tools.s, w.system, w.rules, w.effort);
        if (!has) j->save_at[0] = r->t.n; /* new chats with the same rules begin here */
    }
    uint64_t level = 0;
    if (w.effort && (!room_kind(r, EFFORT, &level) || (int)level != w.effort)) { add_effort(r, w.effort); add_end(&r->t); }
    for (int i = 0; i < known; i++) m = m->next;
    for (int i = known; i < w.n; i++, m = m->next) { room_part(r, MESSAGE, w.marks[i]); add_message(r, j, m); }
    if (r->t.n > r->c.n) j->save_at[1] = r->t.n;
    room_part(r, MESSAGE, 0); /* the answer: its number is known when it is there */
    token_add(&r->t, TURN_START); words_add(&r->t, "assistant\n", 10); token_add(&r->t, THINK_START);
    if (!w.effort) token_add(&r->t, THINK_END);
    j->state = w.effort ? THINKING : SAYING;
    j->from = r->c.n; j->known = r->c.n; j->prompt = r->t.n;
    j->most = (int)json_num(in, "max_tokens", json_num(in, "max_completion_tokens", 0));
    j->think_most = w.think; j->think_least = w.effort > 1 ? THINK_LEAST : 0;
    int ctx = (int)json_num(in, "context", 0);
    if (ctx <= 0 || ctx > rooms_most()) ctx = rooms_most();
    forget(&w);
    if (j->prompt + 16 > ctx) {
        char s[160];
        snprintf(s, sizeof s, "Prompt (%d tokens) exceeds the available context size (%d tokens)", j->prompt, ctx);
        r->parts--;
        refuse(j, 400, s);
        return -1;
    }
    if (j->most <= 0 || j->most > ctx - j->prompt) j->most = ctx - j->prompt;
    total.saved += j->known;
    return 1;
}
static void end(Job *j, const char *why) {
    Room *r = j->room;
    if (r) {
        if (j->state == CALLING && j->call.n) call_step(j, 1); else write_rest(j);
        if (r->c.n >= j->prompt || j->wrote) { /* it has begun to answer: give the message its number */
            Json *m = json_obj();
            json_set_str(m, "role", "assistant"); json_set_str(m, "content", j->text.s ? j->text.s : "");
            if (j->all_calls->child) json_set(m, "tool_calls", json_copy(j->all_calls));
            if (j->text.n || j->all_calls->child) r->part[r->parts - 1].mark = mark_of(m);
            json_free(m);
            if (j->state == THINKING) token_add(&r->t, THINK_END);
            if (j->state == CALLING) token_add(&r->t, CALL_END);
            token_add(&r->t, TURN_END); words_add(&r->t, "\n", 1);
        } else if (r->parts && j->prompt) { r->t.n = r->part[--r->parts].from; if (r->t.n < r->c.n) r->t.n = r->c.n; } /* stopped while reading: what was read stays */
        r->busy = 0; r->used_at = now_s();
        if (r->t.n < r->c.n || (r->parts && r->part[r->parts - 1].from > r->t.n)) room_wake(r);
    }
    if (why) {
        if (j->stream) send_delta(j, NULL, why);
        else {
            Json *o = json_obj(), *a = json_arr(), *c = json_obj(), *m = json_obj(), *t;
            json_set_str(m, "role", "assistant"); json_set_str(m, "content", j->text.s ? j->text.s : "");
            if (j->thought.n) json_set_str(m, "reasoning_content", j->thought.s);
            if (j->all_calls->child) json_set(m, "tool_calls", json_copy(j->all_calls));
            json_set_num(c, "index", 0); json_set(c, "message", m); json_set_str(c, "finish_reason", why); json_push(a, c); json_set(o, "choices", a);
            json_set(o, "usage", used(j));
            t = json_obj();
            json_set_num(t, "prompt_n", j->prompt - j->known); json_set_num(t, "cache_n", j->known); json_set_num(t, "prompt_ms", j->reading * 1e3);
            json_set_num(t, "prompt_per_second", j->reading > 0 ? (j->prompt - j->known) / j->reading : 0);
            json_set_num(t, "predicted_n", j->wrote); json_set_num(t, "predicted_ms", j->writing * 1e3);
            json_set_num(t, "predicted_per_second", j->writing > 0 ? j->wrote / j->writing : 0);
            json_set(o, "timings", t);
            pthread_mutex_lock(&j->lock); j->status = 200; json_write(&j->out, o); pthread_mutex_unlock(&j->lock);
            json_free(o);
        }
    }
    pthread_mutex_lock(&queue_lock);
    for (Job **p = &queue; *p; p = &(*p)->next) if (*p == j) { *p = j->next; break; }
    pthread_mutex_unlock(&queue_lock);
    total.jobs--;
    pthread_mutex_lock(&j->lock); /* from here on it belongs to its connection */
    if (why && j->stream) buf_str(&j->out, "data: [DONE]\n\n");
    j->over = 1;
    pthread_cond_signal(&j->wake);
    pthread_mutex_unlock(&j->lock);
}
static int place_at(const Room *r, int token) { /* the place the model gives this token */
    int place = 0, i = 0;
    for (int k = 0; k < r->pics && r->pic[k].at < token; k++) {
        place += r->pic[k].at - i;
        place += r->pic[k].wide > r->pic[k].high ? r->pic[k].wide : r->pic[k].high;
        i = r->pic[k].at + r->pic[k].rows;
    }
    return place + token - i;
}
static int (*places)[3];
static float *picture_rows;
static int places_for;
static void run_to(Job *j, int n, int want, float *out) {
    Room *r = j->room;
    Batch b = { .token = r->t.t + r->c.n, .n = n, .want = want, .out = out, .guessed = want == 2 };
    if (r->pics) {
        if (places_for < n) {
            places = xrealloc(places, sizeof *places * (size_t)n);
            picture_rows = xrealloc(picture_rows, sizeof *picture_rows * DIM * (size_t)n);
            places_for = n;
        }
        memset(picture_rows, 0, sizeof *picture_rows * DIM * (size_t)n);
        int at = place_at(r, r->c.n);
        for (int i = 0; i < n; i++) {
            Pic *p = b.token[i] == PICTURE ? room_picture_at(r, r->c.n + i) : NULL;
            if (!p) { places[i][0] = places[i][1] = places[i][2] = at++; continue; }
            int k = r->c.n + i - p->at, row = p->wide ? k / p->wide : 0, col = p->wide ? k % p->wide : 0;
            int from = at - k; /* where its first token sits, even when it began in an earlier batch */
            places[i][0] = from;
            places[i][1] = from + row;
            places[i][2] = from + col;
            const float *v = room_picture_rows(r, p);
            if (v) memcpy(picture_rows + (size_t)i * DIM, v + (size_t)k * DIM, DIM * sizeof *v);
            if (k == p->rows - 1) at = from + (p->wide > p->high ? p->wide : p->high);
        }
        b.place = (const int (*)[3])places;
        b.picture = picture_rows;
    }
    model_run(&r->c, &b);
}
static void run(Job *j, int n, int want) { run_to(j, n, want, j->next_word); }

/* ---- guessing ahead ----
 * What comes next is foretold from the text alone: where the same last few tokens went by before, here or in another
 * chat that is open, whatever followed them may follow again. It costs a search and nothing else, and when an answer
 * quotes code or repeats a phrase it is right most of the time. The guesses are put to the model beside the token just
 * written, all in one pass, and it says what follows each. As long as it would have chosen the guess itself, the next
 * word is had for less than half the price; the first that it would not have chosen ends the run, and is right itself.
 * Each word is drawn from the same numbers, to the last digit, with the same throw of the dice as without guessing,
 * so the answer is the same too.
 *
 * A wrong guess costs its share of a pass. So he counts how often a guess stood after so many tokens that were alike,
 * and how long a pass takes with one token and with each one more, and puts as many guesses to the model as give the
 * most words a second on this machine: none at all, often enough. */
static struct { float right, all; } stood[ALIKE_MOST + 1];
static double one_s, more_s; /* seconds: a pass with one token, and each guess more in it */

static double odds(int alike) { /* that a guess stands: at first as in 39 chats they were counted in, soon as in this one */
    if (alike > ALIKE_MOST) alike = ALIKE_MOST;
    double at_first = alike == ALIKE_MOST ? 0.97 : alike > 8 ? 0.85 : 0.13 + 0.085 * alike;
    return (stood[alike].right + 10 * at_first) / (stood[alike].all + 10);
}
static void learn(Job *j, int token) { /* this token came where something was foretold */
    if (!j->alike) return;
    int a = j->alike > ALIKE_MOST ? ALIKE_MOST : j->alike;
    stood[a].right = stood[a].right * 0.98f + (token == j->foretold);
    stood[a].all = stood[a].all * 0.98f + 1;
    j->alike = 0;
}
static int foretell(const Room *r, int *to, int most, int *alike) { /* how many tokens it could foretell */
    const int *end = r->t.t + r->t.n, *best = NULL, *stop = NULL;
    int longest = 0;
    for (int k = -1; k < rooms_n && longest < ALIKE_MOST; k++) {
        const Room *o = k < 0 ? r : &rooms[k];
        if (k >= 0 && (o == r || o->t.n < 2)) continue;
        const int *t = o->t.t, *e = t + o->t.n;
        for (const int *at = e - 1 - (o == r); at >= t && e - at < 1 << 18; at--) { /* the newest first */
            if (*at != end[-1]) continue;
            int m = 1;
            while (m < ALIKE_MOST && at - m >= t && end - 1 - m >= r->t.t && at[-m] == end[-1 - m]) m++;
            if (m > longest && at + 1 < e) { longest = m; best = at + 1; stop = e; if (m == ALIKE_MOST) break; }
        }
    }
    int n = 0;
    while (n < most && best + n < stop && (best[n] < END_TEXT || best[n] > PICTURE)) { to[n] = best[n]; n++; } /* an end, or a picture, is not guessed at */
    *alike = longest;
    return n;
}
static int worth(int alike, int n) { /* of n guesses, as many as give the most words a second */
    double one = one_s > 0 ? one_s : 1, more = more_s > 0 ? more_s : one / 2, all = 1, words = 1, best = 1 / one;
    int k = 0;
    for (int i = 1; i <= n; i++) {
        words += all *= odds(alike + i - 1);
        if (words / (one + i * more) > best) { best = words / (one + i * more); k = i; }
    }
    return k;
}

/* ---- writing ---- */
/* When it has thought enough, it may end the line. Then a sentence is put into its thought that leads to the answer, and the
 * thought ends there. In its training no thought ended in the middle, or with a line break: cut off like that, the small
 * model lost the thread now and then, and went on with something else altogether. */
static int next_token(Job *j, float *row) { /* row: how likely each token is to follow */
    if (j->lasts && j->lasts < j->last.n) return j->last.t[j->lasts++];
    if (j->calls && j->state == SAYING) /* what he does next depends on what comes of this call, so nothing can follow it */
        for (const Json *x = json_get(j->in, "last_call") ? json_get(j->in, "last_call")->child : NULL; x; x = x->next) if (x->str && !strcmp(x->str, j->call_name)) return TURN_END;
    int token = choose_from(j, row), over = j->state == THINKING && j->think_most > 0 ? j->wrote - j->think_most : -1, n;
    if (j->state == THINKING && (token == CALL_START || token == TURN_END || token == END_TEXT)) { /* the thought ends first */
        token_add(&j->last, THINK_END);
        if (token == CALL_START) token_add(&j->last, CALL_START);
        return j->last.t[j->lasts++];
    }
    if (over < 0 || token == THINK_END) return token;
    const char *s = word(token, &n), *line = memchr(s, '\n', (size_t)n), *say = json_str(j->in, "thinking_end", "That is enough thinking. Now I answer.");
    int begins = j->thought.n && j->thought.s[j->thought.n - 1] == '\n';
    if (over < 60 && !line && !begins) return token;
    Buf b = { 0 };
    if (line) buf_add(&b, s, (size_t)(line - s)); /* the full stop that goes with it */
    if (*say && (b.n || !begins)) buf_str(&b, "\n\n");
    buf_str(&b, say);
    add_text(&j->last, &b);
    token_add(&j->last, THINK_END);
    return j->last.t[j->lasts++];
}
static int write_down(Job *j, int token) { /* 0: the answer ends here, and j may be gone */
    Room *r = j->room;
    learn(j, token);
    if (token == TURN_END || token == END_TEXT) { end(j, j->calls ? "tool_calls" : "stop"); return 0; }
    token_add(&r->t, token);
    j->wrote++; total.wrote++;
    write_out(j, token);
    if (j->wrote >= j->most) { end(j, j->calls && j->state != CALLING ? "tool_calls" : "length"); return 0; } /* a call that is complete is not cut off */
    if (chat_room(&r->c, r->t.n)) { refuse(j, 507, "The disk is full."); end(j, NULL); return 0; }
    return 1;
}
static void step(Job *j, int alone) {
    Room *r = j->room;
    double t = seconds();
    if (r->c.n < j->prompt) {
        int from = r->c.n, to = j->prompt, most = alone ? BATCH : SHARED_BATCH;
        for (int i = 0; i < 2; i++) if (j->save_at[i] > from && j->save_at[i] < to) to = j->save_at[i];
        if (to - from > most) to = from + most;
        if (chat_room(&r->c, to)) { refuse(j, 507, "The disk is full."); end(j, NULL); return; }
        reading_job = j; reading_from = from; reading_n = to - from;
        run(j, to - from, to == j->prompt);
        reading_job = NULL;
        total.read += to - from;
        for (int i = 0; i < 2; i++) if (j->save_at[i] == to) { room_stop(r); break; }
        progress(j, to);
        j->reading += seconds() - t;
        return;
    }
    if (r->c.n == r->t.n && !write_down(j, next_token(j, j->next_word))) return;
    int guess[GUESSES], k = guess_n > 0 ? foretell(r, guess, guess_n, &j->alike) : 0; /* the model has yet to read the last token */
    if (k) { j->foretold = guess[0]; if (!guess_always) k = worth(j->alike, k); } else j->alike = 0;
    if (k && chat_room(&r->c, r->t.n + k)) k = 0;
    double begun = seconds();
    if (!k) {
        run(j, 1, 1);
        double took = seconds() - begun;
        one_s += one_s > 0 ? (took - one_s) / 16 : took;
        more_s += more_s > 0 ? (one_s / 2 - more_s) / 256 : 0; /* what was measured once does not hold for ever */
        j->writing += seconds() - t;
        return;
    }
    int alike = j->alike;
    if (!j->rows) j->rows = xmalloc(sizeof(float) * VOCAB * (1 + GUESSES));
    for (int i = 0; i < k; i++) token_add(&r->t, guess[i]);
    run_to(j, 1 + k, 2, j->rows);           /* what follows the last token, and what follows each guess */
    r->t.n -= k;
    double now = seconds(), each = (now - begun - one_s) / k;
    if (one_s > 0 && each > 0) more_s += more_s > 0 ? (each - more_s) / 8 : each;
    j->writing += now - t;
    total.guessed += k;
    for (int i = 0; i < k; i++) {
        j->foretold = guess[i]; j->alike = alike + i;
        int token = next_token(j, j->rows + (size_t)i * VOCAB), same = token == guess[i];
        total.stood += same;
        model_right(&r->c, i + same);       /* said before it is written down, because that may end the answer */
        if (!write_down(j, token) || !same) return; /* the model's own word instead of the guess is one it has yet to read */
    }
    memcpy(j->next_word, j->rows + (size_t)k * VOCAB, VOCAB * sizeof *j->rows); /* all stood, so the word after them is known too */
}
static void *engine(void *x) {
    (void)x;
    double idle = seconds();
    int rested = 1;
    while (!quit) {
        pthread_mutex_lock(&queue_lock);
        Job *j = NULL;
        int n = 0;
        for (Job *q = queue; q; q = q->next) { n++; if (!j || q->spent < j->spent) j = q; }
        if (!j) { struct timespec w; clock_gettime(CLOCK_MONOTONIC, &w); w.tv_sec++; pthread_cond_timedwait(&queue_wake, &queue_lock, &w); }
        pthread_mutex_unlock(&queue_lock);
        if (!j) {
            if (!rested && seconds() - idle > 3) { for (int i = 0; i < rooms_n; i++) room_rest(&rooms[i]); store_save(); rested = 1; }
            continue;
        }
        double t = seconds();
        rested = 0;
        if (j->stop) end(j, j->only_measure ? NULL : "stop");
        else if (j->only_measure) { measure(j); end(j, NULL); }
        else if (!j->room) {
            if (!j->begun) j->begun = t;
            int k = begin(j);
            if (k < 0) end(j, NULL); else if (!k) { usleep(5000); j->spent += 0.005; } else j->spent += seconds() - t;
        } else { j->spent += 1e-3; step(j, n == 1); /* it may be gone now */
            pthread_mutex_lock(&queue_lock);
            for (Job *q = queue; q; q = q->next) if (q == j) q->spent += seconds() - t;
            pthread_mutex_unlock(&queue_lock);
        }
        idle = seconds();
    }
    for (int i = 0; i < rooms_n; i++) { rooms[i].busy = 0; room_rest(&rooms[i]); }
    store_save();
    exit(0);
}

/* ---- HTTP ---- */
static int send_all(int fd, const char *p, size_t n) { while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w < 0 && errno == EINTR) continue; if (w <= 0) return 0; p += w; n -= (size_t)w; } return 1; }
static void reply(int fd, int status, const char *type, const char *body, size_t n) {
    Buf b = { 0 };
    buf_fmt(&b, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", status, status == 200 ? "OK" : "Error", type, n);
    buf_add(&b, body, n);
    send_all(fd, b.s, b.n);
    buf_free(&b);
}
static void reply_json(int fd, Json *o) { Buf b = { 0 }; json_write(&b, o); reply(fd, 200, "application/json", b.s, b.n); buf_free(&b); json_free(o); }
static double heat(void) { /* the processor's temperature, or 0 */
    char p[80], *s;
    for (int i = 0; i < 16; i++) {
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/type", i);
        if (!(s = file_read(p, 64, NULL))) return 0;
        int cpu = strstr(s, "pkg_temp") || strstr(s, "cpu") || strstr(s, "soc");
        free(s);
        if (!cpu) continue;
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", i);
        if (!(s = file_read(p, 64, NULL))) return 0;
        double t = atof(s) / 1000;
        free(s);
        return t;
    }
    return 0;
}
static double own_memory(void) { /* what this program itself holds */
    size_t n = 0;
    char *s = file_read("/proc/self/statm", 200, NULL);
    if (s) { long long all = 0, pages = 0; sscanf(s, "%lld %lld", &all, &pages); n = (size_t)pages * (size_t)sysconf(_SC_PAGESIZE); free(s); }
    return (double)n;
}
static Json *state(void) {
    static float uses[LAYERS * EXPERTS];
    StoreInfo i;
    Json *o = json_obj();
    store_info(&i, uses);
    json_set_str(o, "model", set.name);
    json_set_num(o, "threads", team_size); json_set_num(o, "heat", heat());
    json_set_num(o, "context", rooms_most()); json_set_num(o, "open", open_by_now);
    json_set_str(o, "engine", "Fred");
    json_set_num(o, "writes_per_second", total.wrote_per_s); json_set_num(o, "reads_per_second", total.read_per_s);
    int tokens = 0;
    for (int i = 0; i < rooms_n; i++) if (rooms[i].t.n > tokens && (rooms[i].busy || rooms[i].awake)) tokens = rooms[i].t.n;
    json_set_num(o, "chat_tokens", tokens);
    json_set_num(o, "memory_bytes", own_memory());
    json_set_num(o, "read", (double)total.read); json_set_num(o, "wrote", (double)total.wrote); json_set_num(o, "not_read_again", (double)total.saved);
    json_set_num(o, "memory_free", memory_free());
    json_set_num(o, "memory_all", (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGESIZE));
    json_set_num(o, "experts_bytes", i.bytes); json_set_num(o, "experts_all", i.all); json_set_num(o, "experts_here", i.here);
    json_set_num(o, "experts_found", (double)i.hits); json_set_num(o, "experts_fetched", (double)i.misses);
    json_set_num(o, "chats_bytes", rooms_bytes()); json_set_num(o, "busy", total.jobs);
    json_set_num(o, "guessed", (double)total.guessed); json_set_num(o, "guessed_right", (double)total.stood);
    return o;
}
static Json *experts_used(void) {
    static float uses[LAYERS * EXPERTS];
    StoreInfo i;
    Json *o = json_obj(), *a = json_arr();
    store_info(&i, uses);
    json_set_num(o, "layers", LAYERS); json_set_num(o, "experts", EXPERTS); json_set_num(o, "active", PICKED);
    Json *last = NULL;
    for (int k = 0; k < LAYERS * EXPERTS; k++) { Json *n = xmalloc(sizeof *n); *n = (Json){ .type = J_NUM, .num = floor(uses[k]) }; if (last) last->next = n; else a->child = n; last = n; }
    json_set(o, "uses", a);
    return o;
}
static void chat_request(int fd, char *body, int only_measure) {
    Job *j = xmalloc(sizeof *j);
    memset(j, 0, sizeof *j);
    j->in = json_parse(body);
    if (!j->in || j->in->type != J_OBJ) { static const char *s = "{\"error\":{\"message\":\"That is not JSON.\"}}"; reply(fd, 400, "application/json", s, strlen(s)); json_free(j->in); free(j); return; }
    pthread_mutex_init(&j->lock, NULL); pthread_cond_init(&j->wake, NULL);
    j->only_measure = only_measure;
    j->stream = json_true(j->in, "stream") && !only_measure;
    j->next_word = xmalloc(sizeof(float) * VOCAB);
    j->all_calls = json_arr();
    j->heat = (float)json_num(j->in, "temperature", 1); j->sure = (float)json_num(j->in, "top_p", 0.95); j->among = (int)json_num(j->in, "top_k", 20); j->least = (float)json_num(j->in, "min_p", 0);
    double seed = json_num(j->in, "seed", -1);
    j->dice = seed >= 0 ? (uint64_t)seed : (uint64_t)now_ms() * 0x9e3779b97f4a7c15ull ^ (uint64_t)(uintptr_t)j;
    pthread_mutex_lock(&queue_lock);
    double least = 1e18;
    for (Job *q = queue; q; q = q->next) if (q->spent < least) least = q->spent;
    j->spent = queue ? least : 0;
    Job **p = &queue;
    while (*p) p = &(*p)->next;
    *p = j; total.jobs++;
    pthread_cond_signal(&queue_wake);
    pthread_mutex_unlock(&queue_lock);
    int head = 0, dead = 0;
    for (;;) {
        pthread_mutex_lock(&j->lock);
        if (!j->out.n && !j->over) { struct timespec w; clock_gettime(CLOCK_REALTIME, &w); w.tv_nsec += 200000000; if (w.tv_nsec >= 1000000000) { w.tv_sec++; w.tv_nsec -= 1000000000; } pthread_cond_timedwait(&j->wake, &j->lock, &w); }
        Buf b = { 0 };
        if (j->stream || j->over) { b = j->out; memset(&j->out, 0, sizeof j->out); }
        int over = j->over, status = j->status;
        pthread_mutex_unlock(&j->lock);
        if (!dead && status) {
            if (status != 200 || !j->stream) { if (over) reply(fd, status, "application/json", b.s ? b.s : "", b.n); }
            else {
                static const char H[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
                if (!head++) dead = !send_all(fd, H, sizeof H - 1);
                if (!dead && b.n) dead = !send_all(fd, b.s, b.n);
            }
        }
        buf_free(&b);
        if (over) break;
        struct pollfd q = { fd, POLLRDHUP, 0 }; /* the other side has gone: stop */
        if (!dead && poll(&q, 1, 0) > 0 && q.revents & (POLLRDHUP | POLLHUP | POLLERR)) dead = 1;
        if (dead) j->stop = 1;
    }
    json_free(j->in); json_free(j->all_calls); free(j->next_word); free(j->rows); free(j->last.t);
    buf_free(&j->out); buf_free(&j->text); buf_free(&j->thought); buf_free(&j->half); buf_free(&j->call);
    pthread_mutex_destroy(&j->lock); pthread_cond_destroy(&j->wake);
    free(j);
}
static void *serve(void *x) {
    int fd = (int)(intptr_t)x;
    Buf b = { 0 };
    char t[65536], *end = NULL;
    struct timeval tv = { 30, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    for (;;) { /* up to the end of the heading, however much of the body comes with it */
        end = b.s ? strstr(b.s, "\r\n\r\n") : NULL;
        if (end || b.n >= 65536) break;
        ssize_t n = recv(fd, t, sizeof t, 0);
        if (n <= 0) goto done;
        buf_add(&b, t, (size_t)n);
    }
    if (!end) goto done;
    size_t head = (size_t)(end - b.s) + 4, len = 0;
    char *body = NULL, method[8] = "", path[128] = "";
    int web = 0;
    b.s[head - 2] = 0;
    sscanf(b.s, "%7s %127s", method, path);
    for (char *l = strstr(b.s, "\r\n"); l; l = strstr(l + 2, "\r\n")) { if (!strncasecmp(l + 2, "content-length:", 15)) len = strtoull(l + 17, NULL, 10); if (!strncasecmp(l + 2, "origin:", 7)) web = 1; }
    if (web) { static const char *s = "{\"error\":{\"message\":\"Web pages may not use the engine.\"}}"; reply(fd, 403, "application/json", s, strlen(s)); goto done; }
    if (len > MOST_BODY) goto done;
    body = xmalloc(len + 1);
    size_t have = b.n - head < len ? b.n - head : len;
    memcpy(body, b.s + head, have);
    while (have < len) { ssize_t n = recv(fd, body + have, len - have, 0); if (n <= 0) { free(body); goto done; } have += (size_t)n; }
    body[len] = 0;
    if (!strcmp(method, "GET") && !strcmp(path, "/v1/models")) {
        Json *o = json_obj(), *a = json_arr(), *m = json_obj();
        json_set_str(m, "id", set.name); json_set_str(m, "engine", "fred"); json_set(m, "supports_vision", json_parse(set.eye ? "true" : "false")); json_set_num(m, "max_ctx", rooms_most());
        json_push(a, m); json_set(o, "data", a);
        reply_json(fd, o);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/state")) reply_json(fd, state());
    else if (!strcmp(method, "GET") && !strcmp(path, "/experts")) reply_json(fd, experts_used());
    else if (!strcmp(method, "POST") && !strcmp(path, "/v1/chat/completions")) chat_request(fd, body, 0);
    else if (!strcmp(method, "POST") && !strcmp(path, "/measure")) chat_request(fd, body, 1); /* the same request, to know how long it would take */
    else if (!strcmp(method, "POST") && !strcmp(path, "/guess")) { /* how many tokens to guess ahead, while it runs */
        Json *in = json_parse(body ? body : "");
        int n = (int)json_num(in, "n", -1);
        if (n < 0 || n > GUESSES) reply(fd, 400, "application/json", "{\"error\":{\"message\":\"n must be between 0 and 3\"}}", 0);
        else {
            guess_n = n; guess_always = json_num(in, "always", 0) > 0; /* neither changes what the model says, so what the chats have on disk is still right */
            Json *o = json_obj(); json_set_num(o, "guess", n);
            json_set_num(o, "guessed", (double)total.guessed); json_set_num(o, "stood", (double)total.stood);
            reply_json(fd, o);
        }
        json_free(in);
    }
    else if (!strcmp(method, "POST") && !strcmp(path, "/open")) { /* how much of the refusal direction to take out, while it runs */
        Json *in = json_parse(body ? body : "");
        double by = json_num(in, "by", -1);
        if (by < 0 || by > 8) reply(fd, 400, "application/json", "{\"error\":{\"message\":\"by must be between 0 and 8\"}}", 0);
        else if (model_open_by(by)) reply(fd, 409, "application/json", "{\"error\":{\"message\":\"this engine was started without directions\"}}", 0);
        else {
            /* What the chats have on disk was worked out at the old strength. Reading it back now
             * would mix the two, so it goes; the next question is read again from the start. */
            int busy = rooms_forget();
            open_by_now = by;
            Json *o = json_obj(); json_set_num(o, "open", by); json_set_num(o, "kept", busy);
            reply_json(fd, o);
        }
        json_free(in);
    }
    else { static const char *s = "{\"error\":{\"message\":\"There is nothing here.\"}}"; reply(fd, 404, "application/json", s, strlen(s)); }
    free(body);
done:
    buf_free(&b);
    close(fd);
    return NULL;
}
static void leave(int s) { (void)s; if (quit) _exit(1); quit = 1; }

/* --states: for each line of a file, run the words through the model once and write down what
 * every layer made of the last one. Nothing is generated and no socket is opened. This is the
 * measurement Heretic needs; training/heretic.py turns it into a direction. */
static int write_states(const char *in, const char *out) {
    FILE *f = fopen(in, "r"), *o = f ? fopen(out, "wb") : NULL;
    if (!f || !o) { fprintf(stderr, "fred-engine: cannot open %s\n", f ? out : in); if (f) fclose(f); return 1; }
    float *got = xmalloc((size_t)(LAYERS + 1) * DIM * sizeof *got);
    char *line = NULL;
    size_t cap = 0;
    int lines = 0;
    for (ssize_t n; (n = getline(&line, &cap, f)) > 0; ) {
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n) continue;
        Tokens t = { 0 };
        Chat c = { 0 };
        /* asked the way a chat asks, so the states are the ones a real question makes */
        token_add(&t, TURN_START);
        words_add(&t, "user\n", 5);
        words_add(&t, line, (size_t)n);
        token_add(&t, TURN_END);
        token_add(&t, TURN_START);
        words_add(&t, "assistant\n", 10);
        if (chat_new(&c, t.n + 8, -1) || chat_room(&c, t.n)) { fprintf(stderr, "fred-engine: no room for line %d\n", lines + 1); free(t.t); return 1; }
        memset(got, 0, (size_t)(LAYERS + 1) * DIM * sizeof *got);
        for (int at = 0; at < t.n; ) {
            int k = t.n - at < BATCH ? t.n - at : BATCH;
            Batch b = { .token = t.t + at, .n = k, .want = 0 };
            model_watch(at + k == t.n ? got : NULL, k - 1); /* the last token of the whole question */
            model_run(&c, &b);
            at += k;
        }
        model_watch(NULL, 0);
        if (fwrite(got, sizeof *got, (size_t)(LAYERS + 1) * DIM, o) != (size_t)(LAYERS + 1) * DIM) { fprintf(stderr, "fred-engine: cannot write %s\n", out); return 1; }
        chat_free(&c); free(t.t);
        fprintf(stderr, "\rfred-engine: %d lines", ++lines); fflush(stderr);
    }
    fprintf(stderr, "\rfred-engine: wrote %d x %d x %d numbers to %s\n", lines, LAYERS + 1, DIM, out);
    free(line); free(got); fclose(f);
    return fclose(o) ? 1 : 0;
}

int main(int argc, char **v) {
    const char *model = NULL, *pairs = NULL, *chats = NULL, *usage = NULL, *host = "127.0.0.1", *open_ = NULL;
    double open_by = 1.5;
    const char *eye = NULL, *states_in = NULL, *states_out = NULL;
    int threads = 0, count = 12;
    double limit = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const char *a = v[i], *b = v[i + 1];
        if (!strcmp(a, "--model")) model = b; else if (!strcmp(a, "--pairs")) pairs = b; else if (!strcmp(a, "--port")) set.port = atoi(b); else if (!strcmp(a, "--context")) set.ctx = atoi(b);
        else if (!strcmp(a, "--threads")) threads = atoi(b); else if (!strcmp(a, "--chats")) chats = b; else if (!strcmp(a, "--keep")) count = atoi(b); else if (!strcmp(a, "--usage")) usage = b;
        else if (!strcmp(a, "--pictures")) eye = b; else if (!strcmp(a, "--pixels")) set.pixels = atol(b);
        else if (!strcmp(a, "--states")) states_in = b; else if (!strcmp(a, "--states-out")) states_out = b;
        else if (!strcmp(a, "--guess")) guess_n = atoi(b) < 0 ? 0 : atoi(b) > GUESSES ? GUESSES : atoi(b);
        else if (!strcmp(a, "--memory")) limit = atof(b) * 1e9; else if (!strcmp(a, "--open")) open_ = b; else if (!strcmp(a, "--open-by")) open_by = atof(b); else if (!strcmp(a, "--name")) set.name = (char *)b; else if (!strcmp(a, "--think")) set.think = atoi(b);
        else { fprintf(stderr, "fred-engine: unknown option %s\n", a); return 2; }
    }
    if (!model || !pairs) { fprintf(stderr, "usage: fred-engine --model FILE --pairs FILE [--port N] [--context TOKENS] [--threads N] [--chats FOLDER] [--keep CHATS] [--usage FILE] [--memory GB] [--name TEXT] [--think TOKENS] [--open FILE] [--open-by HOW_MUCH] [--pictures FILE] [--pixels N] [--states QUESTIONS --states-out FILE]\n"); return 2; }
    if (!states_in != !states_out) { fprintf(stderr, "fred-engine: --states needs --states-out as well\n"); return 2; }
    /* Measuring a model that already has the direction taken out measures almost nothing. */
    if (states_in && open_) { fprintf(stderr, "fred-engine: --states is for the model as published; leave --open off\n"); return 2; }
    signal(SIGPIPE, SIG_IGN); signal(SIGTERM, leave); signal(SIGINT, leave);
    if (states_in) {
        team_start(threads);
        if (model_open(model, pairs, usage, limit, BATCH)) { fprintf(stderr, "fred-engine: %s\n", load_error); return 1; }
        if (model_uncensor(open_, open_ ? open_by : 0)) { fprintf(stderr, "fred-engine: %s\n", load_error); return 1; }
        size_t wn;
        uint64_t wat = file_part(&model_file, "tiktoken.model", &wn);
        char *wl = xmalloc(wn + 1);
        if (!wn || file_get(&model_file, wat, wl, wn) || words_open(wl, wn)) { fprintf(stderr, "fred-engine: %s has no list of words\n", model); return 1; }
        return write_states(states_in, states_out);
    }
    pthread_condattr_t ca; pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&queue_wake, &ca);
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons((uint16_t)set.port) };
    inet_pton(AF_INET, host, &at.sin_addr);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(s, (struct sockaddr *)&at, sizeof at)) { fprintf(stderr, "fred-engine: port %d is in use\n", set.port); return 1; }
    double t = seconds();
    team_start(threads);
    if (model_open(model, pairs, usage, limit, BATCH)) { fprintf(stderr, "fred-engine: %s\n", load_error); return 1; }
    open_by_now = open_ ? open_by : 0;
    if (model_uncensor(open_, open_by)) { fprintf(stderr, "fred-engine: %s\n", load_error); return 1; }
    size_t n;
    uint64_t where = file_part(&model_file, "tiktoken.model", &n);
    char *list = xmalloc(n + 1);
    if (!n || file_get(&model_file, where, list, n) || words_open(list, n)) { fprintf(stderr, "fred-engine: %s has no list of words\n", model); return 1; }
    if (eye) set.eye = eye_open(eye); /* a picture needs its own weights; without them Fred says he cannot see */
    if (set.ctx < 4096) set.ctx = 4096;
    if (rooms_open(chats, set.ctx, count < 2 ? 2 : count)) { fprintf(stderr, "fred-engine: cannot write to %s\n", chats); return 1; }
    model_layer = at_layer;
    pthread_t th;
    pthread_create(&th, NULL, engine, NULL);
    listen(s, 32);
    printf("fred-engine: ready after %.1f seconds, %d threads, context %d tokens, http://%s:%d\n", seconds() - t, team_size, rooms_most(), host, set.port);
    fflush(stdout);
    pthread_attr_t pa; pthread_attr_init(&pa); pthread_attr_setdetachstate(&pa, PTHREAD_CREATE_DETACHED); pthread_attr_setstacksize(&pa, 1 << 20);
    for (;;) {
        int fd = accept4(s, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) { if (quit) pause(); continue; }
        if (pthread_create(&th, &pa, serve, (void *)(intptr_t)fd)) close(fd);
    }
}
