<p align="center">
<img alt="Deltagram" src="./assets/banner.svg" width="600" />
</p>

> [!WARNING]
> **Experimental Project**
>
> - Native Qt desktop client combining [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) (`v7.5.2`) as the UI donor with [Chatmail Core](https://github.com/chatmail/core) as the decentralized messaging backend, alongside real Telegram accounts.
> - Features are actively evolving and not yet audited for production use.

---

## Screenshots

| Group Chat, WebXDC & Left Profile Rail | Media, Replies & Voice Messages |
| :---: | :---: |
| ![Group chat and WebXDC](docs/screenshots/02_classic_group_webxdc.png) | ![Media, replies, and voice message](docs/screenshots/03_classic_hermione_media.png) |

| Global Search | Encrypted Call Screen |
| :---: | :---: |
| ![Global search results](docs/screenshots/15_search_results.png) | ![Encrypted call screen](docs/screenshots/16_call_screen_hermione.png) |

| Live WebXDC Mini-App | Pop-out Chat Window |
| :---: | :---: |
| ![Live WebXDC mini-app](docs/screenshots/14_webxdc_running_tinted.png) | ![Pop-out chat window](docs/screenshots/17_popout_chat_window.png) |

**[Browse all 19 screenshots →](docs/SCREENSHOTS.md)** (all 4 per-profile themes, multi-profile drawer, broadcast channels, QR invites, compact `440×760` & medium `980×740` window sizes, and onboarding).

---

## Documentation

- **[Screenshots](docs/SCREENSHOTS.md)** — Full gallery of all 19 screenshots (reproducible via [`scripts/screenshots/generate_screenshots.py`](scripts/screenshots/generate_screenshots.py))
- **[Onboarding](docs/ONBOARDING.md)** & **[Architecture](docs/ARCHITECTURE-RECON.md)** — Project overview and Core/Telegram backend separation
- **[Building (Nix)](docs/NIX.md)** & **[Development](docs/DEVELOPMENT.md)** — Local toolchain, incremental builds (`make build` / `make release`), and tests
- **[Packaging](docker/README.md)** & **[Releasing](docs/RELEASING.md)** — Single-file Linux executable (`dist/deltagram`) and CI releases (Linux, macOS, Windows)
- **[Upstream Sync](docs/UPSTREAM-SYNC.md)** — Syncing with upstream Telegram Desktop ([TDESKTOP_UPSTREAM](TDESKTOP_UPSTREAM))
- **[Compatibility](docs/COMPATIBILITY.md)** · **[QR Codes](docs/QR-CODES.md)** · **[MVP Plan](docs/MVP-PLAN.md)** · **[Publishing](docs/PUBLISHING.md)** · **[Changelog](CHANGELOG.md)**

## License

Licensed under the [GNU General Public License v3.0 or later (GPL-3.0-or-later)](LICENSE).

Derives from [Telegram Desktop](tdesktop/LICENSE) ([LEGAL](tdesktop/LEGAL), including its OpenSSL linking exception); third-party components retain their own licenses, including [Chatmail Core](https://github.com/chatmail/core/blob/main/LICENSE) and [ZXing](licenses/ZXing-LICENSE) (Apache-2.0).
