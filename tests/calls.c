/* calls: what the engine makes of a tool call, however the text of it is cut into tokens, and where one may begin and end. Prints what is wrong.
 * calls MODEL < REQUEST: the tokens the engine makes of that request, so that they can be held against those of the model's own encoder. */
#define main engine_main
#include "../engine/main.c"
#undef main

static const char TOOLS[] = "[{\"type\":\"function\",\"function\":{\"name\":\"draw\",\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"title\":{\"type\":\"string\"},\"ready\":{\"type\":\"string\"},\"html\":{\"type\":\"string\"},\"wide\":{\"type\":\"integer\"},\"loud\":{\"type\":\"boolean\"}}}}}]";
static const struct { const char *said, *want; } SAID[] = {
    { "\n<function=draw>\n<parameter=title>\nA spring\n</parameter>\n<parameter=wide>\n12\n</parameter>\n</function>\n", "{\"title\":\"A spring\",\"wide\":12}" },
    { "\n<function=draw>\n</function>\n", "{}" },
    { "\n<function=draw>\n<parameter=html>\n<p>\n  \"one\"\n\n  two\n</p>\n</parameter>\n</function>\n", "{\"html\":\"<p>\\n  \\\"one\\\"\\n\\n  two\\n</p>\"}" },
    { "\n<function=draw>\n<parameter=loud>\nTrue\n</parameter>\n<parameter=wide>\nnone\n</parameter>\n</function>\n", "{\"loud\":true,\"wide\":null}" },
    /* one that is left empty takes nothing from the next */
    { "\n<function=draw>\n<parameter=title>\nA\n</parameter>\n<parameter=ready>\n</parameter>\n<parameter=html>\n<b>1</b>\n</parameter>\n</function>\n", "{\"title\":\"A\",\"ready\":\"\",\"html\":\"<b>1</b>\"}" },
    { "\n<function=draw>\n<parameter=ready>\n\n</parameter>\n<parameter=title>\nB\n</parameter>\n</function>\n", "{\"ready\":\"\",\"title\":\"B\"}" },
    { "\n<function=draw>\n<parameter=ready></parameter>\n<parameter=wide>\n</parameter>\n<parameter=title>\nC\n</parameter>\n</function>\n", "{\"ready\":\"\",\"wide\":\"\",\"title\":\"C\"}" },
    { "\n<function=draw>\n<parameter=title>\nD\n</parameter>\n<parameter=ready>\n</parameter>\n</function>\n", "{\"title\":\"D\",\"ready\":\"\"}" },
    /* cut off in the middle, because the answer reached its longest length */
    { "\n<function=draw>\n<parameter=title>\nA spr", "{\"title\":\"A spr\"}" },
    { "\n<function=draw>\n<parameter=title>\n", "{\"title\":\"\"}" },
};

/* A call that he writes in letters instead of with the tokens made for it, and things that only look like one. {text} {call} {call} */
static const struct { const char *wrote, *want; } WROTE[] = {
    { "Here it is.\n<tool_call>\n<function=draw>\n<parameter=title>\nA\n</parameter>\n</function>\n</tool_call>", "Here it is.\n|{\"title\":\"A\"}" },
    { "<tool_call>\n<function=draw>\n<parameter=wide>\n3\n</parameter>\n</function>\n</tool_call>\n<tool_call>\n<function=draw>\n</function>\n</tool_call>", "\n|{\"wide\":3}|{}" },
    { "<function=draw>\n<parameter=html>\n<p>\n</parameter>\n</function>\n\nDone.", "\n\nDone.|{\"html\":\"<p>\"}" },
    { "<tool_call>\n<function=draw>\n<parameter=title>\nA</b>", "|{\"title\":\"A</b>\"}" },          /* cut off */
    { "<tool_call>\n<function=draw>\n</function>\n</tool_", "|{}" },
    { "<tool_call>\n<function=paint>\n</function>\n</tool_call>", "<tool_call>\n<function=paint>\n</function>\n</tool_call>" }, /* he has no such function */
    { "I draw it: <tool_call>\n<function=draw>\n</function>\n</tool_call>", "I draw it: |{}" },
    { "It begins with `<tool_call>`, then <function=draw>, and a < b.", "It begins with `<tool_call>`, then <function=draw>, and a < b." },
    { "Like this:\n```xml\n<tool_call>\n<function=draw>\n</function>\n</tool_call>\n```\n", "Like this:\n```xml\n<tool_call>\n<function=draw>\n</function>\n</tool_call>\n```\n" },
    { "```html\n<p>1</p>\n```\n<tool_call>\n<function=draw>\n</function>\n</tool_call>", "```html\n<p>1</p>\n```\n|{}" },
    { "<p>\n<b>\xe2\x82\xac</b>\n<", "<p>\n<b>\xe2\x82\xac</b>\n<" },
    { "a\n<tool", "a\n<tool" },
};

static void wrote(Buf *out, const Job *j) { /* what the other program gets, put together from the pieces it is sent in */
    Buf text = { 0 };
    for (const char *p = j->out.s, *e; p && (p = strstr(p, "data: ")) && (e = strstr(p, "\n\n")); p = e) {
        char *line = xstrndup(p + 6, (size_t)(e - p) - 6);
        Json *o = json_parse(line);
        buf_str(&text, json_str(json_get(json_get(o, "choices")->child, "delta"), "content", ""));
        json_free(o); free(line);
    }
    if (strcmp(text.s ? text.s : "", j->text.s ? j->text.s : "")) printf("sent: %s\nkept: %s\n", text.s, j->text.s);
    if (text.n) buf_add(out, text.s, text.n); else buf_str(out, "");
    for (const Json *c = j->all_calls->child; c; c = c->next) buf_fmt(out, "|%s", json_str(json_get(c, "function"), "arguments", "nothing"));
    buf_free(&text);
}

/* What he may write where: in a call only its own end ends it, and a thought ends before a call or an answer begins. {best} {second} {third best} */
static const struct { const char *where; int state, stage, wrote, best, second, third, want, then; } PICKS[] = {
    { "a call in the middle of a call", CALLING, 2, 9, CALL_START, TURN_END, 7, 7, 0 },
    { "a call between two arguments", CALLING, 1, 9, CALL_START, CALL_END, 7, CALL_END, 0 },
    { "the end of the answer in a call", CALLING, 2, 9, END_TEXT, TURN_END, 7, 7, 0 },
    { "the end of a call in an argument", CALLING, 2, 9, CALL_END, 7, 8, CALL_END, 0 },
    { "the end of a call that is whole", CALLING, 3, 9, CALL_END, 7, 8, CALL_END, 0 },
    { "a call in an answer", SAYING, 0, 9, CALL_START, 7, 8, CALL_START, 0 },
    { "the end of an answer", SAYING, 0, 9, TURN_END, 7, 8, TURN_END, 0 },
    { "the end of no call", SAYING, 0, 9, CALL_END, THINK_END, 7, 7, 0 },
    { "a call in a thought", THINKING, 0, 99, CALL_START, 7, 8, THINK_END, CALL_START },
    { "the end of the answer in a thought", THINKING, 0, 99, TURN_END, 7, 8, THINK_END, 0 },
    { "a call before there is a thought", THINKING, 0, 9, CALL_START, THINK_END, 7, 7, 0 },
    { "the end of a thought", THINKING, 0, 99, THINK_END, 7, 8, THINK_END, 0 },
};
static void picks(void) {
    float *row = xmalloc(sizeof(float) * VOCAB);
    for (size_t i = 0; i < sizeof PICKS / sizeof *PICKS; i++) {
        Job j = { .state = PICKS[i].state, .call_stage = PICKS[i].stage, .wrote = PICKS[i].wrote, .may_call = 1, .think_least = THINK_LEAST, .among = 20, .sure = 1 };
        for (int t = 0; t < VOCAB; t++) row[t] = 0;
        row[PICKS[i].best] = 3; row[PICKS[i].second] = 2; row[PICKS[i].third] = 1;
        int got = next_token(&j, row), then = j.lasts < j.last.n ? next_token(&j, row) : 0;
        if (got != PICKS[i].want || then != PICKS[i].then) printf("%s: %d, then %d\ninstead of %d, then %d\n", PICKS[i].where, got, then, PICKS[i].want, PICKS[i].then);
        free(j.last.t);
    }
    /* Behind a call that everything else depends on the answer ends, whatever he would rather write. */
    for (int last = 0; last < 2; last++) {
        Job j = { .state = SAYING, .calls = 1, .may_call = 1, .among = 20, .sure = 1, .call_name = "show", .in = json_parse(last ? "{\"last_call\":[\"read\",\"show\"]}" : "{\"last_call\":[\"read\"]}") };
        for (int t = 0; t < VOCAB; t++) row[t] = 0;
        row[CALL_START] = 3;
        int got = next_token(&j, row);
        if (got != (last ? TURN_END : CALL_START)) printf("behind a call that is%s the last one: %d\n", last ? "" : " not", got);
        json_free(j.in);
    }
    free(row);
}

/* Where an argument begins, he takes the best that can stand there, whatever he would rather write. The words of a small list that is made here. */
static const char *const FEW[] = { "<", "title", "parameter", "=html", ">\n", "\n", "</", "function", "<title", "/", "=", "<para", "meter", " " };
static const struct { const char *call, *best, *second, *third, *want; } FORM[] = {
    { "\n<function=draw>\n", "<title", "title", "<", "<" },
    { "\n<function=draw>\n<", "title", "=html", "parameter", "parameter" },
    { "\n<function=draw>\n<", "title", "/", "parameter", "/" },
    { "\n<function=draw>\n</", "title", "parameter", "function", "function" },
    { "\n<function=draw>\n<parameter", ">\n", "title", "=html", "=html" },
    { "\n<function=draw>\n<parameter=", "title", "<", "=", "title" },
    { "\n<function=draw>\n<parameter=html", ">\n", "<", "=", ">\n" },
    { "\n<function=draw>\n", "\n", "title", "<", "\n" },
    { "\n<function=draw>\n<parameter=html>\n", "<title", "title", "<", "<title" },                        /* in an argument he may write anything */
    { "\n<function=draw>\n<parameter=html>\n<p>\n</parameter>\n", "<title", "</", "<", "</" },
    { "\n<function=draw>\n<parameter=html>\n<p>\n</parameter>\n<para", "title", "function", "meter", "meter" },
    { "", "title", "</", "\n", "\n" },
    { "\n<", "title", "parameter", "function", "function" },
    { "\n<function=draw>\nhm", "title", "<", "=", "title" },                                                     /* it is too late for that */
};
static int few(const char *w) { for (int i = 0; i < (int)(sizeof FEW / sizeof *FEW); i++) if (!strcmp(FEW[i], w)) return i; abort(); }
static void forms(void) {
    static const char SIX[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    Buf list = { 0 };
    for (int i = 0; i < (int)(sizeof FEW / sizeof *FEW); i++) { /* as it is in the model file */
        uint32_t v = 0; int bits = 0;
        for (const char *p = FEW[i]; *p; p++) for (v = v << 8 | (unsigned char)*p, bits += 8; bits >= 6; bits -= 6) buf_add(&list, SIX + (v >> (bits - 6) & 63), 1);
        if (bits) buf_add(&list, SIX + (v << (6 - bits) & 63), 1);
        buf_fmt(&list, " %d\n", i);
    }
    words_open(list.s, list.n);
    float *row = xmalloc(sizeof(float) * VOCAB);
    for (size_t i = 0; i < sizeof FORM / sizeof *FORM; i++) {
        Job j = { .lock = PTHREAD_MUTEX_INITIALIZER, .state = CALLING, .may_call = 1, .among = 20, .sure = 1, .all_calls = json_arr() };
        pthread_cond_init(&j.wake, NULL);
        buf_str(&j.call, FORM[i].call); call_step(&j, 0);
        for (int t = 0; t < VOCAB; t++) row[t] = 0;
        row[few(FORM[i].best)] = 3; row[few(FORM[i].second)] = 2; row[few(FORM[i].third)] = 1;
        int got = next_token(&j, row);
        if (got != few(FORM[i].want)) printf("after %s he takes token %d and not %s\n", FORM[i].call, got, FORM[i].want);
        json_free(j.all_calls); buf_free(&j.call); buf_free(&j.out);
    }
    free(row); buf_free(&list);
}

static int tokens_of(const char *model) {
    static char in[1 << 24];
    size_t n = fread(in, 1, sizeof in - 1, stdin), size;
    in[n] = 0;
    if (file_open(&model_file, model)) { fprintf(stderr, "%s cannot be opened\n", model); return 1; }
    uint64_t at = file_part(&model_file, "tiktoken.model", &size);
    char *list = xmalloc(size + 1);
    Job j = { .in = json_parse(in) };
    Wish w;
    Room r = { 0 };
    if (!size || file_get(&model_file, at, list, size) || words_open(list, size) || !j.in || !understand(&j, &w)) { fprintf(stderr, "no list of words, or no messages\n"); return 1; }
    add_rules(&r, &j, w.tools.s, w.system, w.rules, w.effort);
    for (const Json *m = w.first; m; m = m->next) add_message(&r, &j, m);
    for (int i = 0; i < r.t.n; i++) printf("%d ", r.t.t[i]);
    puts("");
    return 0;
}

int main(int argc, char **v) {
    if (argc > 1) return tokens_of(v[1]);
    for (size_t i = 0; i < sizeof SAID / sizeof *SAID; i++) for (size_t step = 1; step < 200; step += step < 30 ? 1 : 57) {
        Job j = { .stream = 1, .lock = PTHREAD_MUTEX_INITIALIZER, .dice = 7 };
        pthread_cond_init(&j.wake, NULL);
        j.in = json_parse(TOOLS); j.tools = j.in; j.all_calls = json_arr();
        const char *s = SAID[i].said;
        for (size_t at = 0, n = strlen(s); at < n; at += step) { buf_add(&j.call, s + at, at + step < n ? step : n - at); call_step(&j, 0); }
        call_step(&j, 1);
        const char *got = json_str(json_get(j.all_calls->child, "function"), "arguments", "nothing");
        if (strcmp(got, SAID[i].want) || j.all_calls->child->next) printf("%zu characters at a time:%sgives %s\ninstead of %s\n", step, s, got, SAID[i].want);
        json_free(j.in); json_free(j.all_calls); buf_free(&j.call); buf_free(&j.out);
    }
    for (size_t i = 0; i < sizeof WROTE / sizeof *WROTE; i++) for (size_t step = 1; step < 200; step += step < 30 ? 1 : 57) {
        Job j = { .stream = 1, .lock = PTHREAD_MUTEX_INITIALIZER, .dice = 7, .state = SAYING, .may_call = 1 };
        Buf got = { 0 };
        pthread_cond_init(&j.wake, NULL);
        j.in = json_parse(TOOLS); j.tools = j.in; j.all_calls = json_arr();
        const char *s = WROTE[i].wrote;
        for (size_t at = 0, n = strlen(s); at < n; at += step) write_text(&j, s + at, at + step < n ? step : n - at);
        if (j.state == CALLING) call_step(&j, 1); else write_rest(&j);
        wrote(&got, &j);
        if (strcmp(got.s, WROTE[i].want)) printf("%zu characters at a time: %s\ngives %s\ninstead of %s\n", step, s, got.s, WROTE[i].want);
        json_free(j.in); json_free(j.all_calls); buf_free(&j.call); buf_free(&j.out); buf_free(&j.text); buf_free(&j.half); buf_free(&got);
    }
    picks();
    forms();
    return 0;
}
