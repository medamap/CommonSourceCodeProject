# Mailbox アクセスガイド

NeoCSCP のアプリを外部から観測・操作するための公式経路が **mailbox** である。
ファイル経由のコマンド／返信プロトコルで、人間のテスターと同じく、AI クライアントが
「画面を見て、操作して、結果を確認する」自律制御を行うために設計されている。

現時点で実装済みの外部制御経路は mailbox のみである（gRPC サーバは設計段階で未実装）。
AI デバッガ向けの読み取り専用経路については [AI-assisted debugger 経路](../m6-ai-debugger.md) も参照。

## 機種別ページ

- [X1 シリーズ（x1 / x1turbo / x1turboz / x1twin）](x1-series.md)

機種が増えたら、このページに機種別ページへのリンクを足していく。

## 起動方法

ビルド済みのアプリ本体（バンドル内の実行バイナリ）を、引数 `--mailbox-dir` で起動する。

```sh
<machine>.app/Contents/MacOS/<machine>-real --mailbox-dir <mailbox-dir>
```

起動すると `<mailbox-dir>` の下に次の構成ができる。

```text
<mailbox-dir>/
  inbox/commands.jsonl     クライアント → アプリ（コマンドを追記する）
  outbox/replies.jsonl     アプリ → クライアント（返信が追記される）
  outbox/artifacts/        スクリーンショット等の成果物
```

ホームフォルダ（ROM やメディアの置き場）の決まりは
[ホームフォルダの仕様](../m6-home-folder.md) を参照。

## プロトコル

やり取りは **1 行 1 JSON オブジェクト（JSONL）** で行う。

- クライアントは、コマンドを `inbox/commands.jsonl` に 1 行追記する。
- アプリはフレーム境界でコマンドを処理し、返信を `outbox/replies.jsonl` に 1 行追記する。
  即時応答ではない。到着順に処理される。
- 返信は `request_id` でコマンドと相関する。クライアントは自分が付けた
  `request_id` を持つ `is_reply: true` の行を探して結果を読む。

### エンベロープ（外側の JSON）

| フィールド | 意味 |
|---|---|
| `request_id` | 相関 ID。クライアントが一意に付ける |
| `command` | コマンド名（例: `control.key`） |
| `payload` | コマンド固有のパラメータを入れた **JSON 文字列**（オブジェクトそのものではない） |
| `sequence` | アプリ側の通し番号（返信で付く） |
| `frame_index` | 処理されたフレーム番号（返信で付く） |
| `virtual_time_us` | 起動からのエミュレーション時間（返信で付く） |
| `is_reply` | 返信なら `true` |
| `status` | `"ok"` またはエラー状態 |
| `status_detail` | 補足メッセージ |

`payload` の中身も JSON で、多くのコマンドでは
`protocol_version`、`request_id`、`status`、`error`（成功時は `null`）を含む返信が返る。
**成否は外側の `status` と、payload 内の `error` の両方を見て判定すること。**

### 実例（実測済み）

コマンド行（`control.key` で A キーをタップ）:

```json
{"request_id":"key-1","command":"control.key","payload":"{\"request_id\": \"key-1\", \"action\": \"tap\", \"virtual_key\": \"VK_A\"}"}
```

返信行（抜粋）:

```json
{"request_id":"key-1","command":"control.key","sequence":1,"frame_index":1,"is_reply":true,"status":"ok","payload":"{\"protocol_version\":1,\"command\":\"control.key\",\"request_id\":\"key-1\",\"status\":\"ok\",\"action\":\"tap\",\"virtual_key\":\"Keyboard.Legacy.VK_A\",\"legacy_vk\":65,\"input_path\":\"osd_input/input_router\",\"error\":null}"}
```

## AI 自律制御の基本ループ

1. **観測する**: `observe.screenshot` で画面を取り、`observe.targets` /
   `observe.memory` で状態を読む。
2. **判断する**: 返信の `status` と payload 内 `error` が成功を示しているか確認する。
   スクリーンショットは `outbox/artifacts/` に `scr_<番号>_...` の形で増えていくので、
   **常に最新の番号のファイル**を現在の画面として扱う。
3. **操作する**: `control.*`（入力・リセット）、`media.*`（メディアの出し入れ）、
   `menu.invoke`（メニュー実行）を送る。
4. **検証する**: もう一度観測し、意図した状態になったかを確認してから次へ進む。

注意:

- `control.wait_vblank` のような遅延返信（deferred reply）のコマンドは、
  返信が後のフレームで届く。通常の返信と同じく `request_id` で突合する。
- 起動直後には `mailbox.alert_gate` の通知行が outbox に書かれることがある。
  これはコマンドへの返信ではないので、自分の `request_id` と一致しない行は読み飛ばす。

## コマンドカタログ（系統別）

実装（`NeoCSCP/platform/mac/mac_cp_*.cpp`）に存在するコマンドの一覧。

### observe（観測）

| コマンド | 内容 |
|---|---|
| `observe.list` | 観測可能な対象の一覧 |
| `observe.targets` | 観測対象（デバイス／領域）の解決 |
| `observe.memory` | メモリ読み取り（payload に `target` / `length` 等） |
| `observe.screenshot` | 現在の画面を artifacts に保存 |

`observe.error` は未対応の観測topicに対するエラー応答topicであり、送信するコマンドではない。
このほか、タップ操作の音フィードバック等の観測イベントが返信に含まれることがある。

### control（操作）

| コマンド | 内容 |
|---|---|
| `control.key` | キー入力。payload: `action`（`tap` / `down` / `up` / `press` / `release` / `hold`）、`virtual_key`（例: `VK_A`） |
| `control.key_send` | キー列の送信 |
| `control.mouse` | マウス操作（payload に `dx` / `dy` 等） |
| `control.joystick` | ジョイスティック入力 |
| `control.reset` | リセット |
| `control.wait_vblank` | VBlank 同期待ち（遅延返信） |

`control.error` は未対応の操作topicに対するエラー応答topicであり、送信するコマンドではない。

### media（メディア）

payload の主なキー: `kind`（`floppy` / `tape` / `cart` / `quickdisk` / `harddisk` / `cdrom`）、
`drive` / `slot` / `index`、`path`。

| コマンド | 内容 |
|---|---|
| `media.list` / `media.slots` | スロット構成の照会 |
| `media.state` / `media.status` / `media.query` | 挿入状態の照会 |
| `media.insert` / `media.mount` / `media.open` | メディアを入れる |
| `media.eject` / `media.unmount` / `media.close` | メディアを出す |
| `media.recent` | 最近使ったメディア |
| `media.menu` / `media.open_menu` | メディア関連メニューの取得・表示 |

### menu（メニュー）

| コマンド | 内容 |
|---|---|
| `menu.query` | 機種ごとのメニュー構成の照会 |
| `menu.invoke` | メニュー項目の実行（対象は旧来のコマンド名で指定する） |

### device / catalog（デバイス情報）

| コマンド | 内容 |
|---|---|
| `device.catalog` | デバイスカタログの照会 |
| `device.describe` | デバイスの説明情報 |
| `device.dump` | デバイス状態のダンプ |

読み取り専用の AI デバッガ経路では `catalog.dump` が正式な状態取得経路になる
（詳細は [AI-assisted debugger 経路](../m6-ai-debugger.md)）。
