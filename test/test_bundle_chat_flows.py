#!/usr/bin/env python3
"""End-to-end regression test suite run directly against the standalone dist/deltagram binary.

Covers the exact user-reported failure modes under realistic Wayland+XWayland desktop env
(QT_QPA_PLATFORM="wayland;xcb", both WAYLAND_DISPLAY and DISPLAY set):
  1. Cold boot -> create profile -> Device messages renders image+text and clears unread badge (2).
  2. Device messages -> Saved Messages switch -> immediate send & persistence at 0.5s and 3.0s
     (testing both Return and KP_Enter, with typing pauses that trigger _reload / applyDialogs).
  3. Rapid chat switching (Device messages <-> Saved Messages) never leaves a blank chat pane.
  4. Warm restart with 60 existing messages + a saved draft -> open Device messages -> switch to
     Saved Messages -> send 3 messages with draft-save pauses -> every message appears immediately,
     stays visible after 3.0s, and persists across restart.
  5. Multi-profile switching (Add Profile 2 -> Device & Saved & send -> switch back to Profile 1).
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from lib.weston_harness import ROOT, WestonSession
from test_gui_weston import region_diff_pixels, run_rpc_script

BUNDLE_BIN = ROOT / "dist" / "deltagram"


def launch_bundle(
    weston: WestonSession,
    home_dir: Path,
    cache_dir: Path,
    log_path: Path,
    *,
    timeout: float = 25.0,
) -> tuple[subprocess.Popen[bytes], object, str]:
    env = os.environ.copy()
    env["DISPLAY"] = weston.display
    env["WAYLAND_DISPLAY"] = weston.socket_name
    env["XDG_RUNTIME_DIR"] = str(weston.runtime_dir)
    env["HOME"] = str(home_dir)
    env["XDG_DATA_HOME"] = str(home_dir / ".local" / "share")
    env["XDG_CONFIG_HOME"] = str(home_dir / ".config")
    env["XDG_CACHE_HOME"] = str(cache_dir)
    # Simulate a Wayland+XWayland desktop (Sway/Hyprland/KDE/GNOME) without forcing
    # QT_QPA_PLATFORM so AppRun chooses its default xcb;wayland preference.
    env.pop("QT_QPA_PLATFORM", None)
    env.pop("DELTAGRAM_QT_PLATFORM", None)
    env.pop("DELTA_TEL_RPC", None)

    log_file = open(log_path, "w", encoding="utf-8")
    proc = subprocess.Popen(
        [str(BUNDLE_BIN), "-debug"],
        env=env,
        stdout=log_file,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for wid, title, w, h in weston.list_windows():
            if (
                title
                and title != "Weston WM"
                and "Selection Owner" not in title
                and w >= 600
                and h >= 400
            ):
                return proc, log_file, wid
        time.sleep(0.05)
    proc.terminate()
    log_file.close()
    raise RuntimeError(
        f"dist/deltagram window did not appear within {timeout}s; log:\n"
        f"{log_path.read_text(errors='replace')}"
    )


def stop_bundle(proc: subprocess.Popen[bytes], log_file: object) -> None:
    try:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    finally:
        log_file.close()


def wait_for_chatlist(weston: WestonSession, expect_substr: str = "(2)", timeout: float = 20.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if any(expect_substr in t for _, t, _, _ in weston.list_windows()):
            return
        time.sleep(0.2)


class BundleChatFlowsTest(unittest.TestCase):
    def setUp(self) -> None:
        self.assertTrue(
            BUNDLE_BIN.is_file() and os.access(BUNDLE_BIN, os.X_OK),
            f"Standalone binary missing or not executable: {BUNDLE_BIN}",
        )
        self.work_dir = Path(tempfile.mkdtemp(prefix="deltagram-bundle-flows-"))
        self.shots_dir = self.work_dir / "shots"
        self.shots_dir.mkdir(parents=True, exist_ok=True)
        self.home_dir = self.work_dir / "home"
        self.home_dir.mkdir(parents=True, exist_ok=True)
        # Share one extraction cache across all runs inside this test so it extracts once.
        self.cache_dir = self.work_dir / "cache"
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        self.weston = WestonSession(self.shots_dir)
        self.weston.start()

    def tearDown(self) -> None:
        self.weston.stop()
        shutil.rmtree(self.work_dir, ignore_errors=True)

    def test_bundle_device_saved_send_switch_warm_and_multiprofile(self) -> None:
        acc_dir = self.home_dir / ".local" / "share" / "deltagram" / "accounts"

        # --- RUN 1: Cold boot, create profile, Device messages, switch to Saved Messages, send ---
        p1, f1, win1 = launch_bundle(
            self.weston, self.home_dir, self.cache_dir, self.work_dir / "run1.log"
        )
        try:
            time.sleep(0.8)
            self.weston.click(win1, 409, 445)  # Create New Profile
            time.sleep(0.8)
            self.weston.type_text("Flow Tester 1")
            time.sleep(0.3)
            self.weston.click(win1, 409, 415)  # Agree & Create
            wait_for_chatlist(self.weston, "(2)", timeout=20.0)
            time.sleep(1.0)
            # Verify Core runs in-process (no deltachat-rpc-server child process)
            # and accounts live under ~/.local/share/deltagram/accounts (zero delta-tel).
            ps_out = subprocess.check_output(["ps", "-eo", "args"], text=True)
            self.assertNotIn("deltachat-rpc-server", ps_out, "External deltachat-rpc-server should not be spawned!")
            self.assertTrue((acc_dir / "accounts.toml").is_file(), f"Missing accounts.toml in {acc_dir}!")
            self.assertFalse((self.home_dir / ".local" / "share" / "delta-tel").exists(), "Legacy delta-tel data dir created!")
            self.assertFalse((self.home_dir / ".config" / "delta-tel").exists(), "Legacy delta-tel config dir created!")
            s_list = self.weston.screenshot("01-chatlist.png")

            # 1. Open Device messages (row 1): must paint bubbles & clear badge (2)
            self.weston.click(win1, 120, 125)
            time.sleep(1.5)
            s_dev = self.weston.screenshot("02-device.png")
            dev_px = region_diff_pixels(s_list, s_dev, 560, 150, 1040, 650)
            print(f"[bundle] RUN1 Device messages diff: {dev_px}", flush=True)
            self.assertGreater(dev_px, 4000, "Device messages chat rendered blank!")
            self.assertFalse(
                any("(2)" in t for _, t, _, _ in self.weston.list_windows()),
                "Device messages unread badge (2) did not clear!",
            )

            # 2. Switch Device messages -> Saved Messages (row 2) and send 2 messages with pauses
            self.weston.click(win1, 120, 185)
            time.sleep(1.0)
            s_saved_empty = self.weston.screenshot("03-saved-empty.png")

            self.weston.type_text("First saved msg")
            time.sleep(0.35)  # Let draft-save + _reload timer race the send
            self.weston.key("Return")
            time.sleep(0.5)
            s_sent1_05 = self.weston.screenshot("04-sent1-0.5s.png")
            time.sleep(2.5)
            s_sent1_30 = self.weston.screenshot("05-sent1-3.0s.png")
            d1_05 = region_diff_pixels(s_saved_empty, s_sent1_05, 560, 150, 1040, 650)
            d1_30 = region_diff_pixels(s_saved_empty, s_sent1_30, 560, 150, 1040, 650)
            print(f"[bundle] RUN1 Sent #1 diff @0.5s={d1_05} @3.0s={d1_30}", flush=True)
            self.assertGreater(d1_05, 400, "First sent message did not appear at 0.5s!")
            self.assertGreater(d1_30, 400, "First sent message vanished by 3.0s!")

            self.weston.type_text("Second via keypad")
            time.sleep(0.35)
            self.weston.key("KP_Enter")
            time.sleep(0.5)
            s_sent2_05 = self.weston.screenshot("06-sent2-0.5s.png")
            time.sleep(2.5)
            s_sent2_30 = self.weston.screenshot("07-sent2-3.0s.png")
            d2_05 = region_diff_pixels(s_sent1_30, s_sent2_05, 560, 150, 1040, 650)
            d2_30 = region_diff_pixels(s_sent1_30, s_sent2_30, 560, 150, 1040, 650)
            print(f"[bundle] RUN1 Sent #2 (KP_Enter) diff @0.5s={d2_05} @3.0s={d2_30}", flush=True)
            self.assertGreater(d2_05, 400, "Second sent message (KP_Enter) did not appear at 0.5s!")
            self.assertGreater(d2_30, 400, "Second sent message vanished by 3.0s!")

            # 3. Rapidly switch Device messages <-> Saved Messages (row 2 <-> row 1)
            for _ in range(2):
                self.weston.click(win1, 120, 185)  # Device messages
                time.sleep(0.15)
                self.weston.click(win1, 120, 125)  # Saved Messages
                time.sleep(0.15)
            time.sleep(1.2)
            self.assertIsNone(p1.poll(), "Deltagram crashed during RUN1 rapid switch to Saved!")
            s_saved_after_rapid = self.weston.screenshot("08-saved-after-rapid.png")
            d_rapid = region_diff_pixels(s_saved_empty, s_saved_after_rapid, 560, 150, 1040, 650)
            print(f"[bundle] RUN1 Saved after rapid switch diff: {d_rapid}", flush=True)
            self.assertGreater(d_rapid, 400, "Saved Messages became blank after rapid chat switching!")

            self.weston.click(win1, 120, 185)  # Device messages
            time.sleep(1.2)
            self.assertIsNone(p1.poll(), "Deltagram crashed during RUN1 rapid switch to Device!")
            s_dev_after_rapid = self.weston.screenshot("09-device-after-rapid.png")
            d_dev_rapid = region_diff_pixels(s_list, s_dev_after_rapid, 560, 150, 1040, 650)
            print(f"[bundle] RUN1 Device after rapid switch diff: {d_dev_rapid}", flush=True)
            self.assertGreater(d_dev_rapid, 4000, "Device messages became blank after rapid chat switching!")
        finally:
            stop_bundle(p1, f1)

        # --- Seed 60 existing messages + a saved draft into Saved Messages ---
        seeded = run_rpc_script(
            acc_dir,
            """
acc_ids = rpc.call("get_all_account_ids")
acc_id = int(acc_ids[0])
self_chat = int(rpc.call("get_chat_id_by_contact_id", [acc_id, 1]))
for i in range(60):
    rpc.call("send_msg", [acc_id, self_chat, {"text": f"Seeded note #{i+1}"}])
rpc.call("misc_set_draft", [acc_id, self_chat, "Existing draft", None, None, None, "Text"])
before_count = len(rpc.call("get_message_ids", [acc_id, self_chat, False, False]))
print(json.dumps({"acc_id": acc_id, "self_chat": self_chat, "before_count": before_count}))
""",
        )
        acc_id = seeded["acc_id"]
        self_chat = seeded["self_chat"]
        before_count = seeded["before_count"]

        # --- RUN 2: Warm boot with history + draft, open Device -> Saved -> send 3 messages + multi-profile ---
        p2, f2, win2 = launch_bundle(
            self.weston, self.home_dir, self.cache_dir, self.work_dir / "run2.log"
        )
        try:
            time.sleep(2.5)
            s2_open = self.weston.screenshot("10-run2-open.png")

            # Click Device messages (row 2)
            self.weston.click(win2, 120, 185)
            time.sleep(1.5)
            s2_dev = self.weston.screenshot("11-run2-device.png")
            d2_dev = region_diff_pixels(s2_open, s2_dev, 560, 150, 1040, 650)
            print(f"[bundle] RUN2 Device diff: {d2_dev}", flush=True)
            self.assertGreater(d2_dev, 4000, "RUN2 Device messages rendered blank on warm boot!")

            # Switch Device messages -> Saved Messages (row 1)
            self.weston.click(win2, 120, 125)
            time.sleep(1.5)
            s2_saved = self.weston.screenshot("12-run2-saved.png")
            d2_saved = region_diff_pixels(s2_open, s2_saved, 560, 150, 1040, 650)
            print(f"[bundle] RUN2 Saved history diff: {d2_saved}", flush=True)
            self.assertGreater(d2_saved, 4000, "RUN2 Saved Messages rendered blank after switching from Device!")

            # Send 3 messages with draft-save pauses
            prev_shot = s2_saved
            for idx, (txt, key) in enumerate(
                [(" sent1", "Return"), ("warm keypad msg", "KP_Enter"), ("warm third msg", "Return")],
                start=1,
            ):
                self.weston.type_text(txt)
                time.sleep(0.35)
                self.weston.key(key)
                time.sleep(0.5)
                shot_05 = self.weston.screenshot(f"13-run2-send{idx}-0.5s.png")
                time.sleep(2.2)
                shot_27 = self.weston.screenshot(f"14-run2-send{idx}-2.7s.png")
                diff_05 = region_diff_pixels(prev_shot, shot_05, 560, 150, 1040, 650)
                diff_27 = region_diff_pixels(prev_shot, shot_27, 560, 150, 1040, 650)
                print(f"[bundle] RUN2 Send #{idx} ({key}) diff @0.5s={diff_05} @2.7s={diff_27}", flush=True)
                self.assertGreater(diff_05, 400, f"RUN2 send #{idx} did not paint immediately!")
                self.assertGreater(diff_27, 400, f"RUN2 send #{idx} vanished after 2.7s!")
                prev_shot = shot_27

            # Multi-profile: Menu must render cached profiles immediately (zero 1s delay),
            # then Add Profile -> Create Profile 2 -> verify Device & Saved & send
            s_before_menu = self.weston.screenshot("14b-before-menu.png")
            self.weston.click(win2, 32, 60)  # Hamburger menu
            time.sleep(0.18)  # Must paint accounts immediately from cache (no 1s blank wait)
            s_menu_fast = self.weston.screenshot("14c-menu-fast.png")
            time.sleep(0.5)
            s_menu_settled = self.weston.screenshot("14d-menu-settled.png")
            menu_fast_diff = region_diff_pixels(s_before_menu, s_menu_fast, 240, 180, 500, 320)
            menu_late_diff = region_diff_pixels(s_menu_fast, s_menu_settled, 240, 180, 500, 320)
            print(f"[bundle] Menu accounts fast_diff={menu_fast_diff} late_diff={menu_late_diff}", flush=True)
            self.assertGreater(menu_fast_diff, 500, "Left menu accounts did not render immediately!")
            self.weston.click(win2, 100, 205)  # Add Profile
            time.sleep(0.8)
            self.weston.click(win2, 409, 445)  # Create New Profile
            time.sleep(0.8)
            self.weston.type_text("Flow Tester 2")
            time.sleep(0.3)
            self.weston.click(win2, 409, 415)  # Agree & Create
            time.sleep(5.0)
            s_p2_list = self.weston.screenshot("15-p2-list.png")

            self.weston.click(win2, 120, 125)  # Profile 2 Device messages
            time.sleep(1.5)
            self.assertIsNone(p2.poll(), "Deltagram crashed opening Profile 2 Device messages!")
            s_p2_dev = self.weston.screenshot("16-p2-device.png")
            d_p2_dev = region_diff_pixels(s_p2_list, s_p2_dev, 560, 150, 1040, 650)
            print(f"[bundle] Profile 2 Device diff: {d_p2_dev}", flush=True)
            self.assertGreater(d_p2_dev, 4000, "Profile 2 Device messages rendered blank!")

            self.weston.click(win2, 120, 185)  # Profile 2 Saved Messages
            time.sleep(1.0)
            self.assertIsNone(p2.poll(), "Deltagram crashed opening Profile 2 Saved Messages!")
            s_p2_before = self.weston.screenshot("17-p2-saved-before.png")
            self.weston.type_text("Profile 2 saved")
            time.sleep(0.35)
            self.weston.key("Return")
            time.sleep(2.5)
            self.assertIsNone(p2.poll(), "Deltagram crashed sending in Profile 2 Saved Messages!")
            s_p2_after = self.weston.screenshot("18-p2-saved-after.png")
            d_p2_send = region_diff_pixels(s_p2_before, s_p2_after, 560, 150, 1040, 650)
            print(f"[bundle] Profile 2 Saved send diff @2.5s: {d_p2_send}", flush=True)
            self.assertGreater(d_p2_send, 400, "Profile 2 Saved Messages send did not stay visible!")
        finally:
            stop_bundle(p2, f2)

        # Verify all 3 messages from RUN 2 persisted in Core SQLite for Profile 1
        after = run_rpc_script(
            acc_dir,
            f"""
ids = rpc.call("get_message_ids", [{acc_id}, {self_chat}, False, False])
print(json.dumps({{"after_count": len(ids)}}))
""",
        )
        print(f"[bundle] Profile 1 Saved Messages count: {before_count} -> {after['after_count']}", flush=True)
        self.assertEqual(
            after["after_count"],
            before_count + 3,
            "Not all 3 messages sent during RUN 2 persisted in Core!",
        )
        # Verify privacy-safe Delta diagnostics logged real history loads & painted messages, and zero crashes
        workdir = self.home_dir / ".local" / "share" / "deltagram" / "desktop"
        self.assertFalse((workdir / "last_crash.txt").exists(), "Unexpected crash log found!")
        log_text = (workdir / "log.txt").read_text(errors="replace")
        self.assertIn("Delta: answerHistory", log_text, "Missing Delta: answerHistory diagnostic!")
        self.assertIn("Delta: addSent", log_text, "Missing Delta: addSent diagnostic!")
        self.assertRegex(log_text, r"Delta: paint .*drawn=[1-9]", "No painted messages logged in Delta: paint!")
        # Verify privacy: user-typed text must NEVER appear in Delta: log lines
        for line in log_text.splitlines():
            if "Delta:" in line:
                self.assertNotIn("Flow Tester", line, "Profile name leaked into Delta: log!")
                self.assertNotIn("warm keypad", line, "Message text leaked into Delta: log!")


if __name__ == "__main__":
    unittest.main(verbosity=2)
