/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smc.h"

#include <initguid.h>
#include <setupapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "record.h"

#ifdef TIDEMARK_TEST
/* The test build has a battery made of files: %TIDEMARK_TEST%\limit, charge, current, ac; no-driver = no driver. */
static int test_number(const char *name, int missing)
{
    char path[MAX_PATH], text[32] = "";
    FILE *f;

    snprintf(path, sizeof(path), "%s\\%s", getenv("TIDEMARK_TEST"), name);
    f = fopen(path, "r");
    if (f == NULL)
        return missing;
    if (fgets(text, sizeof(text), f) == NULL)
        text[0] = '\0';
    fclose(f);
    return atoi(text);
}

DWORD smc_open(struct smc *s)
{
    s->h = NULL;
    return test_number("no-driver", 0) ? ERROR_FILE_NOT_FOUND : 0;
}

void smc_close(struct smc *s)
{
    (void)s;
}

DWORD smc_read(struct smc *s, struct battery *b)
{
    (void)s;
    b->limit = test_number("limit", NO_LIMIT);
    b->charge = test_number("charge", 64);
    b->current_ma = test_number("current", 1500);
    /* A battery that obeys: no current at or above the limit. */
    if (b->charge >= b->limit && !test_number("disobeys", 0))
        b->current_ma = 0;
    b->current_known = true;
    b->on_ac = test_number("ac", 1) != 0;
    return 0;
}

DWORD smc_set_limit(struct smc *s, int limit, int *applied)
{
    char path[MAX_PATH], text[16];
    DWORD got;
    HANDLE f;

    (void)s;
    if (test_number("refuses", 0))
        return ERROR_NOT_SUPPORTED;
    if (test_number("only-80", 0) && limit != NO_LIMIT)
        limit = 80;
    snprintf(path, sizeof(path), "%s\\limit", getenv("TIDEMARK_TEST"));
    f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return GetLastError();
    WriteFile(f, text, (DWORD)snprintf(text, sizeof(text), "%d\n", limit), &got, NULL);
    CloseHandle(f);
    *applied = limit;
    return 0;
}

#else

/* AppleSmcGpioIoctl.h, version 3 */
DEFINE_GUID(kSmcGuid, 0x7f3ea6f2, 0x96a4, 0x4c0f, 0xb6, 0xa8, 0x2a, 0x8a, 0x55, 0xe0, 0xbe, 0x26);
#define IOCTL_SMC 0x480008u
#define FN_READ_KEY 2u
#define FN_SET_CHARGE_LIMIT 7u

struct diag_in {
    uint32_t version, function;
    char key[4];
    uint32_t size, fan, rpm;
};
struct diag_out {
    uint32_t session_up, crashed;
    uint64_t shmem;
    uint32_t notifications, last_result;
    uint64_t connected;
    uint32_t size;
    uint8_t data[32];
    uint32_t key_size;
    char key_type[4];
    uint32_t key_flags;
};

DWORD smc_open(struct smc *s)
{
    SP_DEVICE_INTERFACE_DATA itf = { .cbSize = sizeof(itf) };
    union {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W d;
        BYTE raw[1024];
    } detail;
    DWORD error;
    HDEVINFO set = SetupDiGetClassDevsW(&kSmcGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);

    s->h = INVALID_HANDLE_VALUE;
    if (set == INVALID_HANDLE_VALUE)
        return GetLastError();
    detail.d.cbSize = sizeof(detail.d);
    if (SetupDiEnumDeviceInterfaces(set, NULL, &kSmcGuid, 0, &itf) &&
        SetupDiGetDeviceInterfaceDetailW(set, &itf, &detail.d, sizeof(detail), NULL, NULL))
        s->h = CreateFileW(detail.d.DevicePath, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    error = s->h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    SetupDiDestroyDeviceInfoList(set);
    /* No such device at all */
    return error == ERROR_NO_MORE_ITEMS ? ERROR_FILE_NOT_FOUND : error;
}

void smc_close(struct smc *s)
{
    if (s->h != INVALID_HANDLE_VALUE)
        CloseHandle(s->h);
    s->h = INVALID_HANDLE_VALUE;
}

static DWORD call(struct smc *s, uint32_t function, const char *key, uint32_t size, struct diag_out *out)
{
    struct diag_in in = { .version = 3u, .function = function, .size = size };
    DWORD got = 0;

    if (key != NULL)
        memcpy(in.key, key, 4);
    memset(out, 0, sizeof(*out));
    if (!DeviceIoControl(s->h, IOCTL_SMC, &in, sizeof(in), out, sizeof(*out), &got, NULL))
        return GetLastError();
    return got >= sizeof(*out) ? 0 : ERROR_INVALID_DATA;
}

/* A little-endian key of up to four bytes; -1 when the firmware has none. */
static long long read_key(struct smc *s, const char *key, uint32_t size)
{
    struct diag_out out;
    uint32_t v = 0;

    if (call(s, FN_READ_KEY, key, size, &out) != 0 || out.size != size)
        return -1;
    memcpy(&v, out.data, size);
    return v;
}

DWORD smc_read(struct smc *s, struct battery *b)
{
    /* CHWA is one switch (80 % or none), CHLS holds the percent in its low byte. A Mac has one of them. */
    long long chwa = read_key(s, "CHWA", 1), chls = chwa < 0 ? read_key(s, "CHLS", 2) : -1;
    long long charge = read_key(s, "BUIC", 1), ma = read_key(s, "B0AC", 2);
    SYSTEM_POWER_STATUS ps;

    if (chwa < 0 && chls < 0)
        return ERROR_NOT_SUPPORTED;
    b->limit = NO_LIMIT;
    if (chwa > 0)
        b->limit = 80;
    else if (chls >= 0 && limit_valid(chls & 0xff))
        b->limit = (int)(chls & 0xff);
    b->charge = charge >= 0 && charge <= 100 ? (int)charge : -1;
    b->current_known = ma >= 0;
    b->current_ma = ma >= 0 ? (int)(int16_t)ma : 0;
    b->on_ac = GetSystemPowerStatus(&ps) && ps.ACLineStatus == 1;
    return 0;
}

DWORD smc_set_limit(struct smc *s, int limit, int *applied)
{
    struct diag_out out;
    uint32_t v = 0;
    DWORD error = call(s, FN_SET_CHARGE_LIMIT, NULL, (uint32_t)limit, &out);

    if (error != 0)
        return error;
    memcpy(&v, out.data, sizeof(v));
    *applied = (int)v;
    return limit_valid(*applied) ? 0 : ERROR_INVALID_DATA;
}
#endif
