/* The chats the engine has in mind. Each one stays on disk with everything it takes to go on, so nothing is read twice:
 * not after a restart, not after going back to an earlier message, and not when Fred gets other tools in between. */
#ifndef FRED_ROOMS_H
#define FRED_ROOMS_H
#include "model.h"
#include "words.h"

enum { RULES, EFFORT, MESSAGE };   /* the first two are the engine's own and not part of the chat as Fred knows it */
typedef struct { int from, kind; uint64_t mark; } Part; /* a message: its first token, and a number that tells it from others */
typedef struct { int at, rows, wide, high; float *vec; } Pic; /* a picture: where its tokens start, and what the model reads in their place */
typedef struct { int at; uint8_t *state; } Stop;        /* a moment to go back to; its state is in memory, or else on disk */
#define STOPS 6

typedef struct Room {
    char name[64];
    int id, awake, busy;            /* awake: c is ready to use; busy: an answer is being written */
    Chat c;
    Tokens t;                       /* all it has read, and what it will read next */
    Part *part;
    int parts, room_for;
    Stop stop[STOPS];
    int stops;
    Pic *pic;                       /* the pictures of this chat, in the order they were read */
    int pics, pics_room;
    long long used_at;
} Room;

int rooms_open(const char *folder, int most, int count); /* folder: NULL to keep all in memory; count: how many chats */
extern Room *rooms;
extern int rooms_n;
int rooms_most(void);
void room_part(Room *r, int kind, uint64_t mark);       /* what follows in t belongs to a new message */
/* A room for these messages. *known: how many of them it already holds. NULL if there is no space on the disk. */
Room *room_for(const char *name, uint64_t rules, const uint64_t *marks, int n, int *known);
/* The one it would go on from, or NULL, with nothing changed. *have: tokens it would not read again, *upto: tokens that agree. */
const Room *room_best(const char *name, uint64_t rules, const uint64_t *marks, int n, int *known, int *have, int *upto);
int room_wake(Room *r);
void room_stop(Room *r);                                 /* remembers this moment */
void room_rest(Room *r);                                 /* nothing to do for now: puts everything on the disk */
int rooms_forget(void);                                  /* throws away every chat; gives back how many were busy and kept */
void rooms_tidy(const Room *now);                         /* closes the chats that were not used for a while */
void room_note(Room *r);                                 /* writes down what it holds */
int room_kind(const Room *r, int kind, uint64_t *mark);  /* the last part of that kind: 1 if there is one */
/* Keeps what the model reads in place of a picture's tokens. Takes vec, and writes it beside the chat. */
void room_picture(Room *r, int at, int rows, int wide, int high, float *vec);
Pic *room_picture_at(Room *r, int token);                /* the picture whose tokens cover this one, or NULL */
const float *room_picture_rows(Room *r, Pic *p);         /* reads it back from the disk if need be; NULL if it is gone */
double rooms_bytes(void);                                /* on disk */
#endif
