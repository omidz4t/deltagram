"""Reusable headless Weston + XWayland GUI test harness for Deltagram."""
from __future__ import annotations

import glob
import os
import shutil
import signal
import subprocess
import time
from pathlib import Path
from typing import Any


ROOT = Path(__file__).resolve().parents[2]
DATA_DIR = Path(os.environ.get("DELTA_TEL_DATA", str(ROOT / "data")))


def find_xdotool() -> str:
    """Locate xdotool either on PATH or inside ./data/nix/store."""
    on_path = shutil.which("xdotool")
    if on_path:
        return on_path
    matches = sorted(glob.glob(str(DATA_DIR / "nix/store/*-xdotool-*/bin/xdotool")))
    if matches:
        return matches[-1]
    raise FileNotFoundError(
        "xdotool not found. Fetch it once via: ./nix/enter.sh nix shell nixpkgs#xdotool --command true"
    )


def _nix_store_path(host_path: str) -> str:
    prefix = str(DATA_DIR / "nix")
    if host_path.startswith(prefix):
        return "/nix" + host_path[len(prefix):]
    return host_path


class WestonSession:
    """Manages a dedicated headless Weston compositor with pixman + XWayland."""

    def __init__(
        self,
        work_dir: Path,
        *,
        socket_name: str = "deltagram-test-wl",
        width: int = 1280,
        height: int = 800,
    ) -> None:
        self.work_dir = work_dir
        self.shots_dir = work_dir / "shots"
        self.shots_dir.mkdir(parents=True, exist_ok=True)
        self.socket_name = socket_name
        self.width = width
        self.height = height
        self.runtime_dir = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
        self.display: str = ":0"
        self._weston: subprocess.Popen[Any] | None = None
        self._xdotool_nix = _nix_store_path(find_xdotool())

    def start(self) -> None:
        sock = Path(self.runtime_dir) / self.socket_name
        for p in (sock, Path(f"{sock}.lock")):
            if p.exists():
                p.unlink()
        log_path = self.work_dir / "weston.log"
        self._weston_log = open(log_path, "w", encoding="utf-8")
        env = os.environ.copy()
        env["XDG_RUNTIME_DIR"] = self.runtime_dir
        self._weston = subprocess.Popen(
            [
                "weston",
                "--backend=headless",
                "--renderer=pixman",
                "--debug",
                f"--socket={self.socket_name}",
                f"--width={self.width}",
                f"--height={self.height}",
                "--xwayland",
                "--idle-time=0",
            ],
            stdout=self._weston_log,
            stderr=subprocess.STDOUT,
            env=env,
        )
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            if log_path.exists():
                text = log_path.read_text(errors="replace")
                for line in text.splitlines():
                    if "xserver listening on display " in line:
                        self.display = line.split("xserver listening on display ", 1)[1].strip()
                        return
            time.sleep(0.1)
        raise RuntimeError(f"Weston did not report XWayland display; log:\n{log_path.read_text(errors='replace')}")

    def stop(self) -> None:
        if self._weston is not None:
            self._weston.terminate()
            try:
                self._weston.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._weston.kill()
                self._weston.wait(timeout=5)
            self._weston = None
        if getattr(self, "_weston_log", None) is not None:
            self._weston_log.close()
            self._weston_log = None

    def xdo(self, script: str) -> str:
        cmd = [
            str(ROOT / "nix/enter.sh"),
            "bash",
            "-c",
            f"export DISPLAY={self.display}; XDOT={self._xdotool_nix}; {script}",
        ]
        res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        return res.stdout

    def find_window(self, pid: int | None = None) -> str | None:
        if pid is not None:
            out = self.xdo(f"$XDOT search --onlyvisible --pid {pid} 2>/dev/null || true")
        else:
            out = self.xdo("$XDOT search --onlyvisible --class Telegram 2>/dev/null || true")
        lines = [ln.strip() for ln in out.splitlines() if ln.strip()]
        return lines[-1] if lines else None

    def click(self, win: str, x: int, y: int) -> None:
        self.xdo(
            f"$XDOT windowactivate --sync {win} 2>/dev/null || true; "
            f"$XDOT mousemove --sync --window {win} {x} {y}; "
            f"sleep 0.08; "
            f"$XDOT click 1"
        )

    def right_click(self, win: str, x: int, y: int) -> None:
        self.xdo(
            f"$XDOT windowactivate --sync {win} 2>/dev/null || true; "
            f"$XDOT mousemove --sync --window {win} {x} {y}; "
            f"sleep 0.08; "
            f"$XDOT click 3"
        )

    def type_text(self, text: str) -> None:
        escaped = text.replace("'", "'\"'\"'")
        self.xdo(f"$XDOT type --delay 25 '{escaped}'")

    def key(self, key_name: str) -> None:
        self.xdo(f"$XDOT key {key_name}")

    def list_windows(self) -> list[tuple[str, str, int, int]]:
        out = self.xdo(
            'for id in $($XDOT search --onlyvisible --name ".*" 2>/dev/null); do '
            'geom=$($XDOT getwindowgeometry "$id" 2>/dev/null | awk \'/Geometry:/ {print $2}\'); '
            'echo "$id|$geom|$($XDOT getwindowname "$id" 2>/dev/null)"; done'
        )
        result: list[tuple[str, str, int, int]] = []
        for line in out.splitlines():
            parts = line.split("|", 2)
            if len(parts) == 3:
                wid, geom, title = parts[0].strip(), parts[1].strip(), parts[2].strip()
                w = h = 0
                if "x" in geom:
                    try:
                        ws, hs = geom.split("x", 1)
                        w, h = int(ws), int(hs)
                    except ValueError:
                        pass
                result.append((wid, title, w, h))
        return result

    def screenshot(self, filename: str) -> Path:
        for old in self.shots_dir.glob("wayland-screenshot-*.png"):
            old.unlink()
        env = os.environ.copy()
        env["XDG_RUNTIME_DIR"] = self.runtime_dir
        env["WAYLAND_DISPLAY"] = self.socket_name
        subprocess.run(
            ["weston-screenshooter"],
            cwd=self.shots_dir,
            env=env,
            check=True,
            timeout=10,
        )
        shots = sorted(self.shots_dir.glob("wayland-screenshot-*.png"))
        if not shots:
            raise RuntimeError("weston-screenshooter did not produce a PNG")
        dest = self.shots_dir / filename
        shots[-1].rename(dest)
        return dest

    def __enter__(self) -> WestonSession:
        self.start()
        return self

    def __exit__(self, *_: Any) -> None:
        self.stop()


class DeltagramApp:
    """Runs the built Deltagram GUI binary inside ./nix/develop.sh on a WestonSession."""

    def __init__(
        self,
        weston: WestonSession,
        work_dir: Path,
        *,
        accounts_dir: Path | None = None,
        home_dir: Path | None = None,
    ) -> None:
        self.weston = weston
        self.work_dir = work_dir
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self.accounts_dir = accounts_dir or (work_dir / "acc")
        self.home_dir = home_dir or (work_dir / "home")
        self.accounts_dir.mkdir(parents=True, exist_ok=True)
        self.home_dir.mkdir(parents=True, exist_ok=True)
        self.log_path = work_dir / "app.log"
        self._proc: subprocess.Popen[Any] | None = None
        self.window_id: str | None = None
        self.boot_ms: float = 0.0

    def launch(self, timeout: float = 15.0) -> str:
        self._log_file = open(self.log_path, "w", encoding="utf-8")
        # Measure from launch inside the dev shell (excluding nix develop evaluation overhead).
        marker = self.work_dir / "spawn_ts.txt"
        if marker.exists():
            marker.unlink()
        inner = f"""
export DISPLAY={self.weston.display}
export QT_QPA_PLATFORM=xcb
export QT_XCB_GL_INTEGRATION=none
export LIBGL_ALWAYS_SOFTWARE=1
unset DELTA_TEL_RPC
export DELTAGRAM_CORE_LIB="{DATA_DIR}/cargo-target/debug/libdeltachat.so"
export DC_ACCOUNTS_PATH="{self.accounts_dir}"
export HOME="{self.home_dir}"
python3 -c 'import time; open("{marker}", "w").write(str(time.monotonic()))'
exec "{DATA_DIR}/tdesktop-release/bin/Telegram"
"""
        self._proc = subprocess.Popen(
            [str(ROOT / "nix/develop.sh"), "--command", "bash", "-c", inner],
            cwd=ROOT,
            stdout=self._log_file,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        deadline = time.monotonic() + timeout
        t_spawn: float | None = None
        while time.monotonic() < deadline:
            if t_spawn is None and marker.exists():
                try:
                    t_spawn = float(marker.read_text().strip())
                except ValueError:
                    pass
            if t_spawn is not None:
                # Find the main visible Telegram/Deltagram top-level window (non-empty title, width >= 600).
                for wid, title, w, h in self.weston.list_windows():
                    if (
                        title
                        and title != "Weston WM"
                        and "Selection Owner" not in title
                        and w >= 600
                        and h >= 400
                    ):
                        self.window_id = wid
                        self.boot_ms = (time.monotonic() - t_spawn) * 1000.0
                        return wid
            time.sleep(0.03)
        raise RuntimeError(f"Deltagram window did not appear within {timeout}s; log:\n{self.log_path.read_text(errors='replace')}")

    def stop(self) -> None:
        if self._proc is not None:
            # nix/enter.sh runs inside `unshare --pid --fork`, where PID 1 ignores
            # SIGTERM by default. Send SIGKILL to the whole process group so the
            # GUI and its child deltachat-rpc-server exit cleanly and release locks.
            try:
                pgid = os.getpgid(self._proc.pid)
                os.killpg(pgid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            try:
                self._proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
            self._proc = None
        if getattr(self, "_log_file", None) is not None:
            self._log_file.close()
            self._log_file = None
        # Wait briefly until Weston drops the closed X11 window.
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            if not any(w >= 600 and t and t != "Weston WM" for _, t, w, _ in self.weston.list_windows()):
                break
            time.sleep(0.05)

    def __enter__(self) -> DeltagramApp:
        self.launch()
        return self

    def __exit__(self, *_: Any) -> None:
        self.stop()
