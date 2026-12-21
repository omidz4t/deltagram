# Releases

`scripts/semantic-release.py` is a dependency-free Python 3 script that prepares
local releases from committed Conventional Commits. It follows these rules:

| Commit | Version change |
| --- | --- |
| `feat:` or `feat(scope):` | Minor; reset patch to zero |
| `fix:` or `perf:` | Patch |
| Any conventional type with `!` or a `BREAKING CHANGE:` / `BREAKING-CHANGE:` footer | Major; reset minor and patch to zero |
| Other conventional types, including `docs`, `build`, `ci`, `test`, `chore` and `refactor` | No release by themselves |

The highest required change wins. Maintenance commits appear in the changelog
when accompanied by a release-triggering commit. Non-conventional messages are
reported and ignored. This implements the rules above, rather than all of
semantic-release's plugin, prerelease, revert or publishing behavior.

## Automated GitHub releases

The public repository publishes Linux x86_64, macOS arm64 and Windows x64
releases from `main`.
The first release is **v0.1.0**. Subsequent versions use the rules above and the
latest merged release tag. Documentation-only commits do not create releases.
Pull requests run checks and builds without publication.

Public releases require the repository Actions secrets `TDESKTOP_API_ID` and
`TDESKTOP_API_HASH` for the project's own
[Telegram application](https://core.telegram.org/api/obtaining_api_id).
Telegram's sample application ID is limited to testing and must not be shipped
to end users. Pull-request and validation builds use test mode without those
production secrets. Missing production inputs stop a publish build.

A successful GUI build records its API mode, binary SHA256 and version in
`deltagram.build-provenance.json`; CI also records its input commit. Staging
verifies that evidence against the binary, version file and CMake API-mode flag
before replacing packaging output. The publish job verifies it again before
creating or changing a release. The evidence contains no API ID/hash, and the
CMake cache is not uploaded.

The workflow prepares version metadata and changelogs in its workspace, builds
Core and the Qt client, checks RPC, verifies the portable executable, and creates
packages. The release starts as a draft. The `Publish release` job publishes it
only after all three platforms have built and uploaded their files, and
`scripts/publish-release.sh` checks that each expected file is there.

If a platform fails, the release stays a draft. Its version commit and tag are
already on `main` by then. After a temporary failure, choose "Re-run failed jobs"
on that run: it uploads the missing files and publishes the draft. If the code
needs a fix, the next release gets a new version and its notes start after the
unpublished tag, so copy the notes of the draft into it and delete the draft.

Assets include `deltagram.stripped`, the portable `deltagram` executable, Debian,
RPM and Arch packages, release notes, checksums and a matching source archive.
The non-secret GUI build-provenance JSON accompanies those assets.
Use `deltagram-VERSION-source.tar.gz` for the exact prepared build sources;
GitHub's default source archives reflect the tagged input commit, whose checked-in
version can differ from a later version generated during CI.

Contributors sign their source commits locally. CI creates no commits and needs
no personal signing key. Release tags point to the signed source commit. The
latest release tag is authoritative for automated version calculation.

To request a run explicitly:

```sh
gh workflow run build.yml --repo omidz4t/deltagram -f publish=true
```

Set `publish=false` to run checks and compile without creating a release. Runs
on the same branch are queued to avoid overlapping release publication. Compiler,
Cargo and Nix caches are reused; GUI compilation uses four jobs.

Local release commands likewise require `DELTA_TEL_API_MODE=production` and the
two API values in a private environment. Do not put their values in source,
command arguments or logs. Explicit validation-only packages can be made with
`bash nix/release.sh --allow-test-api` (or `all --allow-test-api` for every
package format). Those packages retain test-mode provenance and cannot pass the
production publish checks. API test mode does not select Telegram TestDCs.

## Local version preparation

For preparation aligned with GitHub tags, fetch tags and run
`python3 scripts/ci-release.py` locally. Review its working-tree edits before
committing. The lower-level commands below use the changelog marker unless an
explicit `--since` boundary is supplied.

Commit the source changes first using your identity, a conventional message and
`git commit -S`. The script reads committed history, not staged or working-tree
changes. Run from any directory:

```sh
python3 scripts/semantic-release.py --dry-run
python3 scripts/semantic-release.py
# Or use the project's Python toolchain:
make version
make release
```

`.version` contains the current plain `MAJOR.MINOR.PATCH` version. A hidden
`release-commit` marker in `CHANGELOG.md` identifies the last processed commit.
Only subsequent commits are analyzed. The initial project version is `0.1.0`; its baseline is recorded in the changelog. If there is no marker, the script requires
a local `v<current-version>` tag. `--since <revision>` explicitly overrides this
boundary. Complete Git history is required; use `git fetch --unshallow` when
starting from a shallow clone. Fetch tags too when using a tag boundary.

Examples:

```sh
python3 scripts/semantic-release.py --since v0.1.0 --dry-run
python3 scripts/semantic-release.py --date 2026-10-07
```

The date defaults to UTC; `--date YYYY-MM-DD` makes release notes reproducible.
`--root PATH` selects a different checkout, primarily for isolated tests.

A release updates these files together:

- `.version`: canonical project version.
- `CHANGELOG.md`: dated notes with commit identifiers and the next history boundary.
- `tdesktop/Telegram/build/version`: numeric/string build metadata, preserving beta status.
- `tdesktop/Telegram/SourceFiles/core/version.h`: version compiled into the main app.
- `tdesktop/changelog.txt`: app release notes in the donor/AppStream format, preserving earlier entries.

Validation happens before writing. Inconsistent app metadata, invalid versions,
unavailable history, closed-alpha versions and app version component overflow
are rejected. The donor encodes components as three decimal digits, so each
component must be at most 999. Repeating the command without new release-worthy
commits leaves files unchanged. Release-file edits already in the working tree
must be reviewed: the script prepends to existing changelogs and requires version
files to agree.

After reviewing the generated files, commit them together using a signed message
such as `chore(release): prepare 0.2.0`. Optional release tags must also be signed,
for example `git tag -s v0.2.0 -m 'Release 0.2.0'`. The script does not create
commits or tags, push, enable Actions or publish a release.

Local builds and CI no longer increment the version on every compilation. They
build the prepared version, retaining incremental records and compiler caches.
`make release` packages that version; it does not analyze commits automatically.
The old `nix/bump-version.py` helper remains for its historical regression tests
but is no longer called by builds.
