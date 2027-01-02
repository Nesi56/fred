#ifndef FRED_AGENT_H
#define FRED_AGENT_H
#include "ready.h"
#include "util.h"

typedef struct {
    char *engine_host, *engine_port, *engine_key;
    int ctx;               /* most tokens of context to use; 0: all the engine has */
    int want;              /* fewer, as chosen in the browser; 0: no less */
    int max_tokens;        /* longest single reply */
    int whole;             /* a long chat that the engine no longer has is read again from the start, not in a short version */
} EngineConfig;

typedef struct Turn {
    const EngineConfig *engine;
    const char *root;      /* the folder he works in: the project in Code mode, else the same as kept */
    const char *kept;      /* this chat's own folder, for what the user gave him here and what he showed or made here */
    const char *data;      /* the data folder, to reach the user's other chats; NULL leaves that off */
    const char *chat_id;   /* this chat, left out of the list of others */
    int code;              /* 1: agent with tools that change things */
    int online;            /* may search and read the web */
    int github;            /* online, and the project is on GitHub; set by turn_run */
    const Json *expert;    /* whose job this is (experts.h), or NULL */
    Json *own;             /* results that expert has written in this turn; set by turn_run */
    int writes;            /* files written or edited in this turn; set by turn_run */
    Json *copies;          /* what he changed in this turn although it stays as it is, and the copy that has all of it; set by turn_run */
    char *page;            /* the last page he made in this turn, for when he changes a part of it; the caller frees it */
    int flaws;             /* how often one did not work when it was tried: a whole page counts twice, a change once */
    char *best, *lacks, *called; /* the last one whose script ran through, what did not work in it all the same, and its title */
    int lost;              /* there was nothing to see to the last: he is to do without */
    long long since;       /* when it last finished: results that have not changed after that are its own, too */
    const char *extra;     /* goes with the message for the model to read, or NULL */
    const Json *files;     /* files the user put on this message: read whether or not it names them */
    Json *messages;        /* the chat; set by turn_run */
    int think;             /* reason first: 0 no, 1 briefly, 2 at length */
    int skip;              /* this reply only: answer without reasoning */
    char *made;            /* the last visual the user was shown in this turn; the caller frees it */
    int told;              /* he was asked whether what it says can be right */
    int shows;             /* how often he has shown one page of his own, each time in place of the last */
    int hush;              /* his next reply is in words: nothing may be called in it */
    int again;             /* it came with Fred. 1: if he shows the same one once more, that takes its place. 2: only if he then names the result that is wanted. 3: the message asks for just this, as it is */
    char *opened;          /* each that came with Fred and was shown in this turn, with its values, on a line of its own; the caller frees it */
    int unfit;             /* how often in this turn one that came with Fred was sent back before the user saw it: what he described cannot work */
    const Ready *fits;     /* the finished visual that the message seems to be about, or NULL */
    int see;               /* the message asks for something to be seen */
    int words;             /* it is about a file or a chat, and asks for nothing to be seen: a visual is stopped as it begins */
    int mull;              /* a visual comes out right more often if he reasons first. He did not: 1 ask again, 2 this reply, 3 done. 4: in this reply he checks what it says */
    int vision;            /* the engine can see pictures; set by turn_run */
    int own_engine;        /* it is Fred's own, which takes the reasoning effort as a setting; set by turn_run */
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
    /* Has the browser try a page, out of sight: nothing else here could run one. Returns what is
     * wrong with it, or NULL: nothing is, or nobody is looking. says: the numbers on it, or NULL. */
    char *(*try)(void *user, const char *path, char **says);
} Turn;

/* Runs one user message to completion, appending to messages. pictures is
 * NULL or an array of paths in the chat's folder. */
int turn_run(Turn *t, Json *messages, const char *text, const Json *pictures);

/* Has an expert's results checked in the way its contract says: 1 good, 0 not,
 * -1 if the user is to decide. why gets the reason, notes what the check found. */
int turn_check(Turn *t, const Json *expert, Buf *why, Buf *notes);

/* Puts one of the ready-made visuals (ready.h) into a chat's folder. Returns its path there, or NULL. */
char *ready_put(const Ready *v, const char *start, const char *kept);
/* The message with the call that shows it, as Fred would write it. start can be NULL. */
Json *ready_call(const Ready *v, const char *start);

/* What the engine answers to a plain request such as /tarkh/telemetry, or NULL. */
char *engine_get(const EngineConfig *e, const char *path);

/* 0 if the engine does not answer, 2 if it is Fred's own, 1 if it is another one. name gets the model
 * name, vision whether it can see, ctx the context to use and most the largest that could be chosen. */
int engine_alive(const EngineConfig *e, char *name, size_t cap, int *vision, int *ctx, int *most);

/* Tokens a chat takes: counted by the engine where it has read it, else guessed. */
double chat_tokens(const Json *messages);
/* A chat with more tokens than this is summed up before the next reply. */
double compact_at(int ctx);
#endif
