# 描画方式の選択（Mac > Display > Draw Method、TEM-0158）

boss 決定（2026-11-30）に基づく、描画バックエンドの選択メニューと
途中切替の実装記録。器（プラットフォームトップレベルと Display）は
TEM-0161 で用意した。

## メニュー

- 経路: Mac > Display > Draw Method。ラジオ6件:
  Auto / Metal / OpenGLES30 / OpenGLES20 / CoreGraphics / Direct。
- Auto の行は、Auto が選択されている間だけ動的ラベルで
  「Auto (Metal)」のように実際に動いているバックエンド名を括弧に
  示す。Auto 以外を選ぶと括弧は消えて「Auto」に戻る。
- 印は実際に描画中のバックエンドに付く（Auto 選択中は Auto の行）。
  保存したバックエンドが起動環境で使えずフォールバックした場合は、
  印も実際に動いている方へ付く。
- 選択できないものは隠さずグレーアウトする。判定は候補の probe
  （組み込み・実行時 API・表面対応）で行い、Mac ビルドでは
  OpenGLES30／OpenGLES20 が常に対象外になる。Direct は常時選択可。

## 途中切替と保存

- 切替は描画スイッチ（MacRenderSwitch の switch_to／switch_auto）を
  通す。エミュレーションは再起動せず継続する。
- 選択はシェル設定の `render_backend` に保存され、次回起動でも
  使われる。要求自体はフォールバックしても保持される。
- mailbox: `param.get`/`param.set draw_method`（auto | metal |
  coregraphics | direct、永続化つき）と、読み取り専用の
  `param.get draw_method_effective`（実際に動いているバックエンド）。
  既存の render_backend／render_backend_requested も従来どおり。

## 検証の範囲

- 機械確認済み: メニュー木と行の表示・動的ラベル・グレーアウト、
  Metal → CoreGraphics → Direct → Metal → Auto の途中切替と画面の
  継続、OpenGLES30 の切替拒否、mailbox の取得・設定、設定保存と
  再起動後の同バックエンド起動
  （`tools/neocscp/smoke_boot/run_draw_checks.sh`）。
- 実機確認に残るもの: メニューの見た目と切替時の画面の見え方。
