#!/usr/bin/env python3
"""Prepare and publish Conventional Commit releases using Python 3.11+ and Git."""

import argparse
import dataclasses
import datetime
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

VERSION = re.compile(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\Z")
HEADER = re.compile(r"^(\w+)(?:\(([^\r\n)]+)\))?(!)?: (.+)$")
BREAKING = re.compile(r"^BREAKING[ -]CHANGE:\s*(.*)$", re.MULTILINE)
MARKER = re.compile(r"<!-- release-commit: ([0-9a-f]{40,64}) -->")
REPOSITORY = "https://github.com/omidz4t/deltagram"

VERSION_FILES = (
    ".version",
    "CHANGELOG.md",
    "tdesktop/Telegram/build/version",
    "tdesktop/Telegram/SourceFiles/core/version.h",
    "tdesktop/changelog.txt",
)


class ReleaseError(Exception):
    """An expected validation or release failure safe to display in CI."""


def run(root, args, *, env=None, input_text=None):
    """Execute commands directly without a shell."""
    child_env = os.environ.copy()
    for key in ("GIT_INDEX_FILE", "GIT_WORK_TREE", "GIT_DIR"):
        child_env.pop(key, None)
    child_env.update(env or {})
    result = subprocess.run(
        args,
        cwd=root,
        env=child_env,
        input=input_text,
        text=True,
        capture_output=True,
        check=False,
    )
    if result.returncode:
        raise ReleaseError(
            f"{args[0]} {args[1]} failed (exit {result.returncode}): {result.stderr.strip()}"
        )
    return result.stdout


def git(root, *args, env=None, input_text=None):
    return run(
        root,
        ["git", "-c", "core.hooksPath=/dev/null", *args],
        env=env,
        input_text=input_text,
    )


def version_tuple(value):
    if not VERSION.fullmatch(value):
        raise ReleaseError(f"Expected a stable MAJOR.MINOR.PATCH version, got: {value!r}")
    parts = tuple(map(int, value.split(".")))
    if any(p > 999 for p in parts):
        raise ReleaseError("App version components must be between 0 and 999")
    return parts


def bump(version, level, *, allow_major=False):
    major, minor, patch = version_tuple(version)
    if level == 3 and allow_major:
        return f"{major + 1}.0.0"
    if level >= 2:
        return f"{major}.{minor + 1}.0"
    return f"{major}.{minor}.{patch + 1}"


def replace_once(pattern, replacement, text):
    result, count = re.subn(pattern, replacement, text, flags=re.MULTILINE)
    if count != 1:
        raise ReleaseError(f"Expected exactly one app version field matching: {pattern}")
    return result


def app_versions(metadata, header, version):
    major, minor, patch = version_tuple(version)
    fields = dict(line.split() for line in metadata.splitlines() if line.strip())
    if fields.get("AlphaVersion") != "0":
        raise ReleaseError("Closed alpha versions need a separate release policy")
    if fields.get("BetaChannel") not in ("0", "1"):
        raise ReleaseError("Invalid BetaChannel in app metadata")
    number = major * 1000000 + minor * 1000 + patch
    values = {
        "AppVersion": str(number),
        "AppVersionStrMajor": f"{major}.{minor}",
        "AppVersionStrSmall": version,
        "AppVersionStr": version,
        "AppVersionOriginal": version + (".beta" if fields["BetaChannel"] == "1" else ""),
    }
    for name, value in values.items():
        metadata = replace_once(
            rf"^{name}(\s+)\S+$",
            lambda m, n=name, v=value: n + m[1] + v,
            metadata,
        )
    header = replace_once(
        r"^constexpr auto AppVersion = \d+;$",
        f"constexpr auto AppVersion = {number};",
        header,
    )
    header = replace_once(
        r'^constexpr auto AppVersionStr = "[^"]+";$',
        f'constexpr auto AppVersionStr = "{version}";',
        header,
    )
    return metadata, header, fields["BetaChannel"] == "1"


def write_files_atomic(updates):
    """Write all version files atomically; restore originals on any failure."""
    originals = {path: path.read_bytes() for path in updates}
    staged = {}
    replaced = []
    try:
        for path, content in updates.items():
            fd, name = tempfile.mkstemp(prefix="." + path.name + ".", dir=path.parent)
            staged[path] = Path(name)
            with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as stream:
                stream.write(content)
            staged[path].chmod(path.stat().st_mode & 0o777)
        for path, tmp in staged.items():
            os.replace(tmp, path)
            replaced.append(path)
    except BaseException:
        for path in replaced:
            path.write_bytes(originals[path])
        raise
    finally:
        for tmp in staged.values():
            tmp.unlink(missing_ok=True)


@dataclasses.dataclass(frozen=True)
class Commit:
    sha: str
    message: str


@dataclasses.dataclass(frozen=True)
class Change:
    sha: str
    kind: str
    scope: str
    description: str
    breaking: str
    level: int


def changes_from_commits(commits):
    """Classify Conventional Commits; breaking severity capped to minor unless opted in."""
    cancelled = set()
    for commit in reversed(commits):
        if commit.sha in cancelled:
            continue
        match = re.search(
            r"^This reverts commit ([0-9a-f]{7,40})\.$", commit.message, re.MULTILINE
        )
        if match:
            original = next((c for c in commits if c.sha.startswith(match[1])), None)
            if original:
                cancelled.update((original.sha, commit.sha))

    changes = []
    for commit in commits:
        if commit.sha in cancelled:
            continue
        subject, _, body = commit.message.partition("\n")
        match = HEADER.match(subject)
        revert = subject.startswith('Revert "') and "This reverts commit " in body
        breaking_match = BREAKING.search(body)
        if not match and not revert and not breaking_match:
            continue
        kind, scope, bang, description = (
            match.groups() if match else ("revert" if revert else "", "", "", subject)
        )
        kind = (kind or "").lower()
        scope = scope or ""
        if kind == "chore" and scope == "release":
            continue
        breaking = breaking_match[1].strip() if breaking_match else ""
        if breaking_match and not breaking:
            breaking = description
        is_breaking = bool(bang) or bool(breaking_match)
        if is_breaking:
            level = 3
        elif kind == "feat":
            level = 2
        elif kind in ("fix", "perf", "revert"):
            level = 1
        else:
            continue
        changes.append(
            Change(
                sha=commit.sha,
                kind=kind,
                scope=scope,
                description=description.strip(),
                breaking=breaking,
                level=level,
            )
        )
    return changes


def read_commits(root, base_ref):
    rev_range = f"{base_ref}..HEAD" if base_ref else "HEAD"
    raw = git(root, "log", "--reverse", "--format=%H%x1f%B%x1e", rev_range)
    commits = []
    for record in raw.split("\x1e"):
        record = record.strip()
        if not record:
            continue
        sha, _, msg = record.partition("\x1f")
        if sha:
            commits.append(Commit(sha=sha.strip(), message=msg.strip()))
    return commits


def latest_stable_tag(root):
    tags = git(root, "tag", "--merged", "HEAD").splitlines()
    stable = []
    for tag in tags:
        tag = tag.strip()
        if tag.startswith("v") and VERSION.fullmatch(tag[1:]):
            stable.append((version_tuple(tag[1:]), tag))
    if not stable:
        return None
    stable.sort()
    return stable[-1]


def render_notes(version, changes, *, date_str):
    groups = [
        ("Breaking Changes", [c for c in changes if c.level == 3]),
        ("Features", [c for c in changes if c.kind == "feat" and c.level < 3]),
        ("Bug Fixes", [c for c in changes if c.kind == "fix" and c.level < 3]),
        ("Performance", [c for c in changes if c.kind == "perf" and c.level < 3]),
        ("Reverts", [c for c in changes if c.kind == "revert" and c.level < 3]),
    ]
    lines = [f"## {version} ({date_str})", ""]
    for heading, items in groups:
        if not items:
            continue
        lines.append(f"### {heading}")
        for c in items:
            prefix = f"**{c.scope}**: " if c.scope else ""
            short = c.sha[:7]
            lines.append(f"- {prefix}{c.description} ([{short}]({REPOSITORY}/commit/{c.sha}))")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def update_changelog(existing, section_md, head_sha):
    marker_line = f"<!-- release-commit: {head_sha} -->\n"
    cleaned = MARKER.sub("", existing).lstrip("\n")
    if cleaned.startswith("# Changelog"):
        first, _, rest = cleaned.partition("\n")
        return f"{first}\n\n{marker_line}\n{section_md}\n{rest.lstrip()}"
    return f"# Changelog\n\n{marker_line}\n{section_md}\n{cleaned}"


def update_app_changelog(existing, version, changes, date_str):
    # tdesktop's appstream changelog parser expects DD.MM.YY + blank line before bullets.
    dt = datetime.date.fromisoformat(date_str)
    short_date = dt.strftime("%d.%m.%y")
    lines = [f"{version} ({short_date})", ""]
    for c in changes:
        prefix = f"{c.scope}: " if c.scope else ""
        lines.append(f"- {prefix}{c.description}")
    entry = "\n".join(lines) + "\n\n"
    return entry + existing.lstrip("\n")


def check_versions(root):
    version = (root / ".version").read_text(encoding="utf-8").strip()
    version_tuple(version)
    meta_path = root / "tdesktop/Telegram/build/version"
    hdr_path = root / "tdesktop/Telegram/SourceFiles/core/version.h"
    expected_meta, expected_hdr, _ = app_versions(
        meta_path.read_text(encoding="utf-8"),
        hdr_path.read_text(encoding="utf-8"),
        version,
    )
    if meta_path.read_text(encoding="utf-8") != expected_meta:
        raise ReleaseError("tdesktop/Telegram/build/version disagrees with .version")
    if hdr_path.read_text(encoding="utf-8") != expected_hdr:
        raise ReleaseError("tdesktop/Telegram/SourceFiles/core/version.h disagrees with .version")
    return version


def write_github_output(path, values):
    if not path:
        return
    with open(path, "a", encoding="utf-8") as stream:
        for k, v in values.items():
            stream.write(f"{k}={v}\n")


def plan_and_apply(
    root,
    *,
    write=False,
    push=False,
    allow_major=False,
    name=None,
    email=None,
    github_output=None,
    notes_file=None,
    date_str=None,
):
    root = Path(root).resolve()
    if git(root, "rev-parse", "--is-shallow-repository").strip() == "true":
        raise ReleaseError("Full Git history is required; checkout with fetch-depth: 0")

    current_file_version = check_versions(root)
    tag_info = latest_stable_tag(root)
    if tag_info:
        tag_ver_tuple, base_tag = tag_info
        base_version = ".".join(map(str, max(tag_ver_tuple, version_tuple(current_file_version))))
        base_ref = base_tag
    else:
        base_version = current_file_version
        marker = MARKER.search((root / "CHANGELOG.md").read_text(encoding="utf-8"))
        base_ref = marker[1] if marker else None

    commits = read_commits(root, base_ref)
    changes = changes_from_commits(commits)
    head_sha = git(root, "rev-parse", "HEAD").strip()

    if not changes:
        write_github_output(
            github_output,
            {"released": "false", "version": base_version, "tag": f"v{base_version}", "sha": head_sha},
        )
        print(f"No release-worthy commits since {base_ref or 'start'}; version remains {base_version}.")
        return None

    max_level = max(c.level for c in changes)
    next_version = bump(base_version, max_level, allow_major=allow_major)
    next_tag = f"v{next_version}"
    today = date_str or datetime.date.today().isoformat()
    section_md = render_notes(next_version, changes, date_str=today)

    if notes_file:
        notes_path = Path(notes_file)
        notes_path.parent.mkdir(parents=True, exist_ok=True)
        notes_path.write_text(section_md, encoding="utf-8")

    if not write:
        print(f"{base_version} -> {next_version} ({len(changes)} changes)")
        print(section_md)
        write_github_output(
            github_output,
            {"released": "false", "version": next_version, "tag": next_tag, "sha": head_sha},
        )
        return next_version

    meta_path = root / "tdesktop/Telegram/build/version"
    hdr_path = root / "tdesktop/Telegram/SourceFiles/core/version.h"
    changelog_path = root / "CHANGELOG.md"
    app_log_path = root / "tdesktop/changelog.txt"
    expected_meta, expected_hdr, _ = app_versions(
        meta_path.read_text(encoding="utf-8"),
        hdr_path.read_text(encoding="utf-8"),
        next_version,
    )
    write_files_atomic(
        {
            root / ".version": next_version + "\n",
            changelog_path: update_changelog(
                changelog_path.read_text(encoding="utf-8"), section_md, head_sha
            ),
            meta_path: expected_meta,
            hdr_path: expected_hdr,
            app_log_path: update_app_changelog(
                app_log_path.read_text(encoding="utf-8"), next_version, changes, today
            ),
        }
    )

    out_dir = root / "data/release-plan"
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "version").write_text(next_version + "\n", encoding="utf-8")
    (out_dir / "notes.md").write_text(section_md, encoding="utf-8")

    release_sha = head_sha
    if push:
        git_env = {}
        if name:
            git_env["GIT_AUTHOR_NAME"] = name
            git_env["GIT_COMMITTER_NAME"] = name
        if email:
            git_env["GIT_AUTHOR_EMAIL"] = email
            git_env["GIT_COMMITTER_EMAIL"] = email
        git(root, "add", "--", *VERSION_FILES)
        git(root, "commit", "-m", f"chore(release): {next_tag}", env=git_env)
        release_sha = git(root, "rev-parse", "HEAD").strip()
        git(root, "tag", "-a", next_tag, "-m", f"Deltagram {next_tag}", env=git_env)
        git(root, "push", "origin", "HEAD:refs/heads/main", f"refs/tags/{next_tag}")

    write_github_output(
        github_output,
        {"released": "true", "version": next_version, "tag": next_tag, "sha": release_sha},
    )
    print(f"Released {base_version} -> {next_version} ({next_tag} @ {release_sha[:12]})")
    return next_version


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    parser.add_argument("--check", action="store_true", help="Verify all version files agree")
    parser.add_argument("--dry-run", action="store_true", help="Compute next version without writing")
    parser.add_argument("--write", action="store_true", help="Write bumped version files and changelog")
    parser.add_argument("--push", action="store_true", help="Commit, tag, and push release to origin main")
    parser.add_argument("--allow-major", action="store_true", help="Allow breaking changes to bump major")
    parser.add_argument("--name", default=None, help="Git author/committer name for release commit")
    parser.add_argument("--email", default=None, help="Git author/committer email for release commit")
    parser.add_argument("--github-output", default=os.environ.get("GITHUB_OUTPUT"))
    parser.add_argument("--notes-file", default=None)
    parser.add_argument("--date", default=None)
    args = parser.parse_args(argv)

    root = Path(args.root)
    try:
        if args.check:
            v = check_versions(root)
            print(f"Version check passed: {v}")
            return 0
        if args.push and not args.write:
            raise ReleaseError("--push requires --write")
        plan_and_apply(
            root,
            write=args.write and not args.dry_run,
            push=args.push and not args.dry_run,
            allow_major=args.allow_major,
            name=args.name,
            email=args.email,
            github_output=args.github_output,
            notes_file=args.notes_file,
            date_str=args.date,
        )
        return 0
    except ReleaseError as exc:
        print(f"release.py error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
