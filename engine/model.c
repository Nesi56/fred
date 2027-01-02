#include "model.h"
#include "num.h"
#include "team.h"
#include "words.h"
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#ifdef __AVX2__
#include <immintrin.h>
#endif

typedef struct { Mat down, up; float *norm; uint16_t *share; } Mix; /* mixes the four streams into one input */
typedef struct {
    int full;
    Mix mix[2];                                    /* before the attention, before the experts */
    Mat in[4], out;                                /* full: query, key, value, index; else: query-key-value, gate */
    float *conv, *norm, *decay, *decay_add;        /* conv: [4][8192] */
    uint16_t *a, *b;
    float *q_norm, *k_norm, *iq_norm, *ik_norm;
    uint16_t *router, *share;
    Mat gate, up, down;                            /* the expert that always works */
} Layer;

File model_file;
double model_time[8];
void (*model_layer)(int);
static Layer layers[LAYERS];
static Mat head;
static float *last_norm;
/* How much of one direction is taken out of everything each layer writes. The model will not refuse what it can still do;
 * it is the user's own copy on their own computer. 0 leaves the model as it came. */
static float *no_way;   /* [LAYERS + 1][DIM]: the last one is for the words themselves */
static float how_much_less;
static const float *now_no_way;
static int now_layer;
/* The same vectors the directions above are taken out of, written down for one token. With these
 * from a question the model refuses and one it does not, the direction can be worked out from the
 * model itself, instead of being taken on trust from someone else's file. See training/heretic.py. */
static float *watch;
static int watch_token = -1;
static void watch_put(int slot, const float *v, int token) {
    if (watch && token == watch_token) memcpy(watch + (size_t)slot * DIM, v, DIM * sizeof(float));
}
void model_watch(float *to, int token) { watch = to; watch_token = to ? token : -1; }
static void take_out(float *y, int n, const float *r, float by) { /* y -= by * r * (r . y), for n tokens */
    if (!r || by == 0) return;
    for (int i = 0; i < n; i++, y += DIM) { float k = dot(r, y, DIM) * by; for (int j = 0; j < DIM; j += 8) save8(y + j, load8(y + j) - k * load8(r + j)); }
}
int model_uncensor(const char *path, double by) {
    if (!path || by == 0) { no_way = NULL; how_much_less = 0; return 0; }
    size_t n = (size_t)(LAYERS + 1) * DIM * sizeof(float);
    char head[8];
    float *d = keep(n);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t got = fd < 0 ? -1 : read(fd, head, 8);
    if (got == 8 && memcmp(head, "FREDDIR1", 8)) got = -1;
    for (size_t at = 0; got == 8 && at < n; ) { ssize_t k = read(fd, (char *)d + at, n - at); if (k <= 0) { got = -1; break; } at += (size_t)k; }
    if (fd >= 0) close(fd);
    if (got != 8) { snprintf(load_error, sizeof load_error, "%s does not hold directions for Fred", path); return -1; }
    for (int i = 0; i <= LAYERS; i++) { float k = 1.f / sqrtf(dot(d + i * DIM, d + i * DIM, DIM) + 1e-12f); for (int j = 0; j < DIM; j++) d[i * DIM + j] *= k; }
    no_way = d; how_much_less = (float)by;
    return 0;
}
/* How much to take out, without loading the model again, so the dial can be tried against the
 * questions in one sitting (evals/refusals.py --sweep) instead of once per restart. */
int model_open_by(double by) {
    if (!no_way) return -1;
    how_much_less = (float)by;
    return 0;
}
static uint16_t *last_down, *last_up;
static File pair_file;
static const uint8_t *pair_map;
static struct { const uint8_t *code, *size; float book[32]; } shard[128];
static struct { int64_t times[3], from[16], size[16]; Mat key, value; float *key_norm, *query_norm, *conv_norm, *conv; } pairs;
#define SHARD_ROWS 1250028
#define END_OF_TEXT 248044

/* Room for one batch. */
static int cap;
static float *H, *N, *X, *Y, *wide, *raw, *low, *mid, *turned, *inject, *rot, *logit;
static Many m_wide, m_dim, m_dim2, m_low, m_half, m_mid;
/* One token goes through the matrices with tables of its own, and so do a few; that reads the weights once for all of
 * them. For more it is quicker to write the weights out, which takes longer but is also done once. Where that begins was
 * measured; the tables of the streams are four times as big, and leave the fast memory sooner. */
#define FEW 8
static inline int few(int bits, int n) { return n <= (bits == 6 ? 4 : bits == 5 ? 6 : FEW); }
static int guessing; /* this pass holds guesses: it takes the same way as one token alone, so that every digit is the same */
static inline int few_wide(int bits, int n) { return guessing || n <= (bits == 6 ? 2 : 4); }
static uint8_t *tables;
static float *scratch[64];
#define SCRATCH (512 * 64 * 4)

static double seconds(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

/* ---- opening ---- */
#define L "model.language_model.layers.%d."
static void load_mix(const File *f, Mix *m, const char *part, int l) {
    char s[160];
    snprintf(s, sizeof s, L "%s.", l, part);
    load_mat(f, &m->down, "%sinput_mix_weight_down.weight", s);
    load_mat(f, &m->up, "%sinput_mix_weight_up.weight", s);
    m->norm = load_floats(f, WIDE, 1, "%shc_norm.weight", s);
    m->share = load_exact(f, STREAMS * WIDE, "%sblock_inject_weight.weight", s);
}
static float *load_conv(const File *f, const char *name) { /* [channel][step] to [step][channel] */
    float *a = load_floats(f, WIDE * 4, 0, "%s", name), *b = keep(sizeof(float) * WIDE * 4);
    for (int c = 0; c < WIDE; c++) for (int i = 0; i < 4; i++) b[i * WIDE + c] = a[c * 4 + i];
    return b;
}
static void load_layer(const File *f, int l) {
    Layer *y = &layers[l];
    char s[160];
    y->full = l % 4 == 3;
    load_mix(f, &y->mix[0], "attn_hyper_connection", l);
    load_mix(f, &y->mix[1], "mlp_hyper_connection", l);
    if (y->full) {
        static const char *const in[] = { "q_proj", "k_proj", "v_proj", "indexer.index_qk_proj" };
        for (int i = 0; i < 4; i++) load_mat(f, &y->in[i], L "self_attn.%s.weight", l, in[i]);
        load_mat(f, &y->out, L "self_attn.o_proj.weight", l);
        y->q_norm = load_floats(f, 256, 1, L "self_attn.q_norm.weight", l);
        y->k_norm = load_floats(f, 256, 1, L "self_attn.k_norm.weight", l);
        y->iq_norm = load_floats(f, 128, 1, L "self_attn.indexer.q_layernorm.weight", l);
        y->ik_norm = load_floats(f, 128, 1, L "self_attn.indexer.k_layernorm.weight", l);
    } else {
        load_mat(f, &y->in[0], L "linear_attn.in_proj_qkv.weight", l);
        load_mat(f, &y->in[1], L "linear_attn.in_proj_z.weight", l);
        load_mat(f, &y->out, L "linear_attn.out_proj.weight", l);
        snprintf(s, sizeof s, L "linear_attn.conv1d.weight", l);
        y->conv = load_conv(f, s);
        y->norm = load_floats(f, 128, 0, L "linear_attn.norm.weight", l);
        y->decay = load_floats(f, 32, 0, L "linear_attn.A_log", l);
        for (int i = 0; i < 32; i++) y->decay[i] = -expf(y->decay[i]);
        y->decay_add = load_floats(f, 32, 0, L "linear_attn.dt_bias", l);
        y->a = load_exact(f, 32 * DIM, L "linear_attn.in_proj_a.weight", l);
        y->b = load_exact(f, 32 * DIM, L "linear_attn.in_proj_b.weight", l);
    }
    y->router = load_exact(f, EXPERTS * DIM, L "mlp.gate.weight", l);
    y->share = load_exact(f, DIM, L "mlp.shared_expert_gate.weight", l);
    load_mat(f, &y->gate, L "mlp.shared_expert.gate_proj.weight", l);
    load_mat(f, &y->up, L "mlp.shared_expert.up_proj.weight", l);
    load_mat(f, &y->down, L "mlp.shared_expert.down_proj.weight", l);
}
static int load_pairs(const File *f, const char *path) { /* a large table of word pairs and triples, looked up in the second layer */
    if (file_open(&pair_file, path)) return -1;
    const char *n = "model.language_model.layers.1.ple.ple_embedding.";
    const Entry *a = file_find(&pair_file, "%slayer_multipliers", n), *b = file_find(&pair_file, "%sngram_heads_offsets", n), *c = file_find(&pair_file, "%sngram_heads_vocab_sizes", n);
    if (!a || !b || !c || file_get(&pair_file, a->data, pairs.times, 24) || file_get(&pair_file, b->data, pairs.from, 128) || file_get(&pair_file, c->data, pairs.size, 128)) return -1;
    off_t size = lseek(pair_file.fd, 0, SEEK_END);
    pair_map = mmap(NULL, (size_t)size, PROT_READ, MAP_SHARED, pair_file.fd, 0);
    if (pair_map == MAP_FAILED) return -1;
    madvise((void *)(uintptr_t)pair_map, (size_t)size, MADV_RANDOM);
    for (int i = 0; i < 128; i++) {
        const Entry *e = file_find(&pair_file, "%sngram_embedding.shard_%d.weight", n, i);
        int8_t bk[32];
        if (!e || e->bits != 4 || e->rows != SHARD_ROWS || e->cols != 128 || file_get(&pair_file, e->book, bk, 32)) return -1;
        for (int j = 0; j < 32; j++) shard[i].book[j] = bk[j] * e->unit;
        shard[i].code = pair_map + e->data; shard[i].size = pair_map + e->scale;
    }
    load_mat(f, &pairs.key, L "ple.key_proj.weight", 1);
    load_mat(f, &pairs.value, L "ple.value_proj.weight", 1);
    pairs.key_norm = load_floats(f, WIDE, 1, L "ple.norm_key.weight", 1);
    pairs.query_norm = load_floats(f, WIDE, 1, L "ple.norm_query.weight", 1);
    pairs.conv_norm = load_floats(f, WIDE, 1, L "ple.norm_conv.weight", 1);
    pairs.conv = load_conv(f, "model.language_model.layers.1.ple.conv1d.weight");
    return 0;
}
static float *room(size_t n) { return keep(n * sizeof(float)); }
int model_open(const char *path, const char *pair_path, const char *usage, double limit, int most) {
    if (file_open(&model_file, path)) return -1;
    for (int l = 0; l < LAYERS; l++) load_layer(&model_file, l);
    load_mat(&model_file, &head, "lm_head.weight");
    last_norm = load_floats(&model_file, WIDE, 1, "model.language_model.hyper_connection_mixer.hc_norm.weight");
    last_down = load_exact(&model_file, 256 * WIDE, "model.language_model.hyper_connection_mixer.input_mix_weight_down.weight");
    last_up = load_exact(&model_file, WIDE * 256, "model.language_model.hyper_connection_mixer.input_mix_weight_up.weight");
    if (!load_error[0] && load_pairs(&model_file, pair_path) && !load_error[0]) snprintf(load_error, sizeof load_error, "%s does not hold the word pairs", pair_path);
    if (load_all()) return -1;
    size_t c = (size_t)(cap = most);
    H = room(c * WIDE); N = room(c * WIDE); X = room(c * DIM); Y = room(c * DIM); wide = room(c * (WIDE + 4096)); raw = room((c + 9) * WIDE);
    low = room(c * 256); mid = room(c * (PICKED + 1) * 512); turned = room(64 * WIDE); inject = room(c * STREAMS); rot = room(c * 64); logit = room(c * (EXPERTS + 8));
    many_new(&m_wide, most, WIDE, keep); many_new(&m_dim, most, DIM, keep); many_new(&m_dim2, most, DIM, keep); many_new(&m_low, most, 256, keep);
    many_new(&m_half, most, WIDE / 2, keep); many_new(&m_mid, most * (PICKED + 1), 512, keep);
    tables = keep(FEW * (PICKED + 2) * ((128 + 16) << 10));
    for (int i = 0; i < team_size && i < 64; i++) scratch[i] = room(SCRATCH);
    return store_open(&model_file, usage, limit);
}

/* ---- chats ---- */
#define MIND ((size_t)DELTAS * 32 * 128 * 128)
#define TAIL ((size_t)DELTAS * 3 * WIDE)
#define ECHO ((size_t)9 * WIDE)
#define P_KEYS ((size_t)FULLS * 2 * PIECE_TOKENS * 256)
#define P_MARKS ((size_t)FULLS * (PIECE_TOKENS / 4) * 128)
#define P_SIZES ((size_t)FULLS * 2 * PIECE_TOKENS * 4)
#define P_MARK_SIZES ((size_t)FULLS * (PIECE_TOKENS / 4) * 4)
const size_t piece_bytes = (2 * P_KEYS + P_MARKS + 2 * P_SIZES + P_MARK_SIZES + 4095) & ~(size_t)4095;
typedef struct { int n, before[2], place; float group[FULLS][128], turn[64]; } Rest;
#define REST 8192
const size_t state_bytes = REST + 2 * MIND + 4 * (TAIL + ECHO); /* the large part as 16-bit floats */

typedef struct { uint8_t *key, *value, *mark; float *key_size, *value_size, *mark_size; } Past; /* of one layer, in one piece */
static inline Past past(const Chat *c, int which, int piece) {
    uint8_t *p = c->past + (size_t)piece * piece_bytes;
    Past o;
    o.key = p + (size_t)which * 2 * PIECE_TOKENS * 256; p += P_KEYS;
    o.value = p + (size_t)which * 2 * PIECE_TOKENS * 256; p += P_KEYS;
    o.mark = p + (size_t)which * (PIECE_TOKENS / 4) * 128; p += P_MARKS;
    o.key_size = (float *)p + which * 2 * PIECE_TOKENS; p += P_SIZES;
    o.value_size = (float *)p + which * 2 * PIECE_TOKENS; p += P_SIZES;
    o.mark_size = (float *)p + which * (PIECE_TOKENS / 4);
    return o;
}
static int room_for_mind(Chat *c) {
    size_t k = (MIND + TAIL + ECHO) * sizeof(float);
    void *m = mmap(NULL, k, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return -1;
    madvise(m, k, MADV_HUGEPAGE);
    c->mind = m; c->tail = c->mind + MIND; c->echo = c->tail + TAIL;
    return 0;
}
int chat_new(Chat *c, int most, int file) {
    memset(c, 0, sizeof *c);
    c->most = most = (most + PIECE_TOKENS - 1) / PIECE_TOKENS * PIECE_TOKENS;
    c->past_file = file;
    size_t n = (size_t)(most / PIECE_TOKENS) * piece_bytes;
    void *p = file < 0 ? mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) : mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    if (p == MAP_FAILED || room_for_mind(c)) { if (p != MAP_FAILED) munmap(p, n); memset(c, 0, sizeof *c); return -1; }
    c->past = p;
    if (file >= 0) { off_t have = lseek(file, 0, SEEK_END); c->pieces = have > 0 ? (int)((size_t)have / piece_bytes) : 0; }
    c->before[0] = c->before[1] = END_OF_TEXT;
    return 0;
}
int chat_room(Chat *c, int tokens) { /* a full disk has to show here, not while the memory is written */
    if (tokens > c->most) return -1;
    if (c->past_file < 0) return 0;
    for (; c->pieces * PIECE_TOKENS < tokens; c->pieces++) if (posix_fallocate(c->past_file, (off_t)((size_t)c->pieces * piece_bytes), (off_t)piece_bytes)) return -1;
    return 0;
}
/* ---- tokens that are only guessed ----
 * The model reads a guess like any other token, but the chat's running memory stays as it was after the
 * token before it: what the guess would change is kept beside it, and the next pass makes the changes of
 * those that were right, in the same order and to the same last bit. So a wrong guess costs its share of
 * one pass; nothing is copied, put back or read again. */
typedef struct { float key[16][128], add[32][128], keep[32]; } Learned; /* by one token in one layer: memory * keep + key * add */
static struct {
    Chat *c;                          /* the chat whose memory has yet to follow, or NULL */
    int right;                        /* how many of the guesses it will follow */
    int token[1 + GUESSES], before, place, n;
    Learned (*learned)[GUESSES];      /* [DELTAS] */
    float *tail, *echo;               /* [DELTAS][3 + 1 + GUESSES][WIDE], [9 + 1 + GUESSES][WIDE]: the rows before these tokens, and theirs */
    float group[FULLS][1 + GUESSES][128], turn[1 + GUESSES][64]; /* after each of them */
} late;
static inline float *late_tail(int which, int row) { return late.tail + (size_t)(which * (3 + 1 + GUESSES) + row) * WIDE; }
static void follow(float *S, const Learned *l, int pair, int h, int col) { /* 16 columns of a head's memory */
    const float *k = l->key[pair];
    F8 d0 = load8(l->add[h] + col), d1 = load8(l->add[h] + col + 8), keep_ = same8(l->keep[h]);
    for (int r = 0; r < 128; r++) { save8(S + r * 16, fused8(load8(S + r * 16), keep_, k[r] * d0)); save8(S + r * 16 + 8, fused8(load8(S + r * 16 + 8), keep_, k[r] * d1)); }
}
static void follow_head(void *a, int p, int me) {
    int which = p / 32, h = p % 32;
    (void)a; (void)me;
    for (int b = 0; b < 8; b++) for (int g = 0; g < late.right; g++) follow(late.c->mind + ((size_t)p * 8 + (size_t)b) * 2048, &late.learned[which][g], h / 2, h, b * 16);
}
static void follow_now(void) { /* when there is no next pass, or another chat's comes first */
    Chat *c = late.c;
    if (!c) return;
    if (late.right) team_run(follow_head, NULL, DELTAS * 32);
    for (int i = 0; i < DELTAS; i++) memcpy(c->tail + (size_t)i * 3 * WIDE, late_tail(i, 1 + late.right), 3 * WIDE * sizeof(float));
    memcpy(c->echo, late.echo + (size_t)(1 + late.right) * WIDE, 9 * WIDE * sizeof(float));
    late.c = NULL;
}
static void forget_late(const Chat *c) { if (late.c == c) late.c = NULL; }
void model_right(Chat *c, int right) {
    if (late.c != c) return;
    late.right = right;
    c->n = late.n + 1 + right; c->place = late.place + 1 + right;
    c->before[0] = right ? late.token[right - 1] : late.before; c->before[1] = late.token[right];
    for (int i = 0; i < FULLS; i++) memcpy(c->group[i], late.group[i][right], sizeof c->group[i]);
    memcpy(c->turn, late.turn[right], sizeof c->turn);
}
static void guesses_begin(Chat *c, const Batch *b) {
    if (!late.learned) {
        late.learned = keep(sizeof *late.learned * DELTAS);
        late.tail = keep(sizeof(float) * DELTAS * (3 + 1 + GUESSES) * WIDE);
        late.echo = keep(sizeof(float) * (9 + 1 + GUESSES) * WIDE);
    }
    memcpy(late.token, b->token, sizeof(int) * (size_t)b->n);
    late.n = c->n; late.before = c->before[1]; late.place = b->place ? b->place[0][0] : c->place;
}

void chat_clear(Chat *c) {
    forget_late(c);
    memset(c->mind, 0, (MIND + TAIL + ECHO) * sizeof(float));
    memset(c->group, 0, sizeof c->group);
    c->before[0] = c->before[1] = END_OF_TEXT;
    c->n = c->place = 0;
}
void chat_free(Chat *c) {
    forget_late(c);
    if (c->mind) munmap(c->mind, (MIND + TAIL + ECHO) * sizeof(float));
    if (c->past) munmap(c->past, (size_t)(c->most / PIECE_TOKENS) * piece_bytes);
    if (c->past && c->past_file >= 0) close(c->past_file);
    memset(c, 0, sizeof *c);
}
typedef _Float16 S8 __attribute__((vector_size(16), aligned(2), may_alias));
static struct { float *f; uint8_t *b; } st;
static void state_out(void *a, int p, int me) { (void)a; (void)me; for (size_t i = (size_t)p << 16; i < (size_t)(p + 1) << 16; i += 8) *(S8 *)(st.b + 2 * i) = __builtin_convertvector(load8(st.f + i), S8); }
static void state_in(void *a, int p, int me) { (void)a; (void)me; for (size_t i = (size_t)p << 16; i < (size_t)(p + 1) << 16; i += 8) save8(st.f + i, __builtin_convertvector(*(const S8 *)(st.b + 2 * i), F8)); }
_Static_assert(MIND % 65536 == 0 && sizeof(Rest) <= REST, "");
void chat_save(Chat *c, uint8_t *to) {
    if (late.c == c) follow_now();
    Rest r = { .n = c->n, .before = { c->before[0], c->before[1] }, .place = c->place };
    memcpy(r.group, c->group, sizeof r.group); memcpy(r.turn, c->turn, sizeof r.turn);
    memset(to, 0, REST); memcpy(to, &r, sizeof r);
    st.f = c->mind; st.b = to + REST;
    team_run(state_out, NULL, (int)(MIND >> 16));
    memcpy(to + REST + 2 * MIND, c->tail, 4 * (TAIL + ECHO)); /* the echo follows the tail */
}
void chat_load(Chat *c, const uint8_t *from) {
    Rest r;
    forget_late(c);
    memcpy(&r, from, sizeof r);
    c->n = r.n; c->before[0] = r.before[0]; c->before[1] = r.before[1]; c->place = r.place;
    memcpy(c->group, r.group, sizeof r.group); memcpy(c->turn, r.turn, sizeof r.turn);
    st.f = c->mind; st.b = (uint8_t *)(uintptr_t)from + REST;
    team_run(state_in, NULL, (int)(MIND >> 16));
    memcpy(c->tail, from + REST + 2 * MIND, 4 * (TAIL + ECHO));
}

/* ---- one input, a few or many, through matrices that share them ---- */
typedef struct { const Mat *m; float *y; int stride; uint8_t *t; size_t step; Spans sp[FEW]; } Term;
static struct { const float *x; int step, n, k; Many *q; Term t[4]; int end[4], chunk; } mul;

static void one_tables(void *a, int p, int me) { /* of one input, two blocks */
    const Mat *m = mul.t[0].m;
    int spans = mat_spans(m->cols), s = p % spans, i = p / spans;
    float *t = turned + (size_t)i * WIDE;
    (void)a; (void)me;
    mat_turn(mul.x + (size_t)i * (size_t)mul.step, s * 2, s * 2 + 2 < m->cols / 256 ? s * 2 + 2 : m->cols / 256, m->sign, m->perm, t);
    for (int k = 0; k < mul.k; k++) mat_tables(mul.t[k].m, t, mul.t[k].t + mul.t[k].step * (size_t)i, &mul.t[k].sp[i], s);
}
static int band_of(int p, int *band) { /* which matrix part p belongs to, and where it begins in it */
    int i = 0;
    while (i < mul.k && p >= mul.end[i]) i++;
    *band = (p - (i ? mul.end[i - 1] : 0)) * mul.chunk;
    return i;
}
static void one_bands(void *a, int p, int me) {
    int g, h, i = band_of(p, &g), j = band_of(p + team_size, &h); /* meanwhile each of the others takes a part */
    float *y = scratch[me];
    const uint8_t *then = j < mul.k ? mat_at(mul.t[j].m, h) : NULL;
    Term *t = &mul.t[i];
    int all = t->m->rows / BAND, end = g + mul.chunk < all ? g + mul.chunk : all, rows = (end - g) * BAND;
    (void)a;
    if (mul.n == 1) { mat_bands(t->m, t->t, t->step, t->sp, 1, g, end, then, t->y + g * BAND); return; }
    mat_bands(t->m, t->t, t->step, t->sp, mul.n, g, end, then, y);
    for (int j = 0; j < mul.n; j++) memcpy(t->y + (size_t)j * (size_t)t->stride + g * BAND, y + j * rows, (size_t)rows * sizeof(float));
}
#define SOME 4 /* tokens prepared in one part */
static void many_in(void *a, int p, int me) {
    const Mat *m = mul.t[0].m;
    float t[WIDE] __attribute__((aligned(64)));
    (void)a; (void)me;
    for (int i = p * SOME; i < mul.n && i < (p + 1) * SOME; i++) { mat_turn(mul.x + (size_t)i * (size_t)mul.step, 0, m->cols / 256, m->sign, m->perm, t); many_fill(mul.q, i, t); }
}
static void many_out(void *a, int p, int me) {
    int i = 0;
    float *y = scratch[me];
    (void)a;
    while (p >= mul.end[i]) i++;
    Term *t = &mul.t[i];
    int g = p - (i ? mul.end[i - 1] : 0);
    mat_band_many(t->m, mul.q, NULL, mul.n, g, y);
    for (int j = 0; j < mul.n; j++) memcpy(t->y + (size_t)j * (size_t)t->stride + g * BAND, y + j * BAND, BAND * sizeof(float));
}
static void multiply(const float *x, int step, int n, Many *q) { /* mul.t[0..mul.k) say with what and where to */
    int parts = 0, cols = mul.t[0].m->cols, some = few(mul.t[0].m->bits, n);
    mul.x = x; mul.step = step; mul.n = n; mul.q = q;
    mul.chunk = !some ? 1 : n > 1 ? 4 : cols > DIM ? 1 : 2 * DIM / cols;
    uint8_t *t = tables;
    for (int i = 0; i < mul.k; i++) {
        mul.t[i].step = mat_table_bytes(mul.t[i].m);
        mul.t[i].t = t; t += mul.t[i].step * (size_t)n;
        parts += (mul.t[i].m->rows / BAND + mul.chunk - 1) / mul.chunk; mul.end[i] = parts;
    }
    if (some) { team_run(one_tables, NULL, mat_spans(cols) * n); team_run(one_bands, NULL, parts); }
    else { team_run(many_in, NULL, (n + SOME - 1) / SOME); team_run(many_out, NULL, parts); }
}

/* ---- the four streams ---- */
static struct { const Mix *m; int n, last, some; size_t step, step_up; Spans down[FEW], up[FEW]; } mx;

static void mix_norm(void *a, int p, int me) { /* one stream of a token */
    int i = p / STREAMS, s = p % STREAMS;
    float *o = N + (size_t)i * WIDE + s * DIM;
    (void)a; (void)me;
    level(H + (size_t)i * WIDE + s * DIM, (mx.last ? last_norm : mx.m->norm) + s * DIM, DIM, o);
    if (!mx.last) for (int j = 0; j < STREAMS; j++) scratch[0][(size_t)i * 16 + (size_t)(s * STREAMS + j)] = dot_brain(mx.m->share + j * WIDE + s * DIM, o, DIM);
}
static void mix_in(void *a, int p, int me) {
    float t[WIDE] __attribute__((aligned(64)));
    const Mat *m = &mx.m->down;
    (void)a; (void)me;
    if (!mx.some) { mat_turn(N + (size_t)p * WIDE, 0, WIDE / 256, m->sign, m->perm, t); many_fill(&m_wide, p, t); return; }
    int i = p / (WIDE / SPAN), s = p % (WIDE / SPAN);
    float *w = turned + (size_t)i * WIDE;
    mat_turn(N + (size_t)i * WIDE, s * 2, s * 2 + 2, m->sign, m->perm, w);
    mat_tables(m, w, tables + mx.step * (size_t)i, &mx.down[i], s);
}
#define COLS 2 /* bands of the output in one part when there are few tokens */
static void mix_down(void *a, int p, int me) {
    float *y = scratch[me];
    (void)a;
    if (mx.last) { /* the last one is kept exact */
        for (int i = 0; i < mx.n; i++) for (int r = p * BAND; r < (p + 1) * BAND; r++) low[i * 256 + r] = dot_brain(last_down + r * WIDE, N + (size_t)i * WIDE, WIDE) / STREAMS;
    } else {
        if (mx.some) mat_bands(&mx.m->down, tables, mx.step, mx.down, mx.n, p, p + 1, mat_at(&mx.m->up, p * COLS), y); else mat_band_many(&mx.m->down, &m_wide, NULL, mx.n, p, y);
        for (int i = 0; i < mx.n; i++) for (int r = 0; r < BAND; r += 8) save8(low + i * 256 + p * BAND + r, load8(y + i * BAND + r) * (1.f / STREAMS));
    }
    for (int i = 0; i < mx.n; i++) for (int r = 0; r < BAND; r += 8) save8(low + i * 256 + p * BAND + r, silu8(load8(low + i * 256 + p * BAND + r)));
}
static void mix_low(void *a, int p, int me) {
    float t[256] __attribute__((aligned(64)));
    (void)a; (void)me;
    mat_turn(low + p * 256, 0, 1, mx.m->up.sign, mx.m->up.perm, t);
    if (mx.some) mat_tables(&mx.m->up, t, tables + mx.step_up * (size_t)p, &mx.up[p], 0); else many_fill(&m_low, p, t);
}
static void mix_up(void *a, int p, int me) {
    int k = mx.some ? COLS : 1, per = DIM / BAND;
    float *y = scratch[me], *w = y + (size_t)mx.n * BAND;
    (void)a;
    for (int b = p * k; b < (p + 1) * k; b++) {
        memset(w, 0, sizeof(float) * (size_t)mx.n * BAND);
        for (int s = 0; s < STREAMS; s++) {
            int g = s * per + b;
            if (mx.last) { for (int i = 0; i < mx.n; i++) for (int r = 0; r < BAND; r++) y[i * BAND + r] = dot_brain(last_up + (g * BAND + r) * 256, low + i * 256, 256); }
            else if (!mx.some) mat_band_many(&mx.m->up, &m_low, NULL, mx.n, g, y);
            else mat_bands(&mx.m->up, tables, mx.step_up, mx.up, mx.n, g, g + 1, mat_at(&mx.m->up, s + 1 < STREAMS ? g + per : (b + 1) % k ? b + 1 : b + 1 + k * (team_size - 1)), y);
            for (int i = 0; i < mx.n; i++) for (int r = 0; r < BAND; r += 8) save8(w + i * BAND + r, load8(w + i * BAND + r) + sigmoid8(load8(y + i * BAND + r)) * load8(N + (size_t)i * WIDE + g * BAND + r));
        }
        for (int i = 0; i < mx.n; i++) for (int r = 0; r < BAND; r += 8) save8(X + (size_t)i * DIM + b * BAND + r, load8(w + i * BAND + r) * (1.f / STREAMS));
    }
}
static void mix(const Mix *m, int n) { /* H to X, and how much of the result each stream will get */
    mx.m = m; mx.n = n; mx.last = !m;
    mx.some = few_wide(m ? m->down.bits : 0, n);
    if (m) { mx.step = mat_table_bytes(&m->down); mx.step_up = mat_table_bytes(&m->up); }
    team_run(mix_norm, NULL, n * STREAMS);
    if (m) for (int i = 0; i < n; i++) for (int j = 0; j < STREAMS; j++) {
        float t = 0;
        for (int s = 0; s < STREAMS; s++) t += scratch[0][(size_t)i * 16 + (size_t)(s * STREAMS + j)];
        inject[i * STREAMS + j] = 2.f / (1.f + expf(-t / STREAMS));
    }
    if (m) team_run(mix_in, NULL, mx.some ? n * (WIDE / SPAN) : n);
    team_run(mix_down, NULL, 256 / BAND);
    if (m) team_run(mix_low, NULL, n);
    team_run(mix_up, NULL, mx.some ? DIM / BAND / COLS : DIM / BAND);
}
static void unmix_part(void *a, int p, int me) {
    (void)a; (void)me;
    watch_put(now_layer, Y + (size_t)p * DIM, p);
    take_out(Y + (size_t)p * DIM, 1, now_no_way, how_much_less);
    for (int s = 0; s < STREAMS; s++) {
        float *h = H + (size_t)p * WIDE + s * DIM;
        const float *y = Y + (size_t)p * DIM, k = inject[p * STREAMS + s];
        for (int i = 0; i < DIM; i += 8) save8(h + i, load8(h + i) + load8(y + i) * k);
    }
}
static void unmix(int n) { team_run(unmix_part, NULL, n); }

/* ---- a running memory of fixed size ---- */
static struct { const Layer *l; float *mind, *tail; const float *before; int n; Learned *late; int right; } dl; /* before: the three rows before these tokens; late: what guesses changed or will change */
#define TURNS 64 /* tokens taken through one head at a time */

static void delta_rates(void *a, int p, int me) { /* how fast each head forgets, and how much it learns */
    int i = p / 8, h = p % 8 * 4;
    (void)a; (void)me;
    for (int e = h + 4; h < e; h++) {
        const float *x = X + (size_t)i * DIM;
        float t = dot_brain(dl.l->a + h * DIM, x, DIM) + dl.l->decay_add[h];
        logit[i * 64 + h] = expf(dl.l->decay[h] * (t > 20 ? t : log1pf(expf(t))));
        logit[i * 64 + 32 + h] = 1.f / (1.f + expf(-dot_brain(dl.l->b + h * DIM, x, DIM)));
    }
}
/* 16 columns of a head's memory, 128 rows: forget, learn what the token adds, and answer its question.
 * With guess, only the first token changes the memory; the others change a copy, and leave here what they would add. */
static void remember(float *S, const float *q, const float *k, const float *v, const float *rate, int h, int n, float *out, Learned *guess, int col) {
    float copy[128 * 16] __attribute__((aligned(64))), *to = S;
    F8 m0 = { 0 }, m1 = m0, o0 = m0, o1 = m0;
    for (int r = 0; r < 128; r++) { F8 s0 = load8(S + r * 16), s1 = load8(S + r * 16 + 8); m0 += k[r] * s0; m1 += k[r] * s1; }
    for (int t = 0; t < n; t++, q += 128, k += 128, v += 128, out += 128, rate += 64) {
        float keep_ = rate[h], learn = rate[32 + h];
        F8 d0 = (load8(v) - keep_ * m0) * learn, d1 = (load8(v + 8) - keep_ * m1) * learn, kept = same8(keep_);
        o0 = o1 = m0 = m1 = same8(0);
        const float *next = k + 128, *from = to;
        if (guess && t) { to = copy; save8(guess[t - 1].add[h] + col, d0); save8(guess[t - 1].add[h] + col + 8, d1); }
        if (t + 1 < n) for (int r = 0; r < 128; r++) {
            F8 s0 = fused8(load8(from + r * 16), kept, k[r] * d0), s1 = fused8(load8(from + r * 16 + 8), kept, k[r] * d1);
            save8(to + r * 16, s0); save8(to + r * 16 + 8, s1);
            o0 += q[r] * s0; o1 += q[r] * s1; m0 += next[r] * s0; m1 += next[r] * s1;
        } else for (int r = 0; r < 128; r++) {
            F8 s0 = fused8(load8(from + r * 16), kept, k[r] * d0), s1 = fused8(load8(from + r * 16 + 8), kept, k[r] * d1);
            save8(to + r * 16, s0); save8(to + r * 16 + 8, s1);
            o0 += q[r] * s0; o1 += q[r] * s1;
        }
        save8(out, o0); save8(out + 8, o1);
    }
}
static void conv_part(const float *w, const float *x, int back, int from, int n, float *out) { /* n tokens, 128 channels; silu after it */
    for (int t = 0; t < n; t++, x += WIDE, out += 128)
        for (int i = 0; i < 128; i += 8) {
            const float *p = x + i, *c = w + from + i;
            save8(out + i, silu8(load8(p - 3 * back) * load8(c) + load8(p - 2 * back) * load8(c + WIDE) + load8(p - back) * load8(c + 2 * WIDE) + load8(p) * load8(c + 3 * WIDE)));
        }
}
static void unit(float *x, int n, float by) { for (int t = 0; t < n; t++, x += 128) { float k = by / sqrtf(dot(x, x, 128) + 1e-6f); for (int i = 0; i < 128; i += 8) save8(x + i, load8(x + i) * k); } }
static void delta_heads(void *a, int p, int me) { /* two heads that share question and key */
    float *q = scratch[me], *k = q + TURNS * 128, *v = k + TURNS * 128, *o = v + TURNS * 128;
    const float *in = raw + 3 * WIDE;
    const int mine[3][2] = { { p * 128, 128 }, { 2048 + p * 128, 128 }, { 4096 + p * 256, 256 } }; /* their channels */
    (void)a;
#define TAILS(to, from) for (int i = 0; i < 3; i++) for (int r = 0; r < 3; r++) memcpy((to) + r * WIDE + mine[i][0], (from) + r * WIDE + mine[i][0], (size_t)mine[i][1] * sizeof(float))
    TAILS(raw, dl.before); /* the three tokens before these */
    for (int f = 0; f < dl.n; f += TURNS) {
        int n = dl.n - f < TURNS ? dl.n - f : TURNS;
        const float *x = in + (size_t)f * WIDE;
        conv_part(dl.l->conv, x + p * 128, WIDE, p * 128, n, q);
        conv_part(dl.l->conv, x + 2048 + p * 128, WIDE, 2048 + p * 128, n, k);
        unit(q, n, 0.0883883476f); unit(k, n, 1); /* the first is 1 / sqrt(128) */
        for (int h = 2 * p; h < 2 * p + 2; h++) {
            conv_part(dl.l->conv, x + 4096 + h * 128, WIDE, 4096 + h * 128, n, v);
            for (int b = 0; b < 8; b++) {
                float *S = dl.mind + (size_t)(h * 8 + b) * 2048;
                for (int g = 0; g < dl.right; g++) follow(S, &dl.late[g], p, h, b * 16); /* the guesses of the last pass that were right */
                remember(S, q, k, v + b * 16, logit + f * 64, h, n, o + b * 16, guessing ? dl.late : NULL, b * 16);
            }
            if (guessing) for (int t = 1; t < n; t++) dl.late[t - 1].keep[h] = logit[t * 64 + h];
            for (int t = 0; t < n; t++) {
                const float *y = o + t * 128, *z = wide + (size_t)(f + t) * 4096 + h * 128;
                float s = 1.f / sqrtf(dot(y, y, 128) / 128 + 1e-6f), *to = N + (size_t)(f + t) * 4096 + h * 128;
                for (int i = 0; i < 128; i += 8) save8(to + i, load8(y + i) * s * load8(dl.l->norm + i) * sigmoid8(load8(z + i)));
            }
        }
    }
    if (!guessing) { TAILS(dl.tail, raw + (size_t)dl.n * WIDE); return; }
    for (int t = 1; t < dl.n; t++) memcpy(dl.late[t - 1].key[p], k + t * 128, 128 * sizeof(float));
    for (int i = 0; i < 3; i++) for (int r = 0; r < 3 + dl.n; r++) memcpy(dl.tail + r * WIDE + mine[i][0], raw + r * WIDE + mine[i][0], (size_t)mine[i][1] * sizeof(float)); /* which of them are the last three will be known later */
#undef TAILS
}
static void delta(const Layer *l, Chat *c, int which, int n) {
    int behind = late.c == c;
    dl.l = l; dl.n = n; dl.mind = c->mind + (size_t)which * 32 * 128 * 128; dl.tail = c->tail + (size_t)which * 3 * WIDE;
    dl.before = behind ? late_tail(which, 1 + late.right) : dl.tail;
    dl.right = behind ? late.right : 0; dl.late = behind || guessing ? late.learned[which] : NULL;
    if (guessing) dl.tail = late_tail(which, 0);
    team_run(delta_rates, NULL, n * 8);
    mul.k = 2;
    mul.t[0] = (Term){ .m = &l->in[0], .y = raw + 3 * WIDE, .stride = WIDE };
    mul.t[1] = (Term){ .m = &l->in[1], .y = wide, .stride = 4096 };
    multiply(X, DIM, n, &m_dim);
    team_run(delta_heads, NULL, 16);
    mul.k = 1;
    mul.t[0] = (Term){ .m = &l->out, .y = Y, .stride = DIM };
    multiply(N, 4096, n, &m_half);
}

/* ---- looking back at the tokens themselves ---- */
static struct { const Layer *l; Chat *c; int which, n, from; } fl;

static float to_bytes(const float *x, int n, uint8_t *o) { /* around 128 */
    F8 m = { 0 };
    for (int i = 0; i < n; i += 8) m = max8(m, abs8(load8(x + i)));
    float top = 1e-20f;
    for (int i = 0; i < 8; i++) if (m[i] > top) top = m[i];
    for (int i = 0; i < n; i++) o[i] = (uint8_t)(lrintf(x[i] * (127.f / top)) + 128);
    return top / 127.f;
}
static void rotate(float *x, const float *r) { /* the first 64 numbers, by the token's position */
    for (int i = 0; i < 32; i += 8) {
        F8 a = load8(x + i), b = load8(x + 32 + i), c = load8(r + i), s = load8(r + 32 + i);
        save8(x + i, a * c - b * s); save8(x + 32 + i, b * c + a * s);
    }
}
/* y[j] = question j (7 bits, n numbers) times a key around 128 */
static inline void ask8(const uint8_t *key, const int8_t *q, int n, int count, int32_t *y) {
#ifdef __AVX2__
    const __m256i one = _mm256_set1_epi16(1);
    for (int j = 0; j < count; j += 4) {
        __m256i s[4] = { _mm256_setzero_si256(), _mm256_setzero_si256(), _mm256_setzero_si256(), _mm256_setzero_si256() };
        for (int i = 0; i < n; i += 32) {
            __m256i k = _mm256_loadu_si256((const __m256i *)(key + i));
            for (int e = 0; e < 4; e++) s[e] = _mm256_add_epi32(s[e], _mm256_madd_epi16(_mm256_maddubs_epi16(k, _mm256_load_si256((const __m256i *)(q + (j + e) * n + i))), one));
        }
        __m256i a = _mm256_hadd_epi32(_mm256_hadd_epi32(s[0], s[1]), _mm256_hadd_epi32(s[2], s[3]));
        _mm_storeu_si128((__m128i *)(y + j), _mm_add_epi32(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1)));
    }
#else
    for (int j = 0; j < count; j++) { int32_t t = 0; for (int i = 0; i < n; i++) t += key[i] * q[j * n + i]; y[j] = t; }
#endif
}
static void questions(const float *x, int n, int count, int8_t *q, float *size, int32_t *sum) { /* to 7 bits */
    for (int j = 0; j < count; j++, x += n, q += n) {
        float top = 1e-20f;
        for (int i = 0; i < n; i++) { float a = fabsf(x[i]); top = a > top ? a : top; }
        sum[j] = 0; size[j] = top / 64.f;
        for (int i = 0; i < n; i++) { q[i] = (int8_t)lrintf(x[i] * (64.f / top)); sum[j] += 128 * q[i]; }
    }
}
static void full_keys(void *a, int p, int me) { /* the token's own question, key and value */
    Chat *c = fl.c;
    const Layer *l = fl.l;
    float *q = wide + (size_t)p * 8192, *kv = N + (size_t)p * 1664;
    size_t at = (size_t)(fl.from + p) % PIECE_TOKENS;
    Past o = past(c, fl.which, (fl.from + p) / PIECE_TOKENS);
    (void)a; (void)me;
    for (int h = 0; h < 16; h++) { level(q + h * 512, l->q_norm, 256, q + h * 512); rotate(q + h * 512, rot + p * 64); }
    for (int h = 0; h < 2; h++, at += PIECE_TOKENS) {
        level(kv + h * 256, l->k_norm, 256, kv + h * 256);
        rotate(kv + h * 256, rot + p * 64);
        o.key_size[at] = to_bytes(kv + h * 256, 256, o.key + at * 256);
        o.value_size[at] = to_bytes(kv + 512 + h * 256, 256, o.value + at * 256);
    }
    for (int h = 0; h < 4; h++) { level(kv + 1024 + h * 128, l->iq_norm, 128, kv + 1024 + h * 128); rotate(kv + 1024 + h * 128, rot + p * 64); }
}
static void full_marks(int n) { /* one mark for every four tokens, by which they are found again */
    Chat *c = fl.c;
    float *g = c->group[fl.which], m[128], turn[64];
    memcpy(turn, c->turn, sizeof turn);
    for (int i = 0; i < n; i++) {
        const float *k = N + (size_t)i * 1664 + 1024 + 512;
        int at = fl.from + i;
        if (at % 4 == 0) { memset(g, 0, sizeof m); memcpy(turn, rot + i * 64, sizeof turn); }
        for (int j = 0; j < 128; j += 8) save8(g + j, load8(g + j) + load8(k + j) * 0.25f);
        if (guessing) { memcpy(late.group[fl.which][i], g, sizeof m); memcpy(late.turn[i], turn, sizeof turn); }
        if (at % 4 != 3) continue;
        Past o = past(c, fl.which, at / PIECE_TOKENS);
        int s = at % PIECE_TOKENS / 4;
        level(g, fl.l->ik_norm, 128, m);
        rotate(m, turn);
        o.mark_size[s] = to_bytes(m, 128, o.mark + s * 128);
    }
    if (fl.which == FULLS - 1) memcpy(c->turn, turn, sizeof turn);
}
static int choose(int i, int *sel) { /* which tokens token i looks at */
    Chat *c = fl.c;
    int all = fl.from + i + 1, groups = all / 4, n = 0;
    if (groups * 4 <= LOOK) { for (; n < all; n++) sel[n] = n; return n; }
    int8_t q[4 * 128] __attribute__((aligned(32)));
    float size[4], *score = malloc(sizeof(float) * (size_t)groups * 2), *copy = score + groups;
    int32_t sum[4], y[4];
    questions(N + (size_t)i * 1664 + 1024, 128, 4, q, size, sum);
    for (int from = 0; from < groups; from += PIECE_TOKENS / 4) {
        Past o = past(c, fl.which, from / (PIECE_TOKENS / 4));
        for (int g = 0; g < PIECE_TOKENS / 4 && from + g < groups; g++) {
            ask8(o.mark + g * 128, q, 128, 4, y);
            float t = 0;
            for (int h = 0; h < 4; h++) { float v = (float)(y[h] - sum[h]) * size[h]; t += v > 0 ? v : 0; }
            score[from + g] = copy[from + g] = t * o.mark_size[g];
        }
    }
    int k = LOOK / 4, lo = 0, hi = groups - 1; /* the k-th largest */
    while (lo < hi) {
        float p = copy[(lo + hi) / 2];
        int a = lo, b = hi;
        while (a <= b) { while (copy[a] > p) a++; while (copy[b] < p) b--; if (a <= b) { float t = copy[a]; copy[a++] = copy[b]; copy[b--] = t; } }
        if (k - 1 <= b) hi = b; else if (k - 1 >= a) lo = a; else break;
    }
    float cut = copy[k - 1];
    int ties = k;
    for (int g = 0; g < groups; g++) ties -= score[g] > cut;
    for (int g = 0; g < groups; g++) if (score[g] > cut || (score[g] == cut && ties-- > 0)) for (int j = 0; j < 4; j++) sel[n++] = g * 4 + j;
    for (int j = groups * 4; j < all; j++) sel[n++] = j;
    free(score);
    return n;
}
static int *seen[64], *seen_n; /* what each token looks at: [n][LOOK + 4] */
static void full_choose(void *a, int p, int me) { (void)a; (void)me; seen_n[p] = choose(p, seen[0] + (size_t)p * (LOOK + 4)); }
static void full_look(void *a, int p, int me) { /* the eight heads of token p / 2 that share keys and values */
    int i = p / 2, g = p % 2, n = seen_n[i];
    const int *sel = seen[0] + (size_t)i * (LOOK + 4);
    Chat *c = fl.c;
    Past at = past(c, fl.which, 0);
    int8_t q[8 * 256] __attribute__((aligned(32)));
    float size[8], flat[8 * 256] __attribute__((aligned(32))), *w = scratch[me], *v = w + 8 * (LOOK + 8);
    int32_t sum[8], y[8];
#define KEPT(what, t, width) ((what) + (size_t)((t) / PIECE_TOKENS) * (piece_bytes / sizeof *(what)) + (size_t)(g * PIECE_TOKENS + (t) % PIECE_TOKENS) * (width)) /* what is kept of token t */
    (void)a;
    for (int h = 0; h < 8; h++) memcpy(flat + h * 256, wide + (size_t)i * 8192 + (g * 8 + h) * 512, 256 * 4);
    questions(flat, 256, 8, q, size, sum);
    for (int j = 0; j < n; j++) {
        ask8(KEPT(at.key, sel[j], 256), q, 256, 8, y);
        float k = *KEPT(at.key_size, sel[j], 1) / 16.f;
        for (int h = 0; h < 8; h++) w[h * (LOOK + 8) + j] = (float)(y[h] - sum[h]) * size[h] * k;
    }
    for (int h = 0; h < 8; h++) { /* to shares that add up to one */
        float *s = w + h * (LOOK + 8), t = 0;
        F8 m = same8(-1e30f), sum_ = { 0 };
        for (int j = n; j & 7; j++) s[j] = -1e30f;
        for (int j = 0; j < n; j += 8) m = max8(m, load8(s + j));
        float top = -1e30f;
        for (int j = 0; j < 8; j++) if (m[j] > top) top = m[j];
        for (int j = 0; j < n; j += 8) { F8 e = exp8(load8(s + j) - top); save8(s + j, e); sum_ += e; }
        t = 1.f / sum8(sum_);
        for (int j = 0; j < n; j++) s[j] *= t * *KEPT(at.value_size, sel[j], 1);
    }
    memset(flat, 0, sizeof flat);
    for (int j = 0; j < n; j += 4) {
        int m = n - j < 4 ? n - j : 4;
        for (int e = 0; e < 4; e++) for (int r = 0; r < 256; r += 8) save8(v + e * 256 + r, e < m ? __builtin_convertvector(__builtin_convertvector(*(const B8 *)(KEPT(at.value, sel[j + e], 256) + r) ^ (int8_t)-128, I8), F8) : same8(0));
        for (int h = 0; h < 8; h++) {
            const float *s = w + h * (LOOK + 8) + j;
            float *o = flat + h * 256, a0 = s[0], a1 = m > 1 ? s[1] : 0, a2 = m > 2 ? s[2] : 0, a3 = m > 3 ? s[3] : 0;
            for (int r = 0; r < 256; r += 8) save8(o + r, load8(o + r) + a0 * load8(v + r) + a1 * load8(v + 256 + r) + a2 * load8(v + 512 + r) + a3 * load8(v + 768 + r));
        }
    }
    for (int h = 0; h < 8; h++) {
        const float *z = wide + (size_t)i * 8192 + (g * 8 + h) * 512 + 256;
        float *to = N + (size_t)i * 4096 + (g * 8 + h) * 256;
        for (int r = 0; r < 256; r += 8) save8(to + r, load8(flat + h * 256 + r) * sigmoid8(load8(z + r)));
    }
}
static void full(const Layer *l, Chat *c, int which, int n) {
    fl.l = l; fl.c = c; fl.which = which; fl.n = n; fl.from = c->n;
    if (!seen_n) { seen_n = malloc(sizeof(int) * (size_t)cap); seen[0] = malloc(sizeof(int) * (size_t)cap * (LOOK + 4)); }
    mul.k = 4;
    mul.t[0] = (Term){ .m = &l->in[0], .y = wide, .stride = 8192 };
    for (int i = 1; i < 4; i++) mul.t[i] = (Term){ .m = &l->in[i], .y = N + (i - 1) * 512, .stride = 1664 };
    multiply(X, DIM, n, &m_dim);
    team_run(full_keys, NULL, n);
    full_marks(n);
    team_run(full_choose, NULL, n);
    team_run(full_look, NULL, n * 2);
    mul.k = 1;
    mul.t[0] = (Term){ .m = &l->out, .y = Y, .stride = DIM };
    multiply(N, 4096, n, &m_half);
}

/* ---- the experts ----
 * Every thread takes work from any expert that is in memory, so nobody waits for the disk while there is something to do. */
enum { ABSENT, STARTING, GATES, TURNING, ADDING, FINISHED };
typedef struct {
    int e, n, first;                 /* expert, its tokens, and where they are in the lists below; e == EXPERTS: the one that always works */
    _Atomic uint32_t ticket;         /* stage in the upper half, next part in the lower: they must be read together */
    _Atomic int left;
    Mat g, u, d;                     /* gate, value, and the way back */
    int some;                        /* few enough tokens to work with tables */
    uint8_t *t, *tu, *td;            /* of its first token; the others follow */
    Spans s[FEW], su[FEW], sd[FEW];
} Job;
static Job jobs[EXPERTS + 1];
static int n_jobs, moe_n, moe_layer;
static const Layer *moe;
static int *who_picked;    /* [cap * 9]: token */
static float *how_much;    /* [cap * 9] */
static uint16_t *picked;   /* [cap][8] */
static float *part_of;     /* [cap * 9][DIM]: what each expert gives to each of its tokens */
static int *part_at;       /* [cap][9]: which of those belong to a token, its best expert first */
static float *x_turned;    /* [FEW][2][DIM]: for the experts, and for the one that always works */

static void route(void *a, int p, int me) { /* 32 rows of the router for every token, then what the experts need of each token */
    const Mat *m = a, *own = &moe->gate;
    (void)me;
    if (p < 8) {
        for (int i = 0; i < moe_n; i++) for (int e = p * 32; e < (p + 1) * 32; e++) logit[(size_t)i * (EXPERTS + 1) + (size_t)e] = dot_brain(moe->router + e * DIM, X + (size_t)i * DIM, DIM);
        return;
    }
    int i = (p - 8) / 2, mine = (p - 8) % 2;
    float t[DIM] __attribute__((aligned(64))), *w = moe_n <= FEW ? x_turned + (size_t)(i * 2 + mine) * DIM : t;
    const float *x = X + (size_t)i * DIM;
    if (mine) logit[(size_t)i * (EXPERTS + 1) + EXPERTS] = dot_brain(moe->share, x, DIM);
    mat_turn(x, 0, DIM / 256, mine ? own->sign : m->sign, mine ? own->perm : m->perm, w);
    if (moe_n > 1) many_fill(mine ? &m_dim2 : &m_dim, i, w);
}
static void pick(int i) { /* the eight best, and their shares */
    const float *o = logit + (size_t)i * (EXPERTS + 1);
    uint16_t *b = picked + i * PICKED;
    float v[PICKED], sum = 0;
    int n = 0;
    for (int e = 0; e < EXPERTS; e++) {
        if (n == PICKED && o[e] <= v[PICKED - 1]) continue;
        int j = n < PICKED ? n++ : PICKED - 1;
        for (; j && v[j - 1] < o[e]; j--) { v[j] = v[j - 1]; b[j] = b[j - 1]; }
        v[j] = o[e]; b[j] = (uint16_t)e;
    }
    for (int j = 0; j < PICKED; j++) sum += v[j] = expf(v[j] - o[b[0]]);
    for (int j = 0; j < PICKED; j++) how_much[(size_t)(moe_n * (j + 1) + i)] = v[j] / sum; /* sorted in later */
}
#define GATE_PARTS 16  /* 32 rows of gates and of values each */
#define ADD_PARTS 16   /* 128 rows each */
/* The experts finish in any order, and a sum made in another order has other last digits: enough
 * to change a word, now and then, where two are all but tied. So it waits for all of them, and
 * is always made in the same order: asked again from the same point, a question then has the
 * same answer. */
static void add_up(void *a, int i, int me) {
    const int *at = part_at + (size_t)i * (PICKED + 1);
    const float *q[PICKED + 1];
    float *o = Y + (size_t)i * DIM;
    (void)a; (void)me;
    for (int k = 0; k <= PICKED; k++) q[k] = part_of + (size_t)at[k] * DIM;
    for (int r = 0; r < DIM; r += 8) {
        F8 sum = load8(q[0] + r);
        for (int k = 1; k <= PICKED; k++) sum += load8(q[k] + r);
        save8(o + r, sum);
    }
}
static void open_stage(Job *j, int stage, int parts) { atomic_store(&j->left, parts); atomic_store_explicit(&j->ticket, (uint32_t)stage << 16, memory_order_release); }
static int parts_in(const Job *j, int stage) { return stage == GATES ? GATE_PARTS : stage == TURNING ? (j->n + 15) / 16 : stage == ADDING ? ADD_PARTS : 0; }
static void do_part(Job *j, int stage, int p, int me) {
    float *y = scratch[me];
    float *m = mid + (size_t)j->first * 512;
    const int *tok = who_picked + j->first;
    int own = j->e == EXPERTS;
    if (stage == GATES && !own) {
        if (j->some) mat_bands(&j->g, j->t, mat_table_bytes(&j->g), j->s, j->n, p, p + 1, NULL, y); else mat_band_many(&j->g, &m_dim, tok, j->n, p, y);
        for (int i = 0; i < j->n; i++) for (int r = 0; r < 32; r += 8) save8(m + i * 512 + p * 32 + r, silu8(load8(y + i * BAND + r)) * load8(y + i * BAND + 32 + r));
    } else if (stage == GATES) { /* two matrices of 512 rows: 64 of the one or the other */
        const Mat *w = p & 1 ? &j->u : &j->g;
        if (j->some) mat_bands(w, p & 1 ? j->tu : j->t, mat_table_bytes(w), p & 1 ? j->su : j->s, j->n, p / 2, p / 2 + 1, p + 1 == GATE_PARTS ? j->d.code : mat_at(p & 1 ? &j->g : &j->u, (p + 1) / 2), y); else mat_band_many(w, &m_dim2, NULL, j->n, p / 2, y);
        float *to = p & 1 ? m : wide; /* the gates wait in room that only the attention uses */
        for (int i = 0; i < j->n; i++) memcpy(to + (size_t)i * 512 + p / 2 * BAND, y + i * BAND, BAND * sizeof(float));
    } else if (stage == TURNING) {
        float t[512] __attribute__((aligned(64)));
        for (int i = p * 16; i < j->n && i < (p + 1) * 16; i++) {
            if (own) for (int r = 0; r < 512; r += 8) save8(m + i * 512 + r, silu8(load8(wide + i * 512 + r)) * load8(m + i * 512 + r));
            mat_turn(m + i * 512, 0, 2, j->d.sign, j->d.perm, t);
            if (j->some) mat_tables(&j->d, t, j->td + mat_table_bytes(&j->d) * (size_t)i, &j->sd[i], 0); else many_fill(&m_mid, j->first + i, t);
        }
    } else {
        const float *w = how_much + j->first;
        for (int g = p * 2; g < p * 2 + 2; g++) {
            if (j->some) mat_bands(&j->d, j->td, mat_table_bytes(&j->d), j->sd, j->n, g, g + 1, g + 1 < 2 * ADD_PARTS || j + 1 == jobs + n_jobs ? NULL : j[1].g.code, y);
            else {
                Many q = m_mid;
                q.x += (size_t)j->first * 256; q.mul += j->first; q.sum += j->first;
                mat_band_many(&j->d, &q, NULL, j->n, g, y);
            }
            for (int i = 0; i < j->n; i++) { float *o = part_of + (size_t)(j->first + i) * DIM + g * BAND; for (int r = 0; r < BAND; r += 8) save8(o + r, load8(y + i * BAND + r) * w[i]); }
        }
    }
}
static int work_on(Job *j, int me) { /* 1 if there was something to do */
    for (int did = 0; ; did = 1) {
        uint32_t t = atomic_load_explicit(&j->ticket, memory_order_acquire);
        if (t == (uint32_t)ABSENT << 16) {
            int own = j->e == EXPERTS;
            if (!own && !store_get(moe_layer, j->e, &j->g, &j->d)) return did;
            if (!atomic_compare_exchange_strong(&j->ticket, &t, (uint32_t)STARTING << 16)) continue;
            if (j->some) for (int i = 0; i < j->n; i++) for (int s = 0; s < DIM / SPAN; s++) {
                const float *x = x_turned + (size_t)(who_picked[j->first + i] * 2 + own) * DIM;
                mat_tables(&j->g, x, j->t + mat_table_bytes(&j->g) * (size_t)i, &j->s[i], s);
                if (own) mat_tables(&j->u, x, j->tu + mat_table_bytes(&j->u) * (size_t)i, &j->su[i], s);
            }
            open_stage(j, GATES, GATE_PARTS);
            continue;
        }
        if ((int)(t & 0xffff) >= parts_in(j, (int)(t >> 16))) return did;
        t = atomic_fetch_add_explicit(&j->ticket, 1, memory_order_acquire);
        int stage = (int)(t >> 16), p = (int)(t & 0xffff);
        if (p >= parts_in(j, stage)) return did;
        do_part(j, stage, p, me);
        if (atomic_fetch_sub(&j->left, 1) > 1) continue;
        if (stage != ADDING) { open_stage(j, stage + 1, parts_in(j, stage + 1)); continue; }
        atomic_store(&j->ticket, (uint32_t)FINISHED << 16);
        if (j->e < EXPERTS) store_done(moe_layer, j->e);
    }
}
static void work(void *a, int p, int me) {
    (void)a; (void)p;
    for (;;) {
        int busy = 0, did = 0, i = me * n_jobs / team_size; /* each begins with another expert, and so reads it in one straight line */
        for (int k = 0; k < n_jobs; k++, i = i + 1 < n_jobs ? i + 1 : 0) if (atomic_load_explicit(&jobs[i].ticket, memory_order_relaxed) >> 16 != FINISHED) { busy = 1; did |= work_on(&jobs[i], me); }
        if (!busy) return;
        if (!did) breathe();
    }
}
static void experts(const Layer *l, int layer, int n) {
    uint16_t uses[EXPERTS] = { 0 };
    int start[EXPERTS + 1], at = 0;
    Mat up, down;
    moe = l; moe_layer = layer; moe_n = n;
    if (!picked) {
        picked = malloc(sizeof *picked * (size_t)cap * PICKED);
        who_picked = malloc(sizeof(int) * (size_t)cap * (PICKED + 1));
        how_much = malloc(sizeof(float) * (size_t)cap * (2 * PICKED + 2));
        part_of = room((size_t)cap * (PICKED + 1) * DIM);
        part_at = malloc(sizeof(int) * (size_t)cap * (PICKED + 1));
        x_turned = room((size_t)FEW * 2 * DIM);
    }
    Mat order;
    store_order(layer, &order);
    team_run(route, &order, 8 + 2 * n);
    for (int i = 0; i < n; i++) { pick(i); for (int j = 0; j < PICKED; j++) uses[picked[i * PICKED + j]]++; }
    store_want(layer, uses);
    /* those that still have to be read come first, so that their places are soon free again */
    n_jobs = 0;
    for (int round = 0; round < 2; round++) for (int e = 0; e < EXPERTS; e++) if (uses[e] && store_get(layer, e, &up, &down) == round) {
        Job *j = &jobs[n_jobs++];
        j->e = e; j->n = uses[e]; j->first = start[e] = at; at += uses[e]; uses[e] = 0;
        j->g = round ? up : (Mat){ 0 }; /* so that it can be fetched early if it is here */
        atomic_store(&j->ticket, (uint32_t)ABSENT << 16);
    }
    Job *j = &jobs[n_jobs++];
    j->e = EXPERTS; j->n = n; j->first = at; j->g = l->gate; j->u = l->up; j->d = l->down;
    float *share = how_much + (size_t)moe_n * (PICKED + 1); /* move the shares to where each expert finds its own */
    memcpy(share, how_much + moe_n, sizeof(float) * (size_t)n * PICKED);
    for (int i = 0; i < n; i++) {
        int *mine = part_at + (size_t)i * (PICKED + 1);
        for (int k = 0; k < PICKED; k++) { int s = mine[k] = start[picked[i * PICKED + k]]++; who_picked[s] = i; how_much[s] = share[(size_t)k * (size_t)n + (size_t)i]; }
        mine[PICKED] = at + i;
        who_picked[at + i] = i;
        how_much[at + i] = 1.f / (1.f + expf(-logit[(size_t)i * (EXPERTS + 1) + EXPERTS]));
    }
    uint8_t *t = tables;
    for (int i = 0; i < n_jobs; i++) {
        Job *q = &jobs[i];
        size_t k = (size_t)q->n;
        q->some = n <= FEW && few(q->e < EXPERTS ? store_bits(layer, q->e) : l->gate.bits, q->n);
        if (!q->some) continue;
        q->t = t; t += k * (64 << 10);
        if (q->e == EXPERTS) { q->tu = t; t += k * (64 << 10); }
        q->td = t; t += k * (16 << 10);
    }
    atomic_store(&j->ticket, (uint32_t)ABSENT << 16);
    team_run(work, NULL, team_size);
    if (n == 1) add_up(NULL, 0, 0); else team_run(add_up, NULL, n);
}

/* ---- word pairs and triples ---- */
static struct { const int *token; int n; int64_t (*id)[16]; int before[2]; } pr;
static void pair_ids(int i, int64_t *id) {
    int t0 = pr.token[i], t1 = i > 0 ? pr.token[i - 1] : pr.before[1], t2 = i > 1 ? pr.token[i - 2] : pr.before[i];
    if (t1 == END_OF_TEXT) t2 = END_OF_TEXT;
    uint64_t two = (uint64_t)t0 * (uint64_t)pairs.times[0] ^ (uint64_t)t1 * (uint64_t)pairs.times[1], three = two ^ (uint64_t)t2 * (uint64_t)pairs.times[2];
    for (int h = 0; h < 16; h++) { int64_t v = (int64_t)(h < 8 ? two : three) % pairs.size[h]; id[h] = (v < 0 ? v + pairs.size[h] : v) + pairs.from[h]; }
}
static void pair_ask(void *a, int i, int me) { /* the disk can look for all of them at the same time */
    (void)a; (void)me;
    pair_ids(i, pr.id[i]);
    for (int h = 0; h < 16; h++) {
        int s = (int)(pr.id[i][h] / SHARD_ROWS); size_t r = (size_t)(pr.id[i][h] % SHARD_ROWS);
        const uint8_t *p[2] = { shard[s].code + r / 4 * 128 + (r & 3) * 16, shard[s].size + r * 2 };
        for (int k = 0; k < 2; k++) madvise((void *)((uintptr_t)p[k] & ~4095ul), 4096, MADV_WILLNEED);
    }
}
static void pair_get(void *a, int i, int me) {
    (void)a; (void)me;
    for (int h = 0; h < 16; h++) {
        int s = (int)(pr.id[i][h] / SHARD_ROWS); size_t r = (size_t)(pr.id[i][h] % SHARD_ROWS);
        const uint8_t *p = shard[s].code + r / 4 * 128 + (r & 3) * 16;
        uint16_t k;
        memcpy(&k, shard[s].size + r * 2, 2);
        float *o = X + (size_t)i * DIM + h * 128, size = half_to_float(k);
        for (int b = 0; b < 2; b++, p += 64) for (int j = 0; j < 32; j++) { int c = j < 16 ? p[j] & 15 : p[j - 16] >> 4; *o++ = shard[s].book[c] * size; *o++ = shard[s].book[16 + c] * size; }
    }
}
static void pair_gate(void *a, int i, int me) {
    float *key = N + (size_t)i * WIDE, *q = scratch[me], *o = raw + (size_t)(9 + i) * WIDE, *v = Y + (size_t)i * DIM;
    (void)a;
    take_out(v, 1, no_way ? no_way + DIM : NULL, how_much_less); /* the words' own layer is the second */
    for (int s = 0; s < STREAMS; s++) {
        level(key + s * DIM, pairs.key_norm + s * DIM, DIM, q + DIM);
        level(H + (size_t)i * WIDE + s * DIM, pairs.query_norm + s * DIM, DIM, q);
        float g = dot(q, q + DIM, DIM) / 45.2548340f, r = sqrtf(fabsf(g) > 1e-6f ? fabsf(g) : 1e-6f);
        g = g == 0 ? 0.5f : 1.f / (1.f + expf(g > 0 ? -r : r));
        for (int j = 0; j < DIM; j += 8) save8(key + s * DIM + j, load8(v + j) * g); /* the key has done its work */
        level(key + s * DIM, pairs.conv_norm + s * DIM, DIM, o + s * DIM);
    }
}
static void pair_add(void *a, int i, int me) {
    float *h = H + (size_t)i * WIDE, *o = scratch[me];
    (void)a;
    for (int c = 0; c < WIDE; c += 128) {
        conv_part(pairs.conv, raw + (size_t)(9 + i) * WIDE + c, 3 * WIDE, c, 1, o);
        for (int j = 0; j < 128; j += 8) save8(h + c + j, load8(h + c + j) + load8(N + (size_t)i * WIDE + c + j) + load8(o + j));
    }
}
static void word_pairs(Chat *c, int n) {
    memcpy(raw, late.c == c ? late.echo + (size_t)(1 + late.right) * WIDE : c->echo, 9 * WIDE * sizeof(float));
    team_run(pair_get, NULL, n);
    mul.k = 1;
    mul.t[0] = (Term){ .m = &pairs.key, .y = N, .stride = WIDE };
    multiply(X, DIM, n, &m_dim);
    mul.t[0] = (Term){ .m = &pairs.value, .y = Y, .stride = DIM };
    multiply(X, DIM, n, &m_dim);
    team_run(pair_gate, NULL, n);
    team_run(pair_add, NULL, n);
    if (guessing) memcpy(late.echo, raw, (size_t)(9 + n) * WIDE * sizeof(float));
    else memcpy(c->echo, raw + (size_t)n * WIDE, 9 * WIDE * sizeof(float));
}

/* ---- the whole way ---- */
static uint64_t embed_at;
static float *embed_size;
static const Batch *now;
static void start(void *a, int i, int me) {
    float *h = H + (size_t)i * WIDE;
    (void)a; (void)me;
    if (now->picture && now->token[i] == PICTURE) memcpy(h, now->picture + (size_t)i * DIM, DIM * sizeof(float)); /* a patch of a picture stands where a token would */
    else {
        uint8_t b[DIM];
        if (file_get(&model_file, embed_at + (uint64_t)now->token[i] * DIM, b, DIM)) memset(b, 128, DIM);
        float k = embed_size[now->token[i]];
        for (int j = 0; j < DIM; j++) h[j] = (float)(b[j] - 128) * k;
    }
    watch_put(LAYERS, h, i); /* the words themselves */
    take_out(h, 1, no_way ? no_way + LAYERS * DIM : NULL, how_much_less);
    for (int s = 1; s < STREAMS; s++) memcpy(h + s * DIM, h, DIM * sizeof(float));
}
static void positions(Chat *c, const Batch *b) {
    static float rate[32];
    if (!rate[0]) for (int i = 0; i < 32; i++) rate[i] = (float)pow(1e7, -i / 32.);
    for (int t = 0; t < b->n; t++) for (int i = 0; i < 32; i++) {
        int axis = i % 3 == 1 ? 1 : i % 3 == 2 && i < 30 ? 2 : 0; /* time, height, width in turn */
        float v = (float)(b->place ? b->place[t][axis] : c->place + t) * rate[i];
        rot[t * 64 + i] = cosf(v); rot[t * 64 + 32 + i] = sinf(v);
    }
}
void model_run(Chat *c, const Batch *b) {
    int n = b->n, deltas = 0, fulls = 0;
    double t0 = seconds(), t1;
    guessing = b->guessed && n > 1 && n <= 1 + GUESSES;
    if (late.c != c) follow_now();
    if (guessing) guesses_begin(c, b);
#define SPENT(i) (t1 = seconds(), model_time[i] += t1 - t0, t0 = t1)
    if (!embed_size) {
        const Entry *e = file_find(&model_file, "model.language_model.embed_tokens.weight");
        uint16_t *h = malloc(VOCAB * 2);
        embed_size = room(VOCAB);
        file_get(&model_file, e->scale, h, VOCAB * 2);
        for (int i = 0; i < VOCAB; i++) embed_size[i] = half_to_float(h[i]);
        free(h);
        embed_at = e->data;
        pr.id = malloc(sizeof *pr.id * (size_t)cap);
    }
    now = b;
    pr.token = b->token; pr.n = n; memcpy(pr.before, c->before, sizeof pr.before);
    team_run(pair_ask, NULL, n);
    team_run(start, NULL, n);
    positions(c, b);
    SPENT(0);
    for (int l = 0; l < LAYERS; l++) {
        const Layer *y = &layers[l];
        now_no_way = no_way ? no_way + (size_t)l * DIM : NULL;
        now_layer = l;
        if (model_layer) model_layer(l);
        if (l == 1) { word_pairs(c, n); SPENT(1); }
        mix(&y->mix[0], n); SPENT(2);
        if (y->full) { full(y, c, fulls++, n); SPENT(4); } else { delta(y, c, deltas++, n); SPENT(3); }
        unmix(n);
        mix(&y->mix[1], n); SPENT(2);
        experts(y, l, n); SPENT(5);
        unmix(n);
    }
    if (b->want) {
        int k = b->want == 2 ? n : 1;
        if (k < n) memcpy(H, H + (size_t)(n - 1) * WIDE, WIDE * sizeof(float));
        mix(NULL, k);
        mul.k = 1;
        mul.t[0] = (Term){ .m = &head, .y = b->out, .stride = VOCAB };
        multiply(X, DIM, k, &m_dim);
        SPENT(6);
    }
    late.c = guessing ? c : NULL;
    if (guessing) { model_right(c, 0); return; } /* until it is said how many were right */
    c->before[0] = n > 1 ? b->token[n - 2] : c->before[1];
    c->before[1] = b->token[n - 1];
    c->n += n;
    if (b->place) { for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) if (b->place[i][k] >= c->place) c->place = b->place[i][k] + 1; }
    else c->place += n;
}
