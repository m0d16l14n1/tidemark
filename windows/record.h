/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The shared record <ESP>/aurora/charge-limit.txt and the two decisions about it. Plain C without any
 * Windows call, so that tests/test_record.c can check it on every system.
 */
#ifndef TIDEMARK_RECORD_H
#define TIDEMARK_RECORD_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NO_LIMIT 100

struct record {
    int limit;         /* 10..100, 100 = no limit */
    char by[12];       /* linux | macos | windows: who changed it last */
    long long at;      /* unix time, 0 = not given */
    int applied_macos; /* what macOS runs (80..100), 0 = not given */
};

static inline bool limit_valid(long long v)
{
    return v >= 10 && v <= NO_LIMIT;
}

/* A number of digits only, -1 for anything else. */
static inline long long digits(const char *s)
{
    long long v = 0;
    int n = 0;

    for (; *s >= '0' && *s <= '9'; s++) {
        if (++n > 15)
            return -1;
        v = v * 10 + (*s - '0');
    }
    return n > 0 && *s == '\0' ? v : -1;
}

/* False when there is no usable record in TEXT. As on Linux and macOS the first line of a name counts,
 * and lines nobody knows (yet) are skipped. */
static inline bool record_parse(const char *text, struct record *r)
{
    char line[64];

    memset(r, 0, sizeof(*r));
    while (*text != '\0') {
        size_t n = strcspn(text, "\n"), k = n;
        const char *v;

        if (k > 0 && text[k - 1] == '\r')
            k--;
        if (k >= sizeof(line))
            k = 0;
        memcpy(line, text, k);
        line[k] = '\0';
        text += n + (text[n] == '\n');

        v = strchr(line, '=');
        if (v == NULL)
            continue;
        v++;
        if (strncmp(line, "limit=", 6) == 0 && r->limit == 0) {
            long long l = digits(v);
            if (!limit_valid(l))
                return false;
            r->limit = (int)l;
        } else if (strncmp(line, "by=", 3) == 0 && r->by[0] == '\0') {
            if (strcmp(v, "linux") != 0 && strcmp(v, "macos") != 0 && strcmp(v, "windows") != 0)
                return false;
            strcpy(r->by, v);
        } else if (strncmp(line, "at=", 3) == 0 && r->at == 0) {
            long long at = digits(v);
            r->at = at > 0 ? at : 0;
        } else if (strncmp(line, "applied_macos=", 14) == 0 && r->applied_macos == 0) {
            long long a = digits(v);
            r->applied_macos = a >= 80 && a <= NO_LIMIT ? (int)a : 0;
        }
    }
    return r->limit != 0 && r->by[0] != '\0';
}

static inline bool record_same(const struct record *a, const struct record *b)
{
    return a->limit == b->limit && a->at == b->at && strcmp(a->by, b->by) == 0;
}

/*
 * The limit to run after a start. REC: the record, NULL when there is none or it cannot be read. SEEN: the
 * last record of another system that was taken over, NULL when there was none. SAVED: Windows' own value, 0
 * when there is none yet. CURRENT: what the firmware runs now.
 *
 * A record of another system counts once. Without that, a limit set in Windows would be undone by the next
 * start whenever Windows could not write its own record.
 */
static inline int limit_at_start(const struct record *rec, const struct record *seen, int saved, int current,
                                 const char **why)
{
    if (rec != NULL && strcmp(rec->by, "windows") != 0 && (seen == NULL || !record_same(rec, seen))) {
        *why = strcmp(rec->by, "macos") == 0 ? "macOS changed it last" : "Linux changed it last";
        return rec->limit;
    }
    if (limit_valid(saved)) {
        *why = "Windows' saved value";
        return saved;
    }
    *why = "first start, nothing changed";
    return current;
}

/* Whether LIMIT belongs into the record. ASKED: the user has just set it. The first record never says "no
 * limit" by itself: the default of one system must not switch off a limit that was set in another one. */
static inline bool record_due(const struct record *rec, int limit, bool asked)
{
    if (!limit_valid(limit))
        return false;
    if (rec == NULL)
        return limit != NO_LIMIT || asked;
    return rec->limit != limit;
}

enum change {
    CHANGE_NONE,
    CHANGE_LOST, /* the firmware forgot the limit: set it again */
    CHANGE_USER, /* another program set it: keep, save and share it */
};

/* What it means when the firmware runs CURRENT and tidemark had set APPLIED. STORED: the limit the driver
 * remembers from the last time a program set one, 0 = the driver does not say. */
static inline enum change change_kind(int current, int applied, int stored, bool resumed)
{
    if (current == applied)
        return CHANGE_NONE;
    if (current == NO_LIMIT && (stored != 0 ? stored == applied : resumed))
        return CHANGE_LOST;
    return CHANGE_USER;
}

/* The time for a new record: the other systems only take records that are newer than the last one, so it goes
 * up even when the clock of this system is behind. */
static inline long long record_time(const struct record *old, long long now)
{
    return old != NULL && old->at >= now ? old->at + 1 : now;
}

#endif
