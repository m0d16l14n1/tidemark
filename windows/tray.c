/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * tidemark-tray.exe: the charge limit as an icon next to the clock. A windowed program without a window: it asks
 * the tidemark service when the menu opens or the mouse is on the icon, and otherwise sleeps.
 *
 *   tidemark-tray            start (does nothing when the icon was hidden from its menu)
 *   tidemark-tray --show     start, and show the icon again from now on
 *   tidemark-tray --quit     stop the running one
 */
#include <windows.h>
#include <shellapi.h>
#include <windowsx.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "resource.h"
#include "tidemark.h"
#include "version.h"

#define CLASS     "TidemarkTray"
#define WM_TRAY   (WM_APP + 1)
#define T_RETRY   1
#define USER_KEY  "Software\\" TIDEMARK_NAME
#define THEME_KEY "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"

static HWND g_hwnd;
static HICON g_icon;
static UINT g_taskbar;
static bool g_there;
static char g_tip[128] = "tidemark";
static ULONGLONG g_asked;

static DWORD user_number(const char *key, const char *name)
{
    DWORD v = 0, size = sizeof(v);
    return RegGetValueA(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, NULL, &v, &size) == ERROR_SUCCESS ? v : 0;
}

static void remember_hidden(DWORD hidden)
{
    RegSetKeyValueA(HKEY_CURRENT_USER, USER_KEY, "HideIcon", REG_DWORD, &hidden, sizeof(hidden));
}

static void icon_data(NOTIFYICONDATAA *n)
{
    memset(n, 0, sizeof(*n));
    n->cbSize = sizeof(*n);
    n->hWnd = g_hwnd;
    n->uID = 1;
}

static void show_icon(void)
{
    NOTIFYICONDATAA n;
    HICON old = g_icon;
    UINT dpi = GetDpiForWindow(g_hwnd);

    if (dpi == 0)
        dpi = 96;
    g_icon = (HICON)LoadImageA(GetModuleHandleA(NULL),
                               MAKEINTRESOURCEA(user_number(THEME_KEY, "SystemUsesLightTheme") ? IDI_BLACK : IDI_WHITE),
                               IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                               GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0);
    icon_data(&n);
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = g_icon;
    snprintf(n.szTip, sizeof(n.szTip), "%s", g_tip);
    KillTimer(g_hwnd, T_RETRY);
    if (g_there && !Shell_NotifyIconA(NIM_MODIFY, &n))
        g_there = false;
    if (!g_there) {
        if (Shell_NotifyIconA(NIM_ADD, &n)) {
            g_there = true;
            n.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconA(NIM_SETVERSION, &n);
        } else {
            SetTimer(g_hwnd, T_RETRY, 5000, NULL); /* the taskbar is not ready yet */
        }
    }
    if (old != NULL)
        DestroyIcon(old);
}

static void tell(const char *text)
{
    NOTIFYICONDATAA n;

    icon_data(&n);
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_WARNING;
    snprintf(n.szInfoTitle, sizeof(n.szInfoTitle), "tidemark");
    snprintf(n.szInfo, sizeof(n.szInfo), "%s", text);
    Shell_NotifyIconA(NIM_MODIFY, &n);
}

static const char *trouble(const char *reply, bool answered)
{
    int driver = reply_number(reply, "driver", 0);

    if (!answered)
        return "The tidemark service is not running";
    if (driver == ERROR_NOT_SUPPORTED)
        return "This Mac's firmware or driver has no charge limit";
    return driver != 0 ? "The battery cannot be read (AppleSmcGpio)" : NULL;
}

/* "Battery 79 %, charging, stops at 80 %" */
static void describe(const char *reply, char *text, size_t size)
{
    int limit = reply_number(reply, "limit", 100), charge = reply_number(reply, "charge", -1);
    int ma = reply_number(reply, "current", 0);
    char level[16] = "", stop[32] = "";

    if (charge >= 0)
        snprintf(level, sizeof(level), " %d %%,", charge);
    if (limit < 100)
        snprintf(stop, sizeof(stop), ", stops at %d %%", limit);
    snprintf(text, size, "Battery%s %s%s", level, ma > 50 ? "charging" : ma < -50 ? "discharging" : "not charging", stop);
}

static void update_tip(void)
{
    char reply[TIDEMARK_REPLY] = "", text[128];
    const char *bad;
    bool answered;

    if (GetTickCount64() - g_asked < 2000)
        return;
    answered = service_ask("status", reply, sizeof(reply));
    bad = trouble(reply, answered);
    g_asked = GetTickCount64();
    if (bad == NULL)
        describe(reply, text, sizeof(text));
    else
        snprintf(text, sizeof(text), "tidemark: %s", bad);
    if (strcmp(text, g_tip) != 0) {
        strcpy(g_tip, text);
        show_icon();
    }
}

static void open_menu(int x, int y)
{
    static const int steps[] = { 100, 95, 90, 85, 80, 75, 70, 60, 50 };
    char reply[TIDEMARK_REPLY] = "", text[160], by[16];
    bool answered = service_ask("status", reply, sizeof(reply));
    const char *bad = trouble(reply, answered);
    int limit = reply_number(reply, "limit", 0), last = 101;
    HMENU menu = CreatePopupMenu();

    if (menu == NULL)
        return;
    if (bad != NULL) {
        AppendMenuA(menu, MF_STRING | MF_GRAYED, 0, bad);
    } else {
        describe(reply, text, sizeof(text));
        AppendMenuA(menu, MF_STRING | MF_GRAYED, 0, text);
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        for (size_t i = 0; i <= sizeof(steps) / sizeof(steps[0]); i++) {
            int step = i < sizeof(steps) / sizeof(steps[0]) ? steps[i] : 0;
            /* A limit from another system or the command line, 77 for example, gets a line of its own. */
            if (limit < last && limit > step) {
                snprintf(text, sizeof(text), "Stop charging at %d %%", limit);
                AppendMenuA(menu, MF_STRING | MF_CHECKED, IDM_LIMIT + limit, text);
            }
            if (step == 0)
                break;
            if (step == 100)
                snprintf(text, sizeof(text), "No limit (charge to 100 %%)");
            else
                snprintf(text, sizeof(text), "Stop charging at %d %%", step);
            AppendMenuA(menu, MF_STRING | (step == limit ? MF_CHECKED : 0), IDM_LIMIT + step, text);
            last = step;
        }
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        if (reply_number(reply, "share_error", 0) != 0) {
            snprintf(text, sizeof(text), "Not shared with macOS and Linux (error %d)", reply_number(reply, "share_error", 0));
        } else if (reply_text(reply, "by", by, sizeof(by))) {
            snprintf(text, sizeof(text), "Shared with macOS and Linux, last set in %s",
                     strcmp(by, "macos") == 0 ? "macOS" : strcmp(by, "linux") == 0 ? "Linux" : "Windows");
        } else {
            snprintf(text, sizeof(text), "Not shared with macOS and Linux yet");
        }
        AppendMenuA(menu, MF_STRING | MF_GRAYED, 0, text);
    }
    AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(menu, MF_STRING, IDM_HIDE, "&Hide this icon");
    AppendMenuA(menu, MF_STRING, IDM_QUIT, "&Quit (the limit stays)");
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, x, y, 0, g_hwnd, NULL);
    PostMessageA(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

static void set_limit(int limit)
{
    char command[16], reply[TIDEMARK_REPLY] = "", text[96];
    int error;

    snprintf(command, sizeof(command), "set %d", limit);
    if (!service_ask(command, reply, sizeof(reply))) {
        tell("The limit was not changed: the tidemark service is not running.");
        return;
    }
    error = reply_number(reply, "error", 0);
    if (error == ERROR_BUSY)
        tell("The limit was not changed: \"tidemark test\" is running.");
    else if (error != 0) {
        snprintf(text, sizeof(text), "The limit was not changed (error %d).", error);
        tell(text);
    }
    g_asked = 0;
    update_tip();
}

static LRESULT CALLBACK on_message(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_taskbar && msg != 0) {
        g_there = false;
        show_icon();
        return 0;
    }
    switch (msg) {
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
        case WM_CONTEXTMENU:
            open_menu(GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
            break;
        case WM_MOUSEMOVE:
            update_tip();
            break;
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDM_HIDE)
            remember_hidden(1);
        if (LOWORD(wp) == IDM_HIDE || LOWORD(wp) == IDM_QUIT)
            DestroyWindow(w);
        else if (LOWORD(wp) > IDM_LIMIT && LOWORD(wp) <= IDM_LIMIT + 100)
            set_limit(LOWORD(wp) - IDM_LIMIT);
        return 0;
    case WM_TIMER:
        show_icon();
        return 0;
    case WM_SETTINGCHANGE:
        if (lp != 0 && strcmp((const char *)lp, "ImmersiveColorSet") == 0)
            show_icon();
        return 0;
    case WM_DPICHANGED:
        show_icon();
        return 0;
    case WM_DESTROY: {
        NOTIFYICONDATAA n;
        icon_data(&n);
        Shell_NotifyIconA(NIM_DELETE, &n);
        PostQuitMessage(0);
        return 0;
    }
    default:
        return DefWindowProcA(w, msg, wp, lp);
    }
}

static int quit_running(void)
{
    HWND w;

    while ((w = FindWindowA(CLASS, NULL)) != NULL) {
        DWORD pid = 0, rc = WAIT_FAILED;
        HANDLE p;

        GetWindowThreadProcessId(w, &pid);
        p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (PostMessageA(w, WM_CLOSE, 0, 0) && p != NULL)
            rc = WaitForSingleObject(p, 5000);
        if (p != NULL)
            CloseHandle(p);
        if (rc != WAIT_OBJECT_0)
            return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    WNDCLASSA c = { .lpfnWndProc = on_message, .hInstance = GetModuleHandleA(NULL), .lpszClassName = CLASS };
    MSG m;

    if (argc == 2 && strcmp(argv[1], "--quit") == 0)
        return quit_running();
    if (argc == 2 && strcmp(argv[1], "--show") == 0)
        remember_hidden(0);
    else if (argc != 1)
        return 2;
    if (user_number(USER_KEY, "HideIcon"))
        return 0;
    CreateMutexA(NULL, TRUE, "Local\\" TIDEMARK_NAME "-tray");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;

    c.hIcon = LoadIconA(c.hInstance, MAKEINTRESOURCEA(IDI_APP));
    g_taskbar = RegisterWindowMessageA("TaskbarCreated");
    /* Never shown; a top-level window, because message-only ones do not hear about a new taskbar. */
    if (RegisterClassA(&c))
        g_hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, CLASS, "tidemark", WS_POPUP, 0, 0, 0, 0, NULL, NULL, c.hInstance, NULL);
    if (g_hwnd == NULL)
        return 1;
    show_icon();
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    return 0;
}
