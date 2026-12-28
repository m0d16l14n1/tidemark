/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client side of the service's pipe, shared by tidemark.exe and tidemark-tray.exe. */
#include "tidemark.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool service_ask(const char *command, char *reply, size_t size)
{
    /* Not GENERIC_WRITE: that would include the right to create such a pipe. The service must not be able to
     * act as the caller, whoever answers there. */
    const DWORD access = GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES;
    DWORD mode = PIPE_READMODE_MESSAGE, got = 0, error = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE;

    for (int i = 0; i < 20; i++) {
        pipe = CreateFileA(TIDEMARK_PIPE, access, 0, NULL, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY)
            break;
        WaitNamedPipeA(TIDEMARK_PIPE, 500);
    }
    if (pipe == INVALID_HANDLE_VALUE)
        return false;
    if (!SetNamedPipeHandleState(pipe, &mode, NULL, NULL) ||
        !TransactNamedPipe(pipe, (void *)command, (DWORD)strlen(command), reply, (DWORD)size - 1, &got, NULL))
        error = GetLastError();
    CloseHandle(pipe);
    reply[got] = '\0';
    if (error == 0 && got == 0)
        error = ERROR_NO_DATA;
    SetLastError(error);
    return error == 0;
}

bool reply_text(const char *reply, const char *name, char *value, size_t size)
{
    size_t n = strlen(name);

    while (*reply != '\0') {
        size_t len = strcspn(reply, "\n");
        if (len > n && strncmp(reply, name, n) == 0 && reply[n] == '=') {
            len -= n + 1;
            if (len >= size)
                len = size - 1;
            memcpy(value, reply + n + 1, len);
            value[len] = '\0';
            return true;
        }
        reply += len + (reply[len] == '\n');
    }
    value[0] = '\0';
    return false;
}

int reply_number(const char *reply, const char *name, int fallback)
{
    char text[32];
    return reply_text(reply, name, text, sizeof(text)) && text[0] != '\0' ? atoi(text) : fallback;
}
