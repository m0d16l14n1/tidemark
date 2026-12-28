/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The battery charge limit through Glass' AppleSmcGpio driver. */
#ifndef TIDEMARK_SMC_H
#define TIDEMARK_SMC_H

#include <windows.h>
#include <stdbool.h>

struct smc {
    HANDLE h;
};

struct battery {
    int limit;      /* 10..100, 100 = no limit */
    int charge;     /* percent, -1 = unknown */
    int current_ma; /* above 0 = charging */
    bool current_known;
    bool on_ac;
};

/* All return a Windows error code, 0 = done. The driver is only held open for the moment of a call, so that it
 * can be updated while tidemark runs. */
DWORD smc_open(struct smc *s);
void smc_close(struct smc *s);
DWORD smc_read(struct smc *s, struct battery *b);
/* *applied: what the firmware runs now. Older firmware only knows 80 % and no limit. */
DWORD smc_set_limit(struct smc *s, int limit, int *applied);

#endif
