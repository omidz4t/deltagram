#!/usr/bin/env bash
# Publish a draft GitHub release once the files of every platform are attached.
# Usage: scripts/publish-release.sh vMAJOR.MINOR.PATCH   (needs GH_TOKEN and GH_REPO)
set -euo pipefail

TAG="${1:?usage: publish-release.sh TAG}"
: "${GH_REPO:?GH_REPO is required}"
VERSION="${TAG#v}"

REQUIRED=(
  "deltagram"
  "deltagram.sha256"
  "deltagram.stripped"
  "deltagram.stripped.sha256"
  "deltagram.version"
  "deltagram.build-provenance.json"
  "deltagram-${VERSION}-linux-x86_64.tar.gz"
  "deltagram_${VERSION}-1_amd64.deb"
  "deltagram-${VERSION}-1.x86_64.rpm"
  "deltagram-${VERSION}-1-x86_64.pkg.tar.zst"
  "deltagram-${VERSION}-source.tar.gz"
  "SHA256SUMS"
  "Deltagram-${VERSION}-macos-arm64.dmg"
  "Deltagram-${VERSION}-macos-arm64.dmg.sha256"
  "Deltagram-${VERSION}-windows-x64.zip"
  "Deltagram-${VERSION}-windows-x64.zip.sha256"
)

if [[ "${REQUIRE_ANDROID:-false}" == true ]]; then
  REQUIRED+=("Deltagram-${VERSION}-arm64-v8a.apk" "Deltagram-${VERSION}-arm64-v8a.apk.sha256")
fi

ID="$(gh release view "$TAG" --json databaseId --jq .databaseId)"
ASSETS="$(gh release view "$TAG" --json assets \
  --jq '.assets[] | select(.state == "uploaded") | .name')"

MISSING=0
for name in "${REQUIRED[@]}"; do
  if ! grep -Fxq -- "$name" <<<"$ASSETS"; then
    echo "Missing release file: $name" >&2
    MISSING=1
  fi
done
if (( MISSING )); then
  echo "$TAG stays a draft." >&2
  exit 1
fi

# "legacy" lets GitHub choose the latest release by date and version, so
# finishing an older release late does not put it above a newer one.
gh api --method PATCH "repos/${GH_REPO}/releases/${ID}" \
  -F draft=false -f make_latest=legacy --jq .html_url
