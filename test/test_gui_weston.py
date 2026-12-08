#!/usr/bin/env python3
"""End-to-end headless Weston GUI test suite for Deltagram (Core + Telegram + WebXDC)."""
from __future__ import annotations

import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "test"))

from lib.rpc_client import create_test_webxdc  # noqa: E402
from lib.weston_harness import DATA_DIR, DeltagramApp, WestonSession  # noqa: E402

RPC_BIN = DATA_DIR / "cargo-target/debug/deltachat-rpc-server"
GUI_BIN = DATA_DIR / "tdesktop-release/bin/Telegram"


def run_rpc_script(acc_dir: Path, code: str) -> dict:
    """Run a short CoreRpcClient snippet inside nix/enter.sh so /nix/store is mounted."""
    full_code = (
        f"import json, sys; sys.path.insert(0, {str(ROOT / 'test')!r}); "
        f"from lib.rpc_client import CoreRpcClient\n"
        f"with CoreRpcClient({str(RPC_BIN)!r}, {str(acc_dir)!r}) as rpc:\n"
        + "\n".join("    " + ln for ln in code.strip().splitlines())
    )
    res = subprocess.run(
        [str(ROOT / "nix/enter.sh"), "python3", "-c", full_code],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    if res.returncode != 0:
        raise RuntimeError(f"run_rpc_script failed ({res.returncode}):\nSTDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}")
    return json.loads(res.stdout.strip().splitlines()[-1])


def read_png_pixels(path: Path) -> tuple[int, int, int, bytes]:
    """Minimal pure-Python RGB/RGBA PNG reader for region pixel diffs."""
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    width = height = color_type = 0
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            width, height, _bit_depth, color_type = struct.unpack(">IIBB", chunk[:10])
        elif tag == b"IDAT":
            idat.extend(chunk)
        elif tag == b"IEND":
            break
    bpp = 3 if color_type == 2 else 4
    raw = zlib.decompress(bytes(idat))
    stride = width * bpp
    out = bytearray()
    prev = bytes(stride)
    idx = 0
    for _ in range(height):
        ftype = raw[idx]
        idx += 1
        row = bytearray(raw[idx:idx + stride])
        idx += stride
        if ftype == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        prev = bytes(row)
        out.extend(row)
    return width, height, bpp, bytes(out)


def region_diff_pixels(p1: Path, p2: Path, x0: int, y0: int, x1: int, y1: int) -> int:
    w1, h1, bpp1, b1 = read_png_pixels(p1)
    w2, h2, bpp2, b2 = read_png_pixels(p2)
    assert (w1, h1, bpp1) == (w2, h2, bpp2)
    diff = 0
    for y in range(y0, min(y1, h1)):
        row_off = y * w1 * bpp1
        for x in range(x0, min(x1, w1)):
            o = row_off + x * bpp1
            if b1[o:o + 3] != b2[o:o + 3]:
                diff += 1
    return diff


class TestDeltagramGuiWeston(unittest.TestCase):
    def setUp(self) -> None:
        if not GUI_BIN.is_file() or not RPC_BIN.is_file():
            self.skipTest(f"Built binaries missing: {GUI_BIN}, {RPC_BIN}")
        self._tmp = tempfile.TemporaryDirectory(prefix="deltagram-gui-test-")
        self.work_dir = Path(self._tmp.name)
        self.weston = WestonSession(
            self.work_dir,
            socket_name=f"deltagram-test-{os.getpid()}",
        )
        self.weston.start()

    def tearDown(self) -> None:
        shots_out = DATA_DIR / "test-shots"
        shots_out.mkdir(parents=True, exist_ok=True)
        for p in sorted(self.weston.shots_dir.glob("*.png")):
            (shots_out / p.name).write_bytes(p.read_bytes())
        for log in self.work_dir.rglob("*.log"):
            (shots_out / f"{log.parent.name}-{log.name}").write_text(log.read_text(errors="replace"))
        self.weston.stop()
        self._tmp.cleanup()

    def test_end_to_end_boot_onboarding_messaging_and_webxdc(self) -> None:
        acc_dir = self.work_dir / "acc"
        home_dir = self.work_dir / "home"

        # 1. Cold boot -> directly to Welcome to Deltagram (NO Telegram account-type chooser!)
        app = DeltagramApp(self.weston, self.work_dir / "run1", accounts_dir=acc_dir, home_dir=home_dir)
        try:
            win = app.launch()
            print(f"[boot] Cold first visible window: {app.boot_ms:.1f} ms")
            self.assertLess(app.boot_ms, 2500.0, "Cold first window boot too slow")
            time.sleep(0.5)
            self.weston.screenshot("01-welcome.png")

            # Click Create New Profile -> Name -> Agree & Create Profile
            self.weston.click(win, 409, 445)
            time.sleep(0.8)
            self.weston.screenshot("02-profile-name.png")
            self.weston.type_text("Weston Tester")
            time.sleep(0.3)
            self.weston.click(win, 409, 415)
            # Wait until chatlist loads (window title gains "(2)" unread Device messages).
            deadline = time.monotonic() + 20.0
            while time.monotonic() < deadline:
                if any("(2)" in t for _, t, _, _ in self.weston.list_windows()):
                    break
                time.sleep(0.25)
            time.sleep(0.8)
            chatlist_shot = self.weston.screenshot("03-main-chatlist.png")

            # 2. Verify Device messages renders both messages and clears unread badge!
            self.weston.click(win, 120, 125)
            time.sleep(1.5)
            device_shot = self.weston.screenshot("03b-device-messages.png")
            dev_px = region_diff_pixels(chatlist_shot, device_shot, 560, 150, 1040, 650)
            print(f"[device] Device messages right-pane pixels changed on open: {dev_px}")
            self.assertGreater(dev_px, 4000, "Device messages did not render in chat pane!")
            self.assertFalse(
                any("(2)" in t for _, t, _, _ in self.weston.list_windows()),
                "Device messages unread badge (2) did not clear after viewing!",
            )

            # 3. Verify Saved Messages immediate send & paint (no availability error!)
            self.weston.click(win, 120, 185)
            time.sleep(0.6)
            before_send = self.weston.screenshot("04-saved-before-send.png")
            self.weston.type_text("Immediate render check!")
            time.sleep(0.2)
            self.weston.key("Return")
            time.sleep(1.2)
            after_send = self.weston.screenshot("05-saved-after-send.png")

            # Right-hand chat viewport in 1280x800 screenshot (window at ~231,68): x=560..1040, y=150..650
            changed_px = region_diff_pixels(before_send, after_send, 560, 150, 1040, 650)
            print(f"[chat] Saved Messages right-pane pixels changed immediately after send: {changed_px}")
            self.assertGreater(
                changed_px,
                400,
                "Sent message did not paint immediately in the chat history viewport!",
            )

            # 4. Verify Empty Group creation (0 contacts!) & immediate Group messaging
            self.weston.click(win, 32, 60)  # Hamburger menu
            time.sleep(0.5)
            self.weston.screenshot("05b-main-menu.png")
            self.weston.click(win, 100, 340)  # New Group
            time.sleep(0.6)
            self.weston.type_text("Solo Group")
            time.sleep(0.2)
            self.weston.key("Return")
            time.sleep(0.7)
            self.weston.click(win, 541, 594)  # Create (with 0 contacts selected!)
            time.sleep(1.5)
            before_grp = self.weston.screenshot("06-group-created.png")
            self.weston.type_text("Hello Solo Group!")
            time.sleep(0.2)
            self.weston.key("Return")
            time.sleep(1.2)
            after_grp = self.weston.screenshot("07-group-sent.png")
            grp_px = region_diff_pixels(before_grp, after_grp, 560, 150, 1040, 650)
            print(f"[group] Solo Group right-pane pixels changed after send: {grp_px}")
            self.assertGreater(grp_px, 400, "Empty group creation or messaging failed!")

            # 5. Verify Channel creation & broadcast immediate paint
            self.weston.click(win, 32, 60)  # Menu
            time.sleep(0.5)
            self.weston.click(win, 100, 380)  # New Channel
            time.sleep(0.6)
            self.weston.type_text("Broadcast Test")
            time.sleep(0.2)
            self.weston.click(win, 541, 418)  # Create
            time.sleep(1.5)
            self.weston.key("Escape")  # Close Subscribers modal
            time.sleep(0.5)
            before_ch = self.weston.screenshot("08-channel-created.png")
            self.weston.type_text("Hello Channel Broadcast!")
            time.sleep(0.2)
            self.weston.key("Return")
            time.sleep(1.2)
            after_ch = self.weston.screenshot("09-channel-sent.png")
            ch_px = region_diff_pixels(before_ch, after_ch, 560, 150, 1040, 650)
            print(f"[channel] Channel right-pane pixels changed after broadcast: {ch_px}")
            self.assertGreater(ch_px, 400, "Channel broadcast did not paint immediately!")

            # 6. Verify Menu -> Add Profile opens Delta Chat Add Profile (no Telegram!) & Back returns cleanly
            self.weston.click(win, 32, 60)  # Menu
            time.sleep(0.5)
            self.weston.screenshot("10-main-menu.png")
            self.weston.click(win, 100, 205)  # Add Profile
            time.sleep(0.8)
            add_profile_shot = self.weston.screenshot("11-add-profile.png")
            self.weston.click(win, 32, 60)  # Back arrow
            time.sleep(0.8)
            back_shot = self.weston.screenshot("12-back-from-add-profile.png")
            back_px = region_diff_pixels(add_profile_shot, back_shot, 240, 100, 1040, 680)
            print(f"[nav] Pixels changed returning via Back from Add Profile: {back_px}")
            self.assertGreater(back_px, 5000, "Back button on Add Profile did not return cleanly!")
        finally:
            app.stop()

        # 6. Seed a real WebXDC app into Saved Messages via Core RPC, then verify
        #    WARM BOOT speed + WebXDC card rendering + launching WebXDC in WebKitGTK!
        xdc_file = create_test_webxdc(
            self.work_dir / "auto-ping.xdc",
            name="Weston Ping XDC",
            auto_ping=True,
            summary_text="Webxdc Verified!",
        )
        seeded = run_rpc_script(
            acc_dir,
            f"""
acc_ids = rpc.call("get_all_account_ids")
assert acc_ids, "Expected configured Core account"
acc_id = int(acc_ids[0])
self_chat = int(rpc.call("get_chat_id_by_contact_id", [acc_id, 1]))
xdc_msg_id = int(rpc.call("send_msg", [acc_id, self_chat, {{"file": {str(xdc_file)!r}, "viewtype": "Webxdc"}}]))
print(json.dumps({{"acc_id": acc_id, "xdc_msg_id": xdc_msg_id}}))
""",
        )
        acc_id = seeded["acc_id"]
        xdc_msg_id = seeded["xdc_msg_id"]

        app2 = DeltagramApp(self.weston, self.work_dir / "run2", accounts_dir=acc_dir, home_dir=home_dir)
        try:
            win2 = app2.launch()
            print(f"[boot] Warm first visible window: {app2.boot_ms:.1f} ms")
            self.assertLess(app2.boot_ms, 1500.0, "Warm first window boot too slow")
            # Wait until chatlist finishes loading after warm boot
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                if any("(2)" in t for _, t, _, _ in self.weston.list_windows()):
                    break
                time.sleep(0.15)
            time.sleep(0.8)
            self.weston.screenshot("13-warm-boot-chatlist.png")

            # Open Saved Messages (row 1 now because we just sent WebXDC to it!)
            self.weston.click(win2, 120, 125)
            time.sleep(1.5)
            self.weston.screenshot("14-webxdc-card.png")

            # Click the "Start" footer button near the bottom of the latest message bubble
            self.weston.click(win2, 680, 560)
            time.sleep(4.0)
            self.weston.screenshot("15-webxdc-running.png")
            windows = self.weston.list_windows()
            print(f"[webxdc] Visible windows after clicking Start: {windows}")
        finally:
            app2.stop()

        # Verify whether WebKitGTK WebXDC window executed webxdc.js and pushed status update to Core!
        verified = run_rpc_script(
            acc_dir,
            f"""
updates = json.loads(rpc.call("get_webxdc_status_updates", [{acc_id}, {xdc_msg_id}, 0]))
info = rpc.call("get_webxdc_info", [{acc_id}, {xdc_msg_id}])
print(json.dumps({{"updates": updates, "info": info}}))
""",
        )
        updates = verified["updates"]
        info = verified["info"]
        print(f"[webxdc] Core updates after GUI launch: {updates}, summary={info.get('summary')!r}")
        self.assertGreaterEqual(
            len(updates),
            1,
            "WebXDC window did not execute webxdc.js sendUpdate back into Core!",
        )
        self.assertEqual(updates[0]["payload"]["ping"], 42)
        self.assertEqual(info.get("summary"), "Webxdc Verified!")


if __name__ == "__main__":
    unittest.main(verbosity=2)
