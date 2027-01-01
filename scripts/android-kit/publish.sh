#!/usr/bin/env bash
# Run with gh authenticated to the repository. No token is stored in the kit.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
cd "$root"
repo=${GH_REPO:-omidz4t/deltagram}
work=${ANDROID_KIT_WORK:-$root/data/android-ci}
case ${1:-} in
  '') bash "$here/build.sh" ;;
  --built) ;;
  *) echo 'Usage: publish.sh [--built]' >&2; exit 2 ;;
esac
sha=$(git rev-parse HEAD)
test "$sha" = "$(gh api "repos/$repo/commits/main" --jq .sha)" || {
  echo "Update main before publishing the kit" >&2
  exit 1
}
cd "$work"
tar --zstd -cf android-arm64.tar.zst -C kit host qt generators arm64
digest=$(sha256sum android-arm64.tar.zst | cut -d' ' -f1)
tag="android-kit-${digest:0:16}"
testdir=$(mktemp -d)
trap 'rm -rf "$testdir"' EXIT
tar --zstd -xf android-arm64.tar.zst -C "$testdir"
ANDROID_CONFIGURE_ONLY=1 "$root/scripts/android-release.sh" "$testdir"
if ! gh release view "$tag" -R "$repo" >/dev/null 2>&1; then
  gh release create "$tag" android-arm64.tar.zst -R "$repo" --target "$sha" \
    --prerelease --latest=false --title "Android build dependencies ${digest:0:12}" \
    --notes "Linux x86_64 tools and ARM64 dependencies for Deltagram CI. Build recipe at $sha in scripts/android-kit. SHA-256: $digest"
fi
url="https://github.com/$repo/releases/download/$tag/android-arm64.tar.zst"
curl -fsSL --retry 4 --retry-all-errors --proto '=https' "$url" -o "$testdir/download"
echo "$digest  $testdir/download" | sha256sum -c -
gh variable set ANDROID_KIT_SHA256 -R "$repo" --body "$digest"
gh variable set ANDROID_KIT_URL -R "$repo" --body "$url"
test "$(gh variable get ANDROID_KIT_URL -R "$repo")" = "$url"
test "$(gh variable get ANDROID_KIT_SHA256 -R "$repo")" = "$digest"
gh workflow run build.yml -R "$repo" --ref main -f platform=android -f publish=false -f verify_packages=false
