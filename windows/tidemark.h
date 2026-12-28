/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TIDEMARK_H
#define TIDEMARK_H

#include <windows.h>
#include <stdbool.h>

#ifdef TIDEMARK_TEST
#define TIDEMARK_NAME "tidemark-test"
#else
#define TIDEMARK_NAME "tidemark"
#endif
#define TIDEMARK_PIPE "\\\\.\\pipe\\" TIDEMARK_NAME
#define TIDEMARK_REPLY 1024

/* One command for the running service ("status", "set 80"); false with the Windows error when none answers. */
bool service_ask(const char *command, char *reply, size_t size);

/* "name=value" lines: the value of NAME, FALLBACK when it is missing. */
int reply_number(const char *reply, const char *name, int fallback);
bool reply_text(const char *reply, const char *name, char *value, size_t size);

#endif
