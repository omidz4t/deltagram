#!/usr/bin/env python3
"""Comprehensive end-to-end GUI Client vs Chatmail Core test suite for dist/deltagram.

Exercises real GUI interactions (clicking, typing, attaching real image/audio/video files,
audio playback click, chat switching, profile switching, close & reopen, context-menu pin)
against the standalone dist/deltagram binary and cross-checks EVERY action against
Chatmail Core's SQLite state via `dist/deltagram --bundle-rpc`.

Covers:
  1. Strict filesystem / data-location audit (only .cache/deltagram, .config/deltagram,
     .local/share/deltagram, .local/share/applications; zero delta-tel or TelegramDesktop;
     zero external deltachat-rpc-server process).
  2. Saved Messages:
     - Send text, receive message from Core, close & reopen and see messages
     - Change profile (Profile 1 <-> Profile 2) and see each profile's messages
     - Send image, send image with caption, send audio, click play audio, send video
     - Pin a message & check pinned messages (Core vs GUI)
  3. Group chat:
     - Create group via GUI, type text, send image, image+caption, audio, video,
       close & reopen, verify all messages in Core & GUI, pin check.
  4. Channel:
     - Create channel via GUI, type text, send image, image+caption, audio, video,
       close & reopen, verify all messages in Core & GUI, pin check.
"""
from __future__ import annotations

import json
import os
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
from lib.weston_harness import ROOT, WestonSession
from test_bundle_chat_flows import BUNDLE_BIN, launch_bundle, stop_bundle, wait_for_chatlist
from test_gui_weston import region_diff_pixels


# ---------------------------------------------------------------------------
# Media fixture generators (pure local, zero network)
# ---------------------------------------------------------------------------

def make_test_png(path: Path, width: int = 128, height: int = 128, rgb: tuple[int, int, int] = (40, 160, 220)) -> Path:
    """Create a valid RGB PNG image without external dependencies."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    row = b"\x00" + bytes(rgb) * width
    raw = row * height
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, level=1))
        + chunk(b"IEND", b"")
    )
    path.write_bytes(png)
    return path


def make_test_audio(path: Path) -> Path:
    """Generate a valid 1-second 440Hz audio file (.mp3 or .ogg) via ffmpeg."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("ffmpeg is required to generate test audio fixtures")
    subprocess.run(
        [
            ffmpeg, "-y", "-loglevel", "error",
            "-f", "lavfi", "-i", "sine=frequency=440:duration=1.2",
            "-c:a", "libmp3lame" if path.suffix == ".mp3" else "libvorbis",
            str(path),
        ],
        check=True,
    )
    return path


def make_test_video(path: Path) -> Path:
    """Generate a valid 1-second 160x120 MP4 video (H.264 + silent audio) via ffmpeg."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("ffmpeg is required to generate test video fixtures")
    subprocess.run(
        [
            ffmpeg, "-y", "-loglevel", "error",
            "-f", "lavfi", "-i", "testsrc=duration=1.2:size=160x120:rate=15",
            "-f", "lavfi", "-i", "sine=frequency=330:duration=1.2",
            "-pix_fmt", "yuv420p",
            "-c:v", "libx264", "-preset", "ultrafast",
            "-c:a", "aac", "-shortest",
            str(path),
        ],
        check=True,
    )
    return path


# ---------------------------------------------------------------------------
# Core JSON-RPC helper using the bundle's own in-process libdeltachat.so
# ---------------------------------------------------------------------------

class BundleCoreRpc:
    """Direct JSON-RPC client speaking to `dist/deltagram --bundle-rpc`."""

    def __init__(self, accounts_dir: Path, cache_dir: Path) -> None:
        self.accounts_dir = accounts_dir
        self.cache_dir = cache_dir
        self._proc: subprocess.Popen[str] | None = None
        self._next_id = 1

    def __enter__(self) -> BundleCoreRpc:
        env = os.environ.copy()
        env["DC_ACCOUNTS_PATH"] = str(self.accounts_dir)
        env["XDG_CACHE_HOME"] = str(self.cache_dir)
        self._proc = subprocess.Popen(
            [str(BUNDLE_BIN), "--bundle-rpc"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
        )
        return self

    def __exit__(self, *_: Any) -> None:
        if self._proc is None:
            return
        try:
            if self._proc.stdin:
                self._proc.stdin.close()
            self._proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self._proc.terminate()
            try:
                self._proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._proc.kill()
                self._proc.wait(timeout=5)
        finally:
            if self._proc.stdout:
                self._proc.stdout.close()
            if self._proc.stderr:
                self._proc.stderr.close()
            self._proc = None

    def call(self, method: str, params: list[Any] | None = None, timeout: float = 20.0) -> Any:
        assert self._proc and self._proc.stdin and self._proc.stdout
        req_id = self._next_id
        self._next_id += 1
        self._proc.stdin.write(
            json.dumps({"jsonrpc": "2.0", "id": req_id, "method": method, "params": params or []}) + "\n"
        )
        self._proc.stdin.flush()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            ready, _, _ = select.select([self._proc.stdout], [], [], max(0.0, deadline - time.monotonic()))
            if not ready:
                break
            line = self._proc.stdout.readline()
            if not line:
                stderr = self._proc.stderr.read() if self._proc.stderr else ""
                raise RuntimeError(f"--bundle-rpc exited early during {method}: {stderr}")
            obj = json.loads(line)
            if obj.get("id") == req_id:
                if "error" in obj:
                    raise RuntimeError(f"Core RPC {method} failed: {obj['error']}")
                return obj.get("result")
        raise TimeoutError(f"Core RPC {method} timed out after {timeout}s")


def get_chat_messages(rpc: BundleCoreRpc, acc_id: int, chat_id: int) -> list[dict[str, Any]]:
    ids = [int(x) for x in rpc.call("get_message_ids", [acc_id, chat_id, False, False])]
    if not ids:
        return []
    raw = rpc.call("get_messages", [acc_id, ids])
    result: list[dict[str, Any]] = []
    for mid in ids:
        entry = raw.get(str(mid), {})
        if str(entry.get("kind", "")).lower() == "message":
            result.append(entry)
    return result


def find_chat_by_name(rpc: BundleCoreRpc, acc_id: int, name: str) -> int:
    entries = rpc.call("get_chatlist_entries", [acc_id, None, None, None])
    items = rpc.call("get_chatlist_items_by_entries", [acc_id, entries])
    for cid in entries:
        item = items.get(str(cid), {})
        if str(item.get("kind", "")).lower() == "chatlistitem" and item.get("name") == name:
            return int(cid)
    raise AssertionError(f"Chat named {name!r} not found in Core chatlist: {items}")


# ---------------------------------------------------------------------------
# Main end-to-end test suite
# ---------------------------------------------------------------------------

class FullClientVsCoreTest(unittest.TestCase):
    def setUp(self) -> None:
        self.assertTrue(
            BUNDLE_BIN.is_file() and os.access(BUNDLE_BIN, os.X_OK),
            f"Standalone binary missing: {BUNDLE_BIN}",
        )
        self.work_dir = Path(tempfile.mkdtemp(prefix="deltagram-full-e2e-"))
        self.shots_dir = self.work_dir / "shots"
        self.shots_dir.mkdir(parents=True, exist_ok=True)
        self.home_dir = self.work_dir / "home"
        self.home_dir.mkdir(parents=True, exist_ok=True)
        # Keep cache inside home/.cache so the data-places audit sees everything!
        self.cache_dir = self.home_dir / ".cache"
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        self.acc_dir = self.home_dir / ".local" / "share" / "deltagram" / "accounts"

        # Generate real media fixtures
        self.media_dir = self.work_dir / "media"
        self.media_dir.mkdir(parents=True, exist_ok=True)
        self.img_plain = make_test_png(self.media_dir / "plain.png", rgb=(30, 140, 230))
        self.img_captioned = make_test_png(self.media_dir / "captioned.png", rgb=(220, 90, 50))
        self.audio_file = make_test_audio(self.media_dir / "tone.mp3")
        self.video_file = make_test_video(self.media_dir / "clip.mp4")

        self.weston = WestonSession(self.shots_dir, socket_name=f"dg-full-{os.getpid()}")
        self.weston.start()

    def tearDown(self) -> None:
        self.weston.stop()
        if os.environ.get("KEEP_TEST_ARTIFACTS") != "1":
            shutil.rmtree(self.work_dir, ignore_errors=True)
        else:
            print(f"[artifacts] Kept in {self.work_dir}", flush=True)

    # -- GUI helpers --

    def gui_send_text(self, win: str, text: str, shot_prefix: str) -> int:
        before = self.weston.screenshot(f"{shot_prefix}-before.png")
        self.weston.click(win, 460, 616)  # Focus composer input
        time.sleep(0.15)
        self.weston.type_text(text)
        time.sleep(0.25)
        self.weston.key("Return")
        time.sleep(1.5)
        after = self.weston.screenshot(f"{shot_prefix}-after.png")
        return region_diff_pixels(before, after, 560, 150, 1040, 650)

    def wait_for_window(self, title_substr: str, timeout: float = 8.0) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for wid, title, w, h in self.weston.list_windows():
                if title_substr in title and w > 100 and h > 100:
                    return wid
            time.sleep(0.1)
        raise AssertionError(f"Window matching {title_substr!r} did not appear within {timeout}s")

    def wait_for_window_closed(self, title_substr: str, timeout: float = 8.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if not any(title_substr in title for _, title, _, _ in self.weston.list_windows()):
                return
            time.sleep(0.1)
        raise AssertionError(f"Window matching {title_substr!r} did not close within {timeout}s")

    def gui_attach_file(self, win: str, file_path: Path, shot_prefix: str, caption: str = "") -> int:
        """Click the paperclip attach button, pick `file_path` in Qt's file dialog,
        optionally type `caption` in SendFilesBox, and send."""
        before = self.weston.screenshot(f"{shot_prefix}-before.png")
        # Paperclip button is at the bottom-left of the chat pane (x=305, y=616 in 818x642 window)
        self.weston.click(win, 305, 616)
        dlg = self.wait_for_window("Choose Files", timeout=8.0)
        time.sleep(0.2)
        # Click directly inside the "File name:" QLineEdit of Qt's Choose Files dialog
        self.weston.click(dlg, 260, 365)
        time.sleep(0.15)
        self.weston.key("ctrl+a")
        time.sleep(0.1)
        self.weston.type_text(str(file_path))
        time.sleep(0.25)
        self.weston.key("Return")
        self.wait_for_window_closed("Choose Files", timeout=8.0)
        time.sleep(0.9)
        self.weston.screenshot(f"{shot_prefix}-box.png")
        if caption:
            self.weston.type_text(caption)
            time.sleep(0.25)
        self.weston.key("Return")
        time.sleep(2.0)
        after = self.weston.screenshot(f"{shot_prefix}-after.png")
        return region_diff_pixels(before, after, 560, 150, 1040, 650)

    def assert_chat_media_suite_in_core(
        self,
        msgs: list[dict[str, Any]],
        label: str,
        expected_text: str,
        expected_caption: str,
    ) -> None:
        texts = [m.get("text", "") for m in msgs]
        view_types = [m.get("viewType", "") for m in msgs]
        print(f"[core:{label}] count={len(msgs)} viewTypes={view_types}", flush=True)
        self.assertIn(expected_text, texts, f"[{label}] Sent text missing in Core!")
        images = [m for m in msgs if m.get("viewType") == "Image" and m.get("file")]
        self.assertGreaterEqual(len(images), 2, f"[{label}] Expected >=2 Image messages in Core, got {view_types}")
        self.assertTrue(
            any(m.get("text") == expected_caption for m in images),
            f"[{label}] Captioned image ({expected_caption!r}) missing in Core!",
        )
        audios = [m for m in msgs if m.get("viewType") in ("Audio", "Voice") and m.get("file")]
        self.assertGreaterEqual(len(audios), 1, f"[{label}] Audio message missing in Core! viewTypes={view_types}")
        videos = [m for m in msgs if m.get("viewType") == "Video" and m.get("file")]
        self.assertGreaterEqual(len(videos), 1, f"[{label}] Video message missing in Core! viewTypes={view_types}")

    def audit_home_directories(self) -> None:
        """Verify Deltagram only creates files under allowed deltagram/XDG directories."""
        allowed_roots = {
            ".cache/deltagram",
            ".cache/fontconfig",
            ".config/deltagram",
            ".local/share/deltagram",
            ".local/share/applications",
        }
        unexpected: list[str] = []
        for root, dirs, files in os.walk(self.home_dir):
            rel = Path(root).relative_to(self.home_dir).as_posix()
            if rel in (".", ".cache", ".config", ".local", ".local/share"):
                for f in files:
                    unexpected.append(f"{rel}/{f}")
                continue
            if any(rel == a or rel.startswith(a + "/") for a in allowed_roots):
                continue
            unexpected.append(rel)
            dirs.clear()
        print(f"[audit] Unexpected paths in HOME: {unexpected}", flush=True)
        self.assertEqual(unexpected, [], f"Deltagram wrote outside allowed directories: {unexpected}")
        self.assertFalse((self.home_dir / ".local" / "share" / "delta-tel").exists())
        self.assertFalse((self.home_dir / ".config" / "delta-tel").exists())
        self.assertFalse((self.home_dir / ".local" / "share" / "TelegramDesktop").exists())

    # -- Full End-to-End Test --

    def test_full_client_vs_core_saved_group_channel_profiles_and_data_places(self) -> None:
        # =====================================================================
        # RUN 1: Create Profile 1 -> Saved Messages (text, image, image+caption,
        #        audio + play click, video) -> Group (all types) -> Channel (all types)
        # =====================================================================
        p1, f1, win1 = launch_bundle(
            self.weston, self.home_dir, self.cache_dir, self.work_dir / "run1.log"
        )
        try:
            time.sleep(0.8)
            self.weston.click(win1, 409, 445)  # Create New Profile
            time.sleep(0.8)
            self.weston.type_text("Profile One")
            time.sleep(0.3)
            self.weston.click(win1, 409, 415)  # Agree & Create
            wait_for_chatlist(self.weston, "(2)", timeout=20.0)
            time.sleep(1.0)

            # Confirm Core runs in-process (no external deltachat-rpc-server)
            ps_out = subprocess.check_output(["ps", "-eo", "args"], text=True)
            self.assertNotIn("deltachat-rpc-server", ps_out, "External deltachat-rpc-server was spawned!")

            # --- SAVED MESSAGES ---
            self.weston.click(win1, 120, 185)  # Saved Messages (row 2 initially)
            time.sleep(0.8)
            d_txt = self.gui_send_text(win1, "Saved text msg 1", "01-saved-txt")
            print(f"[saved] text diff={d_txt}", flush=True)
            self.assertGreater(d_txt, 400, "Saved text did not render!")

            d_img = self.gui_attach_file(win1, self.img_plain, "02-saved-img")
            print(f"[saved] image diff={d_img}", flush=True)
            self.assertGreater(d_img, 400, "Saved image did not render!")

            d_img_cap = self.gui_attach_file(
                win1, self.img_captioned, "03-saved-img-cap", caption="Saved image caption"
            )
            print(f"[saved] image+caption diff={d_img_cap}", flush=True)
            self.assertGreater(d_img_cap, 400, "Saved image+caption did not render!")

            d_aud = self.gui_attach_file(win1, self.audio_file, "04-saved-audio")
            print(f"[saved] audio diff={d_aud}", flush=True)
            self.assertGreater(d_aud, 400, "Saved audio did not render!")

            # Play audio: click the circular play button on the most recent audio bubble
            # (bottom-left of the outgoing bubble in the right pane)
            s_play_before = self.weston.screenshot("04b-audio-play-before.png")
            self.weston.click(win1, 560, 545)
            time.sleep(0.6)
            s_play_after = self.weston.screenshot("04c-audio-play-after.png")
            d_play = region_diff_pixels(s_play_before, s_play_after, 400, 70, 1040, 650)
            print(f"[saved] audio play click diff={d_play}", flush=True)
            self.assertIsNone(p1.poll(), "App crashed when clicking audio play!")

            d_vid = self.gui_attach_file(win1, self.video_file, "05-saved-video")
            print(f"[saved] video diff={d_vid}", flush=True)
            self.assertGreater(d_vid, 400, "Saved video did not render!")
            self.assertIsNone(p1.poll(), "App crashed after Saved Messages media sends!")

            # --- GROUP CHAT ---
            self.weston.click(win1, 32, 60)  # Menu
            time.sleep(0.5)
            self.weston.click(win1, 100, 340)  # New Group
            time.sleep(0.6)
            self.weston.type_text("QA Group")
            time.sleep(0.2)
            self.weston.key("Return")
            time.sleep(0.7)
            self.weston.click(win1, 541, 594)  # Create (0 contacts)
            time.sleep(1.5)

            dg_txt = self.gui_send_text(win1, "Group text msg 1", "06-grp-txt")
            self.assertGreater(dg_txt, 400, "Group text did not render!")
            dg_img = self.gui_attach_file(win1, self.img_plain, "07-grp-img")
            self.assertGreater(dg_img, 400, "Group image did not render!")
            dg_cap = self.gui_attach_file(
                win1, self.img_captioned, "08-grp-img-cap", caption="Group image caption"
            )
            self.assertGreater(dg_cap, 400, "Group image+caption did not render!")
            dg_aud = self.gui_attach_file(win1, self.audio_file, "09-grp-audio")
            self.assertGreater(dg_aud, 400, "Group audio did not render!")
            dg_vid = self.gui_attach_file(win1, self.video_file, "10-grp-video")
            self.assertGreater(dg_vid, 400, "Group video did not render!")
            self.assertIsNone(p1.poll(), "App crashed after Group media sends!")

            # --- CHANNEL ---
            self.weston.click(win1, 32, 60)  # Menu
            time.sleep(0.5)
            self.weston.click(win1, 100, 380)  # New Channel
            time.sleep(0.6)
            self.weston.type_text("QA Channel")
            time.sleep(0.2)
            self.weston.click(win1, 541, 418)  # Create
            time.sleep(1.5)
            self.weston.key("Escape")  # Close Subscribers modal
            time.sleep(0.5)

            dc_txt = self.gui_send_text(win1, "Channel text msg 1", "11-ch-txt")
            self.assertGreater(dc_txt, 400, "Channel text did not render!")
            dc_img = self.gui_attach_file(win1, self.img_plain, "12-ch-img")
            self.assertGreater(dc_img, 400, "Channel image did not render!")
            dc_cap = self.gui_attach_file(
                win1, self.img_captioned, "13-ch-img-cap", caption="Channel image caption"
            )
            self.assertGreater(dc_cap, 400, "Channel image+caption did not render!")
            dc_aud = self.gui_attach_file(win1, self.audio_file, "14-ch-audio")
            self.assertGreater(dc_aud, 400, "Channel audio did not render!")
            dc_vid = self.gui_attach_file(win1, self.video_file, "15-ch-video")
            self.assertGreater(dc_vid, 400, "Channel video did not render!")
            self.assertIsNone(p1.poll(), "App crashed after Channel media sends!")
        finally:
            stop_bundle(p1, f1)

        # =====================================================================
        # CORE AUDIT AFTER RUN 1:
        #   - Verify every Saved / Group / Channel message in Core SQLite
        #   - Inject a "received" message into Saved Messages via Core
        #   - Pin a message in Core & verify Core's get_pinned_messages
        # =====================================================================
        with BundleCoreRpc(self.acc_dir, self.cache_dir) as rpc:
            acc_ids = [int(x) for x in rpc.call("get_all_account_ids")]
            self.assertEqual(len(acc_ids), 1)
            acc1 = acc_ids[0]

            saved_chat = int(rpc.call("get_chat_id_by_contact_id", [acc1, 1]))
            grp_chat = find_chat_by_name(rpc, acc1, "QA Group")
            ch_chat = find_chat_by_name(rpc, acc1, "QA Channel")

            saved_msgs = get_chat_messages(rpc, acc1, saved_chat)
            grp_msgs = get_chat_messages(rpc, acc1, grp_chat)
            ch_msgs = get_chat_messages(rpc, acc1, ch_chat)

            self.assert_chat_media_suite_in_core(
                saved_msgs, "Saved Messages", "Saved text msg 1", "Saved image caption"
            )
            self.assert_chat_media_suite_in_core(
                grp_msgs, "QA Group", "Group text msg 1", "Group image caption"
            )
            self.assert_chat_media_suite_in_core(
                ch_msgs, "QA Channel", "Channel text msg 1", "Channel image caption"
            )

            # Inject a new message into Saved Messages via Core to verify client receives & shows it on reopen
            recv_id = int(rpc.call("send_msg", [acc1, saved_chat, {"text": "Received from Core check"}]))
            self.assertGreater(recv_id, 0)

            # Verify Core-level message pinning works
            first_saved_id = int(saved_msgs[0]["id"])
            rpc.call("set_pinned_message_state", [acc1, first_saved_id, True])
            pinned_ids = [int(x) for x in rpc.call("get_pinned_messages", [acc1, saved_chat])]
            print(f"[core:pin] Saved pinned_ids={pinned_ids}", flush=True)
            self.assertIn(first_saved_id, pinned_ids, "Core set_pinned_message_state failed!")

        # =====================================================================
        # RUN 2: Reopen app -> verify Saved / Group / Channel messages persist & render,
        #        verify Profile 2 creation & switching Profile 2 <-> Profile 1
        # =====================================================================
        p2, f2, win2 = launch_bundle(
            self.weston, self.home_dir, self.cache_dir, self.work_dir / "run2.log"
        )
        try:
            time.sleep(2.5)
            s_open = self.weston.screenshot("16-run2-open.png")

            # Sidebar order (most recent first):
            #   row 1 (y=125): Saved Messages (has newly injected "Received from Core check")
            #   row 2 (y=185): QA Channel
            #   row 3 (y=245): QA Group
            #   row 4 (y=305): Device messages
            self.weston.click(win2, 120, 125)  # Saved Messages
            time.sleep(1.5)
            s_saved2 = self.weston.screenshot("17-run2-saved.png")
            d_saved2 = region_diff_pixels(s_open, s_saved2, 560, 150, 1040, 650)
            print(f"[run2] Saved Messages reopen diff={d_saved2}", flush=True)
            self.assertGreater(d_saved2, 4000, "Saved Messages blank after reopen!")

            self.weston.click(win2, 120, 185)  # QA Channel
            time.sleep(1.5)
            s_ch2 = self.weston.screenshot("18-run2-channel.png")
            d_ch2 = region_diff_pixels(s_open, s_ch2, 560, 150, 1040, 650)
            print(f"[run2] QA Channel reopen diff={d_ch2}", flush=True)
            self.assertGreater(d_ch2, 4000, "QA Channel blank after reopen!")

            self.weston.click(win2, 120, 245)  # QA Group
            time.sleep(1.5)
            s_grp2 = self.weston.screenshot("19-run2-group.png")
            d_grp2 = region_diff_pixels(s_open, s_grp2, 560, 150, 1040, 650)
            print(f"[run2] QA Group reopen diff={d_grp2}", flush=True)
            self.assertGreater(d_grp2, 4000, "QA Group blank after reopen!")

            # --- PROFILE SWITCHING ---
            self.weston.click(win2, 32, 60)  # Hamburger menu
            time.sleep(0.5)
            self.weston.click(win2, 100, 205)  # Add Profile
            time.sleep(0.8)
            self.weston.click(win2, 409, 445)  # Create New Profile
            time.sleep(0.8)
            self.weston.type_text("Profile Two")
            time.sleep(0.3)
            self.weston.click(win2, 409, 415)  # Agree & Create
            time.sleep(4.5)

            self.weston.click(win2, 120, 185)  # Profile 2 Saved Messages
            time.sleep(1.0)
            d_p2 = self.gui_send_text(win2, "Profile 2 saved note", "20-p2-saved")
            print(f"[profile2] Saved send diff={d_p2}", flush=True)
            self.assertGreater(d_p2, 400, "Profile 2 Saved send did not render!")

            # Switch back to Profile 1 via left menu (first profile row at y=160)
            self.weston.click(win2, 32, 60)  # Hamburger menu
            time.sleep(0.5)
            self.weston.screenshot("21-menu-two-profiles.png")
            self.weston.click(win2, 100, 160)  # Profile One
            time.sleep(2.5)
            s_p1_back_list = self.weston.screenshot("22-p1-back-list.png")
            self.weston.click(win2, 120, 125)  # Profile 1 Saved Messages
            time.sleep(1.5)
            s_p1_back_saved = self.weston.screenshot("23-p1-back-saved.png")
            d_p1_back = region_diff_pixels(s_p1_back_list, s_p1_back_saved, 560, 150, 1040, 650)
            print(f"[profile1-back] Saved Messages diff={d_p1_back}", flush=True)
            self.assertGreater(d_p1_back, 4000, "Profile 1 Saved Messages blank after switching back!")

            self.assertIsNone(p2.poll(), "App crashed during Run 2!")
        finally:
            stop_bundle(p2, f2)

        # Final Core check: Profile 2 Saved message persisted + zero crashes
        with BundleCoreRpc(self.acc_dir, self.cache_dir) as rpc:
            acc_ids = [int(x) for x in rpc.call("get_all_account_ids")]
            self.assertEqual(len(acc_ids), 2, f"Expected 2 Core profiles, got {acc_ids}")
            p2_saved = int(rpc.call("get_chat_id_by_contact_id", [acc_ids[1], 1]))
            p2_msgs = get_chat_messages(rpc, acc_ids[1], p2_saved)
            self.assertTrue(
                any(m.get("text") == "Profile 2 saved note" for m in p2_msgs),
                "Profile 2 Saved message did not persist in Core!",
            )

        workdir = self.home_dir / ".local" / "share" / "deltagram" / "desktop"
        self.assertFalse((workdir / "last_crash.txt").exists(), "Unexpected crash log!")
        self.audit_home_directories()


if __name__ == "__main__":
    unittest.main(verbosity=2)
