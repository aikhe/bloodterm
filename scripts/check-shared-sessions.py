#!/usr/bin/env python3
"""Checks that Bloodterm and bmux share sessions, with real programs. Takes a few seconds.

    python scripts/check-shared-sessions.py [folder with bloodterm.exe and bmux.exe, default build]

Uses a private pipe and a temporary config, so it never touches running Bloodterm or bmux sessions.
Stops only what it starts.
"""

from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import threading
import time

if sys.platform != "win32":
    print("check-shared-sessions.py currently requires Windows.", file=sys.stderr)
    sys.exit(1)

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
user32 = ctypes.WinDLL("user32", use_last_error=True)

WM_CLOSE = 0x0010
GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
PROCESS_TERMINATE = 0x0001
SYNCHRONIZE = 0x00100000
EXTENDED_STARTUPINFO_PRESENT = 0x00080000
CREATE_UNICODE_ENVIRONMENT = 0x00000400
STARTF_USESTDHANDLES = 0x00000100
PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE = 0x00020016

# Win32 signatures
EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows.argtypes = [EnumWindowsProc, wintypes.LPARAM]
user32.EnumWindows.restype = wintypes.BOOL
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL

kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
    wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE,
]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.GetNamedPipeServerProcessId.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
kernel32.GetNamedPipeServerProcessId.restype = wintypes.BOOL
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
kernel32.TerminateProcess.restype = wintypes.BOOL
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD
kernel32.CreatePipe.argtypes = [
    ctypes.POINTER(wintypes.HANDLE), ctypes.POINTER(wintypes.HANDLE),
    ctypes.c_void_p, wintypes.DWORD,
]
kernel32.CreatePipe.restype = wintypes.BOOL
kernel32.ReadFile.argtypes = [
    wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p,
]
kernel32.ReadFile.restype = wintypes.BOOL


class COORD(ctypes.Structure):
    _fields_ = [("X", wintypes.SHORT), ("Y", wintypes.SHORT)]


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("lpReserved", wintypes.LPWSTR),
        ("lpDesktop", wintypes.LPWSTR),
        ("lpTitle", wintypes.LPWSTR),
        ("dwX", wintypes.DWORD),
        ("dwY", wintypes.DWORD),
        ("dwXSize", wintypes.DWORD),
        ("dwYSize", wintypes.DWORD),
        ("dwXCountChars", wintypes.DWORD),
        ("dwYCountChars", wintypes.DWORD),
        ("dwFillAttribute", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("wShowWindow", wintypes.WORD),
        ("cbReserved2", wintypes.WORD),
        ("lpReserved2", ctypes.c_void_p),
        ("hStdInput", wintypes.HANDLE),
        ("hStdOutput", wintypes.HANDLE),
        ("hStdError", wintypes.HANDLE),
    ]


class STARTUPINFOEXW(ctypes.Structure):
    _fields_ = [
        ("StartupInfo", STARTUPINFOW),
        ("lpAttributeList", ctypes.c_void_p),
    ]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("hProcess", wintypes.HANDLE),
        ("hThread", wintypes.HANDLE),
        ("dwProcessId", wintypes.DWORD),
        ("dwThreadId", wintypes.DWORD),
    ]


kernel32.CreatePseudoConsole.argtypes = [
    COORD, wintypes.HANDLE, wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(ctypes.c_void_p),
]
kernel32.CreatePseudoConsole.restype = ctypes.c_long
kernel32.ClosePseudoConsole.argtypes = [ctypes.c_void_p]
kernel32.ClosePseudoConsole.restype = None
kernel32.InitializeProcThreadAttributeList.argtypes = [
    ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(ctypes.c_size_t),
]
kernel32.InitializeProcThreadAttributeList.restype = wintypes.BOOL
kernel32.UpdateProcThreadAttribute.argtypes = [
    ctypes.c_void_p, wintypes.DWORD, ctypes.c_size_t, ctypes.c_void_p,
    ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p,
]
kernel32.UpdateProcThreadAttribute.restype = wintypes.BOOL
kernel32.DeleteProcThreadAttributeList.argtypes = [ctypes.c_void_p]
kernel32.DeleteProcThreadAttributeList.restype = None
kernel32.CreateProcessW.argtypes = [
    wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p,
    wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p, wintypes.LPCWSTR,
    ctypes.POINTER(STARTUPINFOEXW), ctypes.POINTER(PROCESS_INFORMATION),
]
kernel32.CreateProcessW.restype = wintypes.BOOL


def find_visible_windows(pid: int) -> list[int]:
    found: list[int] = []

    def cb(hwnd: int, _lparam: int) -> bool:
        if user32.IsWindowVisible(hwnd):
            wpid = wintypes.DWORD(0)
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wpid))
            if wpid.value == pid:
                found.append(hwnd)
        return True

    user32.EnumWindows(EnumWindowsProc(cb), 0)
    return found


def wait_for_window(pid: int, timeout: float = 15.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        wins = find_visible_windows(pid)
        if wins:
            return wins[0]
        time.sleep(0.05)
    raise AssertionError(f"Timed out waiting for visible window of PID {pid}")


def post_close_windows(pid: int) -> None:
    for hwnd in find_visible_windows(pid):
        user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)


def pipe_server_pid(pipe_name: str) -> int | None:
    h = kernel32.CreateFileW(
        pipe_name, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None
    )
    if h == INVALID_HANDLE_VALUE or not h:
        return None
    try:
        pid = wintypes.DWORD(0)
        if kernel32.GetNamedPipeServerProcessId(h, ctypes.byref(pid)):
            return int(pid.value)
        return None
    finally:
        kernel32.CloseHandle(h)


def terminate_pid(pid: int) -> None:
    if pid <= 0:
        return
    h = kernel32.OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, False, pid)
    if not h:
        return
    try:
        kernel32.TerminateProcess(h, 0)
        kernel32.WaitForSingleObject(h, 3000)
    finally:
        kernel32.CloseHandle(h)


class ConPtyProcess:
    """Runs a command inside a private Windows ConPTY and drains stdout in the background."""

    def __init__(self, cmdline: str, cwd: str, env: dict[str, str] | None = None) -> None:
        self.hpc = ctypes.c_void_p(0)
        self.in_r = wintypes.HANDLE(0)
        self.in_w = wintypes.HANDLE(0)
        self.out_r = wintypes.HANDLE(0)
        self.out_w = wintypes.HANDLE(0)
        self.hproc = wintypes.HANDLE(0)
        self.hthread = wintypes.HANDLE(0)
        self.pid = 0
        self.output = bytearray()
        self._attr_buf = None
        self._reader: threading.Thread | None = None

        if not kernel32.CreatePipe(ctypes.byref(self.in_r), ctypes.byref(self.in_w), None, 0):
            raise OSError(ctypes.get_last_error(), "CreatePipe(in) failed")
        if not kernel32.CreatePipe(ctypes.byref(self.out_r), ctypes.byref(self.out_w), None, 0):
            raise OSError(ctypes.get_last_error(), "CreatePipe(out) failed")

        hr = kernel32.CreatePseudoConsole(COORD(80, 24), self.in_r, self.out_w, 0, ctypes.byref(self.hpc))
        if hr != 0:
            raise OSError(f"CreatePseudoConsole failed with HRESULT 0x{hr & 0xFFFFFFFF:08x}")

        attr_size = ctypes.c_size_t(0)
        kernel32.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(attr_size))
        self._attr_buf = ctypes.create_string_buffer(attr_size.value)
        if not kernel32.InitializeProcThreadAttributeList(self._attr_buf, 1, 0, ctypes.byref(attr_size)):
            raise OSError(ctypes.get_last_error(), "InitializeProcThreadAttributeList failed")
        if not kernel32.UpdateProcThreadAttribute(
            self._attr_buf, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
            self.hpc, ctypes.sizeof(ctypes.c_void_p), None, None,
        ):
            raise OSError(ctypes.get_last_error(), "UpdateProcThreadAttribute failed")

        si = STARTUPINFOEXW()
        si.StartupInfo.cb = ctypes.sizeof(STARTUPINFOEXW)
        # Prevent Windows from copying the parent's redirected pipe handles instead of the ConPTY.
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES
        si.lpAttributeList = ctypes.addressof(self._attr_buf)
        pi = PROCESS_INFORMATION()
        cmd_buf = ctypes.create_unicode_buffer(cmdline)
        env_block = None
        creation_flags = EXTENDED_STARTUPINFO_PRESENT
        if env is not None:
            items = sorted(env.items(), key=lambda kv: kv[0].upper())
            env_text = "\0".join(f"{k}={v}" for k, v in items) + "\0\0"
            env_block = ctypes.create_unicode_buffer(env_text)
            creation_flags |= CREATE_UNICODE_ENVIRONMENT
        ok = kernel32.CreateProcessW(
            None, cmd_buf, None, None, False,
            creation_flags, env_block, cwd,
            ctypes.byref(si), ctypes.byref(pi),
        )
        if not ok:
            raise OSError(ctypes.get_last_error(), "CreateProcessW failed")

        self.hproc = pi.hProcess
        self.hthread = pi.hThread
        self.pid = int(pi.dwProcessId)

        # Close child ends of the ConPTY pipes so out_r reaches EOF when ConPTY closes.
        kernel32.CloseHandle(self.in_r)
        self.in_r = wintypes.HANDLE(0)
        kernel32.CloseHandle(self.out_w)
        self.out_w = wintypes.HANDLE(0)

        def drain() -> None:
            buf = ctypes.create_string_buffer(4096)
            read = wintypes.DWORD(0)
            while kernel32.ReadFile(self.out_r, buf, 4096, ctypes.byref(read), None) and read.value > 0:
                self.output.extend(buf.raw[: read.value])

        self._reader = threading.Thread(target=drain, daemon=True)
        self._reader.start()

    def close(self) -> None:
        if self.pid:
            terminate_pid(self.pid)
        if self.hpc and self.hpc.value:
            kernel32.ClosePseudoConsole(self.hpc)
            self.hpc = ctypes.c_void_p(0)
        for attr in ("in_r", "in_w", "out_r", "out_w", "hthread", "hproc"):
            h = getattr(self, attr)
            val = h.value if hasattr(h, "value") else h
            if val:
                kernel32.CloseHandle(val)
                setattr(self, attr, wintypes.HANDLE(0))
        if self._attr_buf is not None:
            kernel32.DeleteProcThreadAttributeList(self._attr_buf)
            self._attr_buf = None
        if self._reader is not None:
            self._reader.join(timeout=1.0)
            self._reader = None


def run_bmux(
    bmux_exe: Path,
    pipe_name: str,
    *args: str,
    check: bool = True,
    env: dict[str, str] | None = None,
    config_path: Path | None = None,
) -> subprocess.CompletedProcess[str]:
    cmd = [str(bmux_exe), "--pipe", pipe_name]
    if config_path is not None:
        cmd.extend(["--config", str(config_path)])
    cmd.extend(args)
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=20, env=env)
    if check and res.returncode != 0:
        raise AssertionError(f"bmux failed ({res.returncode}): {cmd}\nstdout: {res.stdout}\nstderr: {res.stderr}")
    return res


def wait_until(desc: str, fn, timeout: float = 15.0, interval: float = 0.1):
    deadline = time.monotonic() + timeout
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        try:
            val = fn()
            if val:
                return val
        except Exception as exc:
            last_err = exc
        time.sleep(interval)
    raise AssertionError(f"Timed out waiting for {desc}" + (f" (last error: {last_err})" if last_err else ""))


def main() -> int:
    repo = Path(__file__).resolve().parent.parent
    folder = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else repo / "build"
    bt_exe = folder / "bloodterm.exe"
    bmux_exe = folder / "bmux.exe"
    if not bt_exe.is_file() or not bmux_exe.is_file():
        print(f"Missing programs in {folder}. Build bloodterm.main and launcher.main first.", file=sys.stderr)
        return 1

    tag = f"{os.getpid()}-{secrets.token_hex(4)}"
    pipe = rf"\\.\pipe\bt-test-{tag}"

    started_procs: list[subprocess.Popen] = []
    conpty_procs: list[ConPtyProcess] = []
    host_pid: int | None = None

    with tempfile.TemporaryDirectory(prefix="bt-shared-test-") as tmpdir:
        tmp = Path(tmpdir)
        cfg = tmp / "config.toml"
        cfg.write_text(
            'persist_sessions = true\n'
            'confirm_close = false\n'
            'shell = "cmd.exe"\n'
            'window_columns = 100\n'
            'window_rows = 30\n',
            encoding="utf-8",
        )
        # Clean env and empty bmux config so outer BMUX_* and user %APPDATA%\bmux never leak.
        clean_env = {k: v for k, v in os.environ.items() if not k.upper().startswith("BMUX_")}
        bmux_cfg = tmp / "bmux.toml"
        bmux_cfg.write_text("", encoding="utf-8")

        def bmux(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
            return run_bmux(bmux_exe, pipe, *args, check=check, env=clean_env, config_path=bmux_cfg)

        try:
            # 1. Start real Bloodterm on the private pipe.
            print(f"[1/7] Starting Bloodterm on {pipe} ...")
            bt1 = subprocess.Popen(
                [str(bt_exe), "--config", str(cfg), "--session-pipe", pipe],
                cwd=str(tmp),
                env=clean_env,
            )
            started_procs.append(bt1)
            wait_for_window(bt1.pid)

            def get_sessions():
                res = bmux("list", "--json", check=False)
                if res.returncode != 0 or not res.stdout.strip():
                    return None
                data = json.loads(res.stdout)
                if len(data) == 1 and data[0]["attached"] and data[0]["panes"] == 1:
                    return data
                return None

            sessions = wait_until("session attached by Bloodterm", get_sessions)
            host_pid = pipe_server_pid(pipe)
            sess = sessions[0]
            assert sess["attached_kind"] == "gui", f"expected attached_kind='gui', got {sess}"
            assert sess["in_window"] is True, f"expected in_window=True, got {sess}"
            session_name = sess["name"]
            panes0 = json.loads(bmux("list", "--panes", "--json").stdout)
            assert len(panes0) == 1, f"expected 1 pane, got {panes0}"
            pane1_id = panes0[0]["pane_id"]
            orig_cols = panes0[0]["cols"]
            orig_rows = panes0[0]["rows"]
            print(f"    OK: session '{session_name}' (id={sess['session_id']}) pane={pane1_id} size={orig_cols}x{orig_rows} host_pid={host_pid}")

            # 2. Outside `bmux split` appears as attached panes with sizes fitting the window.
            print("[2/7] Running outside `bmux split` and checking attached pane sizes ...")
            split_out = json.loads(bmux("split", "-t", str(pane1_id), "--json").stdout)
            pane2_id = split_out["pane_id"]
            assert pane2_id != pane1_id

            def check_split_fitted():
                ps = json.loads(bmux("list", "--panes", "--json").stdout)
                if len(ps) != 2:
                    return None
                by_id = {p["pane_id"]: p for p in ps}
                if pane1_id not in by_id or pane2_id not in by_id:
                    return None
                p1, p2 = by_id[pane1_id], by_id[pane2_id]
                # Default split is vertical (top/bottom): both panes shrink below orig_rows and fit window.
                if (
                    p1["state"] == "running"
                    and p2["state"] == "running"
                    and p1["rows"] < orig_rows
                    and p2["rows"] < orig_rows
                    and (p1["rows"] + p2["rows"]) <= orig_rows + 1
                    and abs(p1["cols"] - orig_cols) <= 2
                    and abs(p2["cols"] - orig_cols) <= 2
                ):
                    return (p1, p2)
                return None

            p1, p2 = wait_until("split panes resized to fit window", check_split_fitted)
            print(f"    OK: pane {pane1_id} ({p1['cols']}x{p1['rows']}) + pane {pane2_id} ({p2['cols']}x{p2['rows']}) fit {orig_cols}x{orig_rows}")

            # 3. `bmux send` then `bmux read` round-trips and confirms BMUX_PANE is set.
            print("[3/7] Verifying `bmux send` -> `bmux read` round-trip and BMUX_PANE ...")
            token1 = f"BT_P1_{secrets.token_hex(4)}"
            token2 = f"BT_P2_{secrets.token_hex(4)}"
            # pane1 was spawned by Bloodterm (cmd.exe per temp config); pane2 by plain `bmux split` (PowerShell).
            bmux("read", "-t", str(pane1_id), "--wait-idle", "300", "--timeout", "5000", "--json")
            bmux("send", "-t", str(pane1_id), "--enter", f"echo {token1}_%BMUX_PANE%")

            def check_read_pane1():
                rd = json.loads(
                    bmux("read", "-t", str(pane1_id), "--wait-idle", "300", "--timeout", "5000", "--json").stdout
                )
                want = f"{token1}_{pane1_id}"
                if want in rd["text"]:
                    return rd
                return None

            rd1 = wait_until("pane1 send/read round-trip", check_read_pane1)

            # Wait for pane2's shell to settle, then send a PowerShell command that echoes token2 + BMUX_PANE.
            bmux("read", "-t", str(pane2_id), "--wait-idle", "400", "--timeout", "8000", "--json")
            bmux("send", "-t", str(pane2_id), "--enter", f'Write-Output "{token2}_$env:BMUX_PANE"')

            def check_read_pane2():
                rd = json.loads(
                    bmux("read", "-t", str(pane2_id), "--wait-idle", "300", "--timeout", "5000", "--json").stdout
                )
                want = f"{token2}_{pane2_id}"
                if want in rd["text"]:
                    return rd
                return None

            rd2 = wait_until("pane2 send/read round-trip", check_read_pane2)
            print(f"    OK: read back '{token1}_{pane1_id}' (pane {pane1_id}, {rd1['state']}) and '{token2}_{pane2_id}' (pane {pane2_id}, {rd2['state']})")

            # 4. Closing the window leaves the shells running and in_window = true.
            print("[4/7] Closing Bloodterm window (WM_CLOSE) and checking shells stay alive ...")
            post_close_windows(bt1.pid)
            rc1 = bt1.wait(timeout=10)
            assert rc1 == 0, f"expected Bloodterm #1 exit 0, got {rc1}"

            def check_detached_alive():
                ss = json.loads(bmux("list", "--json").stdout)
                ps = json.loads(bmux("list", "--panes", "--json").stdout)
                if len(ss) == 1 and not ss[0]["attached"] and ss[0]["in_window"] and len(ps) == 2:
                    if all(p["state"] == "running" for p in ps):
                        return (ss[0], ps)
                return None

            s_det, ps_det = wait_until("detached session with live panes", check_detached_alive)
            assert {p["pane_id"] for p in ps_det} == {pane1_id, pane2_id}
            print(f"    OK: Bloodterm exited 0; session '{s_det['name']}' detached (in_window=True), panes {[p['pane_id'] for p in ps_det]} still running")

            # 5. Reopening Bloodterm brings back the exact same pane IDs.
            print("[5/7] Reopening Bloodterm and checking it restores the exact same pane IDs ...")
            bt2 = subprocess.Popen(
                [str(bt_exe), "--config", str(cfg), "--session-pipe", pipe],
                cwd=str(tmp),
                env=clean_env,
            )
            started_procs.append(bt2)
            wait_for_window(bt2.pid)

            def check_reattached():
                ss = json.loads(bmux("list", "--json").stdout)
                ps = json.loads(bmux("list", "--panes", "--json").stdout)
                if len(ss) == 1 and ss[0]["attached"] and ss[0]["attached_kind"] == "gui" and len(ps) == 2:
                    return (ss[0], ps)
                return None

            s_re, ps_re = wait_until("Bloodterm reattached to same session", check_reattached)
            assert {p["pane_id"] for p in ps_re} == {pane1_id, pane2_id}, f"pane IDs changed: {ps_re}"
            print(f"    OK: Bloodterm #2 reattached to session '{s_re['name']}' with exact pane IDs {[p['pane_id'] for p in ps_re]}")

            # 6. `bmux attach <other>` typed inside a Bloodterm pane switches the window natively via SwitchRequested.
            print("[6/7] Verifying `bmux attach <other>` inside a Bloodterm pane switches sessions natively ...")
            other_created = json.loads(
                bmux("new", "-d", "other-sw", "--json").stdout
            )
            other_sid = other_created["session_id"]
            bmux("split", "-t", str(other_created["pane_id"]), "-h")
            bmux("split", "-t", str(other_created["pane_id"]))
            bmux("send", "-t", str(pane1_id), "--enter", f'"{bmux_exe}" attach other-sw')

            def check_switched_to_other():
                ss = json.loads(bmux("list", "--json").stdout)
                by_id = {s["session_id"]: s for s in ss}
                s_old = by_id.get(sess["session_id"])
                s_new = by_id.get(other_sid)
                if (
                    s_old and s_new
                    and not s_old["attached"] and not s_old["in_window"]
                    and s_new["attached"] and s_new["attached_kind"] == "gui" and s_new["in_window"]
                ):
                    return (s_old, s_new)
                return None

            s_old, s_new = wait_until("Bloodterm switched natively to other-sw", check_switched_to_other)

            def check_other_fitted():
                ps = json.loads(bmux("list", "--panes", "--session", "other-sw", "--json").stdout)
                by_id = {p["pane_id"]: p for p in ps}
                first = by_id[other_created["pane_id"]]
                rest = [p for p in ps if p is not first]
                below = [p for p in rest if p["cols"] == first["cols"] and abs(p["rows"] - first["rows"]) <= 1]
                beside = [p for p in rest if abs(p["rows"] - orig_rows) <= 1 and abs(p["cols"] + first["cols"] - orig_cols) <= 5]
                assert len(ps) == 3 and below and beside, f"window {orig_cols}x{orig_rows}, panes {[(p['pane_id'], p['cols'], p['rows']) for p in ps]}"
                return ps

            fitted = wait_until("the splits of other-sw to fit the window", check_other_fitted)
            print(f"    OK: Bloodterm #2 switched natively to '{s_new['name']}' (old '{s_old['name']}' detached with in_window=False), splits {[(p['cols'], p['rows']) for p in fitted]}")

            # Switch back to original session before takeover check (other-sw runs PowerShell, use & to invoke path).
            other_pane_id = other_created["pane_id"]
            bmux("read", "-t", str(other_pane_id), "--wait-idle", "400", "--timeout", "8000", "--json")
            bmux("send", "-t", str(other_pane_id), "--enter", f'& "{bmux_exe}" attach "{session_name}"')

            def check_switched_back():
                ss = json.loads(bmux("list", "--json").stdout)
                by_id = {s["session_id"]: s for s in ss}
                s_orig = by_id.get(sess["session_id"])
                if s_orig and s_orig["attached"] and s_orig["attached_kind"] == "gui":
                    return s_orig
                return None

            wait_until("Bloodterm switched back to default", check_switched_back)

            # 7. `bmux attach` elsewhere takes over and Bloodterm lets go cleanly without killing shells.
            print("[7/7] Running `bmux attach` in a ConPTY to take over the session ...")
            attach_cmd = f'"{bmux_exe}" --pipe "{pipe}" --config "{bmux_cfg}" attach "{session_name}"'
            bmux_att = ConPtyProcess(attach_cmd, str(tmp), env=clean_env)
            conpty_procs.append(bmux_att)

            rc2 = bt2.wait(timeout=10)
            assert rc2 == 0, f"expected Bloodterm #2 exit 0 after takeover, got {rc2}"

            def check_taken_over():
                ss = json.loads(bmux("list", "--json").stdout)
                by_id = {s["session_id"]: s for s in ss}
                s_orig = by_id.get(sess["session_id"])
                ps = json.loads(bmux("list", "--panes", "--session", session_name, "--json").stdout)
                if s_orig and s_orig["attached"] and s_orig["attached_kind"] == "tui" and len(ps) == 2:
                    if all(p["state"] == "running" for p in ps):
                        return (s_orig, ps)
                return None

            s_to, ps_to = wait_until("session taken over by bmux TUI", check_taken_over)
            assert {p["pane_id"] for p in ps_to} == {pane1_id, pane2_id}
            print(f"    OK: Bloodterm #2 exited 0 on TakenOver; bmux TUI holds session '{s_to['name']}' with live panes {[p['pane_id'] for p in ps_to]}")

            bmux_att.close()
            conpty_procs.remove(bmux_att)

            # Shut down the sessions cleanly so the host exits on its own.
            bmux("kill", "--all", "--json")
            assert json.loads(bmux("list", "--json").stdout) == []

            print("ALL CHECKS PASSED")
            return 0
        finally:
            for cp in conpty_procs:
                try:
                    cp.close()
                except Exception:
                    pass
            for p in started_procs:
                if p.poll() is None:
                    try:
                        post_close_windows(p.pid)
                        p.wait(timeout=3)
                    except Exception:
                        pass
                if p.poll() is None:
                    terminate_pid(p.pid)
            try:
                bmux("kill", "--all", check=False)
            except Exception:
                pass
            if host_pid:
                terminate_pid(host_pid)


if __name__ == "__main__":
    sys.exit(main())
