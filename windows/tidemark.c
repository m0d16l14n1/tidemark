/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * tidemark for Windows on Apple silicon Macs (Glass drivers): one battery charge limit for macOS, Linux and
 * Windows. The same record on the EFI system partition as in the other two systems:
 *   <ESP>\aurora\charge-limit.txt   limit=<10-100, 100 = no limit>  by=<linux|macos|windows>  at=<unix time>
 *
 * This program is the command line and, as "tidemark service", the service that does the work: it applies the
 * right limit when Windows starts, and saves and shares every change made in Windows. The icon next to the
 * clock is tidemark-tray.exe. Nothing here opens a window.
 */
#include <windows.h>
#include <sddl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp.h"
#include "record.h"
#include "settings.h"
#include "smc.h"
#include "tidemark.h"
#include "version.h"

#define DRIVER_KEY L"SYSTEM\\CurrentControlSet\\Services\\AppleSmcGpio\\Parameters"
#ifdef TIDEMARK_TEST
#define RESUME_WAIT 100
#else
#define RESUME_WAIT 3000
#endif
#define TEST_EVENT L"Global\\" TIDEMARK_NAME "-selftest"

static bool g_service; /* running as the service: messages go to the log */

/* ------------------------------------------------------------------------------------------------ messages */

/* The log lies next to the program: in "Program Files" only administrators can put a link in its place. */
static bool log_path(char *path, size_t size, const char *name)
{
#ifdef TIDEMARK_TEST
    snprintf(path, size, "%s\\%s", getenv("TIDEMARK_TEST"), name);
    return true;
#else
    char *slash;
    DWORD n = GetModuleFileNameA(NULL, path, (DWORD)size);

    if (n == 0 || n >= size || (slash = strrchr(path, '\\')) == NULL ||
        (size_t)(slash - path) + strlen(name) + 2 > size)
        return false;
    strcpy(slash + 1, name);
    return true;
#endif
}

static void say(const char *fmt, ...)
{
    char text[512], path[2 * MAX_PATH], old[2 * MAX_PATH];
    SYSTEMTIME t;
    va_list ap;
    FILE *f;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (!g_service) {
        printf("tidemark: %s\n", text);
        fflush(stdout);
        return;
    }
    if (!log_path(path, sizeof(path), "tidemark.log"))
        return;
    f = fopen(path, "a");
    if (f == NULL)
        return;
    GetLocalTime(&t);
    fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, text);
    fseek(f, 0, SEEK_END);
    if (ftell(f) > 65536) {
        fclose(f);
        log_path(old, sizeof(old), "tidemark.log.old");
        MoveFileExA(path, old, MOVEFILE_REPLACE_EXISTING);
        return;
    }
    fclose(f);
}

static const char *error_text(DWORD error)
{
    static char text[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error,
                             MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text, sizeof(text) - 16, NULL);

    if (n == 0)
        n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, text,
                           sizeof(text) - 16, NULL);
    while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == '.' || text[n - 1] == ' '))
        n--;
    snprintf(text + n, sizeof(text) - n, "%serror %lu", n > 0 ? ", " : "", error);
    return text;
}

static const char *limit_text(int limit)
{
    static char text[2][24];
    static int next;
    char *t = text[next ^= 1];

    if (limit == NO_LIMIT)
        strcpy(t, "no limit");
    else
        snprintf(t, sizeof(text[0]), "%d %%", limit);
    return t;
}

/* --------------------------------------------------------------------------------------------- saved values */

static DWORD setting(const wchar_t *name, DWORD missing)
{
    DWORD v = 0, size = sizeof(v);
    return RegGetValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, name, RRF_RT_REG_DWORD, NULL, &v, &size) == 0 ? v : missing;
}

static DWORD save_setting(const wchar_t *name, DWORD v)
{
    return (DWORD)RegSetKeyValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, name, REG_DWORD, &v, sizeof(v));
}

/* The last record of another system that was taken over. */
static bool seen_record(struct record *r)
{
    char text[128];
    DWORD size = sizeof(text);
    return RegGetValueA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A, "Seen", RRF_RT_REG_SZ, NULL, text, &size) == 0 && record_parse(text, r);
}

static void save_seen(const struct record *r)
{
    char text[128];
    int n = snprintf(text, sizeof(text), "limit=%d\nby=%s\nat=%lld\n", r->limit, r->by, r->at);
    RegSetKeyValueA(HKEY_LOCAL_MACHINE, SETTINGS_KEY_A, "Seen", REG_SZ, text, (DWORD)n + 1);
}

/* What the driver remembers from the last time any program set a limit; 0 = it does not say. */
static int driver_stored(void)
{
#ifndef TIDEMARK_TEST
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, DRIVER_KEY, L"ChargeLimitPercent", RRF_RT_REG_DWORD, NULL, &v, &size) == 0 &&
        limit_valid(v))
        return (int)v;
    return 0;
#else
    return (int)setting(L"DriverStored", 0);
#endif
}

/* While "tidemark test" plays with the limit nothing may be saved or shared. The event goes away with the
 * program that made it, however that ends. */
static bool test_running(void)
{
    HANDLE e = OpenEventW(SYNCHRONIZE, FALSE, TEST_EVENT);
    if (e == NULL)
        return GetLastError() == ERROR_ACCESS_DENIED;
    CloseHandle(e);
    return true;
}

/* ------------------------------------------------------------------------------------------------- the work */

static DWORD apply(int limit, int *applied)
{
    struct smc s;
    struct battery b;
    DWORD error = smc_open(&s);

    if (error == 0) {
        error = smc_set_limit(&s, limit, applied);
        if (error == 0)
            error = smc_read(&s, &b);
        if (error == 0 && b.limit != *applied)
            error = ERROR_INVALID_DATA;
        smc_close(&s);
    }
    if (error != 0)
        say("could not set %s: %s", limit_text(limit), error_text(error));
    else if (*applied != limit)
        say("this Mac's firmware runs %s as %s", limit_text(limit), limit_text(*applied));
    return error;
}

static DWORD read_battery(struct battery *b)
{
    struct smc s;
    DWORD error = smc_open(&s);

    if (error == 0) {
        error = smc_read(&s, b);
        smc_close(&s);
    }
    return error;
}

static void share(int limit, bool asked)
{
    struct record rec;
    enum esp_state state = esp_read(&rec);
    const struct record *old = state == ESP_RECORD ? &rec : NULL;
    DWORD error;

    switch (state) {
    case ESP_NONE:
        say("no EFI system partition found: the limit is kept in Windows only");
        return;
    case ESP_HIBERNATED:
        say("Windows was hibernated: %s is shared at the next full start", limit_text(limit));
        return;
    case ESP_ERROR:
        say("cannot read the EFI system partition: %s", error_text(esp_error()));
        return;
    default:
        break;
    }
    if (!record_due(old, limit, asked)) {
        if (old != NULL)
            save_setting(L"ShareError", 0);
        return;
    }
    error = esp_write(limit, record_time(old, (long long)time(NULL)));
    save_setting(L"ShareError", error);
    if (error != 0)
        say("could not write the shared record: %s", error_text(error));
    else
        say("shared with macOS and Linux: %s", limit_text(limit));
}

static void keep(int limit, int applied)
{
    save_setting(L"Limit", (DWORD)limit);
    save_setting(L"Applied", (DWORD)applied);
}

static DWORD set_limit(int limit)
{
    int applied = limit;
    DWORD error = apply(limit, &applied);

    if (error != 0)
        return error;
    keep(limit, applied);
    say("limit %s, set in Windows", limit_text(limit));
    share(limit, true);
    return 0;
}

/* When Windows has started: the last change wins, whichever system it was made in. */
static DWORD at_start(void)
{
    struct record rec, seen;
    struct battery b;
    enum esp_state state;
    const char *why;
    int limit, applied;
    DWORD error = read_battery(&b);

    if (error != 0)
        return error;
    state = esp_read(&rec);
    if (state == ESP_ERROR)
        say("cannot read the EFI system partition: %s", error_text(esp_error()));
    limit = limit_at_start(state == ESP_RECORD ? &rec : NULL, seen_record(&seen) ? &seen : NULL,
                           (int)setting(L"Limit", 0), b.limit, &why);
    applied = limit;
    /* A firmware that only knows 80 % keeps saying 80 for 70: that is no difference. */
    if (b.limit != limit && !(limit == (int)setting(L"Limit", 0) && b.limit == (int)setting(L"Applied", 0))) {
        error = apply(limit, &applied);
        if (error != 0)
            return error;
        say("limit %s -> %s (%s)", limit_text(b.limit), limit_text(limit), why);
    } else {
        applied = b.limit;
        say("limit %s (%s)", limit_text(limit), why);
    }
    keep(limit, applied);
    if (state == ESP_RECORD && strcmp(rec.by, "windows") != 0)
        save_seen(&rec);
    share(limit, false);
    return 0;
}

/* Has another program (or the firmware) changed the limit? */
static void look(bool resumed)
{
    struct battery b;
    int limit = (int)setting(L"Limit", 0), applied = (int)setting(L"Applied", 0);

    if (test_running() || read_battery(&b) != 0)
        return;
    switch (change_kind(b.limit, applied, driver_stored(), resumed)) {
    case CHANGE_NONE:
        return;
    case CHANGE_LOST:
        if (apply(limit, &applied) == 0)
            say("the firmware had lost the limit: %s again", limit_text(limit));
        return;
    case CHANGE_USER:
        keep(b.limit, b.limit);
        say("limit %s, set by another program", limit_text(b.limit));
        share(b.limit, false);
        return;
    }
}

static void status(char *text, size_t size)
{
    struct battery b;
    struct record rec;
    enum esp_state state = esp_read(&rec);
    DWORD error = read_battery(&b);
    int n = snprintf(text, size, "version=%s\n", TIDEMARK_VERSION);

    if (error != 0)
        n += snprintf(text + n, size - n, "driver=%lu\n", error);
    else
        n += snprintf(text + n, size - n, "driver=0\nlimit=%d\ncharge=%d\nac=%d\n", b.limit, b.charge, b.on_ac);
    if (error == 0 && b.current_known)
        n += snprintf(text + n, size - n, "current=%d\n", b.current_ma);
    n += snprintf(text + n, size - n, "saved=%lu\nesp=%d\nesp_error=%lu\nshare_error=%lu\n", setting(L"Limit", 0),
                  (int)state, esp_error(), setting(L"ShareError", 0));
    if (state == ESP_RECORD)
        snprintf(text + n, size - n, "shared=%d\nby=%s\nat=%lld\napplied_macos=%d\n", rec.limit, rec.by, rec.at,
                 rec.applied_macos);
}

/* ------------------------------------------------------------------------------------------------- service */

static SERVICE_STATUS_HANDLE g_status;
static HANDLE g_stop, g_resumed;

static void report(DWORD state, DWORD exit_code)
{
    SERVICE_STATUS s = {
        .dwServiceType = SERVICE_WIN32_OWN_PROCESS,
        .dwCurrentState = state,
        .dwControlsAccepted = state == SERVICE_RUNNING
            ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_POWEREVENT : 0,
        .dwWin32ExitCode = exit_code,
        .dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 10000 : 0,
    };
    if (g_status != NULL)
        SetServiceStatus(g_status, &s);
}

static DWORD WINAPI on_control(DWORD control, DWORD type, void *data, void *context)
{
    (void)data;
    (void)context;
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_PRESHUTDOWN:
        report(SERVICE_STOP_PENDING, 0);
        SetEvent(g_stop);
        return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (type == PBT_APMRESUMEAUTOMATIC)
            SetEvent(g_resumed);
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

/* Everybody at this Mac may ask and set the limit, as in macOS and in KDE's settings; nobody from the network. */
static HANDLE make_pipe(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE pipe;

    /* 0x12019b: read, write, wait; not "create another instance". */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
            "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12019b;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    pipe = CreateNamedPipeA(TIDEMARK_PIPE, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                            TIDEMARK_REPLY, 256, 0, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    return pipe;
}

/* Ends a started read or write; a client that hangs is dropped after two seconds. */
static bool finish(HANDLE pipe, OVERLAPPED *o, BOOL done, DWORD *got)
{
    if (!done && GetLastError() == ERROR_IO_PENDING && WaitForSingleObject(o->hEvent, 2000) != WAIT_OBJECT_0)
        CancelIo(pipe);
    else if (!done && GetLastError() != ERROR_IO_PENDING)
        return false;
    return GetOverlappedResult(pipe, o, got, TRUE) != 0;
}

static void serve(HANDLE pipe, HANDLE event)
{
    OVERLAPPED o = { .hEvent = event };
    char command[64], reply[TIDEMARK_REPLY];
    DWORD got = 0;

    if (finish(pipe, &o, ReadFile(pipe, command, sizeof(command) - 1, NULL, &o), &got)) {
        command[got] = '\0';
        if (strcmp(command, "status") == 0) {
            status(reply, sizeof(reply));
        } else if (strncmp(command, "set ", 4) == 0 && limit_valid(digits(command + 4))) {
            DWORD error = test_running() ? ERROR_BUSY : set_limit((int)digits(command + 4));
            int n = snprintf(reply, sizeof(reply), "error=%lu\n", error);
            status(reply + n, sizeof(reply) - n);
        } else {
            snprintf(reply, sizeof(reply), "error=%lu\n", (DWORD)ERROR_INVALID_PARAMETER);
        }
        memset(&o, 0, sizeof(o));
        o.hEvent = event;
        if (finish(pipe, &o, WriteFile(pipe, reply, (DWORD)strlen(reply), NULL, &o), &got)) {
            /* Wait for the client to close its end: disconnecting drops what it has not read yet. */
            memset(&o, 0, sizeof(o));
            o.hEvent = event;
            finish(pipe, &o, ReadFile(pipe, command, sizeof(command), NULL, &o), &got);
        }
    }
    DisconnectNamedPipe(pipe);
}

static void service_work(void)
{
    HANDLE client = CreateEventW(NULL, TRUE, FALSE, NULL), io = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE changed = CreateEventW(NULL, FALSE, FALSE, NULL), pipe = make_pipe();
    HKEY driver = NULL;
    OVERLAPPED o;
    int tries = 0;
    bool connecting = false, started = false;

    if (pipe == INVALID_HANDLE_VALUE)
        say("the pipe for the icon and the command line cannot be made: %s", error_text(GetLastError()));

    for (;;) {
        HANDLE wait[4] = { g_stop, g_resumed, changed, client };
        DWORD n = 3, w;

        /* The driver may load after the service: every second for a minute, then every minute. */
        if (!started) {
            DWORD error = at_start();
            started = error == 0;
            if (!started && ++tries == 60)
                say("the charge limit cannot be read: %s (is Glass' AppleSmcGpio driver running?)", error_text(error));
        }
        /* No timer: the driver writes down each limit that a program sets, and that wakes the service. */
        if (started && driver == NULL) {
#ifdef TIDEMARK_TEST
            RegCreateKeyExW(HKEY_LOCAL_MACHINE, SETTINGS_KEY L"\\driver", 0, NULL, 0, KEY_NOTIFY, NULL, &driver, NULL);
#else
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVER_KEY, 0, KEY_NOTIFY, &driver);
#endif
            if (driver != NULL)
                RegNotifyChangeKeyValue(driver, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed, TRUE);
        }

        if (pipe != INVALID_HANDLE_VALUE) {
            if (!connecting) {
                memset(&o, 0, sizeof(o));
                o.hEvent = client;
                ResetEvent(client);
                if (!ConnectNamedPipe(pipe, &o)) {
                    if (GetLastError() == ERROR_PIPE_CONNECTED)
                        SetEvent(client);
                    else if (GetLastError() != ERROR_IO_PENDING) {
                        DisconnectNamedPipe(pipe);
                        Sleep(100);
                        continue;
                    }
                }
                connecting = true;
            }
            n = 4;
        }
        w = WaitForMultipleObjects(n, wait, FALSE, started ? INFINITE : tries < 60 ? 1000 : 60000);
        if (w == WAIT_TIMEOUT)
            continue;
        if (w == WAIT_OBJECT_0 || w >= WAIT_OBJECT_0 + n)
            break;
        switch (w - WAIT_OBJECT_0) {
        case 1:
            /* The driver puts a lost limit back itself: give it the time. */
            if (WaitForSingleObject(g_stop, RESUME_WAIT) != WAIT_OBJECT_0)
                look(true);
            break;
        case 2:
            RegNotifyChangeKeyValue(driver, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed, TRUE);
            look(false);
            break;
        case 3:
            connecting = false;
            serve(pipe, io);
            break;
        }
    }

    if (connecting)
        CancelIo(pipe);
    look(false);
    if (limit_valid(setting(L"Limit", 0)) && !test_running())
        share((int)setting(L"Limit", 0), false);
    if (pipe != INVALID_HANDLE_VALUE)
        CloseHandle(pipe);
    if (driver != NULL)
        RegCloseKey(driver);
    CloseHandle(client);
    CloseHandle(io);
    CloseHandle(changed);
}

static void WINAPI service_main(DWORD argc, wchar_t **argv)
{
    (void)argc;
    (void)argv;
    g_status = RegisterServiceCtrlHandlerExW(L"" TIDEMARK_NAME, on_control, NULL);
    report(SERVICE_RUNNING, 0);
    service_work();
    report(SERVICE_STOPPED, 0);
}

static int run_service(void)
{
    SERVICE_TABLE_ENTRYW table[] = { { L"" TIDEMARK_NAME, service_main }, { NULL, NULL } };

    g_service = true;
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_resumed = CreateEventW(NULL, FALSE, FALSE, NULL);
#ifdef TIDEMARK_TEST
    /* The test starts it as a normal program and uses these events in place of the service manager. */
    g_stop = CreateEventW(NULL, TRUE, FALSE, L"tidemark-test-stop");
    g_resumed = CreateEventW(NULL, FALSE, FALSE, L"tidemark-test-resumed");
    (void)table;
    service_work();
    return 0;
#else
    if (StartServiceCtrlDispatcherW(table))
        return 0;
    fprintf(stderr, "tidemark: \"service\" is for the Windows service manager (error %lu)\n", GetLastError());
    return 1;
#endif
}

/* -------------------------------------------------------------------------------------------- command line */

static void explain(DWORD error)
{
    if (error == ERROR_ACCESS_DENIED)
        fprintf(stderr, "tidemark: access denied. Start the tidemark service, or use a terminal \"as administrator\".\n");
    else if (error == ERROR_FILE_NOT_FOUND)
        fprintf(stderr, "tidemark: Glass' AppleSmcGpio driver was not found.\n");
    else if (error == ERROR_NOT_SUPPORTED)
        fprintf(stderr, "tidemark: this Mac's firmware or driver has no charge limit.\n");
    else
        fprintf(stderr, "tidemark: %s\n", error_text(error));
}

static int command_status(void)
{
    static const char *const esp[] = { "", "no record yet", "not read, Windows was hibernated: from the next full start on",
                                       "no EFI system partition found" };
    char text[TIDEMARK_REPLY], by[16] = "", at[32] = "", when[32] = "";
    bool service = service_ask("status", text, sizeof(text));
    int limit, charge, state;
    DWORD error;

    if (!service)
        status(text, sizeof(text));
    error = (DWORD)reply_number(text, "driver", 0);
    if (error != 0) {
        explain(error);
    } else {
        int ma = reply_number(text, "current", 0);
        limit = reply_number(text, "limit", NO_LIMIT);
        charge = reply_number(text, "charge", -1);
        printf("Battery    ");
        if (charge >= 0)
            printf("%d %%, ", charge);
        printf("%s, %s\n", ma > 50 ? "charging" : ma < -50 ? "discharging" : "not charging",
               reply_number(text, "ac", 0) ? "on AC" : "on battery");
        if (limit == NO_LIMIT)
            printf("Limit      none (charges to 100 %%)\n");
        else
            printf("Limit      stop at %d %%\n", limit);
    }
    limit = reply_number(text, "saved", 0);
    if (limit != 0)
        printf("Saved      %d %%  (applied when Windows starts)\n", limit);
    else
        printf("Saved      nothing yet\n");
    state = reply_number(text, "esp", ESP_NONE);
    if (state == ESP_RECORD) {
        int mac = reply_number(text, "applied_macos", 0);
        time_t t;

        reply_text(text, "by", by, sizeof(by));
        reply_text(text, "at", at, sizeof(at));
        t = (time_t)atoll(at);
        if (t > 0 && localtime(&t) != NULL)
            strftime(when, sizeof(when), " %Y-%m-%d %H:%M", localtime(&t));
        printf("Shared     %d %%, set by %s%s", reply_number(text, "shared", 0), by, when);
        if (mac != 0)
            printf(", macOS runs it as %d %%", mac);
        printf("\n");
    } else if (state == ESP_ERROR && reply_number(text, "esp_error", 0) == ERROR_ACCESS_DENIED) {
        printf("Shared     (only the service or an administrator can read it)\n");
    } else if (state == ESP_ERROR) {
        printf("Shared     cannot be read: %s\n", error_text((DWORD)reply_number(text, "esp_error", 0)));
    } else {
        printf("Shared     %s\n", esp[state]);
    }
    if (reply_number(text, "share_error", 0) != 0)
        printf("           The last change could not be written: %s\n",
               error_text((DWORD)reply_number(text, "share_error", 0)));
    printf("Service    %s\n", service ? "running" : "not running");
    return error != 0;
}

static int command_set(const char *value)
{
    long long limit = digits(value);
    char text[TIDEMARK_REPLY], command[16];
    DWORD error;

    if (!limit_valid(limit)) {
        fprintf(stderr, "tidemark: the limit is 10-100 (100 = no limit)\n");
        return 2;
    }
    snprintf(command, sizeof(command), "set %d", (int)limit);
    if (service_ask(command, text, sizeof(text)))
        error = (DWORD)reply_number(text, "error", 0);
    else if (GetLastError() == ERROR_FILE_NOT_FOUND) /* no service: do it here */
        error = set_limit((int)limit);
    else
        error = GetLastError();
    if (error == ERROR_BUSY) {
        fprintf(stderr, "tidemark: \"tidemark test\" is running\n");
        return 1;
    }
    if (error != 0) {
        explain(error);
        return 1;
    }
    if (limit == NO_LIMIT)
        printf("tidemark: no limit: charges to 100 %%\n");
    else
        printf("tidemark: stops charging at %d %%\n", (int)limit);
    return 0;
}

static struct smc g_test_smc;
static int g_test_old;
static LONG g_test_restored;

static void test_restore(void)
{
    int applied;
    if (InterlockedExchange(&g_test_restored, 1) == 0 && smc_set_limit(&g_test_smc, g_test_old, &applied) != 0)
        fprintf(stderr, "tidemark: could not put %d %% back. Run: tidemark set %d\n", g_test_old, g_test_old);
}

static BOOL WINAPI on_break(DWORD type)
{
    (void)type;
    test_restore();
    return FALSE; /* and end, as without this function */
}

/* The value goes in and out, and with the limit below the charge the battery current really stops: the firmware
 * acts on the limit and does not only store it. The old limit comes back on every way out. */
static int command_test(void)
{
#ifdef TIDEMARK_TEST
    const DWORD step = 50;
#else
    const DWORD step = 5000;
#endif
    HANDLE running;
    struct battery b;
    int applied = 0, before, seconds = 0;
    bool ok = true, stopped = false;
    DWORD error = smc_open(&g_test_smc);

    if (error == 0)
        error = smc_read(&g_test_smc, &b);
    if (error != 0) {
        explain(error);
        return 1;
    }
    running = CreateEventW(NULL, TRUE, FALSE, TEST_EVENT);
    if (running == NULL || GetLastError() == ERROR_ALREADY_EXISTS) {
        explain(running == NULL ? GetLastError() : ERROR_BUSY);
        return 1;
    }
    g_test_old = b.limit;
    before = b.current_ma;
    SetConsoleCtrlHandler(on_break, TRUE);

    ok = smc_set_limit(&g_test_smc, 85, &applied) == 0 && smc_read(&g_test_smc, &b) == 0 && b.limit == applied;
    printf("set 85 %% -> the firmware runs %d %%\n", b.limit);
    if (ok && b.on_ac && before > 100 && b.charge >= 11) {
        int limit = b.charge - 1;

        ok = smc_set_limit(&g_test_smc, limit, &applied) == 0;
        if (ok && applied > b.charge - 1) {
            printf("the firmware cannot stop below %d %%, the charge is %d %%: stop not checked\n", applied, b.charge);
        } else if (ok) {
            printf("on AC at %d %%, charging with %d mA: limit %d %%, up to 90 s until charging stops\n", b.charge, before,
                   applied);
            fflush(stdout);
            do {
                Sleep(step);
                seconds += 5;
                if (smc_read(&g_test_smc, &b) != 0)
                    ok = false;
            } while (ok && b.current_ma > 50 && seconds < 90);
            stopped = ok && b.current_ma <= 50;
            ok = stopped;
            printf("battery current %d -> %d mA after %d s\n", before, b.current_ma, seconds);
        }
    } else if (ok) {
        printf("stop not checked: needs AC and charging with more than 100 mA\n");
    }
    test_restore();
    if (smc_read(&g_test_smc, &b) != 0 || b.limit != g_test_old)
        ok = false;
    printf("%s: the old limit is back: %s\n", !ok ? "FAIL" : stopped ? "PASS" : "PARTIAL", limit_text(b.limit));
    CloseHandle(running);
    smc_close(&g_test_smc);
    return !ok;
}

static int command_esp(void)
{
    struct record rec;
    enum esp_state state = esp_read(&rec);

    printf("Record:   %ls\n", esp_path()[0] != L'\0' ? esp_path() : L"no EFI system partition found");
    switch (state) {
    case ESP_RECORD:
        printf("Content:  limit=%d by=%s at=%lld\n", rec.limit, rec.by, rec.at);
        break;
    case ESP_EMPTY:
        printf("Content:  no record yet\n");
        break;
    case ESP_HIBERNATED:
        printf("Not used: Windows was hibernated since its last full start\n");
        break;
    case ESP_ERROR:
        printf("Error:    %s\n", error_text(esp_error()));
        break;
    default:
        break;
    }
    return state == ESP_ERROR || state == ESP_NONE;
}

static int usage(FILE *f)
{
    fputs("tidemark " TIDEMARK_VERSION ": one battery charge limit for macOS, Linux and Windows\n"
          "\n"
          "  tidemark             battery, limit, saved value, shared record\n"
          "  tidemark set 80      stop charging at 80 %; also saved, and shared with macOS and Linux\n"
          "  tidemark 80          the same\n"
          "  tidemark off         no limit (charge to 100 %)\n"
          "  tidemark test        check that charging really stops at the limit (as administrator, on AC)\n"
          "  tidemark esp         where the shared record is, and what it says (as administrator)\n"
          "  tidemark version\n", f);
    return f == stderr ? 2 : 0;
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "status";

    if (argc > 3 || (argc == 3 && strcmp(c, "set") != 0))
        return usage(stderr);
    if (strcmp(c, "status") == 0)
        return command_status();
    if (strcmp(c, "set") == 0)
        return argc == 3 ? command_set(argv[2]) : usage(stderr);
    if (strcmp(c, "off") == 0)
        return command_set("100");
    if (strcmp(c, "test") == 0)
        return command_test();
    if (strcmp(c, "esp") == 0)
        return command_esp();
    if (strcmp(c, "service") == 0)
        return run_service();
    if (strcmp(c, "version") == 0 || strcmp(c, "--version") == 0) {
        printf("tidemark %s\n", TIDEMARK_VERSION);
        return 0;
    }
    if (strcmp(c, "help") == 0 || strcmp(c, "--help") == 0 || strcmp(c, "-h") == 0 || strcmp(c, "/?") == 0)
        return usage(stdout);
    return digits(c) >= 0 ? command_set(c) : usage(stderr);
}
