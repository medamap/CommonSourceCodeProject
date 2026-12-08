# AI-assisted debugger 経路（phase 4）

AI debugger は read-only の public client である。VM pointer や host file を受け取らず、VM の状態取得は public inbox/outbox の `catalog.dump` だけを authoritative route とする。

```text
public inbox/outbox
  -> catalog.dump
  -> acquisition bundle (catalog.json, dump.bin, decoded-live.json, acquisition.json)
  -> cscp.debug.observation/v1
  -> cscp.debug.explanation/v1
```

`dump.*` は legacy `raw_only` のままであり、意味 descriptor を推測で割り当てない。`machine-catalog.*` と既存 outbox protocol v1 の意味論も変更しない。

## 状態読取と説明

取得 bundle は `tools/neocscp/decoder_replay/run_format_observation.sh` で `cscp.debug.observation/v1` にする。formatter は同一 snapshot descriptor、generation、catalog digest、request/device/target、range、valid ranges、raw SHA-256 を照合し、raw bytes と absolute host path を observation に含めない。

説明は次で生成する。

```sh
tools/neocscp/ai_debugger/run_explain.sh current-observation.json
tools/neocscp/ai_debugger/run_explain.sh after-observation.json before-observation.json
```

出力 `cscp.debug.explanation/v1` は decoded field の値と意味、before/after の変化、次観測候補を持つ。各 state/change は次まで逆追跡できる。

- public request ID と `catalog.dump`
- x1turbo、generation、canonical catalog digest
- device、target kind/key、resolved target、descriptor version
- field key と coordinates
- offset/logical length/valid ranges
- 元 `dump.bin` の SHA-256 と artifact-root-relative ref

次観測候補は `execute:false` の `catalog.dump` template であり、自動実行しない。同じ generation/catalog digest と `read_effect=none` を constraint として返す。

## 比較 gate

before/after 比較は両 observation が次を満たす場合だけ行う。

- schema が `cscp.debug.observation/v1`、status が `ok` または `partial`
- source command が `catalog.dump`、machine variant が x1turbo
- acquisition が ok、raw SHA-256 と安全な artifact ref がある
- device/target、generation、canonical catalog digest が同一
- lifecycle boundary (`reset` / `state_load`) がない

generation 不一致は reset/state-load または stale snapshot として拒否し、digest 不一致、target 不一致も非0終了で拒否する。reset/state-load 後は新しい baseline を取得する。bundle を直接比較する formatter も previous bundle の bytes/hash/catalog/decoded provenance を検証してから `changed_fields` を作る。

## 非公開・禁止境界

説明器は `permit_side_effects=true`、VM pointer、host path/file、sidecar path、raw bytes/Base64 を拒否する。出力 policy は常に read-only、`permit_side_effects:false`、`automatic_execution:false` である。

状態 write、自動実行、有効 breakpoint、命令 step、core debugger 移植はこの経路にない。従来の control command を説明器から呼ぶこともない。
