"""End-to-end smoke tests for CmdTray.exe.

The test drives the application's real windows and messages. It does not move
the mouse or synthesize keyboard input. Menu entries are opened and inspected
through the real TrackPopupMenu window; because input synthesis is avoided,
commands are then posted to the tray window with the same IDs that
TrackPopupMenu returns.

This test uses a private copy of the executable in build/smoke test (a path
with a space on purpose), so the portable settings.ini in dist/ is never
touched.
"""

from __future__ import annotations

import ctypes
import os
import shutil
import subprocess
import sys
import time
from collections import defaultdict
from ctypes import wintypes
from dataclasses import dataclass
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
DIST_EXE = ROOT / "dist" / "CmdTray.exe"
BUILD_DIR = ROOT / "build"
WORK_DIR = BUILD_DIR / "smoke test"
TEST_EXE = WORK_DIR / "CmdTray.exe"
CONFIG_FILE = WORK_DIR / "settings.ini"
DEBUG_LOG = WORK_DIR / "debug.log"

DEFAULT_COMMAND = "cmd.exe"
START = "\u542f\u52a8"   # 启动
STOP = "\u505c\u6b62"    # 停止
EXIT = "\u9000\u51fa"    # 退出
SHOW = "\u663e\u793a"    # 显示
HIDE = "\u9690\u85cf"    # 隐藏

TRAY_CLASS = "CmdTray.HiddenWindow"
EDITOR_CLASS = "CmdTray.EditorWindow"
WM_TRAY_CALLBACK = 0x8001
WM_SHOW_EDITOR = 0x8002
WM_CONTEXTMENU = 0x007B
WM_CANCELMODE = 0x001F
WM_COMMAND = 0x0111
WM_CLOSE = 0x0010
WM_SETTEXT = 0x000C
WM_GETTEXT = 0x000D
WM_GETTEXTLENGTH = 0x000E
NIN_SELECT = 0x0400
IDM_START = 41001
IDM_STOP = 41002
IDM_EXIT = 41003
IDM_TOGGLE_CONSOLE = 41004
IDOK = 1
IDC_COMMAND_EDIT = 1001
BM_CLICK = 0x00F5
MN_GETHMENU = 0x01E1
MF_BYPOSITION = 0x0400
MF_GRAYED = 0x0001
MF_DISABLED = 0x0002
MF_SEPARATOR = 0x0800
DETACHED_PROCESS = 0x00000008
CREATE_NEW_PROCESS_GROUP = 0x00000200
TH32CS_SNAPPROCESS = 0x00000002
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

user32.FindWindowW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR]
user32.FindWindowW.restype = wintypes.HWND
user32.EnumWindows.argtypes = [EnumWindowsProc, wintypes.LPARAM]
user32.EnumWindows.restype = wintypes.BOOL
user32.GetWindowThreadProcessId.argtypes = [
    wintypes.HWND, ctypes.POINTER(wintypes.DWORD),
]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.IsWindow.argtypes = [wintypes.HWND]
user32.IsWindow.restype = wintypes.BOOL
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.GetWindowRect.restype = wintypes.BOOL
user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
user32.GetDlgItem.restype = wintypes.HWND
user32.PostMessageW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
]
user32.PostMessageW.restype = wintypes.BOOL
user32.SendMessageW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
]
user32.SendMessageW.restype = ctypes.c_ssize_t
user32.GetMenuStringW.argtypes = [
    wintypes.HMENU, wintypes.UINT, wintypes.LPWSTR, ctypes.c_int, wintypes.UINT,
]
user32.GetMenuStringW.restype = ctypes.c_int
user32.GetMenuState.argtypes = [wintypes.HMENU, wintypes.UINT, wintypes.UINT]
user32.GetMenuState.restype = wintypes.UINT
user32.GetMenuItemCount.argtypes = [wintypes.HMENU]
user32.GetMenuItemCount.restype = ctypes.c_int
user32.GetMenuDefaultItem.argtypes = [wintypes.HMENU, wintypes.UINT, wintypes.UINT]
user32.GetMenuDefaultItem.restype = wintypes.UINT

kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.QueryFullProcessImageNameW.argtypes = [
    wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
    ctypes.POINTER(wintypes.DWORD),
]
kernel32.QueryFullProcessImageNameW.restype = wintypes.BOOL

advapi32 = ctypes.WinDLL("advapi32", use_last_error=True)
TOKEN_QUERY = 0x0008
TOKEN_INTEGRITY_LEVEL = 25
INTEGRITY_MEDIUM = 0x2000
advapi32.OpenProcessToken.argtypes = [
    wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE),
]
advapi32.OpenProcessToken.restype = wintypes.BOOL
advapi32.GetTokenInformation.argtypes = [
    wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
]
advapi32.GetTokenInformation.restype = wintypes.BOOL
advapi32.GetSidSubAuthorityCount.argtypes = [ctypes.c_void_p]
advapi32.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
advapi32.GetSidSubAuthority.argtypes = [ctypes.c_void_p, wintypes.DWORD]
advapi32.GetSidSubAuthority.restype = ctypes.POINTER(wintypes.DWORD)


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("cntUsage", wintypes.DWORD),
        ("th32ProcessID", wintypes.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t),
        ("th32ModuleID", wintypes.DWORD),
        ("cntThreads", wintypes.DWORD),
        ("th32ParentProcessID", wintypes.DWORD),
        ("pcPriClassBase", wintypes.LONG),
        ("dwFlags", wintypes.DWORD),
        ("szExeFile", wintypes.WCHAR * 260),
    ]


kernel32.Process32FirstW.argtypes = [
    wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W),
]
kernel32.Process32FirstW.restype = wintypes.BOOL
kernel32.Process32NextW.argtypes = [
    wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W),
]
kernel32.Process32NextW.restype = wintypes.BOOL


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def process_integrity_rid(pid: int) -> int:
    process = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not process:
        raise OSError(f"OpenProcess({pid}) failed: {ctypes.get_last_error()}")
    token = wintypes.HANDLE()
    try:
        if not advapi32.OpenProcessToken(process, TOKEN_QUERY, ctypes.byref(token)):
            raise OSError(f"OpenProcessToken({pid}) failed: {ctypes.get_last_error()}")
        needed = wintypes.DWORD()
        advapi32.GetTokenInformation(
            token, TOKEN_INTEGRITY_LEVEL, None, 0, ctypes.byref(needed)
        )
        buffer = ctypes.create_string_buffer(needed.value)
        if not advapi32.GetTokenInformation(
            token, TOKEN_INTEGRITY_LEVEL, buffer, needed, ctypes.byref(needed)
        ):
            raise OSError(f"GetTokenInformation({pid}) failed: {ctypes.get_last_error()}")
        sid = ctypes.c_void_p.from_buffer(buffer).value
        count = advapi32.GetSidSubAuthorityCount(sid).contents.value
        return advapi32.GetSidSubAuthority(sid, count - 1).contents.value
    finally:
        if token:
            kernel32.CloseHandle(token)
        kernel32.CloseHandle(process)


def wait_until(predicate, timeout: float, description: str, interval: float = 0.05):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    raise AssertionError(f"timed out waiting for {description}")


def window_class(hwnd: int) -> str:
    buffer = ctypes.create_unicode_buffer(256)
    user32.GetClassNameW(hwnd, buffer, len(buffer))
    return buffer.value


def window_text(hwnd: int) -> str:
    buffer = ctypes.create_unicode_buffer(1024)
    user32.GetWindowTextW(hwnd, buffer, len(buffer))
    return buffer.value


def pid_of(hwnd: int) -> int:
    pid = wintypes.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return pid.value


def windows_for_pid(pid: int, visible_only: bool = False) -> list[int]:
    result: list[int] = []

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        if pid_of(hwnd) == pid and (not visible_only or user32.IsWindowVisible(hwnd)):
            result.append(hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return result


def console_windows_in_tree(tray_pid: int) -> tuple[list[int], set[int]]:
    """Return hidden or visible classic console windows owned by the job tree."""

    table = process_table()
    tree = descendants(table, tray_pid)
    found: list[int] = []

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        if pid_of(hwnd) in tree and window_class(hwnd) == "ConsoleWindowClass":
            found.append(hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return found, tree


def wait_for_console_window(tray_pid: int, timeout: float = 4.0) -> int:
    def probe():
        windows, _tree = console_windows_in_tree(tray_pid)
        return windows[0] if windows else 0

    return wait_until(probe, timeout, "command console window (hidden or visible)")


def find_window(class_name: str, pid: int | None = None) -> int:
    if pid is None:
        return user32.FindWindowW(class_name, None)
    for hwnd in windows_for_pid(pid):
        if window_class(hwnd) == class_name:
            return hwnd
    return 0


def process_image_path(pid: int) -> str:
    process = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not process:
        return ""
    try:
        buffer = ctypes.create_unicode_buffer(32768)
        length = wintypes.DWORD(len(buffer))
        if not kernel32.QueryFullProcessImageNameW(
            process, 0, buffer, ctypes.byref(length)
        ):
            return ""
        return buffer.value
    finally:
        kernel32.CloseHandle(process)


@dataclass(frozen=True)
class ProcessInfo:
    parent: int
    name: str


def process_table() -> dict[int, ProcessInfo]:
    snapshot = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snapshot == INVALID_HANDLE_VALUE or not snapshot:
        raise ctypes.WinError(ctypes.get_last_error())
    table: dict[int, ProcessInfo] = {}
    entry = PROCESSENTRY32W()
    entry.dwSize = ctypes.sizeof(entry)
    try:
        ok = kernel32.Process32FirstW(snapshot, ctypes.byref(entry))
        while ok:
            table[entry.th32ProcessID] = ProcessInfo(
                entry.th32ParentProcessID, entry.szExeFile.lower()
            )
            ok = kernel32.Process32NextW(snapshot, ctypes.byref(entry))
    finally:
        kernel32.CloseHandle(snapshot)
    return table


def descendants(table: dict[int, ProcessInfo], root_pid: int) -> set[int]:
    children: dict[int, list[int]] = defaultdict(list)
    for pid, info in table.items():
        children[info.parent].append(pid)
    found: set[int] = set()
    stack = list(children.get(root_pid, ()))
    while stack:
        pid = stack.pop()
        if pid in found:
            continue
        found.add(pid)
        stack.extend(children.get(pid, ()))
    return found


def wait_for_command_tree(tray_pid: int, timeout: float = 6.0) -> tuple[set[int], dict[int, str]]:
    """Wait for root cmd -> leaf cmd -> ping from tree_root.cmd."""

    def probe():
        table = process_table()
        tree = descendants(table, tray_pid)
        names = [table[pid].name for pid in tree if pid in table]
        if names.count("cmd.exe") >= 2 and names.count("ping.exe") >= 1:
            return tree, {pid: table[pid].name for pid in tree}
        return None

    return wait_until(probe, timeout, "tree_root.cmd process tree (2 cmd + ping)")


def get_window_text_message(hwnd: int) -> str:
    length = user32.SendMessageW(hwnd, WM_GETTEXTLENGTH, 0, 0)
    buffer = ctypes.create_unicode_buffer(length + 1)
    user32.SendMessageW(hwnd, WM_GETTEXT, length + 1, ctypes.addressof(buffer))
    return buffer.value


def set_window_text_message(hwnd: int, text: str) -> None:
    # SetWindowTextW cannot change controls owned by another process; send
    # WM_SETTEXT explicitly, just as an accessibility client would.
    buffer = ctypes.create_unicode_buffer(text)
    check(bool(user32.SendMessageW(hwnd, WM_SETTEXT, 0, ctypes.addressof(buffer))),
          "could not set edit control text")


def tray_tooltip_lines(log_path: Path = DEBUG_LOG) -> list[str]:
    if not log_path.exists():
        return []
    text = log_path.read_text(encoding="utf-8-sig", errors="replace")
    return [
        line.split("TrayTooltip: ", 1)[1]
        for line in text.splitlines()
        if "TrayTooltip: " in line
    ]


def tooltip_executable(flattened_tooltip: str) -> str | None:
    for part in flattened_tooltip.split(" | "):
        if part.startswith("命令："):
            return part[len("命令："):]
    return None


def wait_for_tooltip_in_log(log_path: Path, previous_count: int,
                            expected_executable: str | None,
                            timeout: float = 3.0) -> str:
    def probe():
        lines = tray_tooltip_lines(log_path)
        if len(lines) <= previous_count:
            return None
        if tooltip_executable(lines[-1]) == expected_executable:
            return lines[-1]
        return None

    return wait_until(
        probe, timeout,
        f"tooltip update with executable label {expected_executable!r}",
    )


def wait_for_tooltip_update(app: "TrayApp", previous_count: int,
                            expected_executable: str | None,
                            timeout: float = 3.0) -> str:
    return wait_for_tooltip_in_log(app.debug_log, previous_count,
                                   expected_executable, timeout)


def find_context_menu(pid: int, timeout: float = 2.0) -> int:
    def probe():
        for hwnd in windows_for_pid(pid):
            if window_class(hwnd) == "#32768" and user32.IsWindowVisible(hwnd):
                return hwnd
        return 0

    return wait_until(probe, timeout, "tray context menu window")


@dataclass
class MenuEntry:
    text: str
    enabled: bool
    separator: bool


@dataclass
class MenuSnapshot:
    entries: list[MenuEntry]
    default_item: int


def close_context_menu(tray_hwnd: int, menu_hwnd: int) -> None:
    check(bool(user32.PostMessageW(tray_hwnd, WM_CANCELMODE, 0, 0)),
          "could not post WM_CANCELMODE to tray window")
    wait_until(
        lambda: not user32.IsWindowVisible(menu_hwnd),
        2.0,
        "context menu to close",
    )
    time.sleep(0.08)


def open_context_menu(tray_hwnd: int, tray_pid: int) -> tuple[int, MenuSnapshot]:
    check(
        bool(user32.PostMessageW(tray_hwnd, WM_TRAY_CALLBACK, 0, WM_CONTEXTMENU)),
        "could not post right-click tray callback",
    )
    menu_hwnd = find_context_menu(tray_pid)
    hmenu = user32.SendMessageW(menu_hwnd, MN_GETHMENU, 0, 0)
    check(bool(hmenu), "popup menu handle is null")
    count = user32.GetMenuItemCount(hmenu)
    entries: list[MenuEntry] = []
    for index in range(count):
        text = ctypes.create_unicode_buffer(128)
        user32.GetMenuStringW(hmenu, index, text, len(text), MF_BYPOSITION)
        state = user32.GetMenuState(hmenu, index, MF_BYPOSITION)
        disabled = bool(state & (MF_GRAYED | MF_DISABLED))
        entries.append(MenuEntry(text.value, not disabled, bool(state & MF_SEPARATOR)))
    default_item = user32.GetMenuDefaultItem(hmenu, 0, 0)
    return menu_hwnd, MenuSnapshot(entries, default_item)


def assert_menu_state(tray_hwnd: int, tray_pid: int, running: bool,
                      console_visible: bool = False) -> None:
    menu_hwnd, snapshot = open_context_menu(tray_hwnd, tray_pid)
    try:
        entries = snapshot.entries
        check(len(entries) == 5, f"expected 5 menu positions, got {len(entries)}")
        check(entries[0].text == START and not entries[0].separator,
              f"first menu entry is not '{START}': {entries[0]!r}")
        check(entries[1].text == STOP and not entries[1].separator,
              f"second menu entry is not '{STOP}': {entries[1]!r}")
        expected_toggle = HIDE if running and console_visible else SHOW
        check(entries[2].text == expected_toggle and not entries[2].separator,
              f"third menu entry is not '{expected_toggle}': {entries[2]!r}")
        check(entries[3].separator, f"fourth menu entry is not a separator: {entries[3]!r}")
        check(entries[4].text == EXIT and not entries[4].separator,
              f"last menu entry is not '{EXIT}': {entries[4]!r}")
        check(entries[0].enabled == (not running),
              f"Start enabled state wrong (running={running})")
        check(entries[1].enabled == running,
              f"Stop enabled state wrong (running={running})")
        check(entries[2].enabled == running,
              f"Show/Hide enabled state wrong (running={running})")
        check(entries[4].enabled, "Exit should always be enabled")
        check(snapshot.default_item == (IDM_STOP if running else IDM_START),
              f"default menu item wrong: {snapshot.default_item}")
    finally:
        close_context_menu(tray_hwnd, menu_hwnd)


def wait_for_menu_state(tray_hwnd: int, tray_pid: int, running: bool,
                        console_visible: bool = False, timeout: float = 4.0) -> None:
    """Poll the real popup until an asynchronous state transition arrives."""

    deadline = time.monotonic() + timeout
    last_error: AssertionError | None = None
    while time.monotonic() < deadline:
        try:
            assert_menu_state(tray_hwnd, tray_pid, running,
                              console_visible=console_visible)
            return
        except AssertionError as exc:
            last_error = exc
            time.sleep(0.08)
    if last_error is not None:
        raise last_error
    raise AssertionError("menu state did not stabilize")


class TrayApp:
    def __init__(self, process: subprocess.Popen, work_dir: Path = WORK_DIR,
                 config_file: Path = CONFIG_FILE, debug_log: Path = DEBUG_LOG):
        self.process = process
        self.pid = process.pid
        self.work_dir = work_dir
        self.config_file = config_file
        self.debug_log = debug_log
        self.tray = wait_until(
            lambda: find_window(TRAY_CLASS, self.pid),
            6.0,
            f"tray window for pid {self.pid}",
        )

    def left_click(self) -> None:
        check(
            bool(user32.PostMessageW(self.tray, WM_TRAY_CALLBACK, 0, NIN_SELECT)),
            "could not post left-click tray callback",
        )
        editor = wait_until(
            lambda: find_window(EDITOR_CLASS, self.pid),
            3.0,
            "editor window",
        )
        wait_until(lambda: bool(user32.IsWindowVisible(editor)), 2.0,
                   "editor window to become visible")
        time.sleep(0.1)

    def editor(self) -> int:
        editor = find_window(EDITOR_CLASS, self.pid)
        check(bool(editor), "editor window does not exist")
        return editor

    def editor_is_visible(self) -> bool:
        return bool(user32.IsWindowVisible(self.editor()))

    def edit_control(self) -> int:
        control = user32.GetDlgItem(self.editor(), IDC_COMMAND_EDIT)
        check(bool(control), "command edit control not found")
        return control

    def editor_text(self) -> str:
        return get_window_text_message(self.edit_control())

    def hide_editor(self) -> None:
        editor = self.editor()
        check(bool(user32.PostMessageW(editor, WM_CLOSE, 0, 0)),
              "could not post WM_CLOSE to editor")
        wait_until(lambda: not self.editor_is_visible(), 2.0,
                   "editor window to hide")
        time.sleep(0.08)

    def save_command(self, command: str) -> None:
        self.left_click()
        control = self.edit_control()
        set_window_text_message(control, command)
        save_button = user32.GetDlgItem(self.editor(), IDOK)
        check(bool(save_button), "Save button not found")
        user32.SendMessageW(save_button, BM_CLICK, 0, 0)
        wait_until(lambda: not self.editor_is_visible(), 3.0,
                   "editor to hide after clicking Save")
        expected = command.replace("\r", " ").replace("\n", " ").replace("\t", " ").strip(" \u3000")
        wait_until(lambda: self.config_file.exists() and
                   read_config_command(self.config_file) == expected, 2.0,
                   "settings.ini to contain the saved command")

    def post_command(self, command_id: int) -> None:
        check(bool(user32.PostMessageW(self.tray, WM_COMMAND, command_id, 0)),
              f"could not post command {command_id}")

    def assert_no_visible_windows(self, description: str) -> None:
        visible = windows_for_pid(self.pid, visible_only=True)
        check(not visible,
              f"{description}: unexpected visible window(s): "
              f"{[(hex(h), window_class(h), window_text(h)) for h in visible]}")


def read_config_command(config_file: Path = CONFIG_FILE) -> str | None:
    if not config_file.exists():
        return None
    raw = config_file.read_bytes()
    if not raw.startswith(b"\xef\xbb\xbf"):
        return None
    text = raw[3:].decode("utf-8")
    for line in text.splitlines():
        if line.startswith("command="):
            return line[len("command="):]
    return None


def launch_from(exe_path: Path = TEST_EXE, work_dir: Path = WORK_DIR,
                debug_log: Path = DEBUG_LOG) -> TrayApp:
    env = os.environ.copy()
    env["CMD_TRAY_DEBUG_LOG"] = str(debug_log)
    process = subprocess.Popen(
        [str(exe_path)],
        cwd=str(work_dir),
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
    )
    return TrayApp(
        process, work_dir=work_dir, config_file=work_dir / "settings.ini",
        debug_log=debug_log,
    )


def launch_app() -> TrayApp:
    return launch_from()


def stop_app(app: TrayApp) -> None:
    if app.process.poll() is None:
        try:
            app.post_command(IDM_EXIT)
            app.process.wait(timeout=5.0)
        except Exception:
            app.process.kill()
            app.process.wait(timeout=3.0)
    wait_until(lambda: not find_window(TRAY_CLASS, app.pid), 3.0,
               "old tray window to disappear after exit")


def cleanup_stale_test_instances() -> None:
    allowed = str(BUILD_DIR).lower() + "\\"
    for _ in range(16):
        tray = find_window(TRAY_CLASS)
        if not tray:
            return
        pid = pid_of(tray)
        image = process_image_path(pid).lower()
        if not image.startswith(allowed):
            raise RuntimeError(
                f"Another CmdTray instance is running outside the test tree: "
                f"pid {pid}, path {image!r}. Exit it before running these tests."
            )
        user32.PostMessageW(tray, WM_COMMAND, IDM_EXIT, 0)
        wait_until(lambda pid=pid: pid not in process_table(), 4.0,
                   "previous test instance to exit")
    raise RuntimeError("too many stale CmdTray instances remained after cleanup")


def write_test_scripts() -> None:
    (WORK_DIR / "tree_root.cmd").write_text(
        "@echo off\r\n"
        "cmd.exe /d /c \"%~dp0tree_leaf.cmd\"\r\n",
        encoding="ascii",
    )
    (WORK_DIR / "tree_leaf.cmd").write_text(
        "@echo off\r\n"
        "ping.exe -t 127.0.0.1 >nul\r\n",
        encoding="ascii",
    )
    (WORK_DIR / "tree_detach.cmd").write_text(
        "@echo off\r\n"
        "ping.exe -n 2 127.0.0.1 >nul\r\n"
        "start \"\" /b cmd.exe /d /c \"%~dp0tree_leaf.cmd\"\r\n"
        "ping.exe -n 2 127.0.0.1 >nul\r\n",
        encoding="ascii",
    )


def visible_windows_for_pids(pids: set[int]) -> list[tuple[int, int, str, str]]:
    found: list[tuple[int, int, str, str]] = []

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        pid = pid_of(hwnd)
        if pid in pids and user32.IsWindowVisible(hwnd):
            found.append((hwnd, pid, window_class(hwnd), window_text(hwnd)))
        return True

    user32.EnumWindows(callback, 0)
    return found


def wait_for_no_descendants(tray_pid: int, timeout: float = 5.0) -> None:
    def gone():
        table = process_table()
        return not descendants(table, tray_pid)

    wait_until(gone, timeout, "all child processes of the tray to exit")


def main() -> int:
    runner_rid = process_integrity_rid(os.getpid())
    if runner_rid < INTEGRITY_MEDIUM:
        print(
            "SKIP: this test runner has Low integrity. Run it from a normal "
            "Windows terminal; CmdTray now refuses to start at Low integrity "
            "because Windows would not let it register a tray icon."
        )
        return 2
    check(DIST_EXE.exists(), f"missing build artifact: {DIST_EXE}")
    cleanup_stale_test_instances()
    WORK_DIR.mkdir(parents=True, exist_ok=True)
    shutil.copy2(DIST_EXE, TEST_EXE)
    for path in (CONFIG_FILE, DEBUG_LOG):
        path.unlink(missing_ok=True)
    write_test_scripts()

    root_command = f'cmd.exe /d /c "{WORK_DIR / "tree_root.cmd"}"'
    detach_command = f'cmd.exe /d /c "{WORK_DIR / "tree_detach.cmd"}"'
    sleeper_command = "ping.exe -n 2 127.0.0.1 >nul & exit /b 0"
    failing_command = "exit /b 7"
    app: TrayApp | None = None
    secondary: TrayApp | None = None
    tracked_pids: set[int] = set()
    passed: list[str] = []

    try:
        print("[1] startup defaults to tray; second launch opens editor")
        app = launch_app()
        check(process_integrity_rid(app.pid) >= INTEGRITY_MEDIUM,
              "smoke-test copy is running at Low integrity; place the build "
              "folder on a normal Medium-labeled directory")
        time.sleep(0.35)
        app.assert_no_visible_windows("at startup")
        editor = app.editor()
        check(not user32.IsWindowVisible(editor), "editor should start hidden")
        check(app.editor_text() == DEFAULT_COMMAND,
              f"unexpected default command: {app.editor_text()!r}")
        initial_tip = wait_for_tooltip_update(app, 0, None)
        check("命令：" not in initial_tip and "cmd.exe" not in initial_tip,
              f"unconfigured tooltip must not show an executable: {initial_tip!r}")

        second = subprocess.Popen(
            [str(TEST_EXE)], cwd=str(WORK_DIR),
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
        )
        try:
            second_rc = second.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            second.kill()
            raise AssertionError("second instance did not exit")
        check(second_rc == 0, f"second instance exit code was {second_rc}")
        wait_until(app.editor_is_visible, 3.0,
                   "second launch to show the primary instance's editor")
        check(app.editor_text() == DEFAULT_COMMAND,
              "editor text differs from default command")
        passed.append("startup hidden + single instance")

        print("[2] left-click callback, cancel/reopen, and context-menu shape")
        set_window_text_message(app.edit_control(), "UNSAVED EDITOR CONTENT")
        app.hide_editor()
        app.left_click()
        check(app.editor_text() == DEFAULT_COMMAND,
              "closing the editor must discard unsaved text")
        app.hide_editor()
        app.assert_no_visible_windows("after hiding the editor")
        assert_menu_state(app.tray, app.pid, running=False)
        passed.append("left-click callback + discard unsaved edit + stopped menu")

        print("[2a] default cmd.exe launches a hidden console; 显示/隐藏 and Stop")
        check(not CONFIG_FILE.exists(), "fresh test should not have settings.ini yet")
        app.post_command(IDM_START)
        default_console = wait_for_console_window(app.pid)
        default_table = process_table()
        default_tree = descendants(default_table, app.pid)
        default_names = [default_table[pid].name for pid in default_tree
                         if pid in default_table]
        check(default_names.count("cmd.exe") >= 1,
              f"default command did not leave a running cmd.exe: {default_names!r}")
        check(not user32.IsWindowVisible(default_console),
              "default cmd.exe console window must start hidden")
        time.sleep(0.5)
        check(app.process.poll() is None, "tray exited while default cmd.exe was running")
        check(bool(descendants(process_table(), app.pid)),
              "default cmd.exe exited on its own; expected an interactive shell")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=False)
        running_tip = wait_until(
            lambda: next(
                (tip for tip in reversed(tray_tooltip_lines(DEBUG_LOG))
                 if "状态：运行中" in tip and "左键编辑命令" in tip),
                None,
            ),
            2.0, "running tooltip without a configured command",
        )
        check("命令：" not in running_tip and "cmd.exe" not in running_tip,
              f"unconfigured running tooltip must not show cmd.exe: {running_tip!r}")
        app.post_command(IDM_TOGGLE_CONSOLE)
        wait_until(lambda: bool(user32.IsWindowVisible(default_console)), 2.0,
                   "default cmd.exe console window to become visible")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=True)
        app.post_command(IDM_TOGGLE_CONSOLE)
        wait_until(lambda: not user32.IsWindowVisible(default_console), 2.0,
                   "default cmd.exe console window to hide again")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=False)
        app.post_command(IDM_STOP)
        wait_until(lambda: not descendants(process_table(), app.pid), 5.0,
                   "default cmd.exe process tree to stop")
        wait_until(lambda: not user32.IsWindow(default_console), 3.0,
                   "default cmd.exe console window to close")
        assert_menu_state(app.tray, app.pid, running=False)
        check(not CONFIG_FILE.exists(),
              "starting the default command must not create settings.ini")
        passed.append(f"default cmd.exe hidden shell {sorted(set(default_names))}")

        print("[2b] tooltip: configured executable basename only, no path or arguments")
        before = len(tray_tooltip_lines(DEBUG_LOG))
        app.save_command(DEFAULT_COMMAND)
        check(CONFIG_FILE.exists(), "saving the default cmd.exe must create settings.ini")
        tip = wait_for_tooltip_update(app, before, "cmd.exe")
        check("命令：cmd.exe | 状态：" in tip,
              f"tooltip does not label the configured executable: {tip!r}")

        tooltip_cases = [
            ("python.exe -m http.server 8080", "python.exe"),
            ('"C:\\Program Files\\My Server\\server.exe" --port 8080 --host 127.0.0.1',
             "server.exe"),
            ('cd /d "D:\\My Server" && server.exe --watch "D:\\Data Files"',
             "server.exe"),
            ('@echo off & "D:\\Apps\\worker.exe" /run', "worker.exe"),
            ('"D:\\Tools\\my tool.exe" --flag value', "my tool.exe"),
            ("C:\\Windows\\System32\\cmd.exe /c echo done", "cmd.exe"),
            ("cmd.exe", "cmd.exe"),
            ("python -m http.server 8080", "python"),
            ('"D:/Portable/tool.exe" -x', "tool.exe"),
            ("echo hello", None),
            ("cd /d D:\\MyServer", None),
        ]
        for tooltip_command, expected_executable in tooltip_cases:
            before = len(tray_tooltip_lines(DEBUG_LOG))
            app.save_command(tooltip_command)
            tip = wait_for_tooltip_update(app, before, expected_executable)
            actual = tooltip_executable(tip)
            check(actual == expected_executable,
                  f"tooltip executable for {tooltip_command!r} is "
                  f"{actual!r}, expected {expected_executable!r}; tooltip={tip!r}")
            if expected_executable is not None:
                check(f"命令：{expected_executable} | 状态：" in tip,
                      f"tooltip leaked path or arguments for {tooltip_command!r}: {tip!r}")
            else:
                check("命令：" not in tip,
                      f"built-in-only command unexpectedly has a label: {tip!r}")
        passed.append("tooltip executable label: basename only; omitted when unconfigured/unidentifiable")

        print("[3] save command, start process tree, verify no terminal windows, stop")
        dirty_command = "  " + root_command + "  "
        before = len(tray_tooltip_lines(DEBUG_LOG))
        app.save_command(dirty_command)
        tip = wait_for_tooltip_update(app, before, "cmd.exe")
        check("server.exe" not in tip and "python" not in tip,
              f"stale executable label in tooltip: {tip!r}")
        raw = CONFIG_FILE.read_bytes()
        check(raw.startswith(b"\xef\xbb\xbf"), "settings.ini has no UTF-8 BOM")
        check(b"command=" + root_command.encode("utf-8") + b"\r\n" in raw,
              "settings.ini did not store the trimmed command exactly")
        app.left_click()
        check(app.editor_text() == root_command,
              "saved command was not restored into the editor")
        app.hide_editor()

        app.post_command(IDM_START)
        tree_pids, tree_names = wait_for_command_tree(app.pid)
        tracked_pids |= tree_pids
        console_hwnd = wait_for_console_window(app.pid)
        check(not user32.IsWindowVisible(console_hwnd),
              "command console window must be hidden immediately after Start")
        time.sleep(0.45)
        visible = visible_windows_for_pids(tree_pids)
        check(not visible, f"cmd tree has visible terminal/GUI windows: {visible!r}")
        check(app.process.poll() is None, "tray exited unexpectedly after Start")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=False)

        print("[3a] 显示/隐藏 toggle: hidden -> 显示 -> shown -> 隐藏 -> hidden")
        app.post_command(IDM_TOGGLE_CONSOLE)
        wait_until(lambda: bool(user32.IsWindowVisible(console_hwnd)), 2.0,
                   "command console window to become visible")
        check(bool(descendants(process_table(), app.pid)),
              "showing the console must not terminate the command")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=True)
        app.post_command(IDM_TOGGLE_CONSOLE)
        wait_until(lambda: not user32.IsWindowVisible(console_hwnd), 2.0,
                   "command console window to become hidden again")
        check(app.process.poll() is None, "tray exited while toggling console")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=False)
        check(not visible_windows_for_pids(tree_pids),
              "hidden console window left a visible terminal")

        app.post_command(IDM_STOP)
        wait_until(
            lambda: not descendants(process_table(), app.pid),
            5.0,
            "entire process tree to be terminated by Stop",
        )
        check(not any(pid in process_table() for pid in tree_pids),
              "a tracked child PID survived Stop")
        wait_until(lambda: not user32.IsWindow(console_hwnd), 3.0,
                   "command console window to close on Stop")
        time.sleep(0.15)
        assert_menu_state(app.tray, app.pid, running=False)
        app.assert_no_visible_windows("after Stop (editor remains hidden)")
        passed.append(
            f"start/stop tree {sorted(tree_names.values())} + hidden/visible console toggle"
        )

        print("[4] root cmd exits while start /b child stays in job; Stop still kills it")
        app.save_command(detach_command)
        app.post_command(IDM_START)

        def detached_state_while_root_alive():
            table = process_table()
            tree = descendants(table, app.pid)
            roots = [
                pid for pid in tree
                if pid in table and table[pid].parent == app.pid
                and table[pid].name == "cmd.exe"
            ]
            if len(roots) != 1:
                return None
            names = [table[pid].name for pid in tree if pid in table]
            # App's cmd.exe -> batch cmd.exe -> background cmd.exe (start /b),
            # plus the root's foreground ping and the background ping.
            if names.count("cmd.exe") < 3 or names.count("ping.exe") < 2:
                return None
            return tree, {pid: table[pid].name for pid in tree}, roots[0]

        # Windows does not re-parent orphans, so descendants() only sees the
        # full tree while the original cmd.exe is still alive. tree_detach.cmd
        # keeps that root alive briefly on both sides of "start /b", allowing
        # us to record its background child subtree before the root exits.
        detached_pids, detached_names, root_cmd_pid = wait_until(
            detached_state_while_root_alive, 6.0,
            "start /b background subtree while the root cmd.exe is alive",
        )
        tracked_pids |= detached_pids
        wait_until(
            lambda: root_cmd_pid not in process_table(),
            4.0,
            "original cmd.exe to exit after start /b",
        )
        orphan_table = process_table()
        alive_after_root_exit = [
            pid for pid in detached_pids
            if pid in orphan_table and orphan_table[pid].name in ("cmd.exe", "ping.exe")
        ]
        orphan_names = [orphan_table[pid].name for pid in alive_after_root_exit]
        check(orphan_names.count("cmd.exe") >= 1 and orphan_names.count("ping.exe") >= 1,
              f"background cmd.exe/ping.exe did not outlive root cmd: {orphan_names!r}")
        time.sleep(0.65)  # let the 250 ms job monitor run at least twice
        check(app.process.poll() is None, "tray exited while job children were alive")
        assert_menu_state(app.tray, app.pid, running=True)
        app.post_command(IDM_STOP)
        wait_until(
            lambda: not any(pid in process_table() for pid in detached_pids),
            5.0,
            "background child tree to be terminated even after root cmd exited",
        )
        check(not any(pid in process_table() for pid in detached_pids),
              "a detached grandchild PID survived Stop")
        assert_menu_state(app.tray, app.pid, running=False)
        passed.append(f"job kept background children tracked {sorted(detached_names.values())}")

        print("[5] natural completion with exit code 0 and non-zero recovery")
        app.save_command(sleeper_command)
        app.post_command(IDM_START)
        wait_until(lambda: bool(descendants(process_table(), app.pid)), 3.0,
                   "short-lived command to start")
        wait_for_no_descendants(app.pid, 6.0)
        wait_for_menu_state(app.tray, app.pid, running=False, timeout=4.0)

        app.save_command(failing_command)
        app.post_command(IDM_START)
        check(app.process.poll() is None, "tray exited after a non-zero command exit")
        wait_for_menu_state(app.tray, app.pid, running=False, timeout=4.0)
        passed.append("exit 0 and exit 7 both return to stopped state")

        print("[6] Exit stops a running tree and exits the tray process")
        app.save_command(root_command)
        app.post_command(IDM_START)
        exit_tree_pids, _ = wait_for_command_tree(app.pid)
        tracked_pids |= exit_tree_pids
        exit_console = wait_for_console_window(app.pid)
        check(not user32.IsWindowVisible(exit_console),
              "restarted command console must start hidden")
        app.post_command(IDM_TOGGLE_CONSOLE)
        wait_until(lambda: bool(user32.IsWindowVisible(exit_console)), 2.0,
                   "console window to become visible before Exit")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=True)
        app.post_command(IDM_EXIT)
        try:
            exit_code = app.process.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            app.process.kill()
            raise AssertionError("tray process did not exit after Exit command")
        check(exit_code == 0, f"tray exit code was {exit_code}, expected 0")
        wait_until(lambda: not any(pid in process_table() for pid in exit_tree_pids),
                   5.0, "running process tree to be terminated by Exit")
        wait_until(lambda: not user32.IsWindow(exit_console), 3.0,
                   "visible console window to close on Exit")
        wait_until(lambda: not find_window(TRAY_CLASS), 3.0,
                   "tray window to be destroyed")
        check(read_config_command() == root_command,
              "saved command was lost after Exit")
        passed.append("Exit terminates tree and returns 0")

        print("[7] restart restores saved command and still starts in tray")
        app = launch_app()
        time.sleep(0.35)
        app.assert_no_visible_windows("on restart")
        app.left_click()
        check(app.editor_text() == root_command,
              "restart did not restore the saved command")
        app.hide_editor()
        assert_menu_state(app.tray, app.pid, running=False)
        passed.append("restart restores portable settings.ini")

        print("[8] different-folder copy runs concurrently with independent config/job")
        second_dir = WORK_DIR / "second copy"
        second_dir.mkdir(parents=True, exist_ok=True)
        second_exe = second_dir / "CmdTray.exe"
        second_log = second_dir / "debug.log"
        shutil.copy2(DIST_EXE, second_exe)
        for leftover in (second_dir / "settings.ini", second_log):
            leftover.unlink(missing_ok=True)
        secondary = launch_from(second_exe, second_dir, second_log)
        check(app.process.poll() is None and secondary.process.poll() is None,
              "copy in another folder did not run alongside the first instance")
        check(app.pid != secondary.pid and app.tray != secondary.tray,
              "second copy reused the first instance's window/process")
        second_initial_tip = wait_for_tooltip_update(secondary, 0, None)
        check("命令：" not in second_initial_tip,
              "second copy with no config must not show a tooltip command")
        secondary.left_click()
        check(secondary.editor_text() == DEFAULT_COMMAND,
              "second copy does not have its own default editor state")
        secondary.hide_editor()

        primary_config_before = CONFIG_FILE.read_bytes()
        second_command = "ping.exe -n 60 127.0.0.1 >nul"
        before = len(tray_tooltip_lines(second_log))
        secondary.save_command(second_command)
        second_tip = wait_for_tooltip_update(secondary, before, "ping.exe")
        check("命令：ping.exe | 状态：" in second_tip,
              f"second copy tooltip wrong: {second_tip!r}")
        check(CONFIG_FILE.read_bytes() == primary_config_before,
              "second copy changed the first copy's settings.ini")
        app.left_click()
        check(app.editor_text() == root_command,
              "second copy changed the first copy's editor command")
        app.hide_editor()

        app.post_command(IDM_START)
        secondary.post_command(IDM_START)
        primary_tree, _ = wait_for_command_tree(app.pid)
        tracked_pids |= primary_tree

        def second_running_tree():
            table = process_table()
            tree = descendants(table, secondary.pid)
            names = [table[pid].name for pid in tree if pid in table]
            if "cmd.exe" in names and "ping.exe" in names:
                return tree
            return None

        second_tree = wait_until(second_running_tree, 5.0,
                                 "second copy's own command tree")
        tracked_pids |= second_tree
        check(not (primary_tree & second_tree),
              "two instances unexpectedly shared child PIDs")
        assert_menu_state(app.tray, app.pid, running=True, console_visible=False)
        assert_menu_state(secondary.tray, secondary.pid,
                          running=True, console_visible=False)

        app.post_command(IDM_STOP)
        wait_until(lambda: not descendants(process_table(), app.pid), 5.0,
                   "first instance's process tree to stop")
        check(secondary.process.poll() is None,
              "stopping the first instance stopped the second instance")
        check(bool(descendants(process_table(), secondary.pid)),
              "stopping the first instance killed the second instance's command")
        assert_menu_state(app.tray, app.pid, running=False)
        assert_menu_state(secondary.tray, secondary.pid,
                          running=True, console_visible=False)

        secondary.post_command(IDM_EXIT)
        second_rc = secondary.process.wait(timeout=5.0)
        check(second_rc == 0, f"second copy exit code was {second_rc}")
        wait_until(lambda: not any(pid in process_table() for pid in second_tree),
                   5.0, "second instance's tree to stop on Exit")
        check(app.process.poll() is None,
              "exiting the second copy also exited the first instance")
        check(find_window(TRAY_CLASS, app.pid) == app.tray,
              "first instance tray window disappeared after second exited")
        secondary = None
        passed.append("different folders allow concurrent instances with separate config/jobs")

        print("PASS")
        for index, item in enumerate(passed, 1):
            print(f"  {index}. {item}")
        return 0
    except Exception:
        print("FAIL", file=sys.stderr)
        if app is not None:
            print(f"tray pid={app.pid} alive={app.process.poll() is None}", file=sys.stderr)
        if DEBUG_LOG.exists():
            lines = DEBUG_LOG.read_text(encoding="utf-8-sig", errors="replace").splitlines()
            print("--- last debug log lines ---", file=sys.stderr)
            for line in lines[-30:]:
                print(line, file=sys.stderr)
        raise
    finally:
        # Exit through the real command first so the Job Object cleanup path is
        # exercised even if a test fails midway.
        if secondary is not None and secondary.process.poll() is None:
            try:
                secondary.post_command(IDM_EXIT)
                secondary.process.wait(timeout=5.0)
            except Exception:
                secondary.process.kill()
                try:
                    secondary.process.wait(timeout=3.0)
                except Exception:
                    pass
        if app is not None and app.process.poll() is None:
            try:
                if not find_window(TRAY_CLASS, app.pid):
                    pass
                else:
                    app.post_command(IDM_EXIT)
                    app.process.wait(timeout=5.0)
            except Exception:
                app.process.kill()
                try:
                    app.process.wait(timeout=3.0)
                except Exception:
                    pass
        # A failed assertion before Exit may have left children; the job's
        # KILL_ON_JOB_CLOSE handles them when the tray process dies.
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            leftover = [pid for pid in tracked_pids if pid in process_table()]
            if not leftover:
                break
            time.sleep(0.05)


if __name__ == "__main__":
    sys.exit(main())
