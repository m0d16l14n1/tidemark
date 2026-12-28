/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The EFI system partition has no drive letter in Windows, but its volume is there, and the system account may
 * open files on it by the volume's device name.
 */
#include "esp.h"
#include "settings.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <winevt.h>

#define DEVICE_PREFIX L"\\\\?\\GLOBALROOT"
#define RECORD_DIR    L"\\aurora"
#define RECORD_FILE   L"\\aurora\\charge-limit.txt"
#define RECORD_TMP    L"\\aurora\\charge-limit.txt.tmp"

static DWORD g_error;

DWORD esp_error(void)
{
    return g_error;
}

/* The device or folder, without a backslash at the end. */
static bool esp_base(wchar_t *base, size_t size)
{
    wchar_t text[MAX_PATH] = L"";
    DWORD bytes = sizeof(text);
    size_t n;

#ifdef TIDEMARK_TEST
    wchar_t dir[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"TIDEMARK_TEST", dir, MAX_PATH);
    _snwprintf(base, size, L"%ls\\esp", dir);
    (void)text; (void)bytes; (void)n;
    return true;
#else
    /* Esp = "S:" or any folder: only for Macs where Windows starts from another EFI system partition than
     * the other systems. */
    if (RegGetValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, L"Esp", RRF_RT_REG_SZ, NULL, text, &bytes) == 0 &&
        text[0] != L'\0') {
        _snwprintf(base, size, L"%ls", text);
    } else {
        bytes = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemPartition", RRF_RT_REG_SZ, NULL, text,
                         &bytes) != 0 || wcsncmp(text, L"\\Device\\", 8) != 0)
            return false;
        _snwprintf(base, size, DEVICE_PREFIX L"%ls", text);
    }
    base[size - 1] = L'\0';
    n = wcslen(base);
    while (n > 0 && base[n - 1] == L'\\')
        base[--n] = L'\0';
    return n > 0;
#endif
}

static bool esp_file(wchar_t *path, size_t size, const wchar_t *name)
{
    wchar_t base[MAX_PATH];

    if (!esp_base(base, MAX_PATH))
        return false;
    _snwprintf(path, size, L"%ls%ls", base, name);
    path[size - 1] = L'\0';
    return true;
}

const wchar_t *esp_path(void)
{
    static wchar_t path[2 * MAX_PATH];

    if (!esp_file(path, 2 * MAX_PATH, RECORD_FILE))
        path[0] = L'\0';
    return path;
}

/*
 * Windows remembers the partition's allocation table and folders in memory, and hibernation (also "fast
 * startup") keeps that memory. When another system ran in between, the files on the partition have changed:
 * Windows would read old data, and write into space that belongs to somebody else's file by now. Windows
 * cannot drop its memory of the volume, because its own boot settings live there. So after a hibernation
 * tidemark does not touch the partition until the next full start.
 */
static bool hibernated_since_start(void)
{
#ifdef TIDEMARK_TEST
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\hibernated", getenv("TIDEMARK_TEST"));
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    /* Kernel-Power 42 = "entering sleep" (5 = hibernate, 6 = a shutdown that hibernates), Kernel-Boot 27 = how
     * the last start was done (0 = full). The tick count goes on through both. */
    static const wchar_t *const kinds[] = {
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=42 and "
        L"TimeCreated[timediff(@SystemTime) <= %llu]] and "
        L"EventData[Data[@Name='TargetState']=5 or Data[@Name='TargetState']=6]]",
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Boot'] and EventID=27 and "
        L"TimeCreated[timediff(@SystemTime) <= %llu]] and EventData[Data[@Name='BootType']!=0]]",
    };
    bool any = false;

    for (int i = 0; i < 2 && !any; i++) {
        wchar_t query[512];
        EVT_HANDLE found, event = NULL;
        DWORD got = 0;

        _snwprintf(query, 512, kinds[i], GetTickCount64());
        query[511] = L'\0';
        found = EvtQuery(NULL, L"System", query, EvtQueryChannelPath | EvtQueryReverseDirection);
        if (found == NULL)
            return true; /* cannot tell */
        any = EvtNext(found, 1, &event, 5000, 0, &got) || GetLastError() != ERROR_NO_MORE_ITEMS;
        if (event != NULL)
            EvtClose(event);
        EvtClose(found);
    }
    return any;
#endif
}

static DWORD read_file(const wchar_t *path, char *text, DWORD size)
{
    /* Past Windows' cache, so that what is read back after writing really comes from the disk. Reads of whole
     * pages into page-aligned memory suit every sector size. */
    static const DWORD page = 16384;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    DWORD got = 0, error = 0;
    char *buf;

    if (f == INVALID_HANDLE_VALUE)
        return GetLastError();
    buf = VirtualAlloc(NULL, page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (buf == NULL || !ReadFile(f, buf, page, &got, NULL))
        error = GetLastError();
    CloseHandle(f);
    if (got > size - 1)
        got = size - 1;
    if (buf != NULL) {
        memcpy(text, buf, got);
        VirtualFree(buf, 0, MEM_RELEASE);
    }
    text[got] = '\0';
    return error;
}

enum esp_state esp_read(struct record *r)
{
    wchar_t path[2 * MAX_PATH];
    char text[512];

    memset(r, 0, sizeof(*r));
    g_error = 0;
    if (!esp_file(path, 2 * MAX_PATH, RECORD_FILE))
        return ESP_NONE;
    if (hibernated_since_start())
        return ESP_HIBERNATED;
    g_error = read_file(path, text, sizeof(text));
    if (g_error == ERROR_FILE_NOT_FOUND || g_error == ERROR_PATH_NOT_FOUND) {
        /* The folder may be missing, but not the partition. */
        wchar_t root[2 * MAX_PATH];
        if (!esp_file(root, 2 * MAX_PATH, L"\\") || GetFileAttributesW(root) == INVALID_FILE_ATTRIBUTES)
            return ESP_ERROR;
        g_error = 0;
        return ESP_EMPTY;
    }
    if (g_error != 0)
        return ESP_ERROR;
    return record_parse(text, r) ? ESP_RECORD : ESP_EMPTY;
}

/* Ask the volume to put everything on the disk, not only this file: the folder entry matters as well. */
static DWORD flush_volume(void)
{
#ifdef TIDEMARK_TEST
    return 0;
#else
    wchar_t base[MAX_PATH], volume[MAX_PATH + 8];
    HANDLE v;
    DWORD error = 0;

    if (!esp_base(base, MAX_PATH))
        return ERROR_PATH_NOT_FOUND;
    if (wcsncmp(base, DEVICE_PREFIX, wcslen(DEVICE_PREFIX)) == 0)
        _snwprintf(volume, MAX_PATH + 8, L"%ls", base);
    else if (wcslen(base) == 2 && base[1] == L':')
        _snwprintf(volume, MAX_PATH + 8, L"\\\\.\\%ls", base);
    else
        return 0; /* a folder of the user's choice */
    volume[MAX_PATH + 7] = L'\0';
    v = CreateFileW(volume, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                    0, NULL);
    if (v == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!FlushFileBuffers(v))
        error = GetLastError();
    CloseHandle(v);
    return error;
#endif
}

DWORD esp_write(int limit, long long at)
{
    wchar_t dir[2 * MAX_PATH], path[2 * MAX_PATH], tmp[2 * MAX_PATH];
    char text[96], back[512];
    int n = snprintf(text, sizeof(text), "limit=%d\nby=windows\nat=%lld\n", limit, at);
    DWORD got = 0;
    HANDLE f;

    g_error = 0;
    if (!esp_file(dir, 2 * MAX_PATH, RECORD_DIR) || !esp_file(path, 2 * MAX_PATH, RECORD_FILE) ||
        !esp_file(tmp, 2 * MAX_PATH, RECORD_TMP))
        return g_error = ERROR_PATH_NOT_FOUND;
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return g_error = GetLastError();
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return g_error = GetLastError();
    if (!WriteFile(f, text, (DWORD)n, &got, NULL) || !FlushFileBuffers(f))
        g_error = GetLastError();
    else if (got != (DWORD)n)
        g_error = ERROR_WRITE_FAULT;
    CloseHandle(f);
    if (g_error == 0 && !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        g_error = GetLastError();
    if (g_error == 0)
        g_error = flush_volume();
    if (g_error == 0)
        g_error = read_file(path, back, sizeof(back));
    if (g_error == 0 && strcmp(back, text) != 0)
        g_error = ERROR_WRITE_PROTECT; /* taken without an error, but not kept */
    if (g_error != 0)
        DeleteFileW(tmp);
    return g_error;
}
