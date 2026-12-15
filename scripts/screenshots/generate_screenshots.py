#!/usr/bin/env python3
"""Reproducible Deltagram screenshot generator with multi-profile Harry Potter Easter eggs.

Creates 3 real Chatmail profiles inside Deltagram (using `dist/deltagram --bundle-rpc`):
  1. Harry Potter           — Gryffindor Common Room (Group + WebXDC), Hermione (media/voice/reply),
                              The Daily Prophet (Channel), Dumbledore, Ron, Hagrid, Snape
  2. Half-Blood Prince      — Dumbledore's Army (Secret Group), Luna Lovegood, Prof. Slughorn,
                              Potions Easter-egg Saved Messages
  3. Prongs (Marauder's Map)— Weasleys' Wizard Wheezes (Channel), Sirius Black, Marauder Saved Messages

Captures screenshots across all 4 built-in Telegram themes (Classic, Day, Tinted, Night)
with the left vertical profile switcher rail enabled, plus WebXDC running live, Settings,
Chat Settings / Themes, Navigation Drawer, Contacts, and QR Invite.

Usage:
    python3 scripts/screenshots/generate_screenshots.py
    python3 scripts/screenshots/generate_screenshots.py --reuse-state
"""
from __future__ import annotations

import argparse
import json
import os
import queue
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "test"))

from lib.weston_harness import WestonSession  # noqa: E402
from build_hogwarts_xdc import build_hogwarts_xdc  # noqa: E402

BUNDLE_BIN = ROOT / "dist" / "deltagram"
ASSETS_DIR = HERE / "assets"
AVATARS_DIR = ASSETS_DIR / "avatars"
MEDIA_DIR = ASSETS_DIR / "media"

CHATMAIL_QR = "dcaccount:nine.testrun.org"


class BundleRpcClient:
    """Line-delimited JSON-RPC 2.0 client speaking to `dist/deltagram --bundle-rpc`."""

    def __init__(self, accounts_dir: Path, cache_dir: Path) -> None:
        self.accounts_dir = accounts_dir
        self.cache_dir = cache_dir
        self.accounts_dir.mkdir(parents=True, exist_ok=True)
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        self._proc: subprocess.Popen[str] | None = None
        self._next_id = 1
        self._lock = threading.Lock()
        self._pending: dict[int, queue.Queue[dict[str, Any]]] = {}
        self._stderr: list[str] = []

    def start(self) -> None:
        env = os.environ.copy()
        env.pop("LD_LIBRARY_PATH", None)
        env["DC_ACCOUNTS_PATH"] = str(self.accounts_dir)
        env["XDG_CACHE_HOME"] = str(self.cache_dir)
        self._proc = subprocess.Popen(
            [str(BUNDLE_BIN), "--bundle-rpc"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
        )
        threading.Thread(target=self._read_stdout, daemon=True).start()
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
            self._stderr.append(line.rstrip())
            if len(self._stderr) > 200:
                self._stderr.pop(0)

    def call(self, method: str, params: list[Any] | None = None, timeout: float = 60.0) -> Any:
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
                f"RPC {method!r} timed out after {timeout}s; stderr tail: {self._stderr[-8:]}"
            ) from exc
        if "error" in reply:
            raise RuntimeError(f"RPC {method} failed: {reply['error']}")
        return reply.get("result")

    def close(self) -> None:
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
            self._proc = None

    def __enter__(self) -> BundleRpcClient:
        self.start()
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()


def create_chatmail_profile(
    rpc: BundleRpcClient,
    *,
    name: str,
    avatar: Path,
    bio: str,
) -> tuple[int, str]:
    """Create and configure a real Chatmail account with name, avatar, and bio."""
    print(f"[setup] Creating Chatmail profile: {name} ...")
    acc = int(rpc.call("add_account"))
    rpc.call("add_transport_from_qr", [acc, CHATMAIL_QR], timeout=90.0)
    rpc.call("set_config", [acc, "displayname", name])
    rpc.call("set_config", [acc, "selfavatar", str(avatar.resolve())])
    rpc.call("set_config", [acc, "selfstatus", bio])
    rpc.call("set_config", [acc, "mdns_enabled", "1"])
    transports = rpc.call("list_transports", [acc]) or []
    addr = transports[0]["addr"] if transports else rpc.call("get_contact", [acc, 1])["address"]
    print(f"[setup]   -> {name}: acc={acc}, addr={addr}")
    return acc, addr


def wait_for_chat_message(
    rpc: BundleRpcClient,
    acc: int,
    chat_id: int,
    substr: str,
    *,
    timeout: float = 45.0,
) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        msg_ids = rpc.call("get_message_ids", [acc, chat_id, False, False]) or []
        if msg_ids:
            batch = rpc.call("get_messages", [acc, msg_ids[-15:]]) or {}
            for mid in reversed(msg_ids[-15:]):
                entry = batch.get(str(mid), {})
                if entry.get("kind") == "message":
                    text = entry.get("text") or ""
                    if substr in text:
                        return int(mid)
        time.sleep(0.5)
    raise TimeoutError(f"Timed out waiting for message containing {substr!r} in acc={acc} chat={chat_id}")


def wait_for_viewtype(
    rpc: BundleRpcClient,
    acc: int,
    chat_id: int,
    viewtype: str,
    *,
    timeout: float = 45.0,
) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        msg_ids = rpc.call("get_message_ids", [acc, chat_id, False, False]) or []
        if msg_ids:
            batch = rpc.call("get_messages", [acc, msg_ids[-15:]]) or {}
            for mid in reversed(msg_ids[-15:]):
                entry = batch.get(str(mid), {})
                if entry.get("kind") == "message" and entry.get("viewType") == viewtype:
                    return int(mid)
        time.sleep(0.5)
    raise TimeoutError(f"Timed out waiting for viewType={viewtype!r} in acc={acc} chat={chat_id}")


def wait_for_group_member_count(
    rpc: BundleRpcClient,
    acc: int,
    chat_id: int,
    min_count: int,
    *,
    timeout: float = 60.0,
) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        contacts = rpc.call("get_chat_contacts", [acc, chat_id]) or []
        if len(contacts) >= min_count:
            return
        time.sleep(0.5)
    raise TimeoutError(f"Group {chat_id} did not reach {min_count} members in time")


def wait_for_can_send(
    rpc: BundleRpcClient,
    acc: int,
    chat_id: int,
    *,
    timeout: float = 45.0,
) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        info = rpc.call("get_full_chat_by_id", [acc, chat_id]) or {}
        if info.get("canSend") and info.get("selfInGroup", True):
            return
        time.sleep(0.5)
    raise TimeoutError(f"Chat {chat_id} on acc={acc} did not become sendable in time")


def wait_for_peer_chat_with_addr(
    rpc: BundleRpcClient,
    acc: int,
    peer_addr: str,
    *,
    timeout: float = 60.0,
) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        cid = rpc.call("lookup_contact_id_by_addr", [acc, peer_addr])
        if cid:
            chat_id = rpc.call("get_chat_id_by_contact_id", [acc, int(cid)])
            if chat_id:
                return int(chat_id)
        time.sleep(0.5)
    raise TimeoutError(f"Timed out waiting for 1:1 chat with {peer_addr} on acc={acc}")


def mark_device_talk_noticed(rpc: BundleRpcClient, acc: int) -> None:
    entries = rpc.call("get_chatlist_entries", [acc, None, None, None]) or []
    items = rpc.call("get_chatlist_items_by_entries", [acc, entries]) or {}
    for cid, item in items.items():
        if item.get("kind") == "ChatListItem" and item.get("isDeviceTalk"):
            rpc.call("marknoticed_chat", [acc, int(cid)])


def seed_hogwarts_world(work_dir: Path) -> dict[str, Any]:
    """Create 3 Harry Potter profiles + Hogwarts cast on Chatmail and exchange rich real conversations."""
    harry_home = work_dir / "harry_home"
    harry_accounts = harry_home / ".local" / "share" / "deltagram" / "accounts"
    peers_accounts = work_dir / "peers_accounts"
    cache_dir = work_dir / "bundle_cache"

    xdc_path = build_hogwarts_xdc()
    great_hall = MEDIA_DIR / "great_hall.png"
    voice_note = MEDIA_DIR / "voice_note.ogg"

    with (
        BundleRpcClient(harry_accounts, cache_dir) as harry_rpc,
        BundleRpcClient(peers_accounts, cache_dir) as peers_rpc,
    ):
        # ── Harry's 3 Deltagram Profiles (Story + Easter Eggs!) ──
        harry_acc, harry_addr = create_chatmail_profile(
            harry_rpc,
            name="Harry Potter",
            avatar=AVATARS_DIR / "harry.png",
            bio="Seeker for Gryffindor | Deltagram Wizard",
        )
        hbp_acc, hbp_addr = create_chatmail_profile(
            harry_rpc,
            name="Half-Blood Prince",
            avatar=AVATARS_DIR / "half_blood_prince.png",
            bio="Property of the Half-Blood Prince · Turn to Page 394",
        )
        prongs_acc, prongs_addr = create_chatmail_profile(
            harry_rpc,
            name="Prongs",
            avatar=AVATARS_DIR / "prongs.png",
            bio="I solemnly swear that I am up to no good · Mischief Managed",
        )

        # ── Hogwarts Cast on peers_rpc ──
        dumbledore_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Albus Dumbledore",
            avatar=AVATARS_DIR / "dumbledore.png",
            bio="Headmaster of Hogwarts School of Witchcraft and Wizardry",
        )
        hermione_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Hermione Granger",
            avatar=AVATARS_DIR / "hermione.png",
            bio="Prefect | Currently reading Hogwarts: A History",
        )
        ron_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Ron Weasley",
            avatar=AVATARS_DIR / "ron.png",
            bio="Gryffindor Keeper | Chudley Cannons fan",
        )
        hagrid_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Rubeus Hagrid",
            avatar=AVATARS_DIR / "hagrid.png",
            bio="Keeper of Keys and Grounds at Hogwarts",
        )
        snape_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Severus Snape",
            avatar=AVATARS_DIR / "snape.png",
            bio="Potions Master. Turn to page 394.",
        )
        luna_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Luna Lovegood",
            avatar=AVATARS_DIR / "luna.png",
            bio="The Quibbler | Looking for Crumple-Horned Snorkacks",
        )
        slughorn_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Prof. Slughorn",
            avatar=AVATARS_DIR / "slughorn.png",
            bio="Potions Master | Host of the Slug Club",
        )
        sirius_acc, _ = create_chatmail_profile(
            peers_rpc,
            name="Sirius Black",
            avatar=AVATARS_DIR / "sirius.png",
            bio="Padfoot | Number 12, Grimmauld Place",
        )

        harry_rpc.call("start_io_for_all_accounts")
        peers_rpc.call("start_io_for_all_accounts")

        # ===================================================================
        # PROFILE 1: HARRY POTTER
        # ===================================================================
        print("\n[setup] === Seeding Profile 1: Harry Potter ===")
        p1_peers = {
            "dumbledore": dumbledore_acc,
            "hermione": hermione_acc,
            "ron": ron_acc,
            "hagrid": hagrid_acc,
            "snape": snape_acc,
        }
        harry_dm: dict[str, int] = {}
        peer_dm_harry: dict[str, int] = {}
        for key, p_acc in p1_peers.items():
            qr = peers_rpc.call("get_chat_securejoin_qr_code", [p_acc, None])
            harry_dm[key] = int(harry_rpc.call("secure_join", [harry_acc, qr]))
        for key, p_acc in p1_peers.items():
            p_chat = wait_for_peer_chat_with_addr(peers_rpc, p_acc, harry_addr)
            peer_dm_harry[key] = p_chat
            peers_rpc.call("accept_chat", [p_acc, p_chat])

        saved1 = int(harry_rpc.call("create_chat_by_contact_id", [harry_acc, 1]))
        harry_rpc.call("send_msg", [harry_acc, saved1, {
            "text": "Marauder's Map reminder: I solemnly swear that I am up to no good."
        }])
        harry_rpc.call("send_msg", [harry_acc, saved1, {
            "text": "Check the Hogwarts House Cup WebXDC before tonight's feast!"
        }])

        # Snape
        peers_rpc.call("send_msg", [snape_acc, peer_dm_harry["snape"], {
            "text": "Potter. Your Draught of Living Death essay is due at midnight. Turn to page 394."
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["snape"], "page 394")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["snape"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["snape"], {
            "text": "Already finished it, Professor! Even added the crushed Sopophorous bean note."
        }])
        wait_for_chat_message(peers_rpc, snape_acc, peer_dm_harry["snape"], "Sopophorous")
        peers_rpc.call("send_msg", [snape_acc, peer_dm_harry["snape"], {
            "text": "Acceptable. Five points to Gryffindor — tell no one."
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["snape"], "Five points")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["snape"]])

        # Hagrid
        peers_rpc.call("send_msg", [hagrid_acc, peer_dm_harry["hagrid"], {
            "text": "Harry! Come down to me hut fer tea later, Fang's been missin' yeh!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["hagrid"], "Fang")
        peers_rpc.call("send_msg", [hagrid_acc, peer_dm_harry["hagrid"], {
            "file": str(voice_note.resolve()),
            "viewtype": "Voice",
        }])
        wait_for_viewtype(harry_rpc, harry_acc, harry_dm["hagrid"], "Voice")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["hagrid"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["hagrid"], {
            "text": "On my way right after Quidditch practice, Hagrid! Save me a rock cake!"
        }])

        # Ron (1 unread badge!)
        peers_rpc.call("send_msg", [ron_acc, peer_dm_harry["ron"], {
            "text": "Bloody brilliant catch at practice today mate! That dive was unreal!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["ron"], "Bloody brilliant")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["ron"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["ron"], {
            "text": "Wait till you see the new Firebolt loop we're trying Saturday."
        }])
        wait_for_chat_message(peers_rpc, ron_acc, peer_dm_harry["ron"], "Firebolt")
        peers_rpc.call("send_msg", [ron_acc, peer_dm_harry["ron"], {
            "text": "Meet me at the Three Broomsticks? First Butterbeer is on me!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["ron"], "Butterbeer")

        # Dumbledore
        peers_rpc.call("send_msg", [dumbledore_acc, peer_dm_harry["dumbledore"], {
            "text": "Ah, Harry. Happiness can be found, even in the darkest of times, if one only remembers to turn on the light."
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["dumbledore"], "Happiness")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["dumbledore"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["dumbledore"], {
            "text": "Thank you, Professor. Also, Deltagram is way faster than sending owls!"
        }])
        wait_for_chat_message(peers_rpc, dumbledore_acc, peer_dm_harry["dumbledore"], "owls")
        peers_rpc.call("send_msg", [dumbledore_acc, peer_dm_harry["dumbledore"], {
            "text": "Indeed, my boy. End-to-end encrypted owls, no less. Do enjoy the feast tonight."
        }])
        d_msg_id = wait_for_chat_message(harry_rpc, harry_acc, harry_dm["dumbledore"], "encrypted owls")
        harry_rpc.call("send_reaction", [harry_acc, d_msg_id, ["⚡"]])
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["dumbledore"]])

        # Broadcast Channel: The Daily Prophet
        channel_id = int(harry_rpc.call("create_broadcast", [harry_acc, "The Daily Prophet"]))
        harry_rpc.call("set_chat_profile_image", [harry_acc, channel_id, str((AVATARS_DIR / "channel_prophet.png").resolve())])
        harry_rpc.call("set_chat_description", [
            harry_acc,
            channel_id,
            "The Wizarding World's Official Encrypted Broadcast Channel. Breaking news from Hogwarts and Diagon Alley.",
        ])
        channel_qr = harry_rpc.call("get_chat_securejoin_qr_code", [harry_acc, channel_id])
        for key in ("dumbledore", "hermione", "ron", "hagrid"):
            peers_rpc.call("secure_join", [p1_peers[key], channel_qr])
        time.sleep(2.5)
        harry_rpc.call("send_msg", [harry_acc, channel_id, {
            "file": str(great_hall.resolve()),
            "text": "BREAKING: Hogwarts Great Hall Prepares for the Annual House Cup Feast! Enchanted floating candles and starry sky confirmed for tonight at 7 PM.",
        }])
        harry_rpc.call("send_msg", [harry_acc, channel_id, {
            "text": "QUIDDITCH FINALS: Gryffindor vs. Slytherin set for Saturday morning. Clear skies forecast over the pitch — Seeker Harry Potter cleared to fly.",
        }])

        # Hermione rich DM
        peers_rpc.call("send_msg", [hermione_acc, peer_dm_harry["hermione"], {
            "text": "Harry! Did you finish the Charms essay yet? Professor Flitwick asked for two full rolls of parchment!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, harry_dm["hermione"], "Charms essay")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["hermione"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["hermione"], {
            "text": "Almost done! Just double-checking the incantation notes from the library."
        }])
        wait_for_chat_message(peers_rpc, hermione_acc, peer_dm_harry["hermione"], "library")
        peers_rpc.call("send_msg", [hermione_acc, peer_dm_harry["hermione"], {
            "file": str(great_hall.resolve()),
            "text": "Look at the Great Hall tonight — the enchanted ceiling is unbelievable!",
        }])
        photo_msg_id = wait_for_chat_message(harry_rpc, harry_acc, harry_dm["hermione"], "enchanted ceiling")
        harry_rpc.call("send_reaction", [harry_acc, photo_msg_id, ["✨"]])
        harry_rpc.call("send_msg", [harry_acc, harry_dm["hermione"], {
            "text": "Whoa, save me a seat by the floating candles! Heading down in 5 minutes!",
            "quotedMessageId": photo_msg_id,
        }])
        reply_on_hermione = wait_for_chat_message(peers_rpc, hermione_acc, peer_dm_harry["hermione"], "floating candles")
        peers_rpc.call("send_reaction", [hermione_acc, reply_on_hermione, ["❤️"]])
        peers_rpc.call("send_msg", [hermione_acc, peer_dm_harry["hermione"], {
            "file": str(voice_note.resolve()),
            "viewtype": "Voice",
        }])
        wait_for_viewtype(harry_rpc, harry_acc, harry_dm["hermione"], "Voice")
        harry_rpc.call("marknoticed_chat", [harry_acc, harry_dm["hermione"]])

        # Group: Gryffindor Common Room + WebXDC
        group_id = int(harry_rpc.call("create_group_chat", [harry_acc, "Gryffindor Common Room", False]))
        harry_rpc.call("set_chat_profile_image", [harry_acc, group_id, str((AVATARS_DIR / "group_hogwarts.png").resolve())])
        harry_rpc.call("set_chat_description", [
            harry_acc,
            group_id,
            "Password: Caput Draconis. End-to-end encrypted Hogwarts house chat with live House Cup WebXDC.",
        ])
        group_qr = harry_rpc.call("get_chat_securejoin_qr_code", [harry_acc, group_id])
        peer_group: dict[str, int] = {}
        for key in ("dumbledore", "hermione", "ron", "hagrid"):
            peer_group[key] = int(peers_rpc.call("secure_join", [p1_peers[key], group_qr]))
        wait_for_group_member_count(harry_rpc, harry_acc, group_id, 5, timeout=60.0)
        for key in ("dumbledore", "hermione", "ron", "hagrid"):
            wait_for_can_send(peers_rpc, p1_peers[key], peer_group[key], timeout=45.0)

        peers_rpc.call("send_msg", [dumbledore_acc, peer_group["dumbledore"], {
            "text": "Welcome to the Gryffindor Common Room on Deltagram, everyone! May your conversations be as bright as Lumos."
        }])
        wait_for_chat_message(harry_rpc, harry_acc, group_id, "Lumos")
        peers_rpc.call("send_msg", [ron_acc, peer_group["ron"], {
            "text": "Wait, Professor Dumbledore is in our common room chat?! Quick, hide the Fizzing Whizzbees!"
        }])
        ron_msg_id = wait_for_chat_message(harry_rpc, harry_acc, group_id, "Fizzing Whizzbees")
        harry_rpc.call("send_reaction", [harry_acc, ron_msg_id, ["😂"]])
        peers_rpc.call("send_msg", [hagrid_acc, peer_group["hagrid"], {
            "text": "Don't mind me, just checkin' in from the hut! Good luck at the feast tonight!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, group_id, "checkin")
        peers_rpc.call("send_msg", [hermione_acc, peer_group["hermione"], {
            "text": "Honestly Ronald... Anyway, I sent the live Hogwarts House Cup WebXDC app below so we can track points together!"
        }])
        wait_for_chat_message(harry_rpc, harry_acc, group_id, "House Cup WebXDC")

        hermione_xdc_msg = int(peers_rpc.call("send_msg", [hermione_acc, peer_group["hermione"], {
            "file": str(xdc_path.resolve()),
            "viewtype": "Webxdc",
        }]))
        harry_xdc_msg = wait_for_viewtype(harry_rpc, harry_acc, group_id, "Webxdc", timeout=60.0)
        peers_rpc.call("send_webxdc_status_update", [
            hermione_acc,
            hermione_xdc_msg,
            json.dumps({
                "payload": {
                    "house": "gryffindor",
                    "delta": 10,
                    "who": "Albus Dumbledore",
                    "reason": "Standing up to your friends",
                },
                "summary": "Gryffindor leads — 490 pts",
                "info": "Albus Dumbledore awarded +10 points to Gryffindor",
            }),
            "Dumbledore awarded +10 to Gryffindor",
        ])
        harry_rpc.call("marknoticed_chat", [harry_acc, group_id])
        harry_rpc.call("send_msg", [harry_acc, group_id, {
            "text": "Gryffindor is leading the House Cup! Tap Start above to open the live scoreboard!"
        }])
        hl_h = wait_for_chat_message(peers_rpc, hermione_acc, peer_group["hermione"], "Tap Start")
        peers_rpc.call("send_reaction", [hermione_acc, hl_h, ["🔥"]])
        hl_d = wait_for_chat_message(peers_rpc, dumbledore_acc, peer_group["dumbledore"], "Tap Start")
        peers_rpc.call("send_reaction", [dumbledore_acc, hl_d, ["⚡"]])
        time.sleep(2.5)
        harry_rpc.call("marknoticed_chat", [harry_acc, group_id])
        mark_device_talk_noticed(harry_rpc, harry_acc)

        # ===================================================================
        # PROFILE 2: HALF-BLOOD PRINCE (Easter Egg Profile!)
        # ===================================================================
        print("\n[setup] === Seeding Profile 2: Half-Blood Prince ===")
        hbp_peers = {"luna": luna_acc, "slughorn": slughorn_acc, "hermione": hermione_acc, "ron": ron_acc}
        hbp_dm: dict[str, int] = {}
        peer_dm_hbp: dict[str, int] = {}
        for key in ("luna", "slughorn"):
            qr = peers_rpc.call("get_chat_securejoin_qr_code", [hbp_peers[key], None])
            hbp_dm[key] = int(harry_rpc.call("secure_join", [hbp_acc, qr]))
        for key in ("luna", "slughorn"):
            p_chat = wait_for_peer_chat_with_addr(peers_rpc, hbp_peers[key], hbp_addr)
            peer_dm_hbp[key] = p_chat
            peers_rpc.call("accept_chat", [hbp_peers[key], p_chat])

        saved2 = int(harry_rpc.call("create_chat_by_contact_id", [hbp_acc, 1]))
        harry_rpc.call("send_msg", [hbp_acc, saved2, {
            "text": "Margin note (p. 10): Crush the Sopophorous bean with the flat side of a silver dagger — releases juice much better than cutting."
        }])
        harry_rpc.call("send_msg", [hbp_acc, saved2, {
            "text": "Antidote shortcut: Just shove a bezoar down their throats."
        }])

        # Prof. Slughorn DM
        peers_rpc.call("send_msg", [slughorn_acc, peer_dm_hbp["slughorn"], {
            "text": "Harry, my boy! Merlins beard, your Draught of Living Death was extraordinary! Slug Club dinner tonight at 8 — bringing the Felix Felicis!"
        }])
        wait_for_chat_message(harry_rpc, hbp_acc, hbp_dm["slughorn"], "Felix Felicis")
        harry_rpc.call("marknoticed_chat", [hbp_acc, hbp_dm["slughorn"]])
        harry_rpc.call("send_msg", [hbp_acc, hbp_dm["slughorn"], {
            "text": "Count me in, Professor! Just following a few... creative margin notes in my textbook."
        }])

        # Luna Lovegood DM (left unread for Profile 2 badge!)
        peers_rpc.call("send_msg", [luna_acc, peer_dm_hbp["luna"], {
            "text": "Hello Harry! I wore my Spectrespecs and spotted Wrackspurts near the Owlery — also The Quibbler's new issue is out!"
        }])
        wait_for_chat_message(harry_rpc, hbp_acc, hbp_dm["luna"], "Spectrespecs")

        # Secret Group: Dumbledore's Army
        da_group = int(harry_rpc.call("create_group_chat", [hbp_acc, "Dumbledore's Army", False]))
        harry_rpc.call("set_chat_profile_image", [hbp_acc, da_group, str((AVATARS_DIR / "prongs.png").resolve())])
        harry_rpc.call("set_chat_description", [
            hbp_acc,
            da_group,
            "Room of Requirement · Walk past the tapestry of Barnabas the Barmy three times. Expecto Patronum practice.",
        ])
        da_qr = harry_rpc.call("get_chat_securejoin_qr_code", [hbp_acc, da_group])
        peer_da: dict[str, int] = {}
        for key in ("luna", "hermione", "ron"):
            peer_da[key] = int(peers_rpc.call("secure_join", [hbp_peers[key], da_qr]))
        wait_for_group_member_count(harry_rpc, hbp_acc, da_group, 4, timeout=60.0)
        for key in ("luna", "hermione", "ron"):
            wait_for_can_send(peers_rpc, hbp_peers[key], peer_da[key], timeout=45.0)

        peers_rpc.call("send_msg", [hermione_acc, peer_da["hermione"], {
            "text": "I enchanted the fake Galleons — wait, Deltagram push alerts are even more reliable! Room of Requirement at 8 PM."
        }])
        wait_for_chat_message(harry_rpc, hbp_acc, da_group, "Galleons")
        peers_rpc.call("send_msg", [luna_acc, peer_da["luna"], {
            "text": "I'm bringing my hare Patronus! And don't worry, there are zero Nargles in end-to-end encrypted relays."
        }])
        luna_da_id = wait_for_chat_message(harry_rpc, hbp_acc, da_group, "Nargles")
        harry_rpc.call("send_reaction", [hbp_acc, luna_da_id, ["✨"]])
        peers_rpc.call("send_msg", [ron_acc, peer_da["ron"], {
            "text": "Just make sure Filch and Mrs. Norris aren't patrolling the seventh floor!"
        }])
        wait_for_chat_message(harry_rpc, hbp_acc, da_group, "Mrs. Norris")
        harry_rpc.call("marknoticed_chat", [hbp_acc, da_group])
        harry_rpc.call("send_msg", [hbp_acc, da_group, {
            "text": "Tonight's drill: Disarming Charm + Corporeal Patronus. See everyone in the Room of Requirement!"
        }])
        da_last = wait_for_chat_message(peers_rpc, luna_acc, peer_da["luna"], "Corporeal Patronus")
        peers_rpc.call("send_reaction", [luna_acc, da_last, ["⚡"]])
        time.sleep(2.0)
        harry_rpc.call("marknoticed_chat", [hbp_acc, da_group])
        mark_device_talk_noticed(harry_rpc, hbp_acc)

        # ===================================================================
        # PROFILE 3: PRONGS (MARAUDER'S MAP EASTER EGG PROFILE!)
        # ===================================================================
        print("\n[setup] === Seeding Profile 3: Prongs (Marauder's Map) ===")
        sirius_qr = peers_rpc.call("get_chat_securejoin_qr_code", [sirius_acc, None])
        prongs_sirius = int(harry_rpc.call("secure_join", [prongs_acc, sirius_qr]))
        sirius_prongs = wait_for_peer_chat_with_addr(peers_rpc, sirius_acc, prongs_addr)
        peers_rpc.call("accept_chat", [sirius_acc, sirius_prongs])

        saved3 = int(harry_rpc.call("create_chat_by_contact_id", [prongs_acc, 1]))
        harry_rpc.call("send_msg", [prongs_acc, saved3, {
            "text": "Secret passage: Tap the One-Eyed Witch statue with 'Dissendium' -> Honeydukes cellar."
        }])
        harry_rpc.call("send_msg", [prongs_acc, saved3, {
            "text": "Messrs. Moony, Wormtail, Padfoot, and Prongs — Mischief Managed."
        }])

        # Sirius Black DM (left with 1 unread badge!)
        peers_rpc.call("send_msg", [sirius_acc, sirius_prongs, {
            "text": "Meet at Number 12, Grimmauld Place — Fidelius Charm is active. The ones who love us never really leave us, Harry."
        }])
        wait_for_chat_message(harry_rpc, prongs_acc, prongs_sirius, "Grimmauld Place")
        harry_rpc.call("marknoticed_chat", [prongs_acc, prongs_sirius])
        harry_rpc.call("send_msg", [prongs_acc, prongs_sirius, {
            "text": "Always, Padfoot. Keeping an eye on the Marauder's Map tonight!"
        }])
        wait_for_chat_message(peers_rpc, sirius_acc, sirius_prongs, "Marauder")
        peers_rpc.call("send_msg", [sirius_acc, sirius_prongs, {
            "text": "P.S. Don't let Kreacher anywhere near your Chatmail QR code!"
        }])
        wait_for_chat_message(harry_rpc, prongs_acc, prongs_sirius, "Kreacher")

        # Broadcast Channel: Weasleys' Wizard Wheezes
        wheezes_ch = int(harry_rpc.call("create_broadcast", [prongs_acc, "Weasleys' Wizard Wheezes"]))
        harry_rpc.call("set_chat_profile_image", [prongs_acc, wheezes_ch, str((AVATARS_DIR / "channel_wheezes.png").resolve())])
        harry_rpc.call("set_chat_description", [
            prongs_acc,
            wheezes_ch,
            "93 Diagon Alley · Skiving Snackboxes, Extendable Ears, and Peruvian Instant Darkness Powder!",
        ])
        wheezes_qr = harry_rpc.call("get_chat_securejoin_qr_code", [prongs_acc, wheezes_ch])
        for p_acc in (ron_acc, hermione_acc, sirius_acc):
            peers_rpc.call("secure_join", [p_acc, wheezes_qr])
        time.sleep(2.5)
        harry_rpc.call("send_msg", [prongs_acc, wheezes_ch, {
            "text": "GRAND OPENING AT 93 DIAGON ALLEY: Skiving Snackboxes, Extendable Ears, and Pygmy Puffs back in stock — 100% encrypted owl delivery!",
        }])
        harry_rpc.call("send_msg", [prongs_acc, wheezes_ch, {
            "text": "EASTER EGG DEAL: Mention 'Mischief Managed' at the counter for a free Patented Daydream Charm! Why are you worrying about You-Know-Who? You should be worrying about U-NO-POO!",
        }])
        mark_device_talk_noticed(harry_rpc, prongs_acc)

        # Select Profile 1 (Harry Potter) as active on boot
        harry_rpc.call("select_account", [harry_acc])

        state = {
            "harry_acc": harry_acc,
            "hbp_acc": hbp_acc,
            "prongs_acc": prongs_acc,
            "group_id": group_id,
            "channel_id": channel_id,
            "da_group": da_group,
            "wheezes_ch": wheezes_ch,
        }
        (work_dir / "state.json").write_text(json.dumps(state, indent=2), encoding="utf-8")
        print("\n[setup] All 3 Harry Potter profiles seeded successfully!")
        return state


def launch_deltagram(
    weston: WestonSession,
    home_dir: Path,
    cache_dir: Path,
    log_path: Path,
    *,
    width: int = 1360,
    height: int = 840,
    suppress_update_banner: bool = True,
    timeout: float = 25.0,
) -> tuple[subprocess.Popen[bytes], Any, str]:
    env = os.environ.copy()
    env["DISPLAY"] = weston.display
    env["WAYLAND_DISPLAY"] = weston.socket_name
    env["XDG_RUNTIME_DIR"] = str(weston.runtime_dir)
    env["HOME"] = str(home_dir)
    env["XDG_DATA_HOME"] = str(home_dir / ".local" / "share")
    env["XDG_CONFIG_HOME"] = str(home_dir / ".config")
    env["XDG_CACHE_HOME"] = str(cache_dir)
    if suppress_update_banner:
        env["DELTA_TEL_TEST_CURRENT_VERSION"] = "99.0.0"
    else:
        env.pop("DELTA_TEL_TEST_CURRENT_VERSION", None)
    env.pop("QT_QPA_PLATFORM", None)
    env.pop("DELTAGRAM_QT_PLATFORM", None)
    env.pop("DELTA_TEL_RPC", None)

    log_file = open(log_path, "w", encoding="utf-8")
    proc = subprocess.Popen(
        [str(BUNDLE_BIN)],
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
                weston.xdo(
                    f"$XDOT windowactivate {wid} 2>/dev/null || true; "
                    f"$XDOT windowmove {wid} 20 20 2>/dev/null || true; "
                    f"$XDOT windowsize {wid} {width} {height} 2>/dev/null || true"
                )
                time.sleep(0.6)
                return proc, log_file, wid
        time.sleep(0.05)
    proc.terminate()
    log_file.close()
    raise RuntimeError(f"Deltagram window did not appear within {timeout}s")


def stop_deltagram(proc: subprocess.Popen[bytes], log_file: Any) -> None:
    try:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    finally:
        log_file.close()


def _get_window_rect(weston: WestonSession, wid: str) -> tuple[int, int, int, int] | None:
    out = weston.xdo(f"$XDOT getwindowgeometry --shell {wid} 2>/dev/null || true")
    vals: dict[str, int] = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            try:
                vals[k.strip()] = int(v.strip())
            except ValueError:
                pass
    w, h = vals.get("WIDTH", 0), vals.get("HEIGHT", 0)
    if w <= 0 or h <= 0:
        return None
    return (max(0, vals.get("X", 0)), max(0, vals.get("Y", 0)), w, h)


def crop_to_window(
    weston: WestonSession,
    wid: str,
    png_path: Path,
    extra_wids: list[str] | None = None,
) -> None:
    rects = [r for r in (_get_window_rect(weston, w) for w in [wid, *(extra_wids or [])]) if r is not None]
    if not rects:
        return
    x0 = max(0, min(r[0] for r in rects))
    y0 = max(0, min(r[1] for r in rects))
    x1 = min(weston.width, max(r[0] + r[2] for r in rects))
    y1 = min(weston.height, max(r[1] + r[3] for r in rects))
    w, h = x1 - x0, y1 - y0
    if w >= 300 and h >= 300:
        tmp = png_path.with_suffix(".crop.png")
        subprocess.run(
            [
                "ffmpeg", "-y", "-loglevel", "error",
                "-i", str(png_path),
                "-vf", f"crop={w}:{h}:{x0}:{y0}",
                str(tmp),
            ],
            check=True,
        )
        tmp.replace(png_path)


def ensure_clean_chat_visibility(work_dir: Path) -> None:
    """Unarchive any accidentally archived chats, clear leftover Call messages, and select Profile 1."""
    harry_accounts = work_dir / "harry_home" / ".local" / "share" / "deltagram" / "accounts"
    cache_dir = work_dir / "bundle_cache"
    if not harry_accounts.exists():
        return
    with BundleRpcClient(harry_accounts, cache_dir) as rpc:
        accounts = rpc.call("get_all_account_ids") or []
        for acc in accounts:
            # 0x01 = DC_GCL_ARCHIVED_ONLY
            archived = rpc.call("get_chatlist_entries", [acc, 1, None, None]) or []
            for cid in archived:
                if int(cid) > 9:
                    rpc.call("set_chat_visibility", [acc, int(cid), "Normal"])
            # Delete any leftover Outgoing Call messages from prior runs so chat order stays deterministic
            entries = rpc.call("get_chatlist_entries", [acc, None, None, None]) or []
            for cid in entries:
                if int(cid) <= 9:
                    continue
                mids = rpc.call("get_message_ids", [acc, int(cid), False, False]) or []
                if not mids:
                    continue
                batch = rpc.call("get_messages", [acc, mids[-10:]]) or {}
                call_mids = [
                    int(mid)
                    for mid in mids[-10:]
                    if batch.get(str(mid), {}).get("viewType") == "Call"
                ]
                if call_mids:
                    rpc.call("delete_messages", [acc, call_mids])
        if accounts:
            rpc.call("select_account", [int(accounts[0])])


def reset_ui_state(harry_home: Path, *, enable_left_profile_rail: bool = True) -> None:
    """Clear UI-only tdata/config (preserving Core accounts) and configure left profile rail + per-profile themes."""
    dg_share = harry_home / ".local" / "share" / "deltagram"
    dg_config = harry_home / ".config" / "deltagram"
    if dg_config.exists():
        shutil.rmtree(dg_config)
    for child in dg_share.glob("*"):
        if child.name != "accounts":
            if child.is_dir():
                shutil.rmtree(child)
            else:
                child.unlink()
    tdata = dg_share / "desktop" / "tdata"
    tdata.mkdir(parents=True, exist_ok=True)
    # Enable Deltagram's left vertical profile switcher rail ("Show profiles instead of folders")
    (tdata / "experimental_options.json").write_text(
        json.dumps({"deltagram-profiles-sidebar": enable_left_profile_rail}, indent=2),
        encoding="utf-8",
    )
    # Configure distinct built-in Telegram themes per profile!
    #   Profile 1 (Harry Potter):      Classic (default green wallpaper)
    #   Profile 2 (Half-Blood Prince): Tinted (deep midnight-teal dark + emerald accent)
    #   Profile 3 (Prongs):            Day (crisp Telegram Day Blue)
    (tdata / "delta_profile_themes.json").write_text(
        json.dumps({
            "profiles": {
                "core:1": {"accent": "", "nightMode": False, "path": "", "systemAccent": False},
                "core:2": {"accent": "#2EBD85", "nightMode": True, "path": ":/gui/night.tdesktop-theme", "systemAccent": False},
                "core:3": {"accent": "#2B88D8", "nightMode": False, "path": ":/gui/day-blue.tdesktop-theme", "systemAccent": False},
            },
            "shareThemeAcrossProfiles": False,
        }, indent=2),
        encoding="utf-8",
    )


def capture_screenshots(work_dir: Path, out_dir: Path) -> list[Path]:
    """Launch Deltagram in headless Weston and capture all multi-profile + multi-theme screenshots."""
    out_dir.mkdir(parents=True, exist_ok=True)
    harry_home = work_dir / "harry_home"
    welcome_home = work_dir / "welcome_home"
    cache_dir = work_dir / "bundle_cache"
    welcome_home.mkdir(parents=True, exist_ok=True)

    weston_dir = work_dir / "weston"
    weston_dir.mkdir(parents=True, exist_ok=True)
    saved: list[Path] = []

    with WestonSession(
        weston_dir,
        socket_name=f"deltagram-shots-{os.getpid()}",
        width=1920,
        height=1080,
    ) as weston:
        def snap(name: str, wid: str | None = None, crop: bool = True, extra_wids: list[str] | None = None) -> Path:
            raw = weston.screenshot(name)
            dest = out_dir / name
            shutil.copy2(raw, dest)
            if crop and wid is not None:
                crop_to_window(weston, wid, dest, extra_wids=extra_wids)
            saved.append(dest)
            print(f"[shot] Saved {dest}")
            return dest

        # 1. Welcome / Onboarding screen
        print("[shot] Capturing 01_welcome.png ...")
        proc, log_f, win = launch_deltagram(
            weston, welcome_home, cache_dir, work_dir / "welcome.log", width=1120, height=740
        )
        try:
            time.sleep(1.2)
            snap("01_welcome.png", win, crop=True)
        finally:
            stop_deltagram(proc, log_f)
            time.sleep(0.5)

        # 2. Launch Harry Potter's 3-profile Deltagram WITH the left vertical profile rail enabled!
        reset_ui_state(harry_home, enable_left_profile_rail=True)
        print("[shot] Launching multi-profile Deltagram (left profile rail enabled) ...")
        proc, log_f, win = launch_deltagram(
            weston, harry_home, cache_dir, work_dir / "harry_gui.log", width=1360, height=840
        )
        try:
            time.sleep(6.0)

            # With left profile rail enabled (~70px wide on far left):
            # - Hamburger menu icon: (35, 32)
            # - Left profile rail avatars:
            #     Profile 1 (Harry Potter):      (35, 95)
            #     Profile 2 (Half-Blood Prince): (35, 158)
            #     Profile 3 (Prongs):            (35, 220)
            # - Chat list column shifts right by ~70px -> click at x=210:
            #     Row 1: (210, 118)
            #     Row 2: (210, 180)
            #     Row 3: (210, 242)
            #     Row 4: (210, 304)

            # Shot 2: Classic Theme — Profile 1 (Harry Potter) — Gryffindor Common Room + WebXDC + Left Profile Rail!
            weston.click(win, 210, 118)
            time.sleep(0.4)
            weston.click(win, 210, 118)
            time.sleep(2.0)
            snap("02_classic_group_webxdc.png", win, crop=True)

            # Shot 15: Global Search! Search for "Gryffindor" across chats & messages (Classic theme + Left Rail)
            weston.click(win, 210, 56)  # Focus search input in left column
            time.sleep(0.5)
            weston.type_text("Gryffindor")
            time.sleep(2.0)
            snap("15_search_results.png", win, crop=True)
            weston.click(win, 505, 56)  # Click × to clear and exit search cleanly
            time.sleep(0.8)

            # Shot 3: Classic Theme — Hermione Granger 1:1 DM (Great Hall photo, reply, reactions, voice note + Left Rail!)
            weston.click(win, 210, 180)
            time.sleep(1.8)
            snap("03_classic_hermione_media.png", win, crop=True)

            # Shot 4: Classic Theme — The Daily Prophet broadcast channel + Left Rail!
            weston.click(win, 210, 242)
            time.sleep(1.8)
            snap("04_classic_daily_prophet.png", win, crop=True)

            # Shot 5: Classic Theme — Albus Dumbledore 1:1 DM + Profile Card!
            weston.click(win, 210, 304)
            time.sleep(1.5)
            weston.click(win, 620, 32)  # Chat header -> Dumbledore profile modal
            time.sleep(1.0)
            snap("05_dumbledore_profile.png", win, crop=True)
            weston.key("Escape")
            time.sleep(0.6)

            # Shot 6: Navigation Drawer showing all 3 Harry Potter profiles (Harry, Half-Blood Prince, Prongs)!
            weston.click(win, 35, 32)
            time.sleep(1.0)
            snap("06_drawer_multi_profiles.png", win, crop=True)

            # Shot 7: Settings page (click Settings in the 3-profile drawer at y=558)
            weston.click(win, 120, 558)
            time.sleep(1.2)
            snap("07_settings_profile.png", win, crop=True)

            # Shot 8: Chat Settings / Appearance & Themes picker (click "Chat Settings" inside Settings modal)
            weston.click(win, 680, 358)
            time.sleep(1.2)
            snap("08_chat_settings_themes.png", win, crop=True)
            # Disable auto-night mode once so per-profile dark themes apply automatically on profile switch!
            weston.click(win, 810, 240)  # Click Night to trigger auto-night disable prompt
            time.sleep(0.8)
            weston.click(win, 825, 492)  # Click "Disable"
            time.sleep(0.8)
            weston.click(win, 555, 240)  # Restore Classic for Profile 1
            time.sleep(0.6)
            weston.click(win, 847, 94)  # Close Chat Settings modal via X button
            time.sleep(0.6)

            # ── PROFILE 3: PRONGS (MARAUDER'S MAP) — DAY BLUE THEME (auto-applied via delta_profile_themes.json)! ──
            # Click Profile 3 avatar on the LEFT VERTICAL PROFILE RAIL!
            weston.click(win, 35, 220)
            time.sleep(2.5)
            # Open Weasleys' Wizard Wheezes channel (Row 1)
            weston.click(win, 210, 118)
            time.sleep(1.8)
            snap("09_day_theme_prongs_wheezes.png", win, crop=True)

            # Open Sirius Black DM on Prongs profile (Row 2)
            weston.click(win, 210, 180)
            time.sleep(1.5)
            snap("10_day_theme_prongs_sirius.png", win, crop=True)

            # ── PROFILE 2: HALF-BLOOD PRINCE — EMERALD NIGHT THEME (auto-applied via delta_profile_themes.json)! ──
            # Click Profile 2 avatar on the LEFT VERTICAL PROFILE RAIL!
            weston.click(win, 35, 158)
            time.sleep(2.5)
            # Open Dumbledore's Army secret group (Row 1)
            weston.click(win, 210, 118)
            time.sleep(1.8)
            snap("11_night_emerald_half_blood_prince.png", win, crop=True)

            # ── PROFILE 1: HARRY POTTER — TINTED DARK BLUE THEME! ──
            # Click Profile 1 avatar on the LEFT VERTICAL PROFILE RAIL!
            weston.click(win, 35, 95)
            time.sleep(2.5)
            # Open Settings -> Chat Settings -> select Tinted theme (3rd theme card)
            weston.click(win, 35, 32)
            time.sleep(0.8)
            weston.click(win, 120, 558)  # Settings
            time.sleep(1.0)
            weston.click(win, 680, 358)  # Chat Settings
            time.sleep(1.0)
            weston.click(win, 725, 240)  # Tinted dark-blue theme card
            time.sleep(0.8)
            weston.click(win, 555, 318)  # Sky-blue accent color (distinct from Emerald Night)
            time.sleep(0.8)
            weston.click(win, 847, 94)  # Close Chat Settings modal via X button
            time.sleep(0.6)
            weston.click(win, 210, 118)  # Open Gryffindor Common Room
            time.sleep(0.4)
            weston.click(win, 210, 118)
            time.sleep(1.8)
            snap("12_tinted_theme_harry_group.png", win, crop=True)

            # Shot 13: QR Invite Code dialog (in Tinted Dark Theme!)
            weston.click(win, 534, 56)  # QR icon next to search bar (shifted +70px by left rail)
            time.sleep(1.1)
            snap("13_qr_invite_tinted.png", win, crop=True)
            weston.click(win, 685, 648)  # Click "Close" button on QR Invite dialog
            time.sleep(0.6)

            # Shot 14: Live Hogwarts House Cup WebXDC running alongside Deltagram (in Tinted Dark Theme!)
            weston.click(win, 210, 118)
            time.sleep(1.2)
            # Click Start on Hogwarts House Cup card (shifted +70px by left rail -> x=615, y=622)
            weston.click(win, 615, 622)
            time.sleep(4.0)
            all_wins = weston.list_windows()
            print(f"[webxdc] Visible windows: {all_wins}")
            xdc_win = None
            for w_id, w_title, w_w, w_h in all_wins:
                if w_id != win and w_title and "Hogwarts" in w_title and w_w >= 300:
                    xdc_win = w_id
                    break
            if xdc_win:
                snap("14_webxdc_running_tinted.png", win, crop=True, extra_wids=[xdc_win])
                weston.xdo(f"$XDOT windowclose {xdc_win} 2>/dev/null || true")
            else:
                snap("14_webxdc_running_tinted.png", win, crop=True)
            time.sleep(0.8)

            # Shot 16: Encrypted Call Screen! Open Hermione Granger (Row 2) -> click Phone Call icon in header
            weston.click(win, 210, 180)
            time.sleep(1.5)
            # In 1360x840 with 3 columns open, Hermione's header icons (middle column ends at x=1068):
            #   Search (~918), Phone Call (~958), Info Panel (~998), More (~1036)
            weston.click(win, 958, 58)
            time.sleep(3.0)
            call_wins = weston.list_windows()
            print(f"[call] Visible windows: {call_wins}")
            call_win = None
            for w_id, w_title, w_w, w_h in call_wins:
                if w_id != win and w_w >= 260 and w_h >= 260 and w_title not in ("", "Weston WM"):
                    call_win = w_id
                    break
            if call_win:
                snap("16_call_screen_hermione.png", win, crop=True, extra_wids=[call_win])
                weston.xdo(f"$XDOT windowclose {call_win} 2>/dev/null || true")
            else:
                snap("16_call_screen_hermione.png", win, crop=True)
            time.sleep(1.0)

            # Shot 17: Pop-out Chat Window! Switch back to Gryffindor Common Room, then right-click Hermione -> Open in New Window
            weston.xdo(
                f"$XDOT windowactivate {win} 2>/dev/null || true; "
                f"$XDOT windowfocus {win} 2>/dev/null || true"
            )
            time.sleep(0.3)
            weston.click(win, 210, 118)
            time.sleep(1.2)
            weston.right_click(win, 210, 195)  # Right-click Hermione Granger
            time.sleep(0.8)
            # "Open in New Window" is shifted above the right-click cursor by AddSeparatorAndShiftUp (~27px above)
            weston.click(win, 250, 168)
            time.sleep(2.2)
            pop_wins = weston.list_windows()
            print(f"[popout] Visible windows: {pop_wins}")
            pop_win = None
            for w_id, w_title, w_w, w_h in pop_wins:
                if w_id != win and w_w >= 300 and w_h >= 300 and w_title and w_title != "Weston WM":
                    pop_win = w_id
                    break
            if pop_win:
                weston.xdo(
                    f"$XDOT windowmove {pop_win} 1400 20 2>/dev/null || true; "
                    f"$XDOT windowsize {pop_win} 480 840 2>/dev/null || true"
                )
                time.sleep(0.6)
                snap("17_popout_chat_window.png", win, crop=True, extra_wids=[pop_win])
                weston.xdo(f"$XDOT windowclose {pop_win} 2>/dev/null || true")
            else:
                snap("17_popout_chat_window.png", win, crop=True)
            time.sleep(0.8)

            # Shot 18: Compact / Small Responsive Window (440x760 — sleek single-column mobile-like width!)
            weston.xdo(f"$XDOT windowsize {win} 440 760 2>/dev/null || true")
            time.sleep(1.2)
            snap("18_compact_small_window.png", win, crop=True)
        finally:
            stop_deltagram(proc, log_f)
            time.sleep(0.6)

        # Shot 19: Medium 2-Column Window (980x740) — ONLY shot with the real auto-update banner enabled!
        print("[shot] Launching medium 2-column window (with auto-update banner enabled) ...")
        proc, log_f, win = launch_deltagram(
            weston,
            harry_home,
            cache_dir,
            work_dir / "medium_update.log",
            width=980,
            height=740,
            suppress_update_banner=False,
        )
        try:
            # Wait briefly so the background GitHub release check populates the Update banner
            time.sleep(6.0)
            weston.click(win, 210, 118)
            time.sleep(0.4)
            weston.click(win, 210, 118)
            time.sleep(1.8)
            snap("19_medium_window_update_banner.png", win, crop=True)
        finally:
            stop_deltagram(proc, log_f)

    return saved


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate reproducible multi-profile Harry Potter Deltagram screenshots.")
    parser.add_argument(
        "--work-dir",
        type=Path,
        default=ROOT / "data" / "screenshot-workspace-multi",
        help="Workspace directory for Chatmail accounts and logs",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=ROOT / "docs" / "screenshots",
        help="Output directory for final PNG screenshots (default: docs/screenshots)",
    )
    parser.add_argument(
        "--reuse-state",
        action="store_true",
        help="Reuse existing Chatmail accounts in --work-dir instead of recreating them.",
    )
    args = parser.parse_args()

    if not BUNDLE_BIN.is_file():
        raise FileNotFoundError(f"Built Deltagram bundle not found at {BUNDLE_BIN}")

    state_file = args.work_dir / "state.json"
    if args.reuse_state and state_file.is_file():
        print(f"[main] Reusing existing seeded workspace at {args.work_dir}")
        ensure_clean_chat_visibility(args.work_dir)
    else:
        if args.work_dir.exists():
            for child in args.work_dir.iterdir():
                if child.name == "bundle_cache":
                    continue
                if child.is_dir():
                    shutil.rmtree(child)
                else:
                    child.unlink()
        args.work_dir.mkdir(parents=True, exist_ok=True)
        seed_hogwarts_world(args.work_dir)

    shots = capture_screenshots(args.work_dir, args.out_dir)
    print(f"\nDone! Captured {len(shots)} screenshots in {args.out_dir}")


if __name__ == "__main__":
    main()
