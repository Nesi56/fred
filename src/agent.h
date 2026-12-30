#ifndef FRED_AGENT_H
#define FRED_AGENT_H
#include "util.h"

typedef struct {
    char *engine_host, *engine_port, *engine_key;
    int ctx;               /* most tokens of context to use; 0: all the engine has */
    int want;              /* fewer, as chosen in the browser; 0: no less */
    int max_tokens;        /* longest single reply */
} EngineConfig;

typedef struct Turn {
    const EngineConfig *engine;
    const char *root;      /* project folder */
    int code;              /* 1: agent with tools that change things */
    int online;            /* may search and read the web */
    int github;            /* online, and the project is on GitHub; set by turn_run */
    const Json *messages;  /* the chat; set by turn_run */
    int think;             /* reason first: 0 no, 1 briefly, 2 at length */
    int skip;              /* this reply only: answer without reasoning */
    int vision;            /* the engine can see pictures; set by turn_run */
    int rejected;          /* the engine refused the last request: 1 as invalid, 2 as too long */
    int ctx, most;         /* context in use, and the most there could be, in tokens; set by turn_run */
    int auto_edit;         /* file edits need no approval */
    Flag *stop;
    void *user;
    /* Called before each step: returns once the engine is this chat's to use, or
     * 0 if it was stopped before that. messages are complete, so it can save them. */
    int (*step)(void *user, double tokens);
    /* Tells the browser what happens. Returns 0 if this is to stop. */
    int (*event)(void *user, const char *type, const Json *data);
    /* Blocks until the person answers: 1 allow, 0 refuse. */
    int (*approve)(void *user, const char *tool, const Json *args, const char *preview);
} Turn;

/* Runs one user message to completion, appending to messages. pictures is
 * NULL or an array of paths in the project. */
int turn_run(Turn *t, Json *messages, const char *text, const Json *pictures);

/* 1 if the engine answers; name gets the model name, vision whether it can
 * see, ctx the context to use and most the largest that could be chosen. */
int engine_alive(const EngineConfig *e, char *name, size_t cap, int *vision, int *ctx, int *most);

/* Tokens a chat takes: counted by the engine where it has read it, else guessed. */
double chat_tokens(const Json *messages);
/* A chat with more tokens than this is summed up before the next reply. */
double compact_at(int ctx, int max_tokens);
#endif
