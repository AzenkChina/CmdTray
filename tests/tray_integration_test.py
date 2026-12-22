"""Real system-tray integration test.

Run this from a normal (at least Medium integrity) Windows user session, for
example:

    python tests\\tray_integration_test.py

The script first verifies that dist\\CmdTray.exe itself starts at Medium
integrity (not Low, where Windows rejects tray registration). It then copies
the EXE into a temporary folder and checks against the real shell:

* Shell_NotifyIcon NIM_ADD/NIM_SETVERSION succeed (see the optional debug
  log, enabled only for the test process).
* Shell_NotifyIconGetRect succeeds when Windows exposes the icon rectangle.
* open editor, edit + save, context menu entries and enabled states;
* the tooltip shows only the configured executable's base name (no directory
  or arguments) and stays silent before any configuration is saved;
* Start creates a cmd.exe/ping.exe tree whose console window starts hidden;
  the 显示/隐藏 menu action really shows and hides that console window;
* Stop kills the tree and closes the console; Exit also kills a running tree
  (even with its console visible) and removes the icon;
* two copies in different folders register two tray icons and run concurrently
  while keeping separate configuration and tooltip text.

Input is driven by window messages (left/right tray callback, menu cancel,
command IDs), never by synthetic keyboard or mouse input.
"""

from __future__ import annotations

import argparse
import ctypes
import os
import shutil
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes
from pathlib import Path

import smoke_test as st
from capture_window import capture as capture_window


ROOT = Path(__file__).resolve().parent.parent
SHELL32 = ctypes.WinDLL("shell32", use_last_error=True)
ADVAPI32 = ctypes.WinDLL("advapi32", use_last_error=True)

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
TOKEN_QUERY = 0x0008
TOKEN_INTEGRITY_LEVEL = 25
INTEGRITY_LOW = 0x1000
INTEGRITY_MEDIUM = 0x2000

ADVAPI32.OpenProcessToken.argtypes = [
    wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE),
]
ADVAPI32.OpenProcessToken.restype = wintypes.BOOL
ADVAPI32.GetTokenInformation.argtypes = [
    wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
]
ADVAPI32.GetTokenInformation.restype = wintypes.BOOL
ADVAPI32.GetSidSubAuthorityCount.argtypes = [ctypes.c_void_p]
ADVAPI32.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
ADVAPI32.GetSidSubAuthority.argtypes = [ctypes.c_void_p, wintypes.DWORD]
ADVAPI32.GetSidSubAuthority.restype = ctypes.POINTER(wintypes.DWORD)


class GUID(ctypes.Structure):
    _fields_ = [
        ("Data1", wintypes.DWORD),
        ("Data2", wintypes.WORD),
        ("Data3", wintypes.WORD),
        ("Data4", ctypes.c_ubyte * 8),
    ]


class NOTIFYICONIDENTIFIER(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.DWORD),
        ("hWnd", wintypes.HWND),
        ("uID", wintypes.UINT),
        ("guidItem", GUID),
    ]


SHELL32.Shell_NotifyIconGetRect.argtypes = [
    ctypes.POINTER(NOTIFYICONIDENTIFIER), ctypes.POINTER(wintypes.RECT),
]
SHELL32.Shell_NotifyIconGetRect.restype = ctypes.c_long


def integrity_rid(pid: int) -> int:
    process = st.kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not process:
        raise OSError(f"OpenProcess({pid}) failed: {ctypes.get_last_error()}")
    token = wintypes.HANDLE()
    try:
        if not ADVAPI32.OpenProcessToken(process, TOKEN_QUERY, ctypes.byref(token)):
            raise OSError(f"OpenProcessToken({pid}) failed: {ctypes.get_last_error()}")
        needed = wintypes.DWORD()
        ADVAPI32.GetTokenInformation(
            token, TOKEN_INTEGRITY_LEVEL, None, 0, ctypes.byref(needed)
        )
        buffer = ctypes.create_string_buffer(needed.value)
        if not ADVAPI32.GetTokenInformation(
            token, TOKEN_INTEGRITY_LEVEL, buffer, needed, ctypes.byref(needed)
        ):
            raise OSError(f"GetTokenInformation({pid}) failed: {ctypes.get_last_error()}")
        sid = ctypes.c_void_p.from_buffer(buffer).value
        count = ADVAPI32.GetSidSubAuthorityCount(sid).contents.value
        return ADVAPI32.GetSidSubAuthority(sid, count - 1).contents.value
    finally:
        if token:
            st.kernel32.CloseHandle(token)
        st.kernel32.CloseHandle(process)


def integrity_name(pid: int) -> str:
    rid = integrity_rid(pid)
    return {
        0x0000: "Untrusted",
        INTEGRITY_LOW: "Low",
        INTEGRITY_MEDIUM: "Medium",
        0x3000: "High",
        0x4000: "System",
    }.get(rid, hex(rid))


def icon_rect(tray_hwnd: int) -> tuple[int, tuple[int, int, int, int] | None]:
    identifier = NOTIFYICONIDENTIFIER()
    identifier.cbSize = ctypes.sizeof(identifier)
    identifier.hWnd = tray_hwnd
    identifier.uID = 1
    rect = wintypes.RECT()
    result = SHELL32.Shell_NotifyIconGetRect(
        ctypes.byref(identifier), ctypes.byref(rect)
    )
    if result != 0:
        return result, None
    return result, (rect.left, rect.top, rect.right, rect.bottom)


def launch(exe: Path, cwd: Path, env: dict[str, str] | None = None) -> subprocess.Popen:
    return subprocess.Popen(
        [str(exe)], cwd=str(cwd), env=env,
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=st.DETACHED_PROCESS | st.CREATE_NEW_PROCESS_GROUP,
    )


def shutdown(proc: subprocess.Popen, tray_hwnd: int) -> int:
    if proc.poll() is None:
        st.user32.PostMessageW(tray_hwnd, st.WM_COMMAND, st.IDM_EXIT, 0)
        try:
            return proc.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3.0)
            raise
    return proc.returncode


def read_debug_log(path: Path) -> str:
    if not path.exists():
        return ""
    return path.read_text(encoding="utf-8-sig", errors="replace")


def wait_for_log(path: Path, needle: str, timeout: float = 4.0) -> str:
    return st.wait_until(
        lambda: read_debug_log(path) if needle in read_debug_log(path) else None,
        timeout, f"debug log entry {needle!r}",
    )


def wait_for_running_tree(tray_pid: int, timeout: float = 5.0):
    def probe():
        table = st.process_table()
        tree = st.descendants(table, tray_pid)
        names = [table[pid].name for pid in tree if pid in table]
        if "cmd.exe" in names and "ping.exe" in names:
            return tree, names
        return None

    return st.wait_until(probe, timeout, "cmd.exe -> ping.exe process tree")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "dist" / "CmdTray.exe")
    parser.add_argument("--screenshot", type=Path,
                        default=ROOT / "docs" / "editor-preview.png")
    args = parser.parse_args()
    source_exe = args.exe.resolve()
    screenshot = args.screenshot.resolve()

    self_rid = integrity_rid(os.getpid())
    if self_rid < INTEGRITY_MEDIUM:
        print(
            f"SKIP: this test runner has integrity {integrity_name(os.getpid())}. "
            "Run it from a normal Windows terminal; Low integrity cannot "
            "register tray icons."
        )
        return 2
    st.check(source_exe.is_file(), f"missing executable: {source_exe}")
    st.check(not st.find_window(st.TRAY_CLASS),
             "a CmdTray instance is already running; exit it before this test")

    probe_proc = None
    probe_tray = 0
    print(f"runner integrity: {integrity_name(os.getpid())}")
    print(f"[0] checking deliverable starts at normal integrity: {source_exe}")
    probe_env = os.environ.copy()
    probe_env.pop("CMD_TRAY_DEBUG_LOG", None)
    probe_proc = launch(source_exe, source_exe.parent, probe_env)
    try:
        probe_tray = st.wait_until(
            lambda: st.find_window(st.TRAY_CLASS, probe_proc.pid),
            5.0, "first-instance tray window",
        )
        probe_rid = integrity_rid(probe_proc.pid)
        print(f"    process integrity: {integrity_name(probe_proc.pid)}")
        st.check(
            probe_rid >= INTEGRITY_MEDIUM,
            "the deliverable is running at Low integrity. Mark it Medium "
            "(build.ps1 does this with icacls) so Windows accepts its tray icon.",
        )
    finally:
        rc = shutdown(probe_proc, probe_tray)
        st.wait_until(lambda: not st.find_window(st.TRAY_CLASS), 3.0,
                      "probe instance to remove its hidden window")

    work = Path(tempfile.mkdtemp(prefix="CmdTray integration "))
    exe = work / "CmdTray.exe"
    shutil.copy2(source_exe, exe)
    config = work / "settings.ini"
    log_path = work / "app-debug.log"
    env = os.environ.copy()
    env["CMD_TRAY_DEBUG_LOG"] = str(log_path)
    app = None
    tray = 0
    app_a2 = None
    tray_a2 = 0
    app_b = None
    tray_b = 0
    work_b: Path | None = None
    tracked: set[int] = set()
    try:
        print(f"[1] launching temporary copy: {work}")
        app = launch(exe, work, env)
        tray = st.wait_until(
            lambda: st.find_window(st.TRAY_CLASS, app.pid), 5.0,
            "tray window",
        )
        st.check(integrity_rid(app.pid) >= INTEGRITY_MEDIUM,
                 f"test copy unexpectedly running at {integrity_name(app.pid)}")
        log = wait_for_log(log_path, "AddTrayIcon success version4=1")
        wait_for_log(log_path, "ShowTrayBalloon")
        st.check("UpdateTrayIcon NIM_MODIFY result=1" in log,
                 "notification icon could not be modified after registration")
        balloon_lines = [
            line for line in read_debug_log(log_path).splitlines()
            if "ShowTrayBalloon" in line
        ]
        st.check(balloon_lines and all("flags=0x90" in line for line in balloon_lines),
                 "a balloon's NIM_MODIFY omitted NIF_SHOWTIP; the hover tip would stop working")
        initial_tip = st.wait_until(
            lambda: (st.tray_tooltip_lines(log_path) or [None])[-1],
            3.0, "initial tray tooltip log",
        )
        st.check(st.tooltip_executable(initial_tip) is None and
                 "cmd.exe" not in initial_tip,
                 f"unconfigured tooltip must not show cmd.exe: {initial_tip!r}")
        hresult, rect = icon_rect(tray)
        if rect is not None:
            st.check(rect[2] > rect[0] and rect[3] > rect[1],
                     f"invalid tray icon rectangle: {rect}")
            print(f"    Shell_NotifyIconGetRect: S_OK, icon bounds={rect}")
        else:
            print("    Shell_NotifyIconGetRect: icon is registered (NIM_ADD/SETVERSION "
                  f"and NIM_MODIFY succeeded), but Windows has it in the hidden-icons "
                  f"overflow (HRESULT 0x{hresult & 0xFFFFFFFF:08X}).")
        print("    tray registration + standard tooltip update: OK")

        print("[2] left-click callback -> editor, screenshot, save command")
        app_pid = app.pid
        st.user32.PostMessageW(tray, st.WM_TRAY_CALLBACK, 0, st.NIN_SELECT)
        editor = st.wait_until(
            lambda: st.find_window(st.EDITOR_CLASS, app_pid), 3.0, "editor window",
        )
        st.wait_until(lambda: bool(st.user32.IsWindowVisible(editor)), 2.0,
                      "editor visible")
        time.sleep(0.25)
        capture_window(st.EDITOR_CLASS, screenshot)
        print(f"    editor screenshot: {screenshot}")

        edit_control = st.user32.GetDlgItem(editor, st.IDC_COMMAND_EDIT)
        st.check(st.get_window_text_message(edit_control) == "cmd.exe",
                 "the editor's initial default command must be cmd.exe")
        command = "ping.exe -n 60 127.0.0.1 >nul"
        tooltip_count_before_save = len(st.tray_tooltip_lines(log_path))
        st.set_window_text_message(edit_control, command)
        save_button = st.user32.GetDlgItem(editor, st.IDOK)
        st.user32.SendMessageW(save_button, st.BM_CLICK, 0, 0)
        st.wait_until(lambda: not st.user32.IsWindowVisible(editor), 3.0,
                      "editor to hide after Save")
        st.wait_until(lambda: config.exists() and command in
                      config.read_text(encoding="utf-8-sig", errors="replace"),
                      2.0, "settings.ini with test command")
        st.check("HideEditor visible=1" in read_debug_log(log_path),
                 "Save did not go through the real editor path")
        saved_tip = st.wait_for_tooltip_in_log(
            log_path, tooltip_count_before_save, "ping.exe")
        st.check("命令：ping.exe | 状态：" in saved_tip and
                 "127.0.0.1" not in saved_tip and "-n 60" not in saved_tip,
                 f"tray tooltip leaked the path or arguments: {saved_tip!r}")

        print("[3] real context menu: stopped -> Start -> 显示/隐藏 -> Stop")
        st.assert_menu_state(tray, app_pid, running=False)
        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_START, 0)
        tree, names = wait_for_running_tree(app_pid)
        tracked |= tree
        console_hwnd = st.wait_for_console_window(app_pid)
        st.check(not st.user32.IsWindowVisible(console_hwnd),
                 "command console window must be hidden initially")
        time.sleep(0.35)
        st.check(app.poll() is None, "tray process exited after Start")
        st.check(not st.visible_windows_for_pids(tree),
                 f"visible cmd/terminal window(s): {st.visible_windows_for_pids(tree)!r}")
        log = read_debug_log(log_path)
        st.check(log.count("UpdateTrayIcon NIM_MODIFY result=1") >= 2,
                 "running-state icon/tooltip update did not succeed")
        st.check("StartProcess created pid=" in log, "no process-start log entry")
        st.assert_menu_state(tray, app_pid, running=True, console_visible=False)
        st.wait_until(
            lambda: any("命令：ping.exe | 状态：运行中" in tip
                        for tip in st.tray_tooltip_lines(log_path)),
            2.0, "tray tooltip to show ping.exe while running",
        )

        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_TOGGLE_CONSOLE, 0)
        st.wait_until(lambda: bool(st.user32.IsWindowVisible(console_hwnd)), 2.0,
                      "command console window to appear after 显示")
        st.check(bool(st.descendants(st.process_table(), app_pid)),
                 "showing the console must not stop the command")
        st.assert_menu_state(tray, app_pid, running=True, console_visible=True)
        print("    menu: 显示 -> clicked -> console visible, menu 隐藏")

        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_TOGGLE_CONSOLE, 0)
        st.wait_until(lambda: not st.user32.IsWindowVisible(console_hwnd), 2.0,
                      "command console window to disappear after 隐藏")
        st.check(app.poll() is None, "tray exited while hiding the console")
        st.check(not st.visible_windows_for_pids(tree),
                 "hidden console window left a visible terminal window")
        st.assert_menu_state(tray, app_pid, running=True, console_visible=False)
        print("    menu: 隐藏 -> clicked -> console hidden, menu 显示")

        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_STOP, 0)
        st.wait_until(
            lambda: not st.descendants(st.process_table(), app_pid), 5.0,
            "Stop to terminate cmd.exe/ping.exe tree",
        )
        st.check(not any(pid in st.process_table() for pid in tree),
                 "tracked process survived Stop")
        st.wait_until(lambda: not st.user32.IsWindow(console_hwnd), 3.0,
                      "command console window to close after Stop")
        st.check("StopProcess pid=" in read_debug_log(log_path),
                 "Stop did not execute TerminateJobObject path")
        st.assert_menu_state(tray, app_pid, running=False)
        print(f"    tree {sorted(names)} stopped; Stop removed every PID and console")

        print("[4] Exit while running: kills tree, removes icon, exit code 0")
        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_START, 0)
        exit_tree, _ = wait_for_running_tree(app_pid)
        tracked |= exit_tree
        exit_console = st.wait_for_console_window(app_pid)
        st.check(not st.user32.IsWindowVisible(exit_console),
                 "restarted command console must start hidden")
        st.user32.PostMessageW(tray, st.WM_COMMAND, st.IDM_TOGGLE_CONSOLE, 0)
        st.wait_until(lambda: bool(st.user32.IsWindowVisible(exit_console)), 2.0,
                      "console window to become visible before Exit")
        st.assert_menu_state(tray, app_pid, running=True, console_visible=True)
        exit_code = shutdown(app, tray)
        st.check(exit_code == 0, f"tray exit code {exit_code}, expected 0")
        st.wait_until(lambda: not any(pid in st.process_table() for pid in exit_tree),
                      5.0, "Exit to terminate running tree")
        st.wait_until(lambda: not st.user32.IsWindow(exit_console), 3.0,
                      "visible console window to close on Exit")
        wait_for_log(log_path, "RemoveTrayIcon result=1")
        st.wait_until(
            lambda: icon_rect(tray)[1] is None,
            3.0, "notification icon to disappear after Exit",
        )
        st.check(command in config.read_text(encoding="utf-8-sig", errors="replace"),
                 "saved command missing from settings.ini after Exit")
        print("    shell icon removed, process tree gone, exit code 0")

        print("[5] real tray: copies in two folders run concurrently")
        work_b = Path(tempfile.mkdtemp(prefix="CmdTray integration B "))
        exe_b = work_b / "CmdTray.exe"
        shutil.copy2(source_exe, exe_b)
        log_a2 = work / "second-run-debug.log"
        log_b = work_b / "app-debug.log"
        env_a2 = os.environ.copy()
        env_a2["CMD_TRAY_DEBUG_LOG"] = str(log_a2)
        env_b = os.environ.copy()
        env_b["CMD_TRAY_DEBUG_LOG"] = str(log_b)

        app_a2 = launch(exe, work, env_a2)
        tray_a2 = st.wait_until(
            lambda: st.find_window(st.TRAY_CLASS, app_a2.pid), 5.0,
            "first copy tray window on second run",
        )
        app_b = launch(exe_b, work_b, env_b)
        tray_b = st.wait_until(
            lambda: st.find_window(st.TRAY_CLASS, app_b.pid), 5.0,
            "second-folder copy tray window",
        )
        st.check(app_a2.pid != app_b.pid and tray_a2 != tray_b,
                 "two folder copies did not get independent processes/windows")
        log_a2_text = wait_for_log(log_a2, "AddTrayIcon success version4=1")
        log_b_text = wait_for_log(log_b, "AddTrayIcon success version4=1")
        st.check("ShowTrayBalloon" in log_a2_text and "ShowTrayBalloon" in log_b_text,
                 "both instances' notification icons were not fully initialized")
        st.check(app_a2.poll() is None and app_b.poll() is None,
                 "a copy exited when the other folder's copy was started")

        tip_a2 = st.wait_until(
            lambda: next((tip for tip in reversed(st.tray_tooltip_lines(log_a2))
                          if "命令：ping.exe" in tip), None),
            3.0, "first copy tooltip after restart",
        )
        tip_b = st.wait_until(
            lambda: (st.tray_tooltip_lines(log_b) or [None])[-1],
            3.0, "second copy initial tooltip",
        )
        st.check(st.tooltip_executable(tip_a2) == "ping.exe",
                 f"first copy lost its own configured tooltip: {tip_a2!r}")
        st.check(st.tooltip_executable(tip_b) is None and "命令：" not in tip_b,
                 f"second copy with no config shows a command label: {tip_b!r}")

        hresult_b, rect_b = icon_rect(tray_b)
        hresult_a2, rect_a2 = icon_rect(tray_a2)
        # Shell_NotifyIconGetRect may report the shared hidden-icons overflow
        # button for both icons, so identical rectangles are not an error here.
        # The two successful NIM_ADD logs, hWnds and live processes establish
        # that both registrations coexist.
        print(f"    both icons registered; GetRect results "
              f"first=(0x{hresult_a2 & 0xFFFFFFFF:08X}, {rect_a2}), "
              f"second=(0x{hresult_b & 0xFFFFFFFF:08X}, {rect_b})")

        rc_a2 = shutdown(app_a2, tray_a2)
        rc_b = shutdown(app_b, tray_b)
        st.check(rc_a2 == 0 and rc_b == 0,
                 f"concurrent copies exit codes were {rc_a2} and {rc_b}, expected 0")
        st.wait_until(lambda: icon_rect(tray_b)[1] is None, 3.0,
                      "second copy's icon to disappear after Exit")
        st.wait_until(lambda: st.find_window(st.TRAY_CLASS, app_a2.pid) == 0 and
                      st.find_window(st.TRAY_CLASS, app_b.pid) == 0,
                      3.0, "both concurrent tray windows to disappear")
        print("    two independent tray icons, tooltips and config files: OK")

        print("PASS: real Shell_NotifyIcon integration")
        return 0
    except Exception:
        print("FAIL", file=sys.stderr)
        log = read_debug_log(log_path)
        if log:
            print("--- last app debug log lines ---", file=sys.stderr)
            for line in log.splitlines()[-30:]:
                print(line, file=sys.stderr)
        raise
    finally:
        for extra_proc, extra_tray in ((app_a2, tray_a2), (app_b, tray_b)):
            if extra_proc is not None and extra_proc.poll() is None:
                try:
                    hwnd = st.find_window(st.TRAY_CLASS, extra_proc.pid) or extra_tray
                    if hwnd:
                        shutdown(extra_proc, hwnd)
                    else:
                        extra_proc.kill()
                        extra_proc.wait(timeout=3.0)
                except Exception:
                    extra_proc.kill()
                    try:
                        extra_proc.wait(timeout=3.0)
                    except Exception:
                        pass
        if app is not None and app.poll() is None:
            tray_hwnd = st.find_window(st.TRAY_CLASS, app.pid)
            if tray_hwnd:
                try:
                    shutdown(app, tray_hwnd)
                except Exception:
                    app.kill()
                    app.wait(timeout=3.0)
        # Give conhost/child processes a moment to leave before removing temp.
        time.sleep(0.3)
        if work_b is not None:
            shutil.rmtree(work_b, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
