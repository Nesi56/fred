#ifndef FRED_VOICE_TEXT_H
#define FRED_VOICE_TEXT_H
/* One spoken phone, or a pause/clause mark. */
typedef struct {
    char name[3];        /* ARPAbet, "" for a clause end */
    unsigned char stress;     /* 0 none, 1 primary, 2 secondary */
    unsigned char word_start; /* first phone of a word */
    unsigned char content;    /* belongs to a content word */
    char end;            /* for clause ends: one of , . ? ! */
} Phone;

typedef struct { Phone *v; int n, cap; } PhoneList;

void text_to_phones(const char *utf8, PhoneList *out);
#endif
