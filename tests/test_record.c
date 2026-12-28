/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Windows side's record and decisions (windows/record.h), on any system: cc -o t tests/test_record.c && ./t */
#include "../windows/record.h"

static int good, bad;

static void check(const char *what, bool ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    ok ? good++ : bad++;
}

static struct record rec(int limit, const char *by, long long at)
{
    struct record r = { .limit = limit, .at = at };
    strcpy(r.by, by);
    return r;
}

static int start(const struct record *r, const struct record *seen, int saved, int current)
{
    const char *why = NULL;
    int v = limit_at_start(r, seen, saved, current, &why);
    return why != NULL ? v : -1;
}

int main(void)
{
    struct record r, mac = rec(90, "macos", 100), mac2 = rec(90, "macos", 200), lin = rec(70, "linux", 300),
                  win = rec(75, "windows", 400);

    check("a record of each system", record_parse("limit=80\nby=linux\nat=5\n", &r) && r.limit == 80 && r.at == 5 &&
          strcmp(r.by, "linux") == 0 && record_parse("limit=80\nby=macos\nat=5\n", &r) &&
          record_parse("limit=80\nby=windows\nat=5\n", &r));
    check("Windows line ends, no line end at the end", record_parse("limit=10\r\nby=macos\r\nat=7", &r) && r.limit == 10 && r.at == 7);
    check("applied_macos", record_parse("limit=70\nby=linux\nat=5\napplied_macos=80\n", &r) && r.applied_macos == 80);
    check("applied_macos out of range is dropped", record_parse("limit=70\nby=linux\nat=5\napplied_macos=20\n", &r) && r.applied_macos == 0);
    check("lines nobody knows are skipped", record_parse("#x\nlimit=70\nfuture=1\nby=linux\nat=5\n", &r) && r.limit == 70);
    check("the first line of a name counts, as on Linux", record_parse("limit=70\nlimit=90\nby=linux\nat=5\n", &r) && r.limit == 70);
    check("no record: empty", !record_parse("", &r));
    check("no record: limit too low", !record_parse("limit=9\nby=linux\nat=5\n", &r));
    check("no record: limit too high", !record_parse("limit=101\nby=linux\nat=5\n", &r));
    check("no record: not a number", !record_parse("limit=8x\nby=linux\nat=5\n", &r) && !record_parse("limit=\nby=linux\n", &r) &&
          !record_parse("limit=-80\nby=linux\n", &r));
    check("no record: a number that would overflow", !record_parse("limit=18446744073709551696\nby=linux\nat=5\n", &r));
    check("no record: unknown system", !record_parse("limit=80\nby=beos\nat=5\n", &r));
    check("no record: nobody", !record_parse("limit=80\nat=5\n", &r));
    check("no record: half a file", !record_parse("lim", &r));
    {
        char longer[200] = "limit=80\nby=macos\nat=5\n";
        memset(longer + 23, 'a', 150);
        longer[173] = '\0';
        check("a line that is too long is skipped", record_parse(longer, &r) && r.limit == 80);
    }

    check("start: another system's record wins", start(&mac, NULL, 80, 100) == 90 && start(&lin, NULL, 80, 100) == 70);
    check("start: Windows' own record does not replace the saved value", start(&win, NULL, 80, 100) == 80);
    check("start: a record counts once", start(&mac, &mac, 80, 100) == 80);
    check("start: the same limit set again counts again", start(&mac2, &mac, 80, 100) == 90);
    check("start: after macOS now Linux", start(&lin, &mac, 90, 100) == 70);
    check("start: no record, saved value", start(NULL, &mac, 80, 100) == 80);
    check("start: nothing at all keeps what is set", start(NULL, NULL, 0, 85) == 85);
    check("start: a broken saved value is not used", start(NULL, NULL, 7, 85) == 85);

    check("share: first record", record_due(NULL, 80, false));
    check("share: a first record never says \"no limit\" by itself", !record_due(NULL, 100, false));
    check("share: unless it was asked for", record_due(NULL, 100, true));
    check("share: nothing new", !record_due(&mac, 90, true) && !record_due(&win, 75, false));
    check("share: a change", record_due(&mac, 80, false) && record_due(&mac, 100, false));
    check("share: never a wrong value", !record_due(&mac, 0, true) && !record_due(NULL, 101, true));
    check("time: now", record_time(NULL, 1000) == 1000 && record_time(&win, 1000) == 1000);
    check("time: newer than the last record even with a slow clock", record_time(&win, 400) == 401 && record_time(&win, 3) == 401);

    check("change: none", change_kind(80, 80, 0, false) == CHANGE_NONE && change_kind(100, 100, 80, true) == CHANGE_NONE);
    check("change: by another program", change_kind(90, 80, 90, false) == CHANGE_USER && change_kind(90, 80, 0, false) == CHANGE_USER);
    check("change: switched off by another program", change_kind(100, 80, 100, false) == CHANGE_USER && change_kind(100, 80, 0, false) == CHANGE_USER);
    check("change: lost by the firmware", change_kind(100, 80, 80, false) == CHANGE_LOST && change_kind(100, 80, 80, true) == CHANGE_LOST);
    check("change: gone after sleep, the driver says nothing", change_kind(100, 80, 0, true) == CHANGE_LOST);
    check("change: another value after sleep is not a loss", change_kind(90, 80, 80, true) == CHANGE_USER);

    printf("== %d passed, %d failed\n", good, bad);
    return bad != 0;
}
