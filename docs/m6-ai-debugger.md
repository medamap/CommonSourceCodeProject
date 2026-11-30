# AI-assisted debugger 経路（TEM-0112）

デバッガの実行コアは制御面側に置く（M5 の決定）。AI クライアントはファイルスプール経由で制御面コマンドを送り、decode 済みの内部状態を [cscp.debug.observation/v1](m6-observation-format.md) で受け取る。本チケットで接続した経路は読み取りと変化の追跡で、書き込みや実行制御は従来の control.* の経路を使う。

## 経路

1. 列挙: `catalog.devices` で観測できるデバイスと対象（レジスタ／領域）の一覧とカタログ digest を得る。
2. 状態の読み取り: `catalog.dump`（device_key／target_kind／target_key、必要なら write_artifact=true）で [取得バンドル](m6-dump-replay.md)を得る。
3. 整形: バンドルを format_observation で v1 観測へ。意味ラベル・単位・倍率つきの値が relevant_fields に、読めなかったものは unknown_fields に理由つきで入る。
4. 変化の追跡: 同じ対象の前回バンドルを一緒に渡すと changed_fields に before／after が出る。セッション全体では観測を並べ、変化だけを集めた一覧（cscp.debug.session/v1 の changes）で追跡する。
5. 実行の前進: `control.step_frames` 等の従来経路で機械を進め、2〜4 を繰り返す。

世代の扱いは [接続の確定事項](m6-dump-replay.md)に従う（generation と catalog_digest の照合、リセットを跨ぐ比較はしない）。

## 実働証拠（smoke_debug シナリオ）

`tools/neocscp/smoke_boot/run_smoke_debug.sh` が毎回、実機シェルに対して次を行う（39チェック）:

- catalog の列挙（7デバイス、digest あり）
- Z80 の pc を読む → 30フレーム進める → もう一度読む: 値が動き、セッションの changes に before／after で記録される
- CRTC のレジスタ領域を読む: relevant_fields 18件
- IPL ページ領域（ipl.page0、256バイト）を読む: バイト列の sha が返信と一致
- 存在しないデバイスの dump はエラーで拒否される

成果物は evidence の debug-session.json（観測3件と changes の一覧）。

## 範囲外

- 状態の書き換え、ブレークポイント等の実行制御の拡張は本経路に含めない（読み取りと追跡が範囲）。
- ライブの常駐アプリへの接続は対象外で、経路は制御面（スプール）経由に一本化する。
