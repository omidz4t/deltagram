# Upstream Telegram Desktop Sync

Deltagram vendors the Telegram Desktop (`tdesktop/`) source tree directly in this repository (including its `cmake/` and `Telegram/lib_*` / `Telegram/ThirdParty/*` submodules as plain directories) rather than tracking it via git submodules.

The root file [`TDESKTOP_UPSTREAM`](../TDESKTOP_UPSTREAM) is the single source of truth for the exact upstream Telegram Desktop release and commit hash currently merged into `tdesktop/`.

## Sync History

| Sync Date | Upstream Version | Upstream Commit | Notes |
| --- | --- | --- | --- |
| 2026-10-07 (initial import) | `7.2.10 beta` (`AppVersion 7002010`) | `d8594c011756265de4385408540bd9f7c787a003` (`2026-10-02`) | Initial donor snapshot (`f3f7066f`) |
| 2026-12-10 | `v7.5.2` (`AppVersion 7005002`) | `1044202c31df95c49a2773fddca6ddb8797b0048` (`2026-12-08`) | Full 3-way merge of `d8594c01..1044202c` (3,106 upstream commits + 19 updated submodules), preserving all Deltagram Core features and stripping external-service features |

## What Is Preserved Across Syncs

When merging a newer upstream Telegram Desktop tag into `tdesktop/`, the following Deltagram-owned files and customizations must always be preserved:

- **Core backend & UI**: everything under `tdesktop/Telegram/SourceFiles/delta/` and `tdesktop/Telegram/ThirdParty/tgcalls/tgcalls/DeltaCallEngine.{h,cpp}`, `DeltaLazyCapturer.h`.
- **Deltagram branding & versioning**:
  - `tdesktop/Telegram/build/version`
  - `tdesktop/Telegram/SourceFiles/core/version.h`
  - `tdesktop/changelog.txt`
  - `tdesktop/AGENTS.md`
  - `bundle_identifier` in `tdesktop/Telegram/CMakeLists.txt` (`org.deltagram.desktop` for the direct macOS build; upstream's ID makes macOS treat Deltagram and Telegram Desktop as one app)
  - `tdesktop/Telegram/Resources/art/`, `winrc/`, and `icons/`
- **Toolchain & CI cache stability**:
  - `tdesktop/Telegram/build/qt_version.py` and `tdesktop/Telegram/build/prepare/prepare.py` build the Windows libraries that `tdesktop/cmake` links, so take both from the same upstream commit as `tdesktop/cmake` (Qt 6.12.1 for `v7.5.2`). The one exception is `tg_owt`: keep it at `TG_OWT_REV` from `.github/workflows/build.yml` until `ThirdParty/tgcalls` is synced too, because newer versions drop the `rtc` and `cricket` names it uses. Linux (Nix) and macOS (Homebrew) get Qt elsewhere. After a change to `prepare.py`, Windows CI starts from the last cached libraries and rebuilds only the stages whose steps or inputs changed. Without a cache, building all of them takes about two hours.
  - `tdesktop/Telegram/CMakeLists.txt` keeps optional `ZXing` / `Qt6Multimedia` (`DELTA_HAS_ZXING`, `DELTA_HAS_QT_MULTIMEDIA`) for static Windows builds and includes all `delta/` sources.
- **Submodule patches**:
  - `tdesktop/Telegram/lib_ui`: `ripple_animation.cpp` (empty-size guard), `gl_detection.cpp` (`QT_OPENGL=software` guard), `layer_widget.cpp` (smooth layer slide/fade transitions).
  - `tdesktop/Telegram/lib_webview`: `webview_linux_webkitgtk.cpp` (`DELTA_TEL_WRAPPER`, software-rendering env vars, custom data protocol), `webview_embed.{h,cpp}` (`initAllFrames`).
  - `tdesktop/Telegram/lib_spellcheck`: `hunspell_controller.cpp`.

## External-Service Features Disabled After Sync

Per Deltagram's privacy and self-contained backend policy, external cloud/AI services introduced or maintained by upstream Telegram Desktop are disabled after every upstream merge:

- **Translation** (`tdesktop/Telegram/SourceFiles/lang/translate_provider.cpp`): `Ui::IsTranslateBackendAvailable()` returns `false` and `Ui::CreateTranslateProvider()` returns `UnavailableTranslateProvider`, hiding all translation UI (`LanguageBox`, message context menus, chat translation) and preventing external URL, platform, or MTProto translation requests.
- **News / For You feed & News auto-translation** (`tdesktop/Telegram/SourceFiles/api/api_news_feed.cpp`): `Api::NewsAvailable()` returns `false` and `Api::NewsAvailableValue()` emits `false`, hiding News from the main menu and settings.
- **Voice Dictation / Speech Transcription** (`tdesktop/Telegram/SourceFiles/settings/sections/settings_calls.cpp`): removed the `calls/transcription` settings button and deep-link trigger.

## How to Sync a Future Upstream Release

1. Read `UPSTREAM_COMMIT` from [`TDESKTOP_UPSTREAM`](../TDESKTOP_UPSTREAM) as `BASE`.
2. Clone or fetch `https://github.com/telegramdesktop/tdesktop.git` into `data/upstream-tdesktop` (gitignored), check out the new target tag `TARGET`, and run `git submodule update --init --recursive --depth 1`.
3. Back up Deltagram's submodule patches (`lib_ui`, `lib_webview`, `lib_spellcheck`) and `DeltaCallEngine.{h,cpp}`, sync updated submodules from `data/upstream-tdesktop` (excluding `.git`), and re-apply the submodule patches.
4. Run a 3-way merge (`git merge-file`) for all non-submodule files changed in `BASE..TARGET` (skipping Deltagram-owned branding/version/icon/`delta/` files), resolve conflicts while keeping all `Delta::` / `AccountBackend::Core` guards and upstream bug/crash fixes.
5. Re-verify that external-service features (translation, News/For You, dictation/AI) remain disabled.
6. Update [`TDESKTOP_UPSTREAM`](../TDESKTOP_UPSTREAM) and this document with the new commit hash and version.
7. Build locally with `DELTA_TEL_JOBS=4 bash nix/release.sh --allow-test-api --fast` and run the offline test suite + `python3 nix/audit-source.py`.
