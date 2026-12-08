"""Reusable JSON-RPC 2.0 client for Chatmail Core (deltachat-rpc-server)."""
from __future__ import annotations

import base64
import json
import os
import queue
import struct
import subprocess
import threading
import time
import zipfile
import zlib
from pathlib import Path
from typing import Any, Callable


class RpcError(RuntimeError):
    """Raised when deltachat-rpc-server returns a JSON-RPC error."""


class CoreRpcClient:
    """Line-delimited JSON-RPC 2.0 client wrapping deltachat-rpc-server."""

    def __init__(self, rpc_binary: str | Path, accounts_dir: str | Path) -> None:
        self.rpc_binary = str(rpc_binary)
        self.accounts_dir = Path(accounts_dir)
        self.accounts_dir.mkdir(parents=True, exist_ok=True)
        self._proc: subprocess.Popen[str] | None = None
        self._next_id = 1
        self._lock = threading.Lock()
        self._pending: dict[int, queue.Queue[dict[str, Any]]] = {}
        self._reader_thread: threading.Thread | None = None
        self._stderr_lines: list[str] = []

    def start(self) -> None:
        env = os.environ.copy()
        env.pop("LD_LIBRARY_PATH", None)
        env["DC_ACCOUNTS_PATH"] = str(self.accounts_dir)
        self._proc = subprocess.Popen(
            [self.rpc_binary],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
        )
        self._reader_thread = threading.Thread(target=self._read_stdout, daemon=True)
        self._reader_thread.start()
        threading.Thread(target=self._read_stderr, daemon=True).start()

    def _read_stdout(self) -> None:
        assert self._proc and self._proc.stdout
        for line in self._proc.stdout:
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except json.JSONDecodeError:
                continue
            req_id = msg.get("id")
            if req_id is not None:
                with self._lock:
                    q = self._pending.pop(req_id, None)
                if q is not None:
                    q.put(msg)

    def _read_stderr(self) -> None:
        assert self._proc and self._proc.stderr
        for line in self._proc.stderr:
            self._stderr_lines.append(line.rstrip())
            if len(self._stderr_lines) > 200:
                self._stderr_lines.pop(0)

    def call(self, method: str, params: list[Any] | None = None, timeout: float = 30.0) -> Any:
        assert self._proc and self._proc.stdin
        q: queue.Queue[dict[str, Any]] = queue.Queue()
        with self._lock:
            req_id = self._next_id
            self._next_id += 1
            self._pending[req_id] = q
            payload = json.dumps({
                "jsonrpc": "2.0",
                "id": req_id,
                "method": method,
                "params": params or [],
            })
            self._proc.stdin.write(payload + "\n")
            self._proc.stdin.flush()
        try:
            reply = q.get(timeout=timeout)
        except queue.Empty as exc:
            raise TimeoutError(
                f"RPC call {method!r} timed out after {timeout}s; stderr tail: {self._stderr_lines[-5:]}"
            ) from exc
        if "error" in reply:
            raise RpcError(f"{method} failed: {reply['error']}")
        return reply.get("result")

    def wait_for_event(
        self,
        predicate: Callable[[dict[str, Any]], bool],
        timeout: float = 10.0,
    ) -> dict[str, Any]:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            remaining = max(0.1, deadline - time.monotonic())
            try:
                ev = self.call("get_next_event", [], timeout=min(remaining, 2.0))
            except TimeoutError:
                continue
            if ev and predicate(ev):
                return ev
        raise TimeoutError(f"Timed out after {timeout}s waiting for Core event")

    def close(self) -> None:
        if self._proc is None:
            return
        if self._proc.poll() is None:
            self._proc.terminate()
            try:
                self._proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._proc.kill()
                self._proc.wait(timeout=5)
        for stream in (self._proc.stdin, self._proc.stdout, self._proc.stderr):
            if stream is not None:
                try:
                    stream.close()
                except OSError:
                    pass
        self._proc = None

    def __enter__(self) -> CoreRpcClient:
        self.start()
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()


def _make_minimal_png(width: int = 32, height: int = 32, rgba: tuple[int, int, int, int] = (42, 165, 238, 255)) -> bytes:
    """Create a tiny valid RGBA PNG without external dependencies."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    row = b"\x00" + bytes(rgba) * width
    raw = row * height
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def create_test_webxdc(
    dest_path: str | Path,
    *,
    name: str = "Deltagram Test App",
    auto_ping: bool = True,
    summary_text: str = "Webxdc Verified!",
) -> Path:
    """Create a valid .xdc (ZIP) WebXDC app for automated testing."""
    dest = Path(dest_path)
    dest.parent.mkdir(parents=True, exist_ok=True)
    manifest = f'name = "{name}"\n'
    auto_js = ""
    if auto_ping:
        auto_js = f"""
  window.addEventListener("load", async () => {{
    try {{
      const updates = [];
      await window.webxdc.setUpdateListener((u) => {{
        updates.push(u);
        const el = document.getElementById("status");
        if (el) el.textContent = "Updates: " + updates.length + " (" + JSON.stringify(u.payload) + ")";
      }}, 0);
      if (updates.length === 0) {{
        window.webxdc.sendUpdate({{
          payload: {{ ping: 42, selfName: window.webxdc.selfName }},
          summary: {json.dumps(summary_text)},
          info: "Test app initialized"
        }}, "test ping");
      }}
    }} catch (err) {{
      const el = document.getElementById("status");
      if (el) el.textContent = "ERROR: " + err;
    }}
  }});
"""
    index_html = f"""<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <title>{name}</title>
  <script src="webxdc.js"></script>
  <style>
    body {{ font-family: sans-serif; padding: 24px; background: #1e293b; color: #f8fafc; }}
    h1 {{ color: #38bdf8; }}
    #status {{ margin-top: 16px; padding: 12px; background: #0f172a; border-radius: 8px; }}
  </style>
</head>
<body>
  <h1>{name}</h1>
  <div id="status">Loading Webxdc...</div>
  <script>{auto_js}</script>
</body>
</html>
"""
    with zipfile.ZipFile(dest, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("manifest.toml", manifest)
        zf.writestr("icon.png", _make_minimal_png())
        zf.writestr("index.html", index_html)
    return dest
