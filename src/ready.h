#ifndef FRED_READY_H
#define FRED_READY_H
#include "util.h"

/* The things to take hold of that come with Fred (visuals/): an orbit, a filter, a board.
 * They are compiled in, so they open at once and without a network. */
typedef struct {
    char *name, *title, *group, *about;
    char *asked, *also;                        /* what people call it, between commas; other words to find it by */
    char *everyday;                            /* what somebody asks to see who does not know its name. With a = in front only if nothing else is asked */
    char *controls;                            /* "Mass (1 kg to 10 kg, now 2 kg); Length (...)", as it starts */
    char *goal;                                /* a result that can be set as well, such as "Output": the page then finds what gives it */
    char *fits;                                /* "high pass => Filter=high pass, RC | ...": what such words in a message set here */
    char *hint;                                /* more that Fred should know when he shows it */
    int place;                                 /* in its group */
    char *html;
} Ready;
const Ready *ready_all(int *n); /* in the order they are shown in */
const Ready *ready_named(const char *name); /* NULL if there is none of that name */
/* The one that is meant by its name, its title, or words that fit no other as well. NULL if it is not clear; near then names some. */
const Ready *ready_find(const char *said, Buf *near);

/* What a message asks to be shown. one: it asks for just this, "show me the Hohmann transfer" or "what does a black hole
 * look like?", and says nothing that Fred would have to think about. Else NULL, and near gets the names of those that come
 * closest. start gets what the message sets in the one, or in the first of them: "Filter=high pass, RC". Returns whether
 * anything is to be shown at all, other than a picture. */
int ready_asked(const char *said, const Ready **one, Buf *near, Buf *start);

/* Whether a message wants words and nothing else: it is about a file or a chat, and no word in it asks for something to look
 * at or to play with, or how something works. */
int ready_words(const char *said);

/* Whether a message may be about the values of this one: it names one of its controls, or a number. */
int ready_touched(const Ready *v, const char *said);

/* The pins of the chips and transistors that a message names, from the table of the board layout. Fred mixes them up from
 * memory. A mere number such as 555 counts only where there is talk of a circuit. */
void ready_pins(const char *said, Buf *out);

/* Marks a page as one of these: its colors were chosen for light and dark, and it was tried. Fred may change one. Then
 * only the first still holds, and it is to be tried like any other. */
#define READY_MARK "<meta name=\"fred\" content=\"ready\">"
#define READY_CHANGED "<meta name=\"fred\" content=\"changed\">"
/* The page. start: what its controls begin with, "Mass=3; Length=2", or NULL. */
void ready_page(const Ready *v, const char *start, Buf *out);
#endif
