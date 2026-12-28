/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TIDEMARK_SETTINGS_H
#define TIDEMARK_SETTINGS_H

/* HKEY_LOCAL_MACHINE: Limit and Applied (Windows' own value, as set and as the firmware runs it), Seen (the last
 * record of another system that was taken over), ShareError, Esp (see esp.c). */
#ifdef TIDEMARK_TEST
#define SETTINGS_KEY_A "SOFTWARE\\tidemark-test"
#else
#define SETTINGS_KEY_A "SOFTWARE\\tidemark"
#endif
#define SETTINGS_KEY L"" SETTINGS_KEY_A

#endif
