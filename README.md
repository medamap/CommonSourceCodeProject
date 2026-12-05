# Common Source Code Project

This repository adds Android platform support to the upstream Common Source Code Project.

The original Android port was started by [Nochi](https://github.com/shikarunochi)
(Twitter [@shikarunochi](https://x.com/shikarunochi)).

## Notes

- Upstream license notice: [License_notice.md](License_notice.md)
- Project documentation: [docs/README.md](docs/README.md)
- Overview: [docs/overview.md](docs/overview.md)
- Build process: [docs/build-process.md](docs/build-process.md)
- Project wiki: <https://github.com/medamap/CommonSourceCodeProject/wiki>
- GPLv2 text: [`license/COPYING.txt`](license/COPYING.txt)

## Repository Layout

Top-level directories in a fresh clone:

- **`NeoCSCP/`** — New cross-platform implementation kept separate from the upstream tree (macOS shell, rendering, config templates, and the `NeoCSCP/BuildBatch/build` build entry point; see [NeoCSCP/BuildBatch/README.md](NeoCSCP/BuildBatch/README.md)).
- **`tools/`** — Build, code-generation, and verification scripts (e.g., `tools/neocscp/`).
- **`persistent/`** — Persistent manifests, menu data, and resource metadata consumed by generation and test scripts.
- **`docs/`** — Project documentation ([docs/README.md](docs/README.md)).
- **`src/`** — Upstream Common Source Code Project emulator core and Android additions (Takeda's original tree).
- **`vc++2017/`**, **`vc++2008/`** — Upstream Visual Studio project files.
- **`androidstudio/`**, **`oboe/`** — Upstream Android port project and Oboe audio library submodule.
- **`tool/`** — Upstream Takeda utility tools.
- **`license/`** — License texts (GPLv2 and third-party notices).
- **`MeOwVERsE/`** — Submodule for MeOwVERsE tooling.
- **`.github/`** — GitHub configuration files.

### macOS Quick Build

```sh
NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
```
