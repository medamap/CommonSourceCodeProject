# プラットフォームトップレベルメニューと表示フィルタ（TEM-0161）

boss 決定（2026-11-30）に基づく、メニューのプラットフォームトップレベル
`{platform}` と、その下の Display > Filter の実装記録。

## メニューの構造

- 生成テーブル（`mac_menu_data.cpp` の `kMenuNodes`）は不変。Mac 側の
  追加ノードは `mac_menu_nodes()` が末尾に足す（TEM-0155 の
  「Open Home Folder」と同じ流儀）。
- トップレベルの表示名はデータに埋め込まない。データは置き場として
  `{platform}` を持ち、`mac_menu_nodes()` が `mac_platform_menu_name()`
  で解決する。現行ビルドは "Mac"、OldMac 別実装（M15）は
  `NEO_OLDMAC_BUILD` で "OldMac" になる。
- 並び位置: バーの最後尾（Host の後ろ）。既存の並びは一切動かさない。
  プラットフォーム固有の設定は今後このトップレベルの下に集める。
- 階層: `{platform}` > Display > Filter > Bilinear / Nearest（ラジオ）。
  Draw Method（TEM-0158）は同じ Display の下に後から入る。

## 階層を開くための是正（mac_menu_view.cpp）

3階層目のポップアップが従来は開けなかった。`open_popup` が「開いている
全てのポップアップの子であること」を要求していたためで、既存の
Host > Screen > アイコンサイズ等も同じ理由で開けない状態だった。
コメント本来の意味（「開いているものの下に開く」＝最深の開いている
ポップアップの子であること）に是正した。単体確認に既存3階層の
回帰チェックを含む。

## Filter の意味と効き方

- 対象はエミュレータ画面（VM フレーム）をウインドウへ拡縮する時の
  サンプリングだけ。GUI 要素は等倍描画の原則どおり対象外。
- 要求値はシェル設定 `display_filter`（`mac_shell.ini` の `[mac]`、
  既定 `bilinear`）。`MacShell::set_display_filter` が
  `FilterSettings.sampling` へ反映し、画面層の交渉
  （`negotiate_mac_filters`）がバックエンド能力と突き合わせて実効値を
  決める。Bilinear 能力を持つのは Metal のみ（Metal はサンプラ状態が
  実際に作れた時だけ能力を申告する）。CoreGraphics と Direct では
  実効は Nearest になる。
- メニューの印は実効値に付く。Bilinear に対応しないバックエンドでは
  Bilinear の行がグレーアウトし、印は Nearest に付く。バックエンドの
  途中切替（TEM-0158）には状態問い合わせがその都度答えるので追随する。
- ラジオの振る舞い（印・選択しても閉じない）は TEM-0145 の仕様どおり、
  状態フックとアイテム種別フックでシェル側コマンドにも適用した。

## mailbox

- `param.get display_filter` / `param.set display_filter`
  （値 `bilinear` | `nearest`、永続化つき）。
- `param.get display_filter_effective`（読み取り専用、交渉後の実効値）。

## 検証の範囲

- 機械確認済み: メニュー木とバーの表示名、ポップアップ階層の開閉、
  既存3階層の回帰、設定の往復と検証、Metal での既定の実効値、
  mailbox の取得・設定、再起動後の永続化、Direct でのグレーアウトと
  実効 Nearest（`tools/neocscp/smoke_boot/run_filter_checks.sh`）。
- 実機確認に残るもの: 「Mac」トップレベルの見た目、拡大時の
  Bilinear／Nearest の見た目の違い。ヘッドレスの fixture では提示面の
  読み戻しが安定した全体像を持たないため、ピクセル証跡は配備後の
  boss 実機確認に委ねる（合格条件の指定どおり）。
