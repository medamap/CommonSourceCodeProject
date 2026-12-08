# AI 向け観測形式 cscp.debug.observation/v1

decoder の出力を、AI が読んで判断に使える形へ整形する。整形は decode の後段の別レイヤー（`tools/neocscp/decoder_replay/format_observation.cpp`、実行は `run_format_observation.sh <バンドル> [前のバンドル]`）で行い、原文（[取得バンドル](m6-dump-replay.md)の `.bin`、DEVICE descriptor、DecodedDump JSON）は捨てずに併置する。authoritative acquisition は `catalog.dump` であり、DEVICE 型による分岐は行わず、同じ catalog snapshot の descriptor metadata を使う。

既存 outbox の `protocol_version:1` は変更しない。public client が bundle を受け取った後に observation へ正規化するため、VM pointer、raw bytes、ホスト絶対 path は AI-facing JSON に含まれない。

## 形式

| 項目 | 内容 |
| --- | --- |
| schema | 固定で `cscp.debug.observation/v1`。`format` は既存 consumer 用の同値 alias |
| request_id / capture | request、source command、machine、frame/sequence、generation、catalog digest を保持する |
| target | device/key/kind、resolved target、descriptor version と同時点 descriptor 由来の意味を保持する |
| status | `ok / partial / raw_only / error`。取得失敗と decode 失敗の詳細は下記の別欄で判定できる |
| acquisition | 外側／内側の取得 status。`decode_status` と `decode_error` から分離する |
| decode_status / decode_error | decoder の code、partial、truncated と error。legacy raw では `not_attempted` / null |
| raw | offset、logical length、byte count、valid ranges、SHA-256、artifact-root-relative ref。raw bytes は含めない |
| decoded | descriptor-driven の意味ラベル付き entry/field。整数 raw は十進文字列、scaled value が無い場合は `scaled_value:null` |
| relevant_fields | 有効な field の互換 summary。64-bit raw は十進文字列 |
| changed_fields | 前のバンドル（同じ対象）を渡した場合に、raw が動いた field を before／after で |
| unknown_fields | AI が推測してはいけない field と理由。欠損 field は `valid:false`、`value:null` となる |
| warnings | `decode_partial`、`decode_truncated`、`frame_sequence_not_recorded`、`generation_changed_since_previous`。hash/provenance 不一致は warning ではなく `status:error` |

分類はタイプ毎のハードコードなしで、descriptor の fields（meaning、unit、value kind、enumeration）と突合して行う。`valid_ranges` の hole は埋めず、decoder が無効とした field の raw/value/formatted は null にする。legacy `dump.*` は descriptor を推測せず `raw_only` とし、absolute path または `..` を含む artifact ref は null にする。

## 実例（smoke_format シナリオの実測）

Z80 の pc を30フレーム前後で2回 dump し、後者を前者と比べて整形した結果（抜粋）:

```json
{
  "schema": "cscp.debug.observation/v1",
  "request_id": "fmt-pc-b",
  "generation": 1,
  "frame_index": 37,
  "sequence": 3,
  "target": {"device_key": "z80_0", "device_type": "chip.z80",
             "target_kind": "register", "target_key": "pc",
             "target_meaning": "Executed instruction program counter (prevpc)"},
  "status": "ok",
  "acquisition": {"code": "ok", "detail": "", "inferred": false},
  "decode_status": {"code": "ok", "partial": false, "truncated": false},
  "relevant_fields": [
    {"coords": [], "key": "value",
     "meaning": "Executed instruction program counter (prevpc)",
     "raw": "3885", "value": "3885", "formatted": "0x0f2d"}
  ],
  "changed_fields": [
    {"coords": [], "key": "value",
     "meaning": "Executed instruction program counter (prevpc)",
     "before": {"raw": "3883", "formatted": "0x0f2b"},
     "after": {"raw": "3885", "formatted": "0x0f2d"}}
  ],
  "unknown_fields": [],
  "warnings": []
}
```

CRTC のレジスタ領域では relevant_fields が18件（R0〜R17 の各値に意味ラベル）になる。分類の負側（invalid な field、申告に無い field、truncated の warning）は合成バンドルで検証している（run_smoke_format.sh が毎回確認する）。
