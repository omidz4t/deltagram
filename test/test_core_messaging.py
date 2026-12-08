#!/usr/bin/env python3
"""Reusable Core messaging test suite: P2P, Groups, Channels, and WebXDC."""
from __future__ import annotations

import base64
import json
import os
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "test"))

from lib.rpc_client import CoreRpcClient, RpcError, create_test_webxdc  # noqa: E402

DATA_DIR = Path(os.environ.get("DELTA_TEL_DATA", str(ROOT / "data")))
RPC_BIN = Path(os.environ.get("DELTA_TEL_RPC", str(DATA_DIR / "cargo-target/debug/deltachat-rpc-server")))


def configure_offline_account(rpc: CoreRpcClient, name: str, email: str) -> int:
    """Create a local Core account with an offline pseudo-transport for RPC tests."""
    before = set(rpc.accounts_dir.rglob("dc.db"))
    acc = int(rpc.call("add_account"))
    (database,) = set(rpc.accounts_dir.rglob("dc.db")) - before
    configured = {
        "addr": email,
        "imap": [],
        "smtp": [],
        "imap_user": "",
        "smtp_user": "",
        "imap_password": "",
        "smtp_password": "",
        "certificate_checks": "Automatic",
        "oauth2": False,
    }
    with sqlite3.connect(database) as db:
        db.execute(
            "INSERT INTO transports(addr, entered_param, configured_param) VALUES(?,?,?)",
            (email, "{}", json.dumps(configured)),
        )
    rpc.call("set_config", [acc, "configured_addr", email])
    rpc.call("set_config", [acc, "displayname", name])
    rpc.call("set_config", [acc, "force_encryption", "0"])
    return acc


class TestCoreMessaging(unittest.TestCase):
    def setUp(self) -> None:
        if not RPC_BIN.is_file():
            self.skipTest(f"deltachat-rpc-server not built at {RPC_BIN}")
        self._tmp = tempfile.TemporaryDirectory(prefix="deltagram-core-test-")
        self.rpc = CoreRpcClient(RPC_BIN, Path(self._tmp.name) / "accounts")
        self.rpc.start()

    def tearDown(self) -> None:
        self.rpc.close()
        self._tmp.cleanup()

    def test_01_p2p_saved_messages_and_contacts(self) -> None:
        acc = configure_offline_account(self.rpc, "Alice", "alice@example.org")

        # Saved Messages via contact id 1
        self_chat = self.rpc.call("create_chat_by_contact_id", [acc, 1])
        self.assertGreater(self_chat, 9)
        resolved_self = self.rpc.call("get_chat_id_by_contact_id", [acc, 1])
        self.assertEqual(resolved_self, self_chat)

        # Send, read, edit, react, and delete in Saved Messages
        msg_id = self.rpc.call("send_msg", [acc, self_chat, {"text": "Hello P2P self"}])
        msg = self.rpc.call("get_message", [acc, msg_id])
        self.assertEqual(msg["text"], "Hello P2P self")

        # Batch get_messages (used by Deltagram's fast history loader)
        batch = self.rpc.call("get_messages", [acc, [msg_id]])
        self.assertEqual(batch[str(msg_id)]["kind"], "message")
        self.assertEqual(batch[str(msg_id)]["text"], "Hello P2P self")

        # Create P2P contact & 1:1 chat
        bob_contact = self.rpc.call("create_contact", [acc, "bob@example.org", "Bob"])
        self.assertGreater(bob_contact, 9)
        dm_chat = self.rpc.call("create_chat_by_contact_id", [acc, bob_contact])
        dm_info = self.rpc.call("get_full_chat_by_id", [acc, dm_chat])
        self.assertEqual(dm_info["chatType"], "Single")
        self.assertEqual(dm_info["name"], "Bob")

        # Send P2P text message & edit
        dm_msg = self.rpc.call("send_msg", [acc, dm_chat, {"text": "Hey Bob!"}])
        self.rpc.call("send_edit_request", [acc, dm_msg, "Hey Bob (edited)!"])
        edited = self.rpc.call("get_message", [acc, dm_msg])
        self.assertEqual(edited["text"], "Hey Bob (edited)!")
        self.assertTrue(edited.get("isEdited"))

        # Reaction
        self.rpc.call("send_reaction", [acc, dm_msg, ["👍"]])
        reactions = self.rpc.call("get_message_reactions", [acc, dm_msg])
        self.assertIsNotNone(reactions)

        # Search contacts (DC_GCL_ADDRESS = 4 includes address contacts created via create_contact)
        found = self.rpc.call("get_contacts", [acc, 4, "Bob"])
        self.assertTrue(any(c["id"] == bob_contact for c in found))

    def test_02_group_empty_creation_members_and_messaging(self) -> None:
        acc = configure_offline_account(self.rpc, "Alice", "alice@example.org")

        # Empty group creation (0 initial members — must succeed!)
        grp_chat = self.rpc.call("create_group_chat", [acc, "Empty Group", False])
        self.assertGreater(grp_chat, 9)
        info = self.rpc.call("get_full_chat_by_id", [acc, grp_chat])
        self.assertEqual(info["chatType"], "Group")
        self.assertEqual(info["name"], "Empty Group")
        self.assertIn(1, info["contactIds"])

        # Edit group name & description
        self.rpc.call("set_chat_name", [acc, grp_chat, "Renamed Group"])
        self.rpc.call("set_chat_description", [acc, grp_chat, "Group description"])
        self.assertEqual(self.rpc.call("get_chat_description", [acc, grp_chat]), "Group description")

        # Unencrypted group member management with address contact
        unenc_grp = self.rpc.call("create_group_chat_unencrypted", [acc, "Team Unenc"])
        bob = self.rpc.call("create_contact", [acc, "bob@example.org", "Bob"])
        self.rpc.call("add_contact_to_chat", [acc, unenc_grp, bob])
        members = self.rpc.call("get_chat_contacts", [acc, unenc_grp])
        self.assertIn(bob, members)

        # Group messaging
        msg_id = self.rpc.call("send_msg", [acc, grp_chat, {"text": "Hello Group!"}])
        msg = self.rpc.call("get_message", [acc, msg_id])
        self.assertEqual(msg["text"], "Hello Group!")

        # Leave group
        self.rpc.call("remove_contact_from_chat", [acc, grp_chat, 1])
        after_leave = self.rpc.call("get_full_chat_by_id", [acc, grp_chat])
        self.assertFalse(after_leave["selfInGroup"])

    def test_03_channel_broadcast_and_constraints(self) -> None:
        acc = configure_offline_account(self.rpc, "Alice", "alice@example.org")

        # Create broadcast channel
        ch_chat = self.rpc.call("create_broadcast", [acc, "News Channel"])
        self.assertGreater(ch_chat, 9)
        info = self.rpc.call("get_full_chat_by_id", [acc, ch_chat])
        self.assertEqual(info["chatType"], "OutBroadcast")
        self.assertEqual(info["name"], "News Channel")
        self.assertTrue(info["canSend"])

        # Set channel description & name
        self.rpc.call("set_chat_description", [acc, ch_chat, "Channel updates"])
        self.assertEqual(self.rpc.call("get_chat_description", [acc, ch_chat]), "Channel updates")

        # Core must forbid direct add_contact_to_chat on OutBroadcast (join is via QR only)
        bob = self.rpc.call("create_contact", [acc, "bob@example.org", "Bob"])
        with self.assertRaises(RpcError):
            self.rpc.call("add_contact_to_chat", [acc, ch_chat, bob])

        # Post broadcast message & check read receipt count
        post_id = self.rpc.call("send_msg", [acc, ch_chat, {"text": "First broadcast!"}])
        post = self.rpc.call("get_message", [acc, post_id])
        self.assertEqual(post["text"], "First broadcast!")
        views = self.rpc.call("get_message_read_receipt_count", [acc, post_id])
        self.assertEqual(views, 0)

    def test_04_webxdc_lifecycle_and_updates(self) -> None:
        acc = configure_offline_account(self.rpc, "Alice", "alice@example.org")
        self_chat = self.rpc.call("create_chat_by_contact_id", [acc, 1])

        # Build a valid .xdc archive and send it into chat
        xdc_path = create_test_webxdc(
            Path(self._tmp.name) / "test-app.xdc",
            name="Counter XDC",
            summary_text="Count: 1",
        )
        msg_id = self.rpc.call(
            "send_msg",
            [acc, self_chat, {"file": str(xdc_path), "viewtype": "Webxdc"}],
        )
        msg = self.rpc.call("get_message", [acc, msg_id])
        self.assertEqual(msg["viewType"], "Webxdc")

        # Verify get_webxdc_info & get_webxdc_blob
        info = self.rpc.call("get_webxdc_info", [acc, msg_id])
        self.assertEqual(info["name"], "Counter XDC")
        self.assertTrue(info.get("icon"))

        index_b64 = self.rpc.call("get_webxdc_blob", [acc, msg_id, "index.html"])
        index_html = base64.b64decode(index_b64 + "==").decode("utf-8")
        self.assertIn("webxdc.js", index_html)

        icon_b64 = self.rpc.call("get_webxdc_blob", [acc, msg_id, info["icon"]])
        icon_bytes = base64.b64decode(icon_b64 + "==")
        self.assertTrue(icon_bytes.startswith(b"\x89PNG"))

        # Send a WebXDC status update and verify round-trip + updated summary
        self.rpc.call(
            "send_webxdc_status_update",
            [acc, msg_id, json.dumps({"payload": {"count": 1}, "summary": "Count: 1"}), "increment"],
        )
        updates_json = self.rpc.call("get_webxdc_status_updates", [acc, msg_id, 0])
        updates = json.loads(updates_json)
        self.assertEqual(len(updates), 1)
        self.assertEqual(updates[0]["payload"]["count"], 1)

        info_after = self.rpc.call("get_webxdc_info", [acc, msg_id])
        self.assertEqual(info_after["summary"], "Count: 1")

        # Realtime channel leave is always safe even when gossip topic is unavailable in offline self-talk
        self.rpc.call("leave_webxdc_realtime", [acc, msg_id])


if __name__ == "__main__":
    unittest.main(verbosity=2)
