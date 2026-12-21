import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name("publish-release.sh")
FILES = """deltagram
deltagram.sha256
deltagram.stripped
deltagram.stripped.sha256
deltagram.version
deltagram.build-provenance.json
deltagram-1.2.3-linux-x86_64.tar.gz
deltagram_1.2.3-1_amd64.deb
deltagram-1.2.3-1.x86_64.rpm
deltagram-1.2.3-1-x86_64.pkg.tar.zst
deltagram-1.2.3-source.tar.gz
SHA256SUMS
Deltagram-1.2.3-macos-arm64.dmg
Deltagram-1.2.3-macos-arm64.dmg.sha256
Deltagram-1.2.3-windows-x64.zip
Deltagram-1.2.3-windows-x64.zip.sha256
""".splitlines()

GH = """#!/usr/bin/env bash
echo "$*" >> "$STUB_DIR/calls"
case "$*" in
  "release view v1.2.3 --json "*" --jq "*) jq -r "${!#}" "$STUB_DIR/release.json" ;;
  api*) echo published ;;
  *) exit 9 ;;
esac
"""


class PublishReleaseTest(unittest.TestCase):
    def publish(self, files, unfinished=()):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "gh").write_text(GH)
            (root / "gh").chmod(0o755)
            (root / "release.json").write_text(json.dumps({
                "databaseId": 42,
                "assets": [
                    {"name": f, "state": "starter" if f in unfinished else "uploaded"}
                    for f in files
                ],
            }))
            env = os.environ | {
                "PATH": f"{root}{os.pathsep}{os.environ['PATH']}",
                "STUB_DIR": str(root),
                "GH_REPO": "owner/repo",
            }
            result = subprocess.run(
                ["bash", str(SCRIPT), "v1.2.3"],
                env=env, text=True, capture_output=True, check=False,
            )
            return result, (root / "calls").read_text()

    def test_complete_release_is_published(self):
        result, calls = self.publish(FILES + ["extra.txt"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(
            "api --method PATCH repos/owner/repo/releases/42"
            " -F draft=false -f make_latest=legacy", calls)

    def test_any_missing_file_keeps_the_draft(self):
        for missing in FILES:
            with self.subTest(missing=missing):
                result, calls = self.publish([f for f in FILES if f != missing])
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(f"Missing release file: {missing}\n", result.stderr)
                self.assertNotIn("PATCH", calls)

    def test_unfinished_upload_keeps_the_draft(self):
        result, calls = self.publish(FILES, unfinished=("SHA256SUMS",))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing release file: SHA256SUMS\n", result.stderr)
        self.assertNotIn("PATCH", calls)


if __name__ == "__main__":
    unittest.main()
