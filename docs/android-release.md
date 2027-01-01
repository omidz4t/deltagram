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

Set repository variables ANDROID_KIT_URL (HTTPS) and ANDROID_KIT_SHA256
to a trusted, relocatable tar.zst archive and its SHA-256 digest. The kit
must be prepared separately for the source revision. Its root contains

- qt/ with Qt for Android ARM64, including Multimedia and WebP
- host/ with matching Linux x86_64 Qt tools
- generators/ with the native CMake build tree containing codegen_emoji,
  codegen_lang and codegen_style under Telegram/codegen/codegen/<tool>/
- arm64/ with cross-compiled dependencies, headers, pkg-config and CMake
  metadata, including lib/libtdesktop_rust.a, lib/libdeltachat.so,
  lib/libcrypto_3.so and lib/libssl_3.so

Use NDK 27.2.12479018 and API 28 for native dependencies. Configure
ANDROID_KEYSTORE_B64 (base64 of the release keystore), ANDROID_KEY_ALIAS,
ANDROID_STORE_PASSWORD and ANDROID_KEY_PASSWORD as Actions secrets.
Set TDESKTOP_API_ID and TDESKTOP_API_HASH for production Telegram access.
Without both, the build uses the donor test API configuration.

For a local build, export the same secrets, ANDROID_SDK_ROOT and
ANDROID_NDK_ROOT. Install JDK 17, SDK 36, build-tools 36.0.0, CMake,
Ninja and the Rust aarch64-linux-android target. Run
`scripts/android-release.sh /absolute/path/to/extracted-kit`.
