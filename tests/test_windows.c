/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Checks the Windows programs from outside, in Windows (as administrator) or Wine. "make -C windows test-programs"
 * builds them with a battery made of files; then, in windows\test:
 *
 *   set TIDEMARK_TEST=C:\some\empty\folder
 *   test-windows.exe
 *
 * The real limit, the real record and an installed tidemark are not touched: these programs use their own names.
 */
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "record.h"
#include "resource.h"
#include "settings.h"
#include "tidemark.h"
#include "version.h"

static char g_dir[MAX_PATH], g_here[MAX_PATH], g_out[4096];
static int g_good, g_bad;

static void check(const char *what, bool ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    ok ? g_good++ : g_bad++;
}

static const char *file(const char *name)
{
    static char path[4][MAX_PATH];
    static int next;
    char *p = path[next++ & 3];
    snprintf(p, MAX_PATH, "%s\\%s", g_dir, name);
    return p;
}

static void put(const char *name, const char *text)
{
    FILE *f = fopen(file(name), "wb");
    if (f != NULL) {
        fputs(text, f);
        fclose(f);
    }
}

static const char *get(const char *name)
{
    static char text[1024];
    FILE *f = fopen(file(name), "rb");
    size_t n = 0;
    if (f != NULL) {
        n = fread(text, 1, sizeof(text) - 1, f);
        fclose(f);
    }
    text[n] = '\0';
    return text;
}

#define RECORD "esp\\aurora\\charge-limit.txt"

static int limit(void)
{
    return atoi(get("limit"));
}

/* "80 windows" */
static bool record_is(int l, const char *by)
{
    struct record r;
    return record_parse(get(RECORD), &r) && r.limit == l && strcmp(r.by, by) == 0;
}

static DWORD setting(const char *name)
{
    DWORD v = 0, size = sizeof(v);
    RegGetValueA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A, name, RRF_RT_REG_DWORD, NULL, &v, &size);
    return v;
}

static void set_setting(const char *name, DWORD v)
{
    RegSetKeyValueA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A, name, REG_DWORD, &v, sizeof(v));
}

static HANDLE start(const char *program, const char *args, HANDLE out)
{
    STARTUPINFOA si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi;
    char line[2 * MAX_PATH];

    if (out != NULL) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = out;
    }
    snprintf(line, sizeof(line), "\"%s\\%s\" %s", g_here, program, args);
    if (!CreateProcessA(NULL, line, NULL, NULL, out != NULL, 0, NULL, NULL, &si, &pi))
        return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static long end(HANDLE p, DWORD ms)
{
    DWORD code = 0;
    long rc = -1;

    if (p == NULL)
        return -2;
    if (WaitForSingleObject(p, ms) == WAIT_OBJECT_0 && GetExitCodeProcess(p, &code))
        rc = (long)code;
    else
        TerminateProcess(p, 99);
    CloseHandle(p);
    return rc;
}

static long run(const char *args)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE out = CreateFileA(file("out.txt"), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, 0, NULL);
    DWORD got = 0;
    long rc = end(start("tidemark.exe", args, out), 20000);

    SetFilePointer(out, 0, NULL, FILE_BEGIN);
    if (!ReadFile(out, g_out, sizeof(g_out) - 1, &got, NULL))
        got = 0;
    g_out[got] = '\0';
    CloseHandle(out);
    return rc;
}

static bool says(const char *text)
{
    return strstr(g_out, text) != NULL;
}

#define WAIT_FOR(condition) ({ int n_ = 0; while (!(condition) && n_++ < 100) Sleep(50); (condition); })

static HANDLE g_stop, g_resumed;

static HANDLE service(void)
{
    char reply[TIDEMARK_REPLY];
    HANDLE p;

    ResetEvent(g_stop);
    p = start("tidemark.exe", "service", NULL);
    WAIT_FOR(service_ask("status", reply, sizeof(reply)));
    return p;
}

static long stop(HANDLE p)
{
    SetEvent(g_stop);
    return end(p, 5000);
}

static WORD subsystem(const char *program)
{
    BYTE head[4096];
    char path[MAX_PATH];
    size_t got = 0;
    LONG at;
    FILE *f;

    snprintf(path, sizeof(path), "%s\\%s", g_here, program);
    f = fopen(path, "rb");
    if (f != NULL) {
        got = fread(head, 1, sizeof(head), f);
        fclose(f);
    }
    if (got < sizeof(IMAGE_DOS_HEADER))
        return 0;
    at = ((IMAGE_DOS_HEADER *)head)->e_lfanew;
    return at > 0 && (size_t)at + sizeof(IMAGE_NT_HEADERS64) <= got
        ? ((IMAGE_NT_HEADERS64 *)(head + at))->OptionalHeader.Subsystem : 0;
}

static void clean(void)
{
    static const char *const names[] = { "limit", "charge", "current", "ac", "no-driver", "refuses", "only-80", "disobeys",
                                         "hibernated", RECORD, "tidemark.log", "tidemark.log.old", "out.txt" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        DeleteFileA(file(names[i]));
    CreateDirectoryA(file("esp"), NULL);
    CreateDirectoryA(file("esp\\aurora"), NULL);
    RegDeleteTreeA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A);
    RegDeleteTreeA(HKEY_CURRENT_USER, "Software\\" TIDEMARK_NAME);
}

static void command_line(void)
{
    clean();
    put("limit", "100");
    check("version", run("version") == 0 && says("tidemark " TIDEMARK_VERSION));
    check("wrong numbers and words are refused", run("set 5") == 2 && run("set 101") == 2 && run("set 8x") == 2 &&
          run("set") == 2 && run("charge") == 2 && run("set 80 90") == 2 && limit() == 100);
    check("help", run("--help") == 0 && says("tidemark set 80"));
    check("status: nothing set yet", run("status") == 0 && says("Limit      none") && says("Saved      nothing yet") &&
          says("Shared     no record yet") && says("Service    not running") && says("Battery    64 %, charging, on AC"));
    check("set without the service", run("set 80") == 0 && limit() == 80 && record_is(80, "windows") && setting("Limit") == 80);
    check("status says so", run("") == 0 && says("stop at 80 %") && says("Shared     80 %, set by windows"));
    check("a bare number", run("75") == 0 && limit() == 75 && record_is(75, "windows"));
    check("off is shared", run("off") == 0 && limit() == 100 && record_is(100, "windows"));
    put("refuses", "1");
    check("a driver that refuses", run("set 80") == 1 && says("no charge limit") && limit() == 100 && setting("Limit") == 100);
    DeleteFileA(file("refuses"));
    put("no-driver", "1");
    check("no driver", run("status") == 1 && says("AppleSmcGpio driver was not found"));
    DeleteFileA(file("no-driver"));
    put(RECORD, "limit=62\nby=linux\nat=1795000000\napplied_macos=80\n");
    check("status shows the record of Linux", run("status") == 0 && says("Shared     62 %, set by linux 2026-") && says("macOS runs it as 80 %"));
    check("esp", run("esp") == 0 && says("charge-limit.txt") && says("limit=62 by=linux at=1795000000"));
}

static void self_test(void)
{
    clean();
    put("limit", "100");
    check("test: PASS, the old limit is back", run("test") == 0 && says("PASS") && says("1500 -> 0 mA") && limit() == 100);
    put("disobeys", "1");
    check("test: a battery that goes on charging is a FAIL, the old limit is back", run("test") == 1 && says("FAIL") && limit() == 100);
    DeleteFileA(file("disobeys"));
    put("ac", "0");
    check("test: on battery only the value is checked", run("test") == 0 && says("PARTIAL") && limit() == 100);
    check("test: nothing is saved or shared", setting("Limit") == 0 && GetFileAttributesA(file(RECORD)) == INVALID_FILE_ATTRIBUTES);
}

static void service_tests(void)
{
    char reply[TIDEMARK_REPLY];
    struct record r;
    HANDLE p, pipe;

    clean();
    put("limit", "100");
    p = service();
    check("first start: nothing changes, nothing is shared", WAIT_FOR(setting("Limit") == 100) && limit() == 100 &&
          GetFileAttributesA(file(RECORD)) == INVALID_FILE_ATTRIBUTES);
    check("service: stops with code 0", stop(p) == 0);

    put(RECORD, "limit=90\nby=macos\nat=4000000000\n");
    p = service();
    check("start: macOS' limit is taken", WAIT_FOR(limit() == 90) && WAIT_FOR(setting("Limit") == 90) && record_is(90, "macos"));
    check("set through the service", run("set 70") == 0 && limit() == 70 && record_is(70, "windows") && setting("Limit") == 70);
    check("the new record is newer than macOS'", record_parse(get(RECORD), &r) && r.at == 4000000001);
    check("status through the service", run("status") == 0 && says("Service    running") && says("stop at 70 %"));

    put("limit", "60");
    set_setting("DriverStored", 60);
    RegSetKeyValueA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A "\\driver", "x", REG_SZ, "1", 2);
    check("another program's change is saved and shared", WAIT_FOR(setting("Limit") == 60) && WAIT_FOR(record_is(60, "windows")));

    put("limit", "100");
    SetEvent(g_resumed);
    check("a limit lost in sleep comes back", WAIT_FOR(limit() == 60) && setting("Limit") == 60 && record_is(60, "windows"));

    check("service: a wrong command", service_ask("set 5", reply, sizeof(reply)) && reply_number(reply, "error", 0) == ERROR_INVALID_PARAMETER &&
          service_ask("format c:", reply, sizeof(reply)) && reply_number(reply, "error", 0) == ERROR_INVALID_PARAMETER && limit() == 60);
    memset(reply, 'x', 200);
    reply[200] = '\0';
    {
        char answer[TIDEMARK_REPLY];
        service_ask(reply, answer, sizeof(answer));
        check("service: a command that is too long does no harm", service_ask("status", answer, sizeof(answer)) && reply_number(answer, "limit", 0) == 60);
    }
    pipe = CreateFileA(TIDEMARK_PIPE, GENERIC_READ | FILE_WRITE_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
    check("service: a client that says nothing is dropped", pipe != INVALID_HANDLE_VALUE && run("status") == 0 && says("Service    running"));
    CloseHandle(pipe);

    put("hibernated", "1");
    check("after a hibernation the record is left alone", run("set 65") == 0 && limit() == 65 && record_is(60, "windows"));
    check("status says why", run("status") == 0 && says("hibernated"));
    stop(p);
    check("also when the service ends", record_is(60, "windows"));
    DeleteFileA(file("hibernated"));
    p = service();
    check("the next full start shares it", WAIT_FOR(record_is(65, "windows")) && limit() == 65);
    stop(p);

    put(RECORD, "limit=85\nby=linux\nat=100\n");
    p = service();
    check("start: Linux' limit is taken", WAIT_FOR(setting("Limit") == 85) && limit() == 85);
    DeleteFileA(file(RECORD));
    RemoveDirectoryA(file("esp\\aurora"));
    put("esp\\aurora", "not a folder");
    check("a record that cannot be written: the limit is set all the same", run("set 55") == 0 && limit() == 55 && setting("Limit") == 55);
    check("status says so", setting("ShareError") != 0 && run("status") == 0 && says("could not be written"));
    stop(p);
    DeleteFileA(file("esp\\aurora"));
    CreateDirectoryA(file("esp\\aurora"), NULL);
    put(RECORD, "limit=85\nby=linux\nat=100\n");
    p = service();
    check("Linux' old record does not undo it at the next start", WAIT_FOR(record_is(55, "windows")) && limit() == 55 && setting("ShareError") == 0);
    stop(p);

    put("only-80", "1");
    put("limit", "100");
    p = service();
    check("firmware that only knows 80 %", WAIT_FOR(setting("Limit") == 55 && setting("Applied") == 80) && limit() == 80);
    check("keeps the wanted value", run("set 70") == 0 && limit() == 80 && setting("Limit") == 70 && record_is(70, "windows"));
    SetEvent(g_resumed);
    Sleep(500);
    check("and does not take 80 for a change", setting("Limit") == 70 && record_is(70, "windows"));
    stop(p);
    DeleteFileA(file("only-80"));

    put("no-driver", "1");
    put("limit", "100");
    p = service();
    check("service: waits for the driver", limit() == 100 && WaitForSingleObject(p, 0) == WAIT_TIMEOUT);
    DeleteFileA(file("no-driver"));
    check("service: and starts to work when it comes", WAIT_FOR(limit() == 70));

    set_setting("DriverStored", 0);
    check("test: PASS with the service", run("test") == 0 && says("PASS") && limit() == 70);
    check("test: the service saved nothing meanwhile", setting("Limit") == 70 && record_is(70, "windows"));
    check("service: stops with code 0 at the end", stop(p) == 0);
}

static HWND tray_window(void)
{
    HWND w = NULL;
    WAIT_FOR((w = FindWindowA("TidemarkTray", NULL)) != NULL);
    return w;
}

static void tray_tests(void)
{
    DWORD_PTR r;
    HANDLE p, tray;
    HWND w;
    bool own;
    DWORD pid = 0;

    clean();
    put("limit", "80");
    check("the icon is a windowed program", subsystem("tidemark-tray.exe") == IMAGE_SUBSYSTEM_WINDOWS_GUI);
    p = service();
    tray = start("tidemark-tray.exe", "", NULL);
    w = tray_window();
    check("icon: runs, without a visible window", w != NULL && !IsWindowVisible(w));
    GetWindowThreadProcessId(w, &pid);
    FreeConsole();
    own = AttachConsole(pid) != 0;
    if (own)
        FreeConsole();
    AttachConsole(ATTACH_PARENT_PROCESS);
    check("icon: has no terminal", !own);
    check("icon: a second one ends by itself", end(start("tidemark-tray.exe", "", NULL), 5000) == 0 && FindWindowA("TidemarkTray", NULL) == w);
    check("icon: sets the limit", SendMessageTimeoutA(w, WM_COMMAND, IDM_LIMIT + 85, 0, SMTO_BLOCK, 5000, &r) && limit() == 85 &&
          record_is(85, "windows"));
    check("icon: no limit", SendMessageTimeoutA(w, WM_COMMAND, IDM_LIMIT + 100, 0, SMTO_BLOCK, 5000, &r) && limit() == 100);
    stop(p);
    check("icon: survives without the service", SendMessageTimeoutA(w, WM_COMMAND, IDM_LIMIT + 85, 0, SMTO_BLOCK, 8000, &r) && limit() == 100);
    PostMessageA(w, RegisterWindowMessageA("TaskbarCreated"), 0, 0);
    PostMessageA(w, WM_SETTINGCHANGE, 0, 0);
    check("icon: survives a new taskbar", SendMessageTimeoutA(w, WM_NULL, 0, 0, SMTO_BLOCK, 5000, &r) != 0);
    PostMessageA(w, WM_COMMAND, IDM_HIDE, 0);
    check("icon: hide ends it", end(tray, 5000) == 0);
    check("icon: and it stays away", end(start("tidemark-tray.exe", "", NULL), 5000) == 0 && FindWindowA("TidemarkTray", NULL) == NULL);
    tray = start("tidemark-tray.exe", "--show", NULL);
    check("icon: --show brings it back", tray_window() != NULL);
    check("icon: --quit", end(start("tidemark-tray.exe", "--quit", NULL), 8000) == 0 && end(tray, 0) == 0);
}

int main(void)
{
    char *slash;

    if (GetEnvironmentVariableA("TIDEMARK_TEST", g_dir, sizeof(g_dir)) == 0) {
        fprintf(stderr, "set TIDEMARK_TEST=<empty folder> first\n");
        return 2;
    }
    CreateDirectoryA(g_dir, NULL);
    GetModuleFileNameA(NULL, g_here, sizeof(g_here));
    slash = strrchr(g_here, '\\');
    if (slash != NULL)
        *slash = '\0';
    g_stop = CreateEventW(NULL, TRUE, FALSE, L"tidemark-test-stop");
    g_resumed = CreateEventW(NULL, FALSE, FALSE, L"tidemark-test-resumed");

    command_line();
    self_test();
    service_tests();
    tray_tests();
    clean();
    printf("== %d passed, %d failed\n", g_good, g_bad);
    return g_bad != 0;
}
