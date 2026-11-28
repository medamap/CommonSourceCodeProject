# TEM-0100 スモークテスト設計

## 1. 対象と成立条件

対象は M5 が実 VM を検証した Mac/Metal の `x1turbo`。C級設計の成果物は観測契約、合否、証拠形式である。M5 TEM-0035 の受理済み統合証拠を契約確認に使う。M6 のスモークシナリオを実行するには、監査者が固定した x1turbo 用起動プロファイルと公開 inbox/outbox を提供する起動経路が要る。起動バイナリ、設定、ROM、ゲスト媒体、比較画像、比較矩形はプロファイルで版と SHA-256 を固定する。ランナーの起動操作は指定のホスト起動コマンドのみ。起動後の刺激・観測は M5 の公開コマンドと、その返信が参照する公開成果物に限る。

プロファイル案は同じ読み取り専用媒体で起動するスモーク用ゲスト。ゲストは初期化と入力受付準備が済んだ時点で静止した READY マーカーを描く。アプリが A の押下と解放を順に受けた場合にだけ、別領域を IDLE から ACK に変え、その状態を保持する。READY はその間も表示する。ゲストは READY を描く前に、予約した Z80 バス領域 0x8000～0x803F に 0x00～0x3F を昇順に書き、試行終了までそのマッピングと内容を維持する。描画には点滅、時計、乱数を入れない。READY と入力状態は 0.25 倍で識別できる大きさとし、縮小後のマーカーがそれぞれ比較矩形内で一意に判別できることを基準承認時に確認する。媒体、起動方法と実画面の基準は監査者確定事項とする。TEM-0035 の既存 IPL フレームは PNG 形式の検証に使える。

## 2. 公開インターフェースと時間境界

- M5 Mac file spool の `inbox.jsonl` と `outbox.jsonl` をアームごとに新設する。単一クライアントが UTF-8/LF の完全な JSON 行を追記する。既存 spool の再利用、切り詰め、並列投入を避ける。クライアントは outbox をバイト位置で追尾し、LF 到達まで末尾の部分行を保持する。各要求は処理済み返信を確認してから次を送る。
- 要求の外側は `{"request_id":"keyed-input-tap-001","command":"control.key","sequence":0,"frame_index":0,"generation":1,"is_reply":false,"status":"ok","status_detail":"","payload":"action=tap key=VK_A hold_frames=2"}` 形式。`generation` の 1 は例で、実行時は直近の `cp.ping` から得る。初回 ping は 0。 `payload` は文字列で、返信ではその内容を JSON として二段階で読む。
- 返信は `is_reply=true`、一意の `request_id`、同じ `command`、正の `sequence` と非減少の `frame_index` で相関する。返信列の `sequence` は厳密増加とし、欠番を許す。観測・操作の内側でも request_id と command を照合する。成功時は両層の status が ok。観測失敗の内側 status は error と構造化された error、外側 status は invalid_argument などのコードになるので両方を記録する。M5 の bridge では外側 `generation=0` があり得る。メモリ応答の内側 `generation` は要求時の `cp.ping` で得た世代と照合する。画像に同等の世代フィールドを要求せず、画像取得区間を同じ世代の ping で挟む。リセット直後は旧世代で要求を続けず、世代 0 の ping で再取得する。
- 初回 ping は起動指示から 30 秒以内、各返信は要求から 5 秒以内、コマンドごとの公開成果物は返信から 5 秒以内を設計上の上限とする。起動完了探索はリセット返信から 30 秒か 1,800 フレームの先着まで。単調時計を使い、フレーム選別は outbox の値を使う。これらは初期設計値であり、実機較正で改定が必要ならプロファイルの新しい版を監査者が承認する。
- 応答待ちの入力・リセットは再送しない。タイムアウト、世代の予期しない変化、重複相関、書き込みエラーは当該試行を閉じ、再試行は別 run ID にする。ステップ中の VM、デバッガ、ホストの内部状態は参照しない。
- M5 の実証では file spool と観測・操作ハンドラを起動側で接続した。起動経路は `cp.ping`、`cp.capabilities`、`control.reset`、`control.key`、`observe.memory`、`observe.screenshot` の実到達性と成果物出力先を提供する。未接続は前提不足として記録する。

## 3. 観測と合否

`control`（無入力）と `keyed`（A 入力）の二つの独立したコールド起動で、各アームに同一プロファイルを適用する。起動→メモリ→入力比較→画面判定の順で進める。起動中の画像は READY の探索、入力時の画像は IDLE/ACK の判定、画面観測は READY 画面の回帰判定に使う。

| 観測 | 手順と合格条件 | 失敗時の切り分けと証拠 |
| --- | --- | --- |
| 起動 | ホスト起動後、`cp.ping` の `pong=true`、`transport=file_spool`、非零世代を確認する。`cp.capabilities` に必要コマンドがあることを確認し、`control.reset` に `kind=hard` を渡す。返信の `reset_kind=hard`、正の `reset_count`、旧 ping より増えた `memory_generation` を確認し、次の ping の世代が一致することを確認する。同じ世代で少なくとも二つの異なる ping フレームを観測し、リセット以降の 0.25 倍画像を約 30 フレームごとに取得する。連続する二つの画像で READY と IDLE の矩形が基準と一致し、後者の `frame_sequence` が増加した時点を起動完了とする。 | ping 無応答は起動・輸送経路、reset 拒否は操作の到達性、時刻だけ進んで READY 不一致は ROM・媒体・ゲスト初期化または画面比較へ切り分ける。PNG 未生成は画面観測の経路として先に確認する。ping/capabilities/reset の JSONL と READY 探索の全 PNG/sidecar、フレーム番号と判定値を保存。 |
| メモリ状態 | READY 検出後、ping で世代と現在フレームを記録し、`observe.memory` へ `device=z80_0 target=memory.bus kind=region offset=32768 length=64 write_artifact=true inline=false artifact=<stem>` を送る。両アームで `source=semantic_declaration`、`semantic_declared=true`、`fallback_used=false`、解決名 `z80_0.memory.bus`、世代一致、offset=32768、論理長・実長=64、`valid_ranges=[{"offset":0,"length":64}]` を要求。期待値は 0x00～0x3F 昇順の 64 バイトで、全バイト一致と SHA-256 `fdeab9acf3710362bd2658cdc9a29e8f9c757fcf9811603a8c447cd1d9151108` を要求する。M5 の既存 IPL 署名は契約の再検証に使う。IPL 領域はゲスト起動後にバンクが切り替わり得るため、このシナリオの判定にはゲスト予約領域を使う。 | stale は世代管理、raw fallback や短い読出しは宣言・範囲の契約、正しい長さでパターン不一致ならゲストの初期化・バンク・番地を調べる。返信、64 バイトの生 `.bin` と `.json` sidecar、最初の不一致オフセットと実測・期待ハッシュを保存。 |
| キー入力 | 各アームで READY/IDLE が一致した 0.25 倍画像を入力直前の基準とする。keyed のみ `control.key` で `action=tap key=VK_A hold_frames=2` を送る。対応返信の `action=tap`、`legacy_vk=65`、`hold_frames=2`、`key_pressed=true` を確認する。keyed の起点はキー返信フレーム、control の起点は入力前画像返信フレーム。両アームとも最初の評価画像は起点 +3 以降の実際に新しいフレームから取り、約 10 フレーム間隔で取得する。keyed の ACK 検出は起点 +120 以内、両アームの全判定は起点から単調時計 5 秒以内とする。keyed は READY を保ち、異なる二つの連続フレームで ACK が一致すること。control は起点 +120 以降の終了確認を含む全画像で IDLE を保ち、異なるフレームの比較に2回以上成功すること。5 秒以内に所定フレームに到達しなければ失敗とする。ping で両区間の世代を確認する。 | 返信失敗は引数・操作経路、ACK 不在は入力経路またはゲスト受付、無入力での ACK はゲスト・基準・試行汚染、評価フレーム不足はフレーム供給に切り分ける。キー返信、両アームの前後 PNG/sidecar、各比較矩形の差分とタイムスタンプを保存。 |
| 0.25 倍画面 | 両アームの起動完了を決めた後者のフレームを基準 READY/IDLE 画面と比較する。要求は `observe.screenshot` に `scale=0.25 write_artifact=true inline=false artifact=<stem>`。返信 `scale="0.25"`、`format=png`、640×400 の原画像情報と 160×100 の PNG を確認する。PNG のシグネチャ、チャンク CRC、終端と RGBA8 デコードを検証。READY/IDLE/ACK の各比較には承認済み画像をデコードした同じ矩形の RGBA 値を使う。画面回帰判定には承認済み静止画全域を使う。同座標の各チャンネル差の許容は 0、異なるピクセルの許容個数も 0。矩形座標は縮小後の左上原点で `[x,y,width,height]`、矩形全体が画像内に収まること。 | 形式・ハッシュ異常は出力・保存、寸法違いはプロファイルや縮小設定、デコード成功でピクセル差があれば描画・ゲスト場面と比較基準の差を切り分ける。PNG/sidecar、比較基準の SHA-256、矩形と差分ピクセル数・最大チャンネル差を保存。0.5/1.0 は追加調査で別名保存できる。 |

PNG の `frame_sequence` は画像の系列、外側の `frame_index` はコマンド処理時点である。画像のフレーム系列をコマンドフレームと直接比較しない。入力後は起点 +3 以降の ping を確認後に画像要求し、入力前画像より新しい系列を確認する。M5 のキャプチャは直近の公開フレームを参照する。調査で古いキャプチャが続く場合は、処理フレームと画像系列の両方を残して輸送・描画を分ける。

判定は、四項目と証拠検証がすべて成功したときに `pass`。準備済み環境で期待値や期限を満たさない場合は `fail`。承認済みプロファイルや公開起動経路が欠ける場合は `blocked`。先行項目の失敗で後続観測を行えない場合、該当項目を `not_run` とし最初の失敗を保持する。

## 4. 証拠パッケージ

保存先はチェックアウト内 `MewMew/Staging/TEM-0100/evidence/x1turbo/<run-id>/`。実装後の検証では検証対象チケットの staging に同じ相対構造を適用できる。run ID は UTC `YYYYMMDDTHHMMSSZ-<8桁小文字16進数>` で、新規作成したディレクトリのみ使用する。各アームは `control/` と `keyed/` に分け、その中に `inbox.jsonl`、`outbox.jsonl`、`artifacts/` を置く。証拠の要求 ID と、M5 に渡す stem は同じ `<arm>-<phase>-<operation>-<nnn>`。連番は 001 からアーム内で要求ごとに増やす（3桁が最小幅）。operation は `ping`、`capabilities`、`reset`、`memory`、`shot`、`tap`、phase は `boot`、`memory`、`input`、`screen`。起動完了の PNG は画面観測にも使い、別コピーの代わりに同一パスを参照する。

- `artifacts/<stem>.bin` と `artifacts/<stem>.json` はメモリ。画像は `artifacts/<stem>.png` と `artifacts/<stem>.json`。stdout の要約だけで代替せず、M5 が出した生 bytes と返信・sidecar を保存する。M5 の `data_ref.path` は単一 basename とし、実行時の設定済み artifact 出力先と突き合わせる。sidecar の実行時絶対パスは原文に残し、移設後は `data_ref.path` と manifest の相対パスで追跡する。親参照、symlink、出力先逸脱は拒否する。
- run 直下に `profile.json`（入力資材・基準の相対パス・SHA-256、版、媒体・設定・起動引数、期待メモリ署名、バス領域と画像矩形）、`reference/`（承認済み比較 PNG のコピー）、`events.jsonl`（要求送信・返信受信・取得・判定時刻の UTC と monotonic 経過 ms、アーム、要求 ID、sequence、frame_index、区分）、`result.json`（四項目の判定、理由コード、実測値、証拠の相対パス、比較値、終了判定）を保存する。JSON/JSONL は UTF-8、改行は LF、JSONL は 1 行 1 オブジェクト。
- `manifest.json` は `schema_version: 1`、`run_id`、`machine: "x1turbo"`、`files`（run 相対 POSIX パスでソートした `path`、`byte_count`、`sha256` の配列）を持つ。spool を閉じてから全ファイルを列挙し、UTF-8 への再変換・改行変換・PNG 再保存をせず、保存された生 bytes を SHA-256（64桁小文字16進数）で計算する。`manifest.json` と `manifest.sha256` は自己参照を避けて配列の対象外とし、`manifest.sha256` に manifest の SHA-256 とファイル名を `<hash>  manifest.json` + LF で記録する。観測成果物は返信、`data_ref`、sidecar、manifest のハッシュと長さが同じことを独立に検証する。PNG のハッシュは保全用、デコード画素は画面合否用である。
- 失敗・中断でも取得済みのファイルに同じ規則を適用し、未取得の証拠と理由を `result.json` に記録する。部分行を証拠 spool から消さず、観測判定には使わない。稼働中の共有ファイルの整形や上書きは行わない。

## 5. 監査で締める項目

1. x1turbo の起動プロファイル（起動コマンド、接続済み公開 spool、成果物の書き出し設定）。M5 の既存統合ではハーネスが接続を提供した。M6 の標準入口は資料照合のみでは確定できない。
2. ゲスト媒体の選定と固定、A の押下・解放を区別する READY/IDLE/ACK、画面基準と矩形、0x8000 の予約・マッピング確認。運用開始前に監査者がプロファイルを承認する。A に反応する既存の適格な x1turbo 用ゲストがある場合も同じ基準を適用する。
3. 30 秒／1,800 フレーム、入力 +120 フレームの初期予算と静止画の完全一致を、承認プロファイルの反復試行で較正する。候補で再現性が出ない場合は証拠を監査者に上げ、同じ x1turbo プロファイルの修正を判断してもらう。現時点で別機種を必要とする根拠はない。

## 6. 契約の根拠

- `MewMew/Instructions/m6-design-smoke.md` と `MewMew/Instructions/m5-cp-{base,observe,control}.md`
- `MewMew/Reports/TEM-0035/final-audit-MUSE.md` と `MewMew/Staging/TEM-0035/reproduce/artifacts/` の公開 spool、PNG、メモリファイル、sidecar
- `NeoCSCP/platform/mac/mac_cp_base.cpp`、`mac_cp_observe.cpp`、`mac_cp_control.cpp`、`mac_shell.cpp` の公開コマンド形成・接続箇所
