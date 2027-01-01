# Android release

The **Build and release** workflow calls **Android ARM64** on main releases.
It checks out the versioned commit and uploads the APK and checksum to the
same draft as the desktop packages. Both files are checked before publication.
With neither kit variable configured, a warning explains why the desktop
release proceeds without Android. A partial configuration or build failure
blocks publication. Pull requests never run the signing job.

To test Android alone, run **Build and release** on main with **platform**
set to **android** and **publish** unchecked. This run fails if the kit is
missing. The standalone **Android release** workflow also remains available.

The workflow builds an ARM64 APK on Ubuntu 24.04. A manual run saves an
Actions artifact. Pushing an android-v* tag also saves the APK and SHA-256
checksum in a draft GitHub release. Published assets are left untouched.

## Build, publish and select the kit

Run `scripts/android-kit/publish.sh` from an up-to-date signed checkout of
main on x86_64 Linux. Authenticate gh with permission to manage releases,
Actions variables and workflow runs. The script builds the kit, configures
the app against a fresh extraction, uploads a content-addressed GitHub
prerelease, verifies the download, sets ANDROID_KIT_URL and ANDROID_KIT_SHA256
and dispatches the Android-only build. The build kit is public. Keep signing
files outside the build directory.

Use `scripts/android-kit/build.sh` for a local build without publication.
Use `scripts/android-kit/publish.sh --built` to publish an existing build.
The default working directory is data/android-ci. Set ANDROID_KIT_WORK to
a fresh absolute directory when changing toolchains or dependency revisions.

Install a C++20 compiler, CMake, Ninja, GNU make, Autotools, pkg-config,
gperf, Python 3, Perl, NASM, Git, curl, rsync, zip, unzip, zstd, Rust via
rustup and aqtinstall 3.3.0. Export ANDROID_NDK_ROOT for NDK 27.2.12479018
and ANDROID_HOME and ANDROID_SDK_ROOT for SDK 36 with build-tools 36.0.0.
Set JOBS to limit compiler concurrency. Allow at least 30 GB free space.

The archive contains Qt 6.12.1 for ARM64 and Linux, five native generators,
the Rust archive and bindings, Chatmail Core, OpenSSL, WebRTC and native
dependencies. Rebuild when changing any of those inputs.

## Signing and local builds

Configure
ANDROID_KEYSTORE_B64 (base64 of the release keystore), ANDROID_KEY_ALIAS,
ANDROID_STORE_PASSWORD and ANDROID_KEY_PASSWORD as Actions secrets.
Set TDESKTOP_API_ID and TDESKTOP_API_HASH for production Telegram access.
Without both, the build uses the donor test API configuration.

For a local build, export the same secrets, ANDROID_SDK_ROOT and
ANDROID_NDK_ROOT. Install JDK 17, SDK 36, build-tools 36.0.0, CMake,
Ninja and the Rust aarch64-linux-android target. Run
`scripts/android-release.sh /absolute/path/to/extracted-kit`.
