<p align="center">
<img alt="Deltagram" src="./assets/banner.svg" width="600" />
</p>

> [!WARNING]
> **Experimental Project**
>
> - Native Qt desktop client combining [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) (`v7.5.2`) as the UI donor with [Chatmail Core](https://github.com/chatmail/core) as the decentralized messaging backend, alongside real Telegram accounts.
> - Features are actively evolving and not yet audited for production use.

---

## Documentation

- **[Onboarding](docs/ONBOARDING.md)** & **[Architecture](docs/ARCHITECTURE-RECON.md)** — Project overview and Core/Telegram backend separation
- **[Building (Nix)](docs/NIX.md)** & **[Development](docs/DEVELOPMENT.md)** — Local toolchain, incremental builds (`make build` / `make release`), and tests
- **[Packaging](docker/README.md)** & **[Releasing](docs/RELEASING.md)** — Single-file Linux executable (`dist/deltagram`) and CI releases (Linux, macOS, Windows)
- **[Upstream Sync](docs/UPSTREAM-SYNC.md)** — Syncing with upstream Telegram Desktop ([TDESKTOP_UPSTREAM](TDESKTOP_UPSTREAM))
- **[Compatibility](docs/COMPATIBILITY.md)** · **[QR Codes](docs/QR-CODES.md)** · **[MVP Plan](docs/MVP-PLAN.md)** · **[Publishing](docs/PUBLISHING.md)** · **[Changelog](CHANGELOG.md)**

## License

Licensed under the [GNU General Public License v3.0 or later (GPL-3.0-or-later)](LICENSE).

Derives from [Telegram Desktop](tdesktop/LICENSE) ([LEGAL](tdesktop/LEGAL), including its OpenSSL linking exception); third-party components retain their own licenses, including [Chatmail Core](https://github.com/chatmail/core/blob/main/LICENSE) and [ZXing](licenses/ZXing-LICENSE) (Apache-2.0).
