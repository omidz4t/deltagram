#!/usr/bin/env python3
"""Unit tests for madmail-style scripts/release.py."""

import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("release", ROOT / "scripts/release.py")
RELEASE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(RELEASE)


class ReleaseScriptTests(unittest.TestCase):
    def make_repo(self, tmp, version="0.4.0"):
        repo = Path(tmp) / "repo"
        repo.mkdir()
        (repo / "tdesktop/Telegram/build").mkdir(parents=True)
        (repo / "tdesktop/Telegram/SourceFiles/core").mkdir(parents=True)
        major, minor, patch = map(int, version.split("."))
        num = major * 1000000 + minor * 1000 + patch
        (repo / ".version").write_text(f"{version}\n", encoding="utf-8")
        (repo / "CHANGELOG.md").write_text("# Changelog\n", encoding="utf-8")
        (repo / "tdesktop/changelog.txt").write_text("", encoding="utf-8")
        (repo / "tdesktop/Telegram/build/version").write_text(
            f"AppVersion         {num}\n"
            f"AppVersionStrMajor {major}.{minor}\n"
            f"AppVersionStrSmall {version}\n"
            f"AppVersionStr      {version}\n"
            f"AppVersionOriginal {version}\n"
            f"BetaChannel        0\n"
            f"AlphaVersion       0\n",
            encoding="utf-8",
        )
        (repo / "tdesktop/Telegram/SourceFiles/core/version.h").write_text(
            f"constexpr auto AppVersion = {num};\n"
            f'constexpr auto AppVersionStr = "{version}";\n',
            encoding="utf-8",
        )
        env = {
            "GIT_AUTHOR_NAME": "Test",
            "GIT_AUTHOR_EMAIL": "test@example.com",
            "GIT_COMMITTER_NAME": "Test",
            "GIT_COMMITTER_EMAIL": "test@example.com",
        }
        RELEASE.git(repo, "init", "-b", "main")
        RELEASE.git(repo, "add", ".")
        RELEASE.git(repo, "commit", "-m", "chore: initial", env=env)
        RELEASE.git(repo, "tag", "-a", f"v{version}", "-m", f"v{version}", env=env)
        return repo, env

    def test_check_and_bump_minor_and_patch(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo, env = self.make_repo(tmp, "0.4.0")
            self.assertEqual(RELEASE.check_versions(repo), "0.4.0")

            # No release-worthy commits yet
            self.assertIsNone(RELEASE.plan_and_apply(repo, write=False))

            # Add a fix commit -> patch bump 0.4.1
            (repo / "a.txt").write_text("1", encoding="utf-8")
            RELEASE.git(repo, "add", "a.txt")
            RELEASE.git(repo, "commit", "-m", "fix(ui): fix lag", env=env)
            self.assertEqual(RELEASE.plan_and_apply(repo, write=False), "0.4.1")

            # Add a feat commit -> minor bump 0.5.0
            (repo / "b.txt").write_text("2", encoding="utf-8")
            RELEASE.git(repo, "add", "b.txt")
            RELEASE.git(repo, "commit", "-m", "feat(macos): add macOS build", env=env)
            out_file = Path(tmp) / "gh_out"
            ver = RELEASE.plan_and_apply(
                repo, write=True, github_output=str(out_file), date_str="2026-12-09"
            )
            self.assertEqual(ver, "0.5.0")
            self.assertEqual(RELEASE.check_versions(repo), "0.5.0")
            self.assertIn("released=true", out_file.read_text(encoding="utf-8"))
            self.assertIn("tag=v0.5.0", out_file.read_text(encoding="utf-8"))
            self.assertIn("## 0.5.0 (2026-12-09)", (repo / "CHANGELOG.md").read_text(encoding="utf-8"))

    def test_breaking_capped_to_minor_unless_allow_major(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo, env = self.make_repo(tmp, "0.4.0")
            (repo / "x.txt").write_text("x", encoding="utf-8")
            RELEASE.git(repo, "add", "x.txt")
            RELEASE.git(repo, "commit", "-m", "feat!: breaking change", env=env)
            self.assertEqual(RELEASE.plan_and_apply(repo, write=False), "0.5.0")
            self.assertEqual(
                RELEASE.plan_and_apply(repo, write=False, allow_major=True), "1.0.0"
            )

    def test_revert_cancels_original_commit(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo, env = self.make_repo(tmp, "0.4.0")
            (repo / "x.txt").write_text("x", encoding="utf-8")
            RELEASE.git(repo, "add", "x.txt")
            RELEASE.git(repo, "commit", "-m", "feat: temporary feature", env=env)
            sha = RELEASE.git(repo, "rev-parse", "HEAD").strip()
            (repo / "x.txt").unlink()
            RELEASE.git(repo, "add", "x.txt")
            RELEASE.git(
                repo,
                "commit",
                "-m",
                f'Revert "feat: temporary feature"\n\nThis reverts commit {sha}.',
                env=env,
            )
            self.assertIsNone(RELEASE.plan_and_apply(repo, write=False))


if __name__ == "__main__":
    unittest.main()
