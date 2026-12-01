# neocscp_home_assets.py — ホーム資産の自動取得・生成

NeoCSCP のホームフォルダに不足しているファイルを、合法的に入手できる
互換ROM/フォントと自動生成で補うツール（TEM-0172）。

## 使い方

```
python3 neocscp_home_assets.py --target-dir <ホームフォルダ>
python3 neocscp_home_assets.py --target-dir <ホームフォルダ> --check
```

- `--target-dir` はホームフォルダ（`CommonSourceCodeProject/` と
  `DISK/` を含む場所）。無ければフォルダごと作る。
- **既にあるファイル（サイズ > 0）は絶対に上書きしない。** その項目の
  ダウンロード・展開・生成は丸ごとスキップされる。
- 終了コード: 全て揃えば 0、不足や失敗が残れば 1。`--check` は
  ダウンロードせず、サイズ表と照合した結果だけを出す。

必要なもの: Python 3、Pillow、fontTools（フォント生成時のみ）。

## 何がどこへ入るか

`<ホーム>/CommonSourceCodeProject/`（エミュレータ本体が読む場所）:

| ファイル | 中身 | 入手方法 |
|---|---|---|
| IPLROM.X1 | 互換IPL (2042バイト) | meister68k X1_compatible_rom の最新 release |
| IPLROM.X1T | 同上 | 同じ `X1_compatible_rom.bin` を両名で配置（note の手順どおり） |
| FNT0808.X1 | 互換 8x8 フォント (2048バイト) | meister68k X1_compatible_font の最新 release（美咲フォント由来） |
| CGROM.X1 | FNT0808.X1 と同内容 | 実物同士がバイト一致であることを実測して同内容で配置 |
| FNT0816.X1 | 8x16 ANK フォント (4096バイト) | DotGothic16 から生成 |
| FNT1616.X1 | 16x16 漢字フォント (306176バイト) | DotGothic16 から生成 |
| PCG0808.X1 | 全ゼロ (6144バイト) | 実物が全ゼロであることを実測。CSCP コアは読まない（他ツール互換用） |

`<ホーム>/DISK/`:

| ファイル | 中身 | 入手方法 |
|---|---|---|
| SWXCV110.d88 | 筑紫版 S-OS SWORD（高速版） | THE SENTINEL `SWXCV110.zip` |
| LosAngeles.d88 | L-os Angeles | THE SENTINEL `LosAngeles.zip` |
| ldsys.d88 | LSX-Dodgers（CP/M80 互換OS） | GitHub tablacus/LSX-Dodgers の最新 release |

ディスクの追加はスクリプト冒頭の `DISKS` 表に1行足すだけ。
X1用 CP/M 単体のディスクイメージの正規配布は THE SENTINEL に無いため、
CP/M 分は CP/M 互換OS の LSX-Dodgers で充てている。

## フォント形式（コア src/vm/x1/display.cpp が正本）

- FNT0808.X1: 256字 × 8バイト（8x8、行ごとに1バイト、MSB が左端）。
- FNT0816.X1: 256字 × 16バイト（8x16）。並びはコード 0x00–0xFF。
  0x7F と 0xE0–0xFF はコアが読み込み後に内蔵字形で上書きする。
- FNT1616.X1: `DISPLAY::jis2knj` の並び = Shift_JIS
  0x8140–0x84BF / 0x8890–0x9FFF / 0xE040–0xEAAF の順に各32バイト。
  1字は16行×左右2バイトの**行インターリーブ**（偶数バイト=左半分の行、
  奇数バイト=右半分。コアが読み込み時にデインターリーブする）。
  cp932 で復号できないコードと、フォントに無い字形はゼログリフ。

## DotGothic16 のラスタライズ

DotGothic16（Google Fonts、SIL Open Font License 1.1）は 16px で
描く前提のドットフォントで、字形グリッドは OS/2 typo metrics の箱
（1000単位em の y ∈ [−120, 880] = 16ドット）にある。ネイティブの
16px で描画し、hhea の箱（24px）から typo 箱の16行を切り出す
（開始行は実測で確定: 全高字形の字形が 4 行目から 16 行に収まる）。
箱の最終行の1行下に落ちるインク（アンダースコア等、輪郭が typo 箱の
下端に接する字形）は最終行へ畳み込む。

## ライセンス

- 互換ROM/互換フォント: 各配布元のライセンスに従う（meister68k）。
  互換フォントの字形は美咲フォント（門真なむ氏）由来で、その
  ライセンスは同梱の LICENSE のとおり。
- DotGothic16: SIL Open Font License 1.1。
- S-OS SWORD / L-os Angeles / LSX-Dodgers: 各配布元の条件に従う。
- このスクリプト自体はプロジェクトのライセンスに従う。
