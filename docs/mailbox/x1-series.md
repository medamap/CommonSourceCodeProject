# Mailbox ガイド: X1 シリーズ

対象機種: **x1 / x1turbo / x1turboz / x1twin**

共通のプロトコル（起動方法、エンベロープ、コマンドカタログ）は
[Mailbox アクセスガイド](README.md) を先に読むこと。
このページは X1 シリーズ固有の情報だけを置く。

X1 シリーズは mailbox の検証が最も進んでいる機種群で、
キー入力の実キー配信まで実機で確認済みである。

## 起動

各機種のビルド済みバイナリを `--mailbox-dir` で起動する（共通手順と同じ）。
ホームフォルダには機種ごとの ROM を配置する。配置先とフォルダ構成は
[ホームフォルダの仕様](../m6-home-folder.md) を参照。

## キー入力（control.key）

- payload の `virtual_key` には Windows 由来のキー名（`VK_A`、`VK_RETURN` など）を書く。
- 返信では、解決されたキーが `Keyboard.Legacy.VK_A` の形で返り、
  `legacy_vk` に数値コード（`VK_A` なら 65）が入る。
- `input_path` が `osd_input/input_router` であれば、キーコード抽象化レイヤを
  通って VM に届いたことを示す。

実測済みの往復（x1、A キーのタップ）:

```json
→ {"request_id":"key-1","command":"control.key","payload":"{\"request_id\": \"key-1\", \"action\": \"tap\", \"virtual_key\": \"VK_A\"}"}
← {"request_id":"key-1","command":"control.key","sequence":1,"frame_index":1,"is_reply":true,"status":"ok","payload":"{\"status\":\"ok\",\"action\":\"tap\",\"virtual_key\":\"Keyboard.Legacy.VK_A\",\"legacy_vk\":65,\"input_path\":\"osd_input/input_router\",\"error\":null}"}
```

`action` は `tap` のほか `down` / `up` / `press` / `release` / `hold` が使える。

## メディア

- フロッピーは `kind: "floppy"` で、`drive` / `slot` と `path` を指定して
  `media.insert` する。挿入後は `media.state` で状態を確認する。
- テープは `kind: "tape"` で同様に扱う。
- 取り出すときは `media.eject`。

## スクリーンショット

`observe.screenshot` を送ると、`outbox/artifacts/` に
`scr_<番号>_<倍率>_frame.png` のようなファイルが追加される。
番号が一番大きいものが最新の画面である。

## 自律制御の進め方（X1 の例）

1. 起動直後は `observe.screenshot` で初期画面（ROM の有無や案内表示）を確認する。
2. メディアが必要なら `media.insert` → `media.state` で挿入を確認する。
3. キー操作は `control.key` で 1 操作ずつ送り、返信の `error` が `null` であることと、
   次のスクリーンショットで画面が変わったことを確認してから次へ進む。
4. 詰まったら `observe.memory` と `device.dump` で状態を取り直す。
