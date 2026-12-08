# Common Source Code Project

**NeoCSCP** は、[Common Source Code Project](https://github.com/medamap/CommonSourceCodeProject/wiki)
（武田俊也氏）の **macOS ネイティブ移植** です。上流のエミュレータコア（`src/`）を
共通のままに、macOS 向けのシェル（画面描画、メニュー、入力）、設定テンプレート、
そして全機種を機械生成するビルドパイプラインを、このリポジトリの `NeoCSCP/` に
足したものです。

## NeoCSCP について

- **対象機種**: チェックアウトにある `vc++2017/*.vcxproj` に対応する **132 機種**。
- **ビルド可能数**: 現行の全機種ビルドでは **71 機種** がビルド可能
  （**2026-12-08 実測**。全機種のビルド台帳は
  `NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/summary.json` に、
  成果物フォルダには 71 個の `.app` が入る）。
- **Universal 2**: 成果物の `.app` は **Universal 2 バイナリ**（`x86_64` +
  `arm64`）で、`x86_64` スライスの最低 macOS は 10.15、`arm64` スライスは 11.0。
  ビルドのたびに `lipo` で 2 スライスの存在と各スライスの最低 OS を確認して記録する。
- **機種別 `.app`**: 1 機種につき 1 つの `{machine}.app` を作り、成果物フォルダ
  （`NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/`）に並べる。フォルダはそのまま
  zip できる。
- **単一チェックアウトから全機種を機械生成**: 機種のソース構成とプリプロセッサ
  定義は `vc++2017/{machine}.vcxproj` と `src/vm/{machine}` から機械的に導出する。
  ツール側に機種名を書かないので、機種を増やしても生成側は触らない。

## ビルド方法

### 前提

- macOS
- Xcode コマンドラインツール（`xcode-select --install` で導入できる）
- Python 3（ビルドパイプラインが使う）

### clone する

```sh
git clone https://github.com/medamap/CommonSourceCodeProject.git
cd CommonSourceCodeProject
```

### 1 機種をビルドする

ビルドの入口は 1 つだけです。

```sh
bash NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
```

`--platform` は必須で、選べる値は `windows` `mac` `old-mac` `android` `ios`
`linux` `wasm` `rasppi-baremetal` の 8 種です（現在ビルドが動くのは `mac`）。

### 全機種をビルドする

```sh
bash NeoCSCP/BuildBatch/build --platform mac --all-targets
```

- `--all-targets`: チェックアウトの**全ビルドターゲット**（`vc++2017/*.vcxproj`
  の 132 機種）を対象にする。機種の選択を何もしない場合もこれになる。
- `--all`: `readme.txt` にある**正典の 122 機種**を対象にする。
- `--machine`: 対象機種。繰り返して指定できる。

その他の主なオプション:

| オプション | 意味 |
| --- | --- |
| `--out-dir <dir>` | 成果物フォルダ（既定 `NeoCSCP/BuildBatch/{platform}_{yyyymmdd}`） |
| `--works-dir <dir>` | 作業フォルダ（既定 `NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}`） |
| `--release` | 成果物フォルダを zip して、チェックサムとリリースノートの下書きを書く |
| `--no-sign` | バンドルに署名をしない |
| `--sign-identity <name>` | 署名に使う証明書の\Common Name（既定はローカルの `NeoCSCP Local Code Signing`） |
| `--no-launcher` | 常駐アプリ launcher を入れない |
| `--reuse-objects` | 前回のオブジェクトファイルを再利用する |
| `--skip-generation` / `--skip-precheck` / `--skip-build` / `--skip-freshness` | 各段を飛ばす |

ビルドは **人手待ちの工程がない** 自動進行です。失敗した機種は理由つきで台帳に
記録され、実行は止まらない。

### 成果物フォルダの形式

```
NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/
  x1turbo.app          機種ごとのアプリバンドル
  mz700.app
  ...
  SHA256SUMS           フォルダ内の各バンドルのダイジェスト
```

同じ日・同じプラットフォームの再ビルドは同じフォルダに入り、バンドルは差し替えられ、
`SHA256SUMS` はフォルダの中身から作り直される。作業フォルダ
（`NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/`）には台帳
（`NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/ledger.jsonl` /
`NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/ledger.txt` /
`NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/summary.json`）、
生成物、precheck の出力、機種ごとの中間ファイルが残る。

### メニュー データセット（`persistent/menu/draft-v7/menu-draft.json`）は自動で戻す

`persistent/menu/draft-v7/menu-draft.json` は 105,262,378 バイトで GitLab の
単一 blob 上限を超えるため、リポジトリには分割パート
（`persistent/menu/draft-v7/split/part-aa` ... `part-af` と
`persistent/menu/draft-v7/split/manifest.md`）が
置かれている。**BuildBatch はビルド開始時に、本体がまだ無い場合は分割パートから
自動で再結合する**（分割を復元したあとのサイズと SHA-256 は
`persistent/menu/draft-v7/split/manifest.md` の
記録と照合し、合わなければ拒否してビルドを止める）。したがって clone 直後に
手作業の追加手順は必要ない。

## 実行方法

### アプリを起動する

成果物フォルダの `{machine}.app` を Finder でダブルクリックする（または
`open NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/{machine}.app`）。

### ini ファイルとホームフォルダ

- 設定を持つ ini は**機種ごとに 1 個**だけで、`.app` に同梱の
  `Contents/Resources/{machine}.ini` が原本である。launcher は次の順で 1 個の ini
  を決める（実バイナリには `--config` と `--home-ini` として渡す）。
  1. バンドルの隣 `{machine}.ini`
  2. バンドル内 `Contents/Resources/{machine}.ini`（自己完結。隣かサポート領域へ写す）
  3. `~/Library/Application Support/NeoCSCP/{machine}.ini`
- ini が無いとき（あるいは記録されたホームが実在しないとき）は**初回起動**として
  扱われ、ウィザードが **自分自身のウィンドウ**にホームの案内を出す。
- 初回起動時の選択肢は 3 つ: **このフォルダを使う**（`.app` のあるフォルダ）、
  **ドキュメントフォルダ**（`~/Documents/NeoCSCP/{machine}ROM`）、
  **Application Support フォルダ**（`~/Library/Application Support/NeoCSCP/{machine}ROM`）。
- 選んだホームに**メディア種別ごとのフォルダ**（`DISK/` `HDD/` `CD/` `QD/` `TAPE/`
  `CART/` `BUBBLE/` `BIN/`）が作られ、ini の `[home]` に `folder = <パス>` として
  記録され、完了案内（Finder で開くボタン付き）が出て起動する。
  以降は ini の記録で解決し、ini を消すと次回また初回になる。
- ウィザードを Cancel（Esc）するとアプリケーションが終了する。ホームが決まる
  までエミュレータ画面は出ない。

### ROM とメディアは利用者が用意する

**リポジトリにも配布物にも ROM は同梱されていない。** 自分の ROM とメディアを
上のフォルダに自分で置く。

- **ROM/FONT** は**ホームフォルダの直下**（メディアフォルダと同じ階層）に置く。
  揃っていない場合は初回起動時に不足ファイル名を含む案内が出て、「続ける」で
  そのまま起動を続けられる。
- **ディスクイメージ等のメディア**はメディア種別ごとのフォルダ
  （`DISK/` `HDD/` `CD/` `QD/` `TAPE/` `CART/` `BUBBLE/` `BIN/`）に置く。
  メニューから選ぶピッカーは、その種別のフォルダを起点に開く。

## 署名と Gatekeeper

- バンドルの署名は**自己署名**で行う。キーチェーンにローカルの自己署名証明書
  `NeoCSCP Local Code Signing` があればそれを使い、無ければ ad-hoc
  （`codesign -s -`）で署名する。どちらの場合も台帳に署名方法が記録される。
- **Apple の公証（notarization）は受けていない**。配布は未公証の配布である。
- したがって**初回起動時は Gatekeeper の許可が要る**。 Finder でアプリを
  右クリックし「開く」を選ぶ（または「システム設定 → プライバシーとセキュリティ」
  で許可する）。二度目以降は起動できる。

## リリースとバージョン形式

- バージョン文字列は **`V` + 年月日 + 英字 1 文字**（例: `V20261208A`）。
  その日の最初のリリースが `A`、同じ日に再リリースするたびに `B`、`C` と上がり、
  日付が変わると `A` に戻る。
- 配布は **GitHub Releases** から
  （<https://github.com/medamap/CommonSourceCodeProject/releases>）。
- `--release` を付けたビルドは、成果物フォルダを zip して
  `NeoCSCP/BuildBatch/{platform}_{yyyymmdd}.zip` を作り、その隣に zip の
  `NeoCSCP/BuildBatch/SHA256SUMS` を、リリースノートの下書きを作業フォルダの
  `NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/release/RELEASE-NOTE-DRAFT.md`
  に書く。

## Notes

This repository adds Android platform support to the upstream Common Source Code Project.

The original Android port was started by [Nochi](https://github.com/shikarunochi)
(Twitter [@shikarunochi](https://x.com/shikarunochi)).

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
bash NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
```
