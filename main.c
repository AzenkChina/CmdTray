/*
 * CmdTray - a generic Win32 tray launcher for local command-line programs.
 *
 * A small, dependency-free Win32 tray utility for starting and stopping
 * a configurable command through cmd.exe.
 *
 * Build: see build.ps1 (x86_64-w64-mingw32-gcc).
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <strsafe.h>
#include <stdarg.h>
#include <wchar.h>

#include "resource.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define MAX_COMMAND_CHARS 32000
#define MAX_CONFIG_BYTES (256u * 1024u)

#define WM_TRAY_CALLBACK (WM_APP + 1)
#define WM_SHOW_EDITOR (WM_APP + 2)

#define IDT_MONITOR 1
#define IDT_RETRY_ICON 2

#define TRAY_ICON_ID 1
#define IDC_COMMAND_EDIT 1001

#define IDM_START 41001
#define IDM_STOP 41002
#define IDM_EXIT 41003
#define IDM_TOGGLE_CONSOLE 41004

#define WINDOW_CLASS_TRAY L"CmdTray.HiddenWindow"
#define WINDOW_CLASS_EDITOR L"CmdTray.EditorWindow"

enum {
    CONFIG_OK = 0,
    CONFIG_MISSING = 1,
    CONFIG_INVALID = 2
};

typedef struct RunningProcess {
    HANDLE job;
    HANDLE process;
    DWORD pid;
    HWND console;
} RunningProcess;

/* MinGW-w64 8.1 predates the declarations of these Windows 10 DPI APIs.
 * Resolve them dynamically so the program still builds with that toolchain
 * and degrades gracefully on a system where they are unavailable. */
typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
typedef UINT (WINAPI *GetDpiForSystemFn)(void);
typedef BOOL (WINAPI *AdjustWindowRectExForDpiFn)(LPRECT, DWORD, BOOL, DWORD, UINT);

static HINSTANCE g_instance;
static HANDLE g_instance_mutex;
static HWND g_tray_wnd;
static HWND g_editor_wnd;

static HWND g_static_title;
static HWND g_static_hint;
static HWND g_static_label;
static HWND g_static_footer;
static HWND g_edit_cmd;
static HWND g_btn_save;
static HWND g_btn_cancel;

static HFONT g_font_title;
static HFONT g_font_body;
static HFONT g_font_label;
static HFONT g_font_edit;
static HFONT g_font_hint;

static HICON g_icon_tray_stopped;
static HICON g_icon_tray_running;
static HICON g_icon_window_big;
static HICON g_icon_window_small;

static WCHAR g_app_dir[32768];
static WCHAR g_config_path[32768];
static WCHAR g_command[MAX_COMMAND_CHARS + 1];

static RunningProcess g_run;
static BOOL g_tray_added;
static BOOL g_editor_positioned;
static BOOL g_ready_notified;
static UINT g_editor_dpi = 96;
static UINT g_taskbar_created_msg;
static int g_config_state = CONFIG_MISSING;
static BOOL g_command_configured;
static DWORD g_last_active_processes = (DWORD)-1;
static GetDpiForWindowFn g_get_dpi_for_window;
static GetDpiForSystemFn g_get_dpi_for_system;
static AdjustWindowRectExForDpiFn g_adjust_window_rect_ex_for_dpi;
static BOOL g_debug_logging;
static WCHAR g_debug_log_path[32768];

static WCHAR g_instance_id[17];
static WCHAR g_instance_mutex_name[96];
static WCHAR g_tray_window_title[96];
static const WCHAR kDefaultCommand[] =
    L"cmd.exe";

static LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
static LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

static int ScalePx(int value, UINT dpi);
static void DebugLog(const WCHAR *format, ...);
static DWORD QueryProcessIntegrityRid(void);
static void ShowLowIntegrityMessage(void);
static void LoadDpiFunctions(void);
static UINT QueryWindowDpi(HWND hwnd);
static UINT QuerySystemDpi(void);
static BOOL AdjustWindowRectForDpi(RECT *rect, DWORD style, BOOL menu,
                                   DWORD ex_style, UINT dpi);
static void FormatWin32Error(DWORD error, WCHAR *buffer, size_t buffer_count);
static void ShowErrorBox(HWND owner, const WCHAR *title, const WCHAR *detail);
static void NotifyExistingInstance(void);
static void InitializePaths(void);
static void BuildInstanceIdentity(void);
static int LoadSettings(void);
static BOOL SaveSettings(const WCHAR *command);
static void NormalizeCommand(WCHAR *command);

static BOOL LoadAppIcons(void);
static void DestroyAppIcons(void);
static BOOL RegisterAppClasses(void);
static BOOL AddTrayIcon(void);
static void RemoveTrayIcon(void);
static void BuildTooltip(WCHAR *buffer, size_t buffer_count);
static void DebugLogTrayTip(const WCHAR *tip);
static void UpdateTrayIcon(void);
static void ShowTrayBalloon(const WCHAR *title, const WCHAR *text, DWORD flags);
static void NotifyTrayReady(void);
static void ShowTrayMenu(int x, int y);
static void HandleMenuCommand(UINT command);

static void UpdateEditorFonts(UINT dpi);
static void DeleteEditorFonts(void);
static BOOL CreateEditorWindow(void);
static void LayoutEditor(HWND hwnd, int width, int height);
static void CenterEditorOnCursorMonitor(HWND hwnd);
static void ShowEditor(void);
static void HideEditor(void);
static void SaveCommandFromEditor(HWND editor);

static void StartProcess(void);
static void StopProcess(BOOL silent);
static void CheckRunningProcess(void);
static HWND FindProcessConsoleWindow(DWORD pid, HANDLE process, int attempts,
                                     DWORD delay_ms);
static BOOL IsConsoleWindowShown(void);
static void ToggleConsoleWindow(void);
static void ExitApplication(void);

static int ScalePx(int value, UINT dpi)
{
    return MulDiv(value, (int)dpi, 96);
}

/* Optional diagnostics: set CMD_TRAY_DEBUG_LOG to a writable file path
 * before launch. Logging is entirely disabled otherwise, with no file I/O. */
static void DebugLog(const WCHAR *format, ...)
{
    SYSTEMTIME now;
    WCHAR line[1400];
    char utf8[4096];
    int utf8_length;
    size_t prefix_length;
    va_list args;
    HANDLE file;
    LARGE_INTEGER size;
    DWORD written;

    if (!g_debug_logging || g_debug_log_path[0] == L'\0') {
        return;
    }
    GetLocalTime(&now);
    StringCchPrintfW(line, ARRAY_LEN(line), L"%02u:%02u:%02u.%03u [%lu] ",
                     now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
                     (unsigned long)GetCurrentThreadId());
    prefix_length = wcslen(line);
    va_start(args, format);
    StringCchVPrintfW(line + prefix_length, ARRAY_LEN(line) - prefix_length,
                      format, args);
    va_end(args);
    StringCchCatW(line, ARRAY_LEN(line), L"\r\n");

    utf8_length = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8),
                                      NULL, NULL);
    if (utf8_length <= 1) {
        return;
    }
    file = CreateFileW(g_debug_log_path, FILE_APPEND_DATA,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    if (GetFileSizeEx(file, &size) && size.QuadPart == 0) {
        static const BYTE bom[] = {0xEF, 0xBB, 0xBF};
        WriteFile(file, bom, (DWORD)sizeof(bom), &written, NULL);
    }
    WriteFile(file, utf8, (DWORD)(utf8_length - 1), &written, NULL);
    CloseHandle(file);
}

/* Shell_NotifyIcon is subject to UIPI: a Low-integrity process cannot register
 * an icon with the Medium-integrity Explorer tray window. Low-integrity
 * copies are usually created when an EXE inherits a Low mandatory label from
 * its folder. Return the integrity RID so startup can fail with a useful
 * message instead of running silently without a tray icon. */
static DWORD QueryProcessIntegrityRid(void)
{
    HANDLE token = NULL;
    DWORD needed = 0;
    DWORD rid = (DWORD)SECURITY_MANDATORY_MEDIUM_RID;
    BYTE *buffer;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return rid;
    }
    GetTokenInformation(token, TokenIntegrityLevel, NULL, 0, &needed);
    if (needed != 0) {
        buffer = (BYTE *)HeapAlloc(GetProcessHeap(), 0, needed);
        if (buffer != NULL) {
            if (GetTokenInformation(token, TokenIntegrityLevel, buffer,
                                    needed, &needed)) {
                TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buffer;
                UCHAR count = *GetSidSubAuthorityCount(label->Label.Sid);
                if (count > 0) {
                    rid = *GetSidSubAuthority(label->Label.Sid,
                                              (DWORD)(count - 1));
                }
            }
            HeapFree(GetProcessHeap(), 0, buffer);
        }
    }
    CloseHandle(token);
    return rid;
}

static void ShowLowIntegrityMessage(void)
{
    WCHAR exe_path[32768];
    WCHAR message[4096];
    DWORD length = GetModuleFileNameW(NULL, exe_path, (DWORD)ARRAY_LEN(exe_path));

    if (length == 0 || length >= ARRAY_LEN(exe_path)) {
        StringCchCopyW(exe_path, ARRAY_LEN(exe_path), L"CmdTray.exe");
    }
    StringCchPrintfW(
        message, ARRAY_LEN(message),
        L"CmdTray 当前以低完整性级别运行，Windows 不允许它注册系统托盘图标。\n\n"
        L"常见原因：CmdTray.exe 位于受限制的文件夹，或复制件继承了该文件夹的“低完整性”标签。\n\n"
        L"解决方法（任选其一）：\n"
        L"1. 把 CmdTray.exe 复制到普通文件夹（如桌面）后重新运行；\n"
        L"2. 在普通命令提示符中运行随附的 copy-cmd-tray.cmd，把程序复制到目标文件夹；\n"
        L"3. 在普通命令提示符中执行：\n"
        L"   icacls \"%ls\" /setintegritylevel Medium\n\n"
        L"完成后重新运行 CmdTray.exe。",
        exe_path);
    MessageBoxW(NULL, message, L"CmdTray 无法显示托盘图标",
                MB_OK | MB_ICONERROR);
}

static void LoadDpiFunctions(void)
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");

    if (user32 == NULL) {
        return;
    }
    {
        FARPROC raw = GetProcAddress(user32, "GetDpiForWindow");
        memcpy(&g_get_dpi_for_window, &raw, sizeof(g_get_dpi_for_window));
    }
    {
        FARPROC raw = GetProcAddress(user32, "GetDpiForSystem");
        memcpy(&g_get_dpi_for_system, &raw, sizeof(g_get_dpi_for_system));
    }
    {
        FARPROC raw = GetProcAddress(user32, "AdjustWindowRectExForDpi");
        memcpy(&g_adjust_window_rect_ex_for_dpi, &raw,
               sizeof(g_adjust_window_rect_ex_for_dpi));
    }
}

static UINT QueryWindowDpi(HWND hwnd)
{
    if (g_get_dpi_for_window != NULL) {
        UINT dpi = g_get_dpi_for_window(hwnd);
        if (dpi != 0) {
            return dpi;
        }
    }
    {
        HDC dc = GetDC(hwnd);
        if (dc != NULL) {
            int dpi = GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(hwnd, dc);
            if (dpi > 0) {
                return (UINT)dpi;
            }
        }
    }
    return 96;
}

static UINT QuerySystemDpi(void)
{
    if (g_get_dpi_for_system != NULL) {
        UINT dpi = g_get_dpi_for_system();
        if (dpi != 0) {
            return dpi;
        }
    }
    {
        HDC dc = GetDC(NULL);
        if (dc != NULL) {
            int dpi = GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(NULL, dc);
            if (dpi > 0) {
                return (UINT)dpi;
            }
        }
    }
    return 96;
}

static BOOL AdjustWindowRectForDpi(RECT *rect, DWORD style, BOOL menu,
                                   DWORD ex_style, UINT dpi)
{
    if (g_adjust_window_rect_ex_for_dpi != NULL &&
        g_adjust_window_rect_ex_for_dpi(rect, style, menu, ex_style, dpi)) {
        return TRUE;
    }
    return AdjustWindowRectEx(rect, style, menu, ex_style);
}

static void FormatWin32Error(DWORD error, WCHAR *buffer, size_t buffer_count)
{
    WCHAR *message = NULL;
    DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        NULL, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        (LPWSTR)&message, 0, NULL);

    if (length != 0 && message != NULL) {
        while (length > 0 &&
               (message[length - 1] == L'\r' || message[length - 1] == L'\n' ||
                message[length - 1] == L' ' || message[length - 1] == L'\t' ||
                message[length - 1] == 0x3000)) {
            message[--length] = L'\0';
        }
        StringCchPrintfW(buffer, buffer_count, L"%ls（错误码 %lu）",
                         message, (unsigned long)error);
        LocalFree(message);
    } else {
        StringCchPrintfW(buffer, buffer_count, L"Windows 错误码 %lu。",
                         (unsigned long)error);
    }
}

static void ShowErrorBox(HWND owner, const WCHAR *title, const WCHAR *detail)
{
    MessageBoxW(owner, detail, title, MB_OK | MB_ICONERROR);
}

/* A second launch does not create a second tray icon. Instead, wake the
 * existing instance and ask it to open its command editor. */
static void NotifyExistingInstance(void)
{
    int attempt;
    HWND hwnd = NULL;

    for (attempt = 0; attempt < 60; ++attempt) {
        hwnd = FindWindowW(WINDOW_CLASS_TRAY, g_tray_window_title);
        if (hwnd != NULL) {
            break;
        }
        Sleep(50);
    }
    DebugLog(L"NotifyExistingInstance hwnd=%p", (void *)hwnd);
    if (hwnd == NULL) {
        return;
    }

    {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != 0) {
            AllowSetForegroundWindow(pid);
        }
    }
    PostMessageW(hwnd, WM_SHOW_EDITOR, 0, 0);
}

static void InitializePaths(void)
{
    DWORD length = GetModuleFileNameW(NULL, g_app_dir, (DWORD)ARRAY_LEN(g_app_dir));
    WCHAR *slash;

    if (length == 0 || length >= ARRAY_LEN(g_app_dir)) {
        g_app_dir[0] = L'\0';
        g_config_path[0] = L'\0';
        return;
    }

    slash = wcsrchr(g_app_dir, L'\\');
    if (slash == NULL) {
        slash = wcsrchr(g_app_dir, L'/');
    }
    if (slash != NULL) {
        if (slash == g_app_dir + 2 && g_app_dir[1] == L':') {
            slash[3] = L'\0'; /* Keep the root slash, e.g. "C:\". */
        } else {
            *slash = L'\0';
        }
    }

    if (FAILED(StringCchPrintfW(g_config_path, ARRAY_LEN(g_config_path),
                                L"%ls\\settings.ini", g_app_dir))) {
        g_config_path[0] = L'\0';
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return;
    }
    BuildInstanceIdentity();
    DebugLog(L"app_dir=%ls config=%ls instance=%ls",
             g_app_dir, g_config_path, g_instance_id);
    SetLastError(ERROR_SUCCESS);
}

/* One instance is allowed per installation folder. The kernel mutex name is
 * derived from that folder, so copies in other folders get their own mutex
 * and can run side by side. The same folder hash is also part of the hidden
 * tray window's title, letting a second launch wake the correct instance. */
static void BuildInstanceIdentity(void)
{
    static const WCHAR kHex[] = L"0123456789ABCDEF";
    WCHAR normalized[32768];
    size_t length = wcslen(g_app_dir);
    unsigned long long hash = 14695981039346656037ULL;
    size_t index;
    int digit;

    if (length >= ARRAY_LEN(normalized)) {
        length = ARRAY_LEN(normalized) - 1;
    }
    memcpy(normalized, g_app_dir, length * sizeof(WCHAR));
    normalized[length] = L'\0';
    CharLowerBuffW(normalized, (DWORD)length);
    for (index = 0; index < length; ++index) {
        hash ^= (unsigned long long)(unsigned short)normalized[index];
        hash *= 1099511628211ULL;
    }

    for (digit = 15; digit >= 0; --digit) {
        g_instance_id[digit] = kHex[hash & 0x0F];
        hash >>= 4;
    }
    g_instance_id[16] = L'\0';

    StringCchPrintfW(g_instance_mutex_name, ARRAY_LEN(g_instance_mutex_name),
                     L"Local\\CmdTray.Instance.%ls", g_instance_id);
    StringCchPrintfW(g_tray_window_title, ARRAY_LEN(g_tray_window_title),
                     L"CmdTray 命令行启动器 [%ls]", g_instance_id);
}

static BOOL WriteAll(HANDLE file, const void *data, DWORD size)
{
    const BYTE *cursor = (const BYTE *)data;

    while (size > 0) {
        DWORD written = 0;
        if (!WriteFile(file, cursor, size, &written, NULL) || written == 0) {
            return FALSE;
        }
        cursor += written;
        size -= written;
    }
    return TRUE;
}

/* settings.ini is deliberately portable: it lives next to the executable and
 * is written as UTF-8. The command is kept on a single "command=" line so that
 * quotes, percent signs and other cmd syntax need no escaping. */
static BOOL SaveSettings(const WCHAR *command)
{
    static const WCHAR kPrefix[] =
        L"# CmdTray settings (UTF-8)\r\ncommand=";
    static const WCHAR kSuffix[] = L"\r\n";
    WCHAR temp_path[32768];
    WCHAR *document = NULL;
    BYTE *bytes = NULL;
    size_t command_length = wcslen(command);
    size_t prefix_length = ARRAY_LEN(kPrefix) - 1;
    size_t suffix_length = ARRAY_LEN(kSuffix) - 1;
    size_t document_length;
    int byte_count;
    HANDLE file = INVALID_HANDLE_VALUE;
    BOOL success = FALSE;
    DWORD error = ERROR_SUCCESS;

    if (FAILED(StringCchPrintfW(temp_path, ARRAY_LEN(temp_path),
                                L"%ls\\settings.ini.tmp", g_app_dir))) {
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return FALSE;
    }

    document_length = prefix_length + command_length + suffix_length;
    document = (WCHAR *)HeapAlloc(GetProcessHeap(), 0,
                                  (document_length + 1) * sizeof(WCHAR));
    if (document == NULL) {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    memcpy(document, kPrefix, prefix_length * sizeof(WCHAR));
    memcpy(document + prefix_length, command, command_length * sizeof(WCHAR));
    memcpy(document + prefix_length + command_length, kSuffix,
           suffix_length * sizeof(WCHAR));
    document[document_length] = L'\0';

    byte_count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, document,
                                     (int)document_length, NULL, 0, NULL, NULL);
    if (byte_count <= 0) {
        error = GetLastError();
        goto cleanup;
    }

    bytes = (BYTE *)HeapAlloc(GetProcessHeap(), 0, 3 + (size_t)byte_count);
    if (bytes == NULL) {
        error = ERROR_OUTOFMEMORY;
        goto cleanup;
    }
    bytes[0] = 0xEF;
    bytes[1] = 0xBB;
    bytes[2] = 0xBF;
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, document,
                            (int)document_length, (LPSTR)(bytes + 3),
                            byte_count, NULL, NULL) != byte_count) {
        error = GetLastError();
        goto cleanup;
    }

    file = CreateFileW(temp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        goto cleanup;
    }
    if (!WriteAll(file, bytes, 3 + (DWORD)byte_count) ||
        !FlushFileBuffers(file)) {
        error = GetLastError();
        goto cleanup;
    }
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;

    if (!MoveFileExW(temp_path, g_config_path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = GetLastError();
        goto cleanup;
    }
    success = TRUE;

cleanup:
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
    }
    if (!success) {
        DeleteFileW(temp_path);
        SetLastError(error != ERROR_SUCCESS ? error : ERROR_GEN_FAILURE);
    }
    if (bytes != NULL) {
        HeapFree(GetProcessHeap(), 0, bytes);
    }
    if (document != NULL) {
        HeapFree(GetProcessHeap(), 0, document);
    }
    return success;
}

static int LoadSettings(void)
{
    HANDLE file;
    LARGE_INTEGER file_size;
    BYTE *raw = NULL;
    WCHAR *wide = NULL;
    DWORD bytes_read = 0;
    DWORD data_length;
    const BYTE *data;
    int wide_length;
    WCHAR *line;
    int result = CONFIG_INVALID;

    StringCchCopyW(g_command, ARRAY_LEN(g_command), kDefaultCommand);

    file = CreateFileW(g_config_path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return CONFIG_MISSING;
        }
        return CONFIG_INVALID;
    }

    if (!GetFileSizeEx(file, &file_size) || file_size.QuadPart <= 0 ||
        file_size.QuadPart > MAX_CONFIG_BYTES) {
        CloseHandle(file);
        return CONFIG_INVALID;
    }

    raw = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)file_size.QuadPart);
    if (raw == NULL) {
        CloseHandle(file);
        return CONFIG_INVALID;
    }
    if (!ReadFile(file, raw, (DWORD)file_size.QuadPart, &bytes_read, NULL) ||
        bytes_read != (DWORD)file_size.QuadPart) {
        goto cleanup;
    }
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;

    data = raw;
    data_length = bytes_read;
    if (data_length >= 3 && data[0] == 0xEF && data[1] == 0xBB &&
        data[2] == 0xBF) {
        data += 3;
        data_length -= 3;
    }
    if (data_length == 0) {
        goto cleanup;
    }

    wide_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      (LPCCH)data, (int)data_length, NULL, 0);
    if (wide_length <= 0) {
        goto cleanup;
    }
    wide = (WCHAR *)HeapAlloc(GetProcessHeap(), 0,
                              ((size_t)wide_length + 1) * sizeof(WCHAR));
    if (wide == NULL) {
        goto cleanup;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)data,
                            (int)data_length, wide, wide_length) != wide_length) {
        goto cleanup;
    }
    wide[wide_length] = L'\0';

    line = wide;
    while (*line != L'\0') {
        WCHAR *line_end = line;
        WCHAR terminator;

        while (*line_end != L'\0' && *line_end != L'\r' &&
               *line_end != L'\n') {
            ++line_end;
        }
        terminator = *line_end;
        *line_end = L'\0';

        if (wcsncmp(line, L"command=", 8) == 0) {
            WCHAR *start = line + 8;
            WCHAR *finish;
            size_t length;

            while (*start == L' ' || *start == L'\t') {
                ++start;
            }
            finish = start + wcslen(start);
            while (finish > start &&
                   (finish[-1] == L' ' || finish[-1] == L'\t')) {
                --finish;
            }
            length = (size_t)(finish - start);
            if (length == 0 || length > MAX_COMMAND_CHARS) {
                result = CONFIG_INVALID;
                break;
            }
            memcpy(g_command, start, length * sizeof(WCHAR));
            g_command[length] = L'\0';
            result = CONFIG_OK;
            break;
        }

        if (terminator == L'\0') {
            break;
        }
        line = line_end + 1;
        if (terminator == L'\r' && *line == L'\n') {
            ++line;
        }
    }

cleanup:
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
    }
    if (wide != NULL) {
        HeapFree(GetProcessHeap(), 0, wide);
    }
    if (raw != NULL) {
        HeapFree(GetProcessHeap(), 0, raw);
    }
    return result;
}

/* A pasted line break or tab would make a single command ambiguous. Replace
 * those with spaces, then trim only the ends; internal spacing is preserved. */
static void NormalizeCommand(WCHAR *command)
{
    WCHAR *cursor;
    WCHAR *start;
    WCHAR *end;
    size_t length;

    for (cursor = command; *cursor != L'\0'; ++cursor) {
        if (*cursor == L'\r' || *cursor == L'\n' || *cursor == L'\t') {
            *cursor = L' ';
        }
    }

    start = command;
    while (*start == L' ' || *start == L'\u3000') {
        ++start;
    }
    end = start + wcslen(start);
    while (end > start && (end[-1] == L' ' || end[-1] == L'\u3000')) {
        --end;
    }
    length = (size_t)(end - start);
    if (start != command) {
        memmove(command, start, length * sizeof(WCHAR));
    }
    command[length] = L'\0';
}

static BOOL LoadAppIcons(void)
{
    int small_cx = GetSystemMetrics(SM_CXSMICON);
    int small_cy = GetSystemMetrics(SM_CYSMICON);
    int large_cx = GetSystemMetrics(SM_CXICON);
    int large_cy = GetSystemMetrics(SM_CYICON);

    g_icon_tray_stopped = (HICON)LoadImageW(
        g_instance, MAKEINTRESOURCEW(IDI_APP_STOPPED), IMAGE_ICON,
        small_cx, small_cy, LR_DEFAULTCOLOR);
    g_icon_tray_running = (HICON)LoadImageW(
        g_instance, MAKEINTRESOURCEW(IDI_APP_RUNNING), IMAGE_ICON,
        small_cx, small_cy, LR_DEFAULTCOLOR);
    g_icon_window_big = (HICON)LoadImageW(
        g_instance, MAKEINTRESOURCEW(IDI_APP_STOPPED), IMAGE_ICON,
        large_cx, large_cy, LR_DEFAULTCOLOR);
    g_icon_window_small = (HICON)LoadImageW(
        g_instance, MAKEINTRESOURCEW(IDI_APP_STOPPED), IMAGE_ICON,
        small_cx, small_cy, LR_DEFAULTCOLOR);

    if (g_icon_tray_stopped == NULL || g_icon_tray_running == NULL ||
        g_icon_window_big == NULL || g_icon_window_small == NULL) {
        if (GetLastError() == ERROR_SUCCESS) {
            SetLastError(ERROR_RESOURCE_DATA_NOT_FOUND);
        }
        return FALSE;
    }
    return TRUE;
}

static void DestroyAppIcons(void)
{
    if (g_icon_window_small != NULL) {
        DestroyIcon(g_icon_window_small);
        g_icon_window_small = NULL;
    }
    if (g_icon_window_big != NULL) {
        DestroyIcon(g_icon_window_big);
        g_icon_window_big = NULL;
    }
    if (g_icon_tray_running != NULL) {
        DestroyIcon(g_icon_tray_running);
        g_icon_tray_running = NULL;
    }
    if (g_icon_tray_stopped != NULL) {
        DestroyIcon(g_icon_tray_stopped);
        g_icon_tray_stopped = NULL;
    }
}

static BOOL RegisterAppClasses(void)
{
    WNDCLASSEXW wc;
    HBRUSH window_brush = GetSysColorBrush(COLOR_WINDOW);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = TrayWndProc;
    wc.hInstance = g_instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WINDOW_CLASS_TRAY;
    if (RegisterClassExW(&wc) == 0) {
        return FALSE;
    }

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = EditorWndProc;
    wc.hIcon = g_icon_window_big;
    wc.hIconSm = g_icon_window_small;
    wc.hbrBackground = window_brush;
    wc.lpszClassName = WINDOW_CLASS_EDITOR;
    if (RegisterClassExW(&wc) == 0) {
        return FALSE;
    }
    return TRUE;
}

static BOOL IsCommandSeparator(WCHAR ch)
{
    return ch == L'&' || ch == L'|' || ch == L'(' || ch == L')' ||
           ch == L'\r' || ch == L'\n';
}

static BOOL IsCmdBuiltinName(const WCHAR *token)
{
    static const WCHAR *const builtins[] = {
        L"assoc", L"break", L"call", L"cd", L"chdir", L"cls", L"color",
        L"copy", L"date", L"del", L"dir", L"echo", L"endlocal", L"erase",
        L"exit", L"for", L"ftype", L"goto", L"if", L"md", L"mkdir",
        L"mklink", L"move", L"path", L"pause", L"popd", L"prompt",
        L"pushd", L"rd", L"rem", L"ren", L"rename", L"rmdir", L"set",
        L"setlocal", L"shift", L"start", L"time", L"title", L"type",
        L"ver", L"verify", L"vol"
    };
    size_t i;

    for (i = 0; i < ARRAY_LEN(builtins); ++i) {
        if (CompareStringOrdinal(token, -1, builtins[i], -1, TRUE) ==
            CSTR_EQUAL) {
            return TRUE;
        }
    }
    return FALSE;
}

/* Return only the executable file name from the saved command: strip the
 * directory and every argument. For common compound commands such as
 * "cd /d D:\Dir && server.exe --port 8080", skip cmd's built-in segments
 * and return the first real executable name. If no executable can be
 * identified (for example a command made only of built-ins), return FALSE. */
static BOOL ExtractExecutableName(const WCHAR *command, WCHAR *name,
                                  size_t name_count)
{
    const WCHAR *p = command;
    WCHAR token[1024];

    if (name == NULL || name_count == 0) {
        return FALSE;
    }
    name[0] = L'\0';

    while (*p != L'\0') {
        const WCHAR *segment_end;
        const WCHAR *q;
        BOOL quoted = FALSE;
        size_t token_length = 0;
        size_t i;

        while (*p != L'\0' &&
               (IsCommandSeparator(*p) || *p == L' ' || *p == L'\t')) {
            ++p;
        }
        if (*p == L'\0') {
            break;
        }

        /* Find the end of this simple command segment, honoring quotes and
         * caret escapes so && or | inside an argument do not split it. */
        q = p;
        while (*q != L'\0') {
            if (*q == L'"') {
                quoted = !quoted;
            } else if (!quoted && IsCommandSeparator(*q)) {
                break;
            } else if (!quoted && *q == L'^' && q[1] != L'\0') {
                ++q;
            }
            ++q;
        }
        segment_end = q;
        q = p;
        while (q < segment_end &&
               (*q == L' ' || *q == L'\t' || *q == L'@')) {
            ++q;
        }
        if (q >= segment_end) {
            p = segment_end;
            continue;
        }

        if (*q == L'"') {
            ++q;
            while (q < segment_end && *q != L'"') {
                if (token_length + 1 < ARRAY_LEN(token)) {
                    token[token_length++] = *q;
                }
                ++q;
            }
        } else {
            while (q < segment_end && *q != L' ' && *q != L'\t' &&
                   *q != L'<' && *q != L'>') {
                if (*q == L'^' && q + 1 < segment_end) {
                    ++q;
                }
                if (token_length + 1 < ARRAY_LEN(token)) {
                    token[token_length++] = *q;
                }
                ++q;
            }
        }
        token[token_length] = L'\0';

        if (token_length != 0 && token[0] != L':' &&
            !IsCmdBuiltinName(token)) {
            const WCHAR *base = token;
            for (i = 0; i < token_length; ++i) {
                if (token[i] == L'\\' || token[i] == L'/') {
                    base = token + i + 1;
                }
            }
            if (*base != L'\0' &&
                SUCCEEDED(StringCchCopyW(name, name_count, base))) {
                return TRUE;
            }
        }
        p = segment_end;
    }
    return FALSE;
}

static void DebugLogTrayTip(const WCHAR *tip)
{
    WCHAR flat[256];
    size_t i;
    size_t j = 0;

    if (!g_debug_logging) {
        return;
    }
    for (i = 0; tip[i] != L'\0' && j + 4 < ARRAY_LEN(flat); ++i) {
        if (tip[i] == L'\r') {
            continue;
        }
        if (tip[i] == L'\n') {
            flat[j++] = L' ';
            flat[j++] = L'|';
            flat[j++] = L' ';
        } else {
            flat[j++] = tip[i];
        }
    }
    flat[j] = L'\0';
    DebugLog(L"TrayTooltip: %ls", flat);
}

static void BuildTooltip(WCHAR *buffer, size_t buffer_count)
{
    WCHAR executable[80];
    const WCHAR *status = g_run.job != NULL ? L"运行中" : L"已停止";

    if (g_command_configured &&
        ExtractExecutableName(g_command, executable, ARRAY_LEN(executable))) {
        StringCchPrintfW(
            buffer, buffer_count,
            L"CmdTray 命令行启动器\r\n命令：%ls\r\n状态：%ls\r\n左键编辑命令，右键打开菜单",
            executable, status);
    } else {
        StringCchPrintfW(
            buffer, buffer_count,
            L"CmdTray 命令行启动器\r\n状态：%ls\r\n左键编辑命令，右键打开菜单",
            status);
    }
}

static BOOL AddTrayIcon(void)
{
    NOTIFYICONDATAW nid;
    BOOL added;
    BOOL versioned;
    DWORD add_error;

    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_tray_wnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY_CALLBACK;
    nid.hIcon = g_run.job != NULL ? g_icon_tray_running : g_icon_tray_stopped;
    BuildTooltip(nid.szTip, ARRAY_LEN(nid.szTip));
    DebugLogTrayTip(nid.szTip);

    SetLastError(ERROR_SUCCESS);
    added = Shell_NotifyIconW(NIM_ADD, &nid);
    add_error = GetLastError();
    if (!added) {
        DebugLog(L"AddTrayIcon NIM_ADD failed error=%lu",
                 (unsigned long)add_error);
        return FALSE;
    }

    nid.uVersion = NOTIFYICON_VERSION_4;
    /* Version 4 carries richer notification events. WM_TRAY_CALLBACK also
     * accepts the legacy mouse messages, so a failed version switch is safe. */
    versioned = Shell_NotifyIconW(NIM_SETVERSION, &nid);
    g_tray_added = TRUE;
    DebugLog(L"AddTrayIcon success version4=%d", versioned ? 1 : 0);
    return TRUE;
}

static void RemoveTrayIcon(void)
{
    NOTIFYICONDATAW nid;

    if (!g_tray_added || g_tray_wnd == NULL) {
        g_tray_added = FALSE;
        return;
    }
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_tray_wnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = 0;
    {
        BOOL removed = Shell_NotifyIconW(NIM_DELETE, &nid);
        DebugLog(L"RemoveTrayIcon result=%d", removed ? 1 : 0);
    }
    g_tray_added = FALSE;
}

static void UpdateTrayIcon(void)
{
    NOTIFYICONDATAW nid;

    ZeroMemory(&nid, sizeof(nid));
    BuildTooltip(nid.szTip, ARRAY_LEN(nid.szTip));
    DebugLogTrayTip(nid.szTip);
    if (!g_tray_added || g_tray_wnd == NULL) {
        return;
    }
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_tray_wnd;
    nid.uID = TRAY_ICON_ID;
    /* NIF_SHOWTIP is a per-call flag. Every modify after switching to
     * NOTIFYICON_VERSION_4 must carry it, or the shell stops showing the
     * standard hover tip. */
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = g_run.job != NULL ? g_icon_tray_running : g_icon_tray_stopped;
    {
        SetLastError(ERROR_SUCCESS);
        BOOL result = Shell_NotifyIconW(NIM_MODIFY, &nid);
        DebugLog(L"UpdateTrayIcon NIM_MODIFY result=%d error=%lu",
                 result ? 1 : 0, (unsigned long)GetLastError());
    }
}

static void ShowTrayBalloon(const WCHAR *title, const WCHAR *text, DWORD flags)
{
    NOTIFYICONDATAW nid;

    if (!g_tray_added || g_tray_wnd == NULL) {
        return;
    }
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_tray_wnd;
    nid.uID = TRAY_ICON_ID;
    /* A notification is also a NIM_MODIFY call. Omitting NIF_SHOWTIP here
     * disables the standard tooltip after the notification is dismissed. */
    nid.uFlags = NIF_INFO | NIF_SHOWTIP;
    StringCchCopyW(nid.szInfoTitle, ARRAY_LEN(nid.szInfoTitle), title);
    StringCchCopyW(nid.szInfo, ARRAY_LEN(nid.szInfo), text);
    nid.dwInfoFlags = flags | NIIF_NOSOUND;
    {
        SetLastError(ERROR_SUCCESS);
        BOOL result = Shell_NotifyIconW(NIM_MODIFY, &nid);
        DebugLog(L"ShowTrayBalloon '%ls' flags=0x%lx result=%d error=%lu",
                 title, (unsigned long)nid.uFlags, result ? 1 : 0,
                 (unsigned long)GetLastError());
    }
}

static void NotifyTrayReady(void)
{
    DebugLog(L"NotifyTrayReady shown=%d config_state=%d", g_ready_notified,
             g_config_state);
    UpdateTrayIcon();
    if (g_ready_notified) {
        return;
    }
    g_ready_notified = TRUE;

    if (g_config_state == CONFIG_INVALID) {
        ShowTrayBalloon(
            L"请检查启动命令",
            L"配置文件无法读取或格式无效，已恢复默认命令 cmd.exe。左键单击托盘图标编辑并保存。",
            NIIF_WARNING);
    } else {
        ShowTrayBalloon(
            L"CmdTray 命令行启动器",
            L"已在系统托盘运行。左键编辑启动命令，右键选择启动、停止或退出。",
            NIIF_INFO);
    }
}

static HFONT CreateUiFont(int point_size, int weight, UINT dpi,
                          const WCHAR *face)
{
    LOGFONTW lf;

    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -MulDiv(point_size, (int)dpi, 72);
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_DEFAULT_PRECIS;
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    StringCchCopyW(lf.lfFaceName, ARRAY_LEN(lf.lfFaceName), face);
    return CreateFontIndirectW(&lf);
}

static void UpdateEditorFonts(UINT dpi)
{
    HFONT title = CreateUiFont(15, FW_BOLD, dpi, L"Microsoft YaHei UI");
    HFONT body = CreateUiFont(9, FW_NORMAL, dpi, L"Microsoft YaHei UI");
    HFONT label = CreateUiFont(9, FW_SEMIBOLD, dpi, L"Microsoft YaHei UI");
    HFONT edit = CreateUiFont(11, FW_NORMAL, dpi, L"Consolas");
    HFONT hint = CreateUiFont(9, FW_NORMAL, dpi, L"Microsoft YaHei UI");

    if (g_static_title != NULL) {
        SendMessageW(g_static_title, WM_SETFONT, (WPARAM)title, TRUE);
        SendMessageW(g_static_hint, WM_SETFONT, (WPARAM)hint, TRUE);
        SendMessageW(g_static_label, WM_SETFONT, (WPARAM)label, TRUE);
        SendMessageW(g_static_footer, WM_SETFONT, (WPARAM)hint, TRUE);
        SendMessageW(g_edit_cmd, WM_SETFONT, (WPARAM)edit, TRUE);
        SendMessageW(g_btn_save, WM_SETFONT, (WPARAM)body, TRUE);
        SendMessageW(g_btn_cancel, WM_SETFONT, (WPARAM)body, TRUE);
    }

    DeleteEditorFonts();
    g_font_title = title;
    g_font_body = body;
    g_font_label = label;
    g_font_edit = edit;
    g_font_hint = hint;
    g_editor_dpi = dpi != 0 ? dpi : 96;
}

static void DeleteEditorFonts(void)
{
    if (g_font_title != NULL) {
        DeleteObject(g_font_title);
        g_font_title = NULL;
    }
    if (g_font_body != NULL) {
        DeleteObject(g_font_body);
        g_font_body = NULL;
    }
    if (g_font_label != NULL) {
        DeleteObject(g_font_label);
        g_font_label = NULL;
    }
    if (g_font_edit != NULL) {
        DeleteObject(g_font_edit);
        g_font_edit = NULL;
    }
    if (g_font_hint != NULL) {
        DeleteObject(g_font_hint);
        g_font_hint = NULL;
    }
}

static BOOL CreateEditorWindow(void)
{
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    /* Owned by the hidden tray window, so it has no taskbar button of its
     * own. It is not WS_EX_TOOLWINDOW, which keeps it reachable to screen
     * readers and accessibility tools while it is open. */
    const DWORD ex_style = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    UINT dpi = QuerySystemDpi();
    RECT rect;
    HWND hwnd;

    if (dpi == 0) {
        dpi = 96;
    }
    rect.left = 0;
    rect.top = 0;
    rect.right = ScalePx(660, dpi);
    rect.bottom = ScalePx(232, dpi);
    if (!AdjustWindowRectForDpi(&rect, style, FALSE, ex_style, dpi)) {
        return FALSE;
    }

    hwnd = CreateWindowExW(
        ex_style, WINDOW_CLASS_EDITOR, L"CmdTray - 启动命令", style,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
        rect.bottom - rect.top, g_tray_wnd, NULL, g_instance, NULL);
    if (hwnd == NULL) {
        return FALSE;
    }
    g_editor_wnd = hwnd;
    return TRUE;
}

static void LayoutEditor(HWND hwnd, int width, int height)
{
    UINT dpi = g_editor_dpi != 0 ? g_editor_dpi : 96;
    int margin = ScalePx(24, dpi);
    int gap = ScalePx(10, dpi);
    int content_width = width - margin * 2;
    int button_width = ScalePx(92, dpi);
    int button_height = ScalePx(36, dpi);
    int button_y = ScalePx(176, dpi);
    int cancel_x;
    int save_x;
    int footer_width;

    (void)hwnd;
    (void)height;
    if (content_width <= 0 || g_edit_cmd == NULL) {
        return;
    }

    MoveWindow(g_static_title, margin, ScalePx(18, dpi), content_width,
               ScalePx(30, dpi), TRUE);
    MoveWindow(g_static_hint, margin, ScalePx(51, dpi), content_width,
               ScalePx(22, dpi), TRUE);
    MoveWindow(g_static_label, margin, ScalePx(86, dpi), content_width,
               ScalePx(22, dpi), TRUE);
    MoveWindow(g_edit_cmd, margin, ScalePx(110, dpi), content_width,
               ScalePx(36, dpi), TRUE);

    cancel_x = width - margin - button_width;
    save_x = cancel_x - gap - button_width;
    footer_width = save_x - gap - margin;
    if (footer_width < 0) {
        footer_width = 0;
    }
    MoveWindow(g_static_footer, margin, button_y, footer_width,
               button_height, TRUE);
    MoveWindow(g_btn_save, save_x, button_y, button_width,
               button_height, TRUE);
    MoveWindow(g_btn_cancel, cancel_x, button_y, button_width,
               button_height, TRUE);
}

static void CenterEditorOnCursorMonitor(HWND hwnd)
{
    POINT cursor;
    HMONITOR monitor;
    MONITORINFO info;
    RECT window_rect;
    int width;
    int height;
    int x;
    int y;

    if (!GetCursorPos(&cursor)) {
        cursor.x = 0;
        cursor.y = 0;
    }
    monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    if (monitor == NULL || !GetMonitorInfoW(monitor, &info)) {
        info.rcWork.left = 0;
        info.rcWork.top = 0;
        info.rcWork.right = GetSystemMetrics(SM_CXSCREEN);
        info.rcWork.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    GetWindowRect(hwnd, &window_rect);
    width = window_rect.right - window_rect.left;
    height = window_rect.bottom - window_rect.top;
    x = info.rcWork.left +
        ((info.rcWork.right - info.rcWork.left) - width) / 2;
    y = info.rcWork.top +
        ((info.rcWork.bottom - info.rcWork.top) - height) / 2;
    SetWindowPos(hwnd, NULL, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ShowEditor(void)
{
    BOOL was_visible;

    DebugLog(L"ShowEditor enter visible=%d",
             g_editor_wnd != NULL && IsWindowVisible(g_editor_wnd) ? 1 : 0);
    if (g_editor_wnd == NULL) {
        return;
    }
    was_visible = IsWindowVisible(g_editor_wnd);
    if (!g_editor_positioned) {
        CenterEditorOnCursorMonitor(g_editor_wnd);
        g_editor_positioned = TRUE;
    }
    if (!was_visible) {
        SetWindowTextW(g_edit_cmd, g_command);
    }

    ShowWindow(g_editor_wnd, SW_SHOWNORMAL);

    if (!was_visible) {
        /* Briefly raising the editor makes the popup visible above a busy
         * desktop even when the shell denies foreground activation. */
        SetWindowPos(g_editor_wnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetWindowPos(g_editor_wnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    }

    {
        BOOL foreground = SetForegroundWindow(g_editor_wnd);
        DebugLog(L"ShowEditor foreground=%d visible=%d active=%d",
                 foreground ? 1 : 0, IsWindowVisible(g_editor_wnd) ? 1 : 0,
                 GetForegroundWindow() == g_editor_wnd ? 1 : 0);
    }
    SetFocus(g_edit_cmd);
    if (was_visible) {
        SendMessageW(g_edit_cmd, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
    } else {
        SendMessageW(g_edit_cmd, EM_SETSEL, 0, -1);
    }
}

static void HideEditor(void)
{
    DebugLog(L"HideEditor visible=%d",
             g_editor_wnd != NULL && IsWindowVisible(g_editor_wnd) ? 1 : 0);
    if (g_editor_wnd != NULL && IsWindowVisible(g_editor_wnd)) {
        ShowWindow(g_editor_wnd, SW_HIDE);
    }
}

static void SaveCommandFromEditor(HWND editor)
{
    int length = GetWindowTextLengthW(g_edit_cmd);
    WCHAR *buffer;
    WCHAR detail[1024];
    WCHAR message[1400];
    BOOL changed;
    BOOL should_save;

    if (length <= 0) {
        MessageBoxW(editor, L"启动命令不能为空。", L"CmdTray 命令行启动器",
                    MB_OK | MB_ICONINFORMATION);
        SetFocus(g_edit_cmd);
        return;
    }
    if (length > MAX_COMMAND_CHARS) {
        MessageBoxW(editor, L"启动命令过长，请缩短后重试。",
                    L"CmdTray 命令行启动器", MB_OK | MB_ICONINFORMATION);
        SetFocus(g_edit_cmd);
        return;
    }

    buffer = (WCHAR *)HeapAlloc(GetProcessHeap(), 0,
                                ((size_t)length + 1) * sizeof(WCHAR));
    if (buffer == NULL) {
        MessageBoxW(editor, L"内存不足，无法保存启动命令。",
                    L"CmdTray 命令行启动器", MB_OK | MB_ICONERROR);
        return;
    }
    GetWindowTextW(g_edit_cmd, buffer, length + 1);
    NormalizeCommand(buffer);
    if (buffer[0] == L'\0') {
        HeapFree(GetProcessHeap(), 0, buffer);
        MessageBoxW(editor, L"启动命令不能为空。", L"CmdTray 命令行启动器",
                    MB_OK | MB_ICONINFORMATION);
        SetFocus(g_edit_cmd);
        return;
    }

    changed = wcscmp(buffer, g_command) != 0;
    should_save = changed || !g_command_configured;
    if (should_save) {
        if (!SaveSettings(buffer)) {
            DWORD error = GetLastError();
            FormatWin32Error(error, detail, ARRAY_LEN(detail));
            StringCchPrintfW(
                message, ARRAY_LEN(message),
                L"无法写入配置文件：\n%ls\n\n%ls\n\n请确认程序所在目录可写。",
                g_config_path, detail);
            HeapFree(GetProcessHeap(), 0, buffer);
            MessageBoxW(editor, message, L"保存启动命令失败",
                        MB_OK | MB_ICONERROR);
            return;
        }
        StringCchCopyW(g_command, ARRAY_LEN(g_command), buffer);
        g_command_configured = TRUE;
    }
    HeapFree(GetProcessHeap(), 0, buffer);

    SetWindowTextW(g_edit_cmd, g_command);
    HideEditor();
    if (should_save) {
        UpdateTrayIcon();
        if (g_run.job != NULL) {
            ShowTrayBalloon(L"启动命令已保存",
                            changed ? L"新命令将在下次启动时生效；当前运行的进程不受影响。"
                                    : L"配置已保存；当前运行的进程不受影响。",
                            NIIF_INFO);
        } else {
            ShowTrayBalloon(
                L"启动命令已保存",
                L"右键单击托盘图标，选择“启动”即可运行新命令。",
                NIIF_INFO);
        }
    }
}

static void ShowTrayMenu(int x, int y)
{
    HMENU menu;
    BOOL running = g_run.job != NULL;
    BOOL console_shown = IsConsoleWindowShown();
    UINT command;

    menu = CreatePopupMenu();
    if (menu == NULL) {
        return;
    }
    AppendMenuW(menu, MF_STRING | (running ? MF_GRAYED : 0),
                IDM_START, L"启动");
    AppendMenuW(menu, MF_STRING | (running ? 0 : MF_GRAYED),
                IDM_STOP, L"停止");
    AppendMenuW(menu, MF_STRING | (running ? 0 : MF_GRAYED),
                IDM_TOGGLE_CONSOLE, console_shown ? L"隐藏" : L"显示");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");
    SetMenuDefaultItem(menu, running ? IDM_STOP : IDM_START, FALSE);

    /* Required by TrackPopupMenu so that clicking elsewhere dismisses it. */
    SetForegroundWindow(g_tray_wnd);
    command = (UINT)TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, x, y,
        g_tray_wnd, NULL);
    DestroyMenu(menu);
    PostMessageW(g_tray_wnd, WM_NULL, 0, 0);

    if (command != 0) {
        HandleMenuCommand(command);
    }
}

static void StartProcess(void)
{
    WCHAR system_dir[1024];
    WCHAR cmd_exe[1200];
    WCHAR cmdline[MAX_COMMAND_CHARS + 1200];
    WCHAR detail[768];
    WCHAR info[512];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process_info;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    HANDLE job;
    DWORD error;
    UINT length;

    if (g_run.job != NULL) {
        StringCchPrintfW(info, ARRAY_LEN(info),
                         L"已有启动命令正在运行（PID %lu）。",
                         (unsigned long)g_run.pid);
        ShowTrayBalloon(L"已在运行", info, NIIF_INFO);
        return;
    }
    if (g_command[0] == L'\0') {
        ShowEditor();
        return;
    }

    length = GetSystemDirectoryW(system_dir, (UINT)ARRAY_LEN(system_dir));
    if (length == 0 || length >= ARRAY_LEN(system_dir) ||
        FAILED(StringCchPrintfW(cmd_exe, ARRAY_LEN(cmd_exe),
                                L"%ls\\cmd.exe", system_dir))) {
        ShowErrorBox(NULL, L"启动失败",
                     L"无法确定 Windows 系统目录中的 cmd.exe。");
        return;
    }

    /* /d skips AutoRun, /s makes cmd remove exactly the outer quote pair,
     * and /c runs the command and then exits. */
    if (FAILED(StringCchPrintfW(cmdline, ARRAY_LEN(cmdline),
                                L"\"%ls\" /d /s /c \"%ls\"",
                                cmd_exe, g_command))) {
        ShowErrorBox(NULL, L"启动失败",
                     L"完整命令行超过 Windows 的长度限制，请缩短启动命令。");
        return;
    }

    job = CreateJobObjectW(NULL, NULL);
    if (job == NULL) {
        error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        {
            WCHAR message[1024];
            StringCchPrintfW(message, ARRAY_LEN(message),
                             L"无法创建用于管理进程树的作业对象。\n%ls", detail);
            ShowErrorBox(NULL, L"启动失败", message);
        }
        return;
    }

    ZeroMemory(&limits, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                 &limits, sizeof(limits))) {
        error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        CloseHandle(job);
        {
            WCHAR message[1024];
            StringCchPrintfW(message, ARRAY_LEN(message),
                             L"无法配置用于管理进程树的作业对象。\n%ls", detail);
            ShowErrorBox(NULL, L"启动失败", message);
        }
        return;
    }

    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    ZeroMemory(&process_info, sizeof(process_info));

    /* CREATE_NEW_CONSOLE + SW_HIDE gives cmd.exe a real, initially hidden
     * console window owned by the classic console host. (The Windows Terminal
     * handoff is skipped for a hidden console.) Keeping the window means the
     * tray menu can later show it for logs and hide it again. The process
     * starts suspended so it cannot spawn anything before joining the job. */
    if (!CreateProcessW(cmd_exe, cmdline, NULL, NULL, FALSE,
                        CREATE_NEW_CONSOLE | CREATE_SUSPENDED, NULL, g_app_dir,
                        &startup, &process_info)) {
        error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        CloseHandle(job);
        {
            WCHAR message[1024];
            StringCchPrintfW(message, ARRAY_LEN(message),
                             L"无法通过 cmd.exe 启动命令。\n%ls\n\n命令：%ls",
                             detail, g_command);
            ShowErrorBox(NULL, L"启动失败", message);
        }
        return;
    }

    if (!AssignProcessToJobObject(job, process_info.hProcess)) {
        error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        TerminateProcess(process_info.hProcess, 1);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        CloseHandle(job);
        {
            WCHAR message[1024];
            StringCchPrintfW(
                message, ARRAY_LEN(message),
                L"无法把新进程加入作业对象，已取消启动。\n%ls", detail);
            ShowErrorBox(NULL, L"启动失败", message);
        }
        return;
    }

    if (ResumeThread(process_info.hThread) == (DWORD)-1) {
        error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        TerminateJobObject(job, 1);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        CloseHandle(job);
        {
            WCHAR message[1024];
            StringCchPrintfW(message, ARRAY_LEN(message),
                             L"无法恢复新进程的运行。\n%ls", detail);
            ShowErrorBox(NULL, L"启动失败", message);
        }
        return;
    }
    CloseHandle(process_info.hThread);

    {
        HWND console_window = FindProcessConsoleWindow(
            process_info.dwProcessId, process_info.hProcess, 50, 10);
        if (console_window != NULL) {
            /* SW_HIDE was requested at creation; enforce it once more in case
             * a console host chose to ignore the startup show state. */
            ShowWindow(console_window, SW_HIDE);
        }

        ZeroMemory(&g_run, sizeof(g_run));
        g_run.job = job;
        g_run.process = process_info.hProcess;
        g_run.pid = process_info.dwProcessId;
        g_run.console = console_window;
        g_last_active_processes = (DWORD)-1;
        DebugLog(L"StartProcess created pid=%lu console=%p hidden=%d command=%ls",
                 (unsigned long)g_run.pid, (void *)console_window,
                 IsConsoleWindowShown() ? 0 : 1, g_command);
        SetTimer(g_tray_wnd, IDT_MONITOR, 250, NULL);
        UpdateTrayIcon();
    }

    StringCchPrintfW(
        info, ARRAY_LEN(info),
        L"PID %lu。右键单击托盘图标可显示或隐藏命令窗口，也可停止它。",
        (unsigned long)g_run.pid);
    ShowTrayBalloon(L"启动命令已执行", info, NIIF_INFO);
}

/* Attach to the console of the command we started, ask for its window handle,
 * and immediately detach. Our process is a GUI program with no console of its
 * own; AttachConsole lets us recover the HWND owned by the console host. */
static HWND FindProcessConsoleWindow(DWORD pid, HANDLE process, int attempts,
                                     DWORD delay_ms)
{
    int attempt;

    for (attempt = 0; attempt < attempts; ++attempt) {
        HWND console = NULL;

        if (AttachConsole(pid)) {
            console = GetConsoleWindow();
            FreeConsole();
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            /* Detach from any console inherited from an unusual launcher and
             * try once more. A normal GUI launch has no console at all. */
            FreeConsole();
            if (AttachConsole(pid)) {
                console = GetConsoleWindow();
                FreeConsole();
            }
        }
        if (console != NULL) {
            return console;
        }
        /* Very short commands (for example "exit /b 7") can terminate before
         * a console window exists. Do not keep the UI blocked for those. */
        if (process != NULL && WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
            break;
        }
        if (delay_ms != 0 && attempt + 1 < attempts) {
            Sleep(delay_ms);
        }
    }
    return NULL;
}

static BOOL IsConsoleWindowShown(void)
{
    return g_run.job != NULL && g_run.console != NULL &&
           IsWindow(g_run.console) && IsWindowVisible(g_run.console);
}

static void ToggleConsoleWindow(void)
{
    HWND console;
    BOOL was_visible;
    BOOL now_visible;

    if (g_run.job == NULL) {
        return;
    }

    console = g_run.console;
    if (console == NULL || !IsWindow(console)) {
        /* The window may have been slow to initialize during Start. */
        console = FindProcessConsoleWindow(g_run.pid, g_run.process, 1, 0);
        if (console == NULL) {
            ShowTrayBalloon(
                L"命令窗口不可用",
                L"没有找到正在运行的命令所对应的控制台窗口。",
                NIIF_WARNING);
            return;
        }
        g_run.console = console;
        ShowWindow(console, SW_HIDE);
    }

    was_visible = IsWindowVisible(console);
    if (was_visible) {
        ShowWindow(console, SW_HIDE);
    } else {
        ShowWindow(console, SW_SHOWNORMAL);
        SetWindowPos(console, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(console);
    }
    now_visible = IsWindowVisible(console);
    DebugLog(L"ToggleConsoleWindow hwnd=%p visible=%d->%d",
             (void *)console, was_visible ? 1 : 0, now_visible ? 1 : 0);
    if (now_visible == was_visible) {
        ShowTrayBalloon(
            L"无法切换命令窗口",
            was_visible ? L"无法隐藏当前命令窗口。"
                        : L"无法显示当前命令窗口。",
            NIIF_WARNING);
    }
}

static void StopProcess(BOOL silent)
{
    DWORD pid;
    BOOL terminated;
    DWORD error = ERROR_SUCCESS;
    WCHAR detail[768];
    WCHAR info[512];

    if (g_run.job == NULL) {
        if (!silent) {
            ShowTrayBalloon(L"当前未运行",
                            L"没有由本工具启动的进程。", NIIF_INFO);
        }
        return;
    }

    pid = g_run.pid;
    DebugLog(L"StopProcess pid=%lu silent=%d", (unsigned long)pid, silent ? 1 : 0);
    KillTimer(g_tray_wnd, IDT_MONITOR);
    terminated = TerminateJobObject(g_run.job, 1);
    if (!terminated) {
        error = GetLastError();
    }
    /* Closing the last job handle also invokes KILL_ON_JOB_CLOSE, which is a
     * fallback if TerminateJobObject itself reported an error. */
    CloseHandle(g_run.process);
    CloseHandle(g_run.job);
    ZeroMemory(&g_run, sizeof(g_run));
    UpdateTrayIcon();

    if (!silent) {
        if (terminated) {
            StringCchPrintfW(info, ARRAY_LEN(info),
                             L"已终止由本工具启动的进程树（PID %lu）。",
                             (unsigned long)pid);
            ShowTrayBalloon(L"已停止", info, NIIF_INFO);
        } else {
            FormatWin32Error(error, detail, ARRAY_LEN(detail));
            StringCchPrintfW(info, ARRAY_LEN(info),
                             L"已关闭作业对象；Windows 报告：%ls", detail);
            ShowTrayBalloon(L"停止时出现错误", info, NIIF_WARNING);
        }
    }
}

static void CheckRunningProcess(void)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting;
    DWORD exit_code = 0;
    DWORD pid;
    WCHAR info[512];

    if (g_run.job == NULL) {
        KillTimer(g_tray_wnd, IDT_MONITOR);
        return;
    }

    ZeroMemory(&accounting, sizeof(accounting));
    if (!QueryInformationJobObject(g_run.job, JobObjectBasicAccountingInformation,
                                   &accounting, sizeof(accounting), NULL)) {
        DWORD error = GetLastError();
        WCHAR detail[768];
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StopProcess(TRUE);
        StringCchPrintfW(info, ARRAY_LEN(info),
                         L"无法查询运行状态，已停止相关进程。%ls", detail);
        ShowTrayBalloon(L"运行状态检查失败", info, NIIF_ERROR);
        return;
    }
    if (accounting.ActiveProcesses != g_last_active_processes) {
        DebugLog(L"Job active processes=%lu", (unsigned long)accounting.ActiveProcesses);
        g_last_active_processes = accounting.ActiveProcesses;
    }
    if (accounting.ActiveProcesses != 0) {
        return;
    }

    pid = g_run.pid;
    if (!GetExitCodeProcess(g_run.process, &exit_code)) {
        exit_code = (DWORD)-1;
    }
    DebugLog(L"Job finished pid=%lu exit=%lu", (unsigned long)pid,
             (unsigned long)exit_code);
    CloseHandle(g_run.process);
    CloseHandle(g_run.job);
    ZeroMemory(&g_run, sizeof(g_run));
    KillTimer(g_tray_wnd, IDT_MONITOR);
    UpdateTrayIcon();

    if (exit_code == 0) {
        StringCchPrintfW(info, ARRAY_LEN(info),
                         L"启动命令已执行完毕（PID %lu，退出码 0）。",
                         (unsigned long)pid);
        ShowTrayBalloon(L"已退出", info, NIIF_INFO);
    } else {
        StringCchPrintfW(
            info, ARRAY_LEN(info),
            L"PID %lu 已退出，退出码 %lu。请检查启动命令或查看命令窗口的输出。",
            (unsigned long)pid, (unsigned long)exit_code);
        ShowTrayBalloon(L"进程已退出", info, NIIF_WARNING);
    }
}

static void HandleMenuCommand(UINT command)
{
    switch (command) {
    case IDM_START:
        StartProcess();
        break;
    case IDM_STOP:
        StopProcess(FALSE);
        break;
    case IDM_TOGGLE_CONSOLE:
        ToggleConsoleWindow();
        break;
    case IDM_EXIT:
        ExitApplication();
        break;
    default:
        break;
    }
}

static void ExitApplication(void)
{
    if (g_run.job != NULL) {
        StopProcess(TRUE);
    }
    if (g_tray_wnd != NULL) {
        KillTimer(g_tray_wnd, IDT_MONITOR);
        KillTimer(g_tray_wnd, IDT_RETRY_ICON);
    }
    RemoveTrayIcon();
    if (g_editor_wnd != NULL) {
        DestroyWindow(g_editor_wnd);
        g_editor_wnd = NULL;
    }
    if (g_tray_wnd != NULL) {
        DestroyWindow(g_tray_wnd);
        g_tray_wnd = NULL;
    }
}

static LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wParam,
                                      LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        UINT dpi = QueryWindowDpi(hwnd);
        g_editor_dpi = dpi;

        g_static_title = CreateWindowExW(
            0, L"STATIC", L"编辑启动命令",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, NULL, g_instance, NULL);
        g_static_hint = CreateWindowExW(
            0, L"STATIC", L"命令通过 cmd.exe 执行，工作目录为程序所在目录。",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, NULL, g_instance, NULL);
        g_static_label = CreateWindowExW(
            0, L"STATIC", L"启动命令",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, NULL, g_instance, NULL);
        g_edit_cmd = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_COMMAND_EDIT,
            g_instance, NULL);
        g_static_footer = CreateWindowExW(
            0, L"STATIC", L"Enter 保存  ·  Esc 取消",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE,
            0, 0, 10, 10, hwnd, NULL, g_instance, NULL);
        g_btn_save = CreateWindowExW(
            0, L"BUTTON", L"保存",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDOK, g_instance, NULL);
        g_btn_cancel = CreateWindowExW(
            0, L"BUTTON", L"取消",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDCANCEL, g_instance, NULL);

        if (g_static_title == NULL || g_static_hint == NULL ||
            g_static_label == NULL || g_edit_cmd == NULL ||
            g_static_footer == NULL || g_btn_save == NULL ||
            g_btn_cancel == NULL) {
            return -1;
        }

        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_icon_window_big);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_icon_window_small);
        SendMessageW(g_edit_cmd, EM_SETLIMITTEXT, (WPARAM)MAX_COMMAND_CHARS, 0);
        SendMessageW(
            g_edit_cmd, EM_SETCUEBANNER, (WPARAM)TRUE,
            (LPARAM)L"例如：python.exe app.py --port 8080");
        UpdateEditorFonts(dpi);
        SetWindowTextW(g_edit_cmd, g_command);
        LayoutEditor(hwnd, ScalePx(660, dpi), ScalePx(232, dpi));
        return 0;
    }
    case WM_SIZE:
        if (g_edit_cmd != NULL) {
            LayoutEditor(hwnd, LOWORD(lParam), HIWORD(lParam));
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT *suggested = (const RECT *)lParam;
        UINT dpi = HIWORD(wParam);
        if (dpi != 0) {
            UpdateEditorFonts(dpi);
        }
        if (suggested != NULL) {
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        {
            RECT client;
            GetClientRect(hwnd, &client);
            LayoutEditor(hwnd, client.right - client.left,
                         client.bottom - client.top);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wParam;
        HWND control = (HWND)lParam;
        COLORREF color = RGB(55, 65, 81);

        if (control == g_static_title) {
            color = RGB(17, 24, 39);
        } else if (control == g_static_hint || control == g_static_footer) {
            color = RGB(100, 116, 139);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        DebugLog(L"Editor WM_COMMAND id=%u notify=%u lParam=%p", id,
                 HIWORD(wParam), (void *)lParam);
        if (id == IDOK) {
            if (lParam == 0 || HIWORD(wParam) == BN_CLICKED) {
                SaveCommandFromEditor(hwnd);
            }
            return 0;
        }
        if (id == IDCANCEL) {
            HideEditor();
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DebugLog(L"Editor WM_CLOSE");
        HideEditor();
        return 0;
    case WM_SHOWWINDOW:
        DebugLog(L"Editor WM_SHOWWINDOW=%d", wParam != 0 ? 1 : 0);
        break;
    case WM_ACTIVATE:
        DebugLog(L"Editor WM_ACTIVATE state=%u", LOWORD(wParam));
        break;
    case WM_KILLFOCUS:
        DebugLog(L"Editor WM_KILLFOCUS new=%p", (void *)wParam);
        break;
    case WM_SETFOCUS:
        DebugLog(L"Editor WM_SETFOCUS old=%p", (void *)wParam);
        break;
    case WM_DESTROY:
        DebugLog(L"Editor WM_DESTROY");
        DeleteEditorFonts();
        g_static_title = NULL;
        g_static_hint = NULL;
        g_static_label = NULL;
        g_static_footer = NULL;
        g_edit_cmd = NULL;
        g_btn_save = NULL;
        g_btn_cancel = NULL;
        return 0;
    case WM_NCDESTROY:
        if (g_editor_wnd == hwnd) {
            g_editor_wnd = NULL;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam,
                                    LPARAM lParam)
{
    if (g_taskbar_created_msg != 0 && msg == g_taskbar_created_msg) {
        g_tray_added = FALSE;
        g_ready_notified = FALSE;
        if (AddTrayIcon()) {
            KillTimer(hwnd, IDT_RETRY_ICON);
            NotifyTrayReady();
        } else {
            SetTimer(hwnd, IDT_RETRY_ICON, 2000, NULL);
        }
        return 0;
    }

    switch (msg) {
    case WM_TRAY_CALLBACK: {
        UINT event = LOWORD(lParam);
        if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
            POINT cursor;
            if (!GetCursorPos(&cursor)) {
                cursor.x = 0;
                cursor.y = 0;
            }
            ShowTrayMenu(cursor.x, cursor.y);
        } else if (event == NIN_SELECT || event == NIN_KEYSELECT ||
                   event == WM_LBUTTONUP || event == NIN_BALLOONUSERCLICK) {
            ShowEditor();
        }
        return 0;
    }
    case WM_SHOW_EDITOR:
        ShowEditor();
        return 0;
    case WM_COMMAND:
        HandleMenuCommand(LOWORD(wParam));
        return 0;
    case WM_TIMER:
        if (wParam == IDT_MONITOR) {
            if (g_run.job != NULL) {
                CheckRunningProcess();
            } else {
                KillTimer(hwnd, IDT_MONITOR);
            }
            return 0;
        }
        if (wParam == IDT_RETRY_ICON) {
            DebugLog(L"Tray retry timer tick added=%d", g_tray_added);
            if (!g_tray_added && AddTrayIcon()) {
                KillTimer(hwnd, IDT_RETRY_ICON);
                NotifyTrayReady();
            }
            return 0;
        }
        break;
    case WM_ENDSESSION:
        if (wParam != 0 && g_run.job != NULL) {
            StopProcess(TRUE);
        }
        return 0;
    case WM_CLOSE:
        ExitApplication();
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_MONITOR);
        KillTimer(hwnd, IDT_RETRY_ICON);
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (g_tray_wnd == hwnd) {
            g_tray_wnd = NULL;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                    PWSTR command_line, int show_command)
{
    HANDLE mutex;
    INITCOMMONCONTROLSEX common_controls;
    MSG msg;
    BOOL got_message = FALSE;
    int exit_code = 1;
    WCHAR detail[768];
    WCHAR message[1024];

    (void)hPrevInstance;
    (void)command_line;
    (void)show_command;
    g_instance = hInstance;
    {
        DWORD debug_length = GetEnvironmentVariableW(
            L"CMD_TRAY_DEBUG_LOG", g_debug_log_path,
            (DWORD)ARRAY_LEN(g_debug_log_path));
        if (debug_length > 0 && debug_length < ARRAY_LEN(g_debug_log_path)) {
            g_debug_logging = TRUE;
            DebugLog(L"WinMain start pid=%lu",
                     (unsigned long)GetCurrentProcessId());
        }
    }
    {
        DWORD integrity_rid = QueryProcessIntegrityRid();
        if (integrity_rid < (DWORD)SECURITY_MANDATORY_MEDIUM_RID) {
            DebugLog(L"Startup refused: low process integrity RID=0x%lX",
                     (unsigned long)integrity_rid);
            ShowLowIntegrityMessage();
            return 1;
        }
    }

    InitializePaths();
    if (g_config_path[0] == L'\0') {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(
            message, ARRAY_LEN(message),
            L"无法确定程序所在目录和配置文件位置。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }

    /* The mutex name is derived from the executable's folder. A copy in a
     * different folder can run concurrently; another launch from this same
     * folder only wakes this instance's editor. */
    mutex = CreateMutexW(NULL, FALSE, g_instance_mutex_name);
    if (mutex == NULL) {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(message, ARRAY_LEN(message),
                         L"无法创建单实例互斥体。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        NotifyExistingInstance();
        return 0;
    }
    g_instance_mutex = mutex;

    common_controls.dwSize = sizeof(common_controls);
    common_controls.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&common_controls);
    g_taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");
    LoadDpiFunctions();

    g_config_state = LoadSettings();
    g_command_configured = (g_config_state == CONFIG_OK);
    DebugLog(L"LoadSettings result=%d configured=%d command=%ls",
             g_config_state, g_command_configured ? 1 : 0, g_command);
    if (!LoadAppIcons()) {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(message, ARRAY_LEN(message),
                         L"无法加载程序图标资源。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }
    if (!RegisterAppClasses()) {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(message, ARRAY_LEN(message),
                         L"无法注册窗口类。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }

    /* This top-level window stays hidden. It receives the TaskbarCreated
     * broadcast and owns the editor and the notification icon. */
    g_tray_wnd = CreateWindowExW(
        0, WINDOW_CLASS_TRAY, g_tray_window_title, WS_OVERLAPPED,
        0, 0, 0, 0, NULL, NULL, g_instance, NULL);
    if (g_tray_wnd == NULL) {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(message, ARRAY_LEN(message),
                         L"无法创建托盘消息窗口。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }

    if (!CreateEditorWindow()) {
        DWORD error = GetLastError();
        FormatWin32Error(error, detail, ARRAY_LEN(detail));
        StringCchPrintfW(message, ARRAY_LEN(message),
                         L"无法创建启动命令编辑窗口。\n%ls", detail);
        ShowErrorBox(NULL, L"CmdTray 命令行启动器", message);
        goto cleanup;
    }

    if (AddTrayIcon()) {
        NotifyTrayReady();
    } else {
        /* The taskbar may not be ready yet at sign-in. Keep trying quietly;
         * TaskbarCreated also triggers a retry after an Explorer restart. */
        SetTimer(g_tray_wnd, IDT_RETRY_ICON, 2000, NULL);
    }

    while ((got_message = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        if (g_editor_wnd != NULL && IsWindowVisible(g_editor_wnd) &&
            IsDialogMessageW(g_editor_wnd, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    exit_code = (got_message == -1) ? 1 : (int)msg.wParam;

cleanup:
    if (g_editor_wnd != NULL && IsWindow(g_editor_wnd)) {
        DestroyWindow(g_editor_wnd);
        g_editor_wnd = NULL;
    }
    if (g_tray_wnd != NULL && IsWindow(g_tray_wnd)) {
        if (g_run.job != NULL) {
            StopProcess(TRUE);
        }
        RemoveTrayIcon();
        DestroyWindow(g_tray_wnd);
        g_tray_wnd = NULL;
    }
    DestroyAppIcons();
    if (g_instance_mutex != NULL) {
        CloseHandle(g_instance_mutex);
        g_instance_mutex = NULL;
    }
    return exit_code;
}
