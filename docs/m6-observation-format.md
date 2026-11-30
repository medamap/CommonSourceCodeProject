# AI 向け観測形式 cscp.debug.observation/v1（TEM-0111）

decoder の出力を、AI が読んで判断に使える形へ整形する。設計は [TEM-0102 decoder 接続設計](m6-decoder-connection-design.md) の段階3。整形は decode の後段の別レイヤー（`tools/neocscp/decoder_replay/format_observation.cpp`、実行は `run_format_observation.sh <バンドル> [前のバンドル]`）で行い、原文（[取得バンドル](m6-dump-replay.md)の .bin、descriptor、DecodedDump JSON）は捨てずに併置する。整形器は再 decode をしない。

## 形式

| 項目 | 内容 |
| --- | --- |
| format | 固定で `cscp.debug.observation/v1` |
| request_id / generation / catalog_digest | 取得時の識別子。digest は同時点のカタログと突合できる |
| frame_index / sequence | 制御面の応答封筒の値。バンドルに記録が無い場合は null にし、warnings に `frame_sequence_not_recorded` を出す |
| target | device_key、device_type、device_meaning、target_kind、target_key、target_meaning。同時点の descriptor 由来 |
| provider_status | 取得側の成否。バンドルに記録が無い場合は `ok` と推定し `inferred: true` を明示する |
| decode_status | decode 側の成否（code、partial、truncated）。provider_status とは分けて保持する |
| bytes | sha256、byte_count、valid_byte_count、valid_ranges。dump.bin と sha が合わない場合は warnings に `bytes_sha_mismatch` |
| relevant_fields | 有効な field を意味ラベル付きで: coords、key、meaning、unit、raw、value（倍率つきは scaled）、formatted、enum_meaning（列挙がある場合） |
| changed_fields | 前のバンドル（同じ対象）を渡した場合に、raw が動いた field を before／after で |
| unknown_fields | AI が推測してはいけない field と理由: `invalid`（読めなかった）、`not_in_descriptor`（申告に無い）、`unlisted_enum_value`（列挙に無い値） |
| warnings | `decode_partial`、`decode_truncated`、`frame_sequence_not_recorded`、`bytes_sha_mismatch`、`generation_changed_since_previous` |

分類はタイプ毎のハードコードなしで、descriptor の fields（meaning、unit、enumeration）と突合して行う。

## 実例（smoke_format シナリオの実測）

Z80 の pc を30フレーム前後で2回 dump し、後者を前者と比べて整形した結果（抜粋）:

```json
{
  "format": "cscp.debug.observation/v1",
  "request_id": "fmt-pc-b",
  "generation": 1,
  "frame_index": 37,
  "sequence": 3,
  "target": {"device_key": "z80_0", "device_type": "chip.z80",
             "target_kind": "register", "target_key": "pc",
             "target_meaning": "Executed instruction program counter (prevpc)"},
  "provider_status": {"code": "ok", "inferred": false},
  "decode_status": {"code": "ok", "partial": false, "truncated": false},
  "relevant_fields": [
    {"coords": [], "key": "value",
     "meaning": "Executed instruction program counter (prevpc)",
     "raw": 3885, "value": 3885, "formatted": "0x0f2d"}
  ],
  "changed_fields": [
    {"coords": [], "key": "value",
     "meaning": "Executed instruction program counter (prevpc)",
     "before": {"raw": 3883, "formatted": "0x0f2b"},
     "after": {"raw": 3885, "formatted": "0x0f2d"}}
  ],
  "unknown_fields": [],
  "warnings": []
}
```

CRTC のレジスタ領域では relevant_fields が18件（R0〜R17 の各値に意味ラベル）になる。分類の負側（invalid な field、申告に無い field、truncated の warning）は合成バンドルで検証している（run_smoke_format.sh が毎回確認する）。
