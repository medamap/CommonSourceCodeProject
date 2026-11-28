# TEM-0103 スモークテストランナー基盤

M5 の公開制御面（`inbox.jsonl` / `outbox.jsonl` と、返信が参照する公開成果物）だけを使う
スモークテストの実行基盤です。コアコード（`src/*.cpp|h`、`src/vm/**`）と `.rc` には触れません。

## 構成

| ファイル | 役割 |
| --- | --- |
| `protocol.py` | 公開プロトコルの envelope と file spool クライアント。要求の追記、outbox のバイト位置追尾、返信の相関と監査 |
| `scenario.py` | シナリオ文書の読込みと検証、ステップモデル |
| `checks.py` | ステップの期待値判定（返信フィールド、成果物ハッシュ、メモリ内容、矩形比較） |
| `runner.py` | シナリオ実行、証拠収集、判定の集約 |
| `evidence.py` | イベントログ、manifest、SHA-256、結果文書 |
| `png.py` | PNG の最小デコーダと矩形比較 |
| `cli.py` | コマンドライン入口 |
| `tests/` | 単体試験とダミー制御面 peer（検証用 regulated double） |

## 実行

```sh
python -m tools.smoke_runner.cli run \
  --profile MewMew/Staging/TEM-0103/scenario/profile-x1turbo-dummy.json \
  --scenario MewMew/Staging/TEM-0103/scenario/scenario-x1turbo-dummy.json \
  --out MewMew/Staging/TEM-0103/evidence/worker/smoke-x1turbo-dummy

python -m tools.smoke_runner.cli verify --run <run-directory>
```

## 規約

- 要求は完全な JSON 行 1 行として inbox に追記し、返信は `request_id` と `command` で相関させる。
- 返信は `is_reply=true`、正の `sequence`、非減少の `frame_index` を満たす。違反はイベントログに記録する。
- 応答待ちの要求は再送しない。タイムアウトは試行を閉じ、`fail`（初期 ping の無応答は `blocked`）として扱う。
- 証拠は実行ディレクトリ配下に集める。`events.jsonl`、`result.json`、`manifest.json`、`manifest.sha256`、
  `profile.json`、`reference/`、アーム毎の `inbox.jsonl` / `outbox.jsonl` / `artifacts/`。
- 起動プロファイルが未確定で公開経路へ到達できない場合は `blocked` として、無言で `pass` にしない。
