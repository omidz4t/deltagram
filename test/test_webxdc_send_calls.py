#!/usr/bin/env python3
"""Runs the Core requests of a mini-app's sendToChat against a real server.

DELTA_TEL_RPC names the deltachat-rpc-server. Nothing leaves the machine.
"""
import os
import re
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
from lib.rpc_client import CoreRpcClient, RpcError  # noqa: E402

RPC_BIN = Path(os.environ.get(
    "DELTA_TEL_RPC",
    str(ROOT / "data/cargo-target/debug/deltachat-rpc-server")))
FLOW = ROOT / "tdesktop/Telegram/SourceFiles/delta/webxdc_send_flow.h"


class WebxdcSendCalls(unittest.TestCase):
    def setUp(self):
        if not RPC_BIN.exists():
            self.skipTest(f"deltachat-rpc-server not found at {RPC_BIN}")
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.rpc = CoreRpcClient(RPC_BIN, self.folder / "accounts")
        self.rpc.start()
        self.addCleanup(self.rpc.close)
        self.used = set()
        self.account = self.rpc.call("add_account", [])
        self.setup("add_pseudo_transport", "ann@example.org")

    def setup(self, method, *params):
        return self.rpc.call(method, [self.account, *params])

    def core(self, method, *params):
        self.used.add(method)
        return self.setup(method, *params)

    def send_app(self, chat):
        path = self.folder / "app.xdc"
        with zipfile.ZipFile(path, "w") as archive:
            archive.writestr("index.html", "<html></html>")
        return self.setup("send_msg", chat, {
            "file": str(path), "filename": "app.xdc", "viewtype": "Webxdc"})

    def check_chat(self, chat, kind, contacts, is_self=False):
        app = self.send_app(chat)
        message = self.core("get_message", app)
        self.assertEqual(
            (message["id"], message["chatId"], message["viewType"]),
            (app, chat, "Webxdc"))
        full = self.core("get_full_chat_by_id", chat)
        self.assertEqual(
            (full["id"], full["chatType"], full["contactIds"]),
            (chat, kind, contacts))
        self.assertIs(full["canSend"], True)
        self.assertIs(full["isContactRequest"], False)
        self.assertIs(full["isSelfTalk"], is_self)
        self.assertIsInstance(full["isEncrypted"], bool)
        self.assertIsNone(full["mailingListAddress"])
        self.assertTrue(full["name"])
        people = [x for x in contacts if x != 1][:3]
        if people:
            found = self.core("get_contacts_by_ids", people)
            self.assertEqual(set(found), {str(x) for x in people})
            for contact in people:
                self.assertEqual(found[str(contact)]["id"], contact)
                self.assertTrue(found[str(contact)]["displayName"])
                self.assertTrue(found[str(contact)]["address"])
                self.assertIs(found[str(contact)]["isBlocked"], False)

        path = self.folder / "upload.txt"
        path.write_text("")
        sent = self.core("send_msg", chat, {
            "text": "hi", "file": str(path), "filename": "two words.txt"})
        saved = self.setup("get_message", sent)
        self.assertEqual(
            (saved["chatId"], saved["text"], saved["fileName"]),
            (chat, "hi", "two words.txt"))

    def test_every_request(self):
        me = self.core("get_contact", 1)
        self.assertEqual((me["id"], me["authName"]), (1, ""))
        self.assertEqual(me["address"], "ann@example.org")
        self.setup("set_config", "displayname", "Ann")
        self.assertEqual(self.core("get_contact", 1)["authName"], "Ann")

        # Only contacts with a key can be written to, so Bob needs an account.
        other = self.rpc.call("add_account", [])
        self.rpc.call("add_pseudo_transport", [other, "bob@example.org"])
        card = self.rpc.call("make_vcard", [other, [1]])
        bob, = self.setup("import_vcard_contents", card)
        self.assertIs(self.core("get_contact", 1)["isBlocked"], False)

        def direct(contact):
            return self.setup("create_chat_by_contact_id", contact)

        self.check_chat(direct(1), "Single", [1], is_self=True)
        self.check_chat(direct(bob), "Single", [bob])
        group = self.setup("create_group_chat", "Family", False)
        self.setup("add_contact_to_chat", group, bob)
        self.check_chat(group, "Group", [bob, 1])
        self.check_chat(self.setup("create_broadcast", "News"), "OutBroadcast", [])

        in_code = set(re.findall(
            r'call\(\s*QStringLiteral\("(\w+)"\)', FLOW.read_text()))
        self.assertTrue(in_code)
        self.assertEqual(in_code, self.used)

    def test_blocked_contact_still_looks_writable(self):
        contact = self.setup("create_contact", "eve@example.org", "Eve")
        chat = self.setup("create_chat_by_contact_id", contact)
        self.setup("block_contact", contact)
        self.assertIs(
            self.setup("get_full_chat_by_id", chat)["canSend"], True)
        found = self.setup("get_contacts_by_ids", [contact])
        self.assertIs(found[str(contact)]["isBlocked"], True)

    def test_failed_send_may_leave_a_message(self):
        contact = self.setup("create_contact", "eve@example.org", "Eve")
        chat = self.setup("create_chat_by_contact_id", contact)
        before = self.setup("get_message_ids", chat, False, False)
        with self.assertRaises(RpcError):
            self.setup("send_msg", chat, {"text": "hi"})
        after = self.setup("get_message_ids", chat, False, False)
        self.assertGreater(len(after), len(before))

    def test_unknown_key_is_an_error(self):
        with self.assertRaises(RpcError):
            self.setup("batch_get_config", [
                "displayname", "configured_addr"])


if __name__ == "__main__":
    unittest.main()
