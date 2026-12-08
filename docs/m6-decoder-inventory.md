# 既存 decoder の棚卸しと接続点の確定（TEM-0109）

調査基準は `milestone/M6` の現行 HEAD。設計は [TEM-0102 decoder 接続設計](m6-decoder-connection-design.md)。本書は現行ツリーでの実測による棚卸しであり、設計との差分があれば本書を新しい実測として扱う。

## 1. 実体

- 指示書の `src/decoder` は現行ツリーにも HEAD にも存在しない（実測で再確認）。実体は次の2ファイルである。
  - `NeoCSCP/include/neo/semantic_decoder.hpp`（149行）: 宣言駆動の汎用デコーダの公開 API。
  - `NeoCSCP/src/semantic/semantic_decoder.cpp`（1,049行）: 実装。デバイス型での分岐は無く、descriptor のメタデータだけでデコードする。保護コア（src/*.h、src/vm/**）への依存は無い。
- 関連: descriptor 型は `NeoCSCP/include/neo/semantic.hpp`（Axis、SemanticField、RegionDescriptor、RegisterDescriptor、DeviceDescriptor、ValidRange、ReadOutcome ほか）。カタログ構築は同ヘッダの `SemanticCatalogBuilder` と `INeoSemanticDevice`（自己申告インタフェース）。

## 2. 公開 API と入力要件

| API | 入力 | 備考 |
| --- | --- | --- |
| `decode_semantic_region` | RegionDescriptor、packed bytes、offset_bytes、logical_length_bytes、valid_ranges、options | 軸（axes）を行列展開し entry ごとに field をデコードする。`max_entries` 既定 4,096。 |
| `decode_semantic_register` | RegisterDescriptor、packed bytes、valid_ranges、options | width_bits は 1〜64。取得窓は ceil(width_bits/8) バイト。 |
| `serialize_decoded_dump_json` | DecodedDump、request_id、generation、catalog_digest、相対 bin パス、sidecar パス | outbox 掲載と AI 可読サイドカーのための正規 JSON 化。 |
| `serialize_device_descriptor_json` / `serialize_semantic_catalog_json` | descriptor / catalog | カタログ側の JSON 化。 |
| `validate_device_descriptor` | DeviceDescriptor | TEM-0026 §6 の構造不変条件を検証する。 |
| `compute_semantic_catalog_digest` / `semantic_sha256_hex` | catalog / bytes | 正規化した SHA-256 ダイジェスト。 |

入力契約（実コードで確認）:
- packed bytes は valid_ranges の順に連結したもので、`byte_count = Σ length` を満たす。valid_ranges は窓先頭からの相対オフセットで昇順・非重複・全て窓内。
- 読めなかった穴はゼロ充填しない。窓の外や穴にかかる field は `valid=false` になり、dump の `partial` が立つ。
- endian は descriptor の宣言どおり（little / big / packed-lsb0）。符号・倍率（scale_num/scale_den）・バイアス・列挙・単位は全て descriptor が正本。
- PNG、JSON、Base64 文字列を bytes として直接渡すことはできない（呼び出し側で packed bytes へ変換する）。

## 3. ビルド状態

- `tools/neocscp/mac_app_bundle.py` の `MAC_NEO_SOURCES` に `NeoCSCP/src/semantic/semantic_decoder.cpp` が含まれ、常駐アプリに組み込まれている（現行配備版でも有効）。
- 単体でもビルドできる: 合成プローブ（descriptor と既知バイト列でデコードを実測する検証プログラム）を `semantic_decoder.cpp` とだけリンクして実行し、16/16 合格を確認した（TEM-0109 の staging に保存）。実測した振る舞い: 軸つき region の2エントリ展開、列挙（enum）の意味付け、倍率つき field の scaled 値、部分 valid_ranges での穴の invalid 化（ゼロ充填なし）、16ビット register のビットフィールド抽出、JSON 化への意味と raw SHA-256 の含有。

## 4. 申告（declarator）の対応表

接続点は `NeoCSCP/platform/mac/mac_vm_device_catalog.{hpp,cpp}` の `VmTemplateDeviceCatalog`。デバイスの自己申告（`INeoSemanticDevice`）を優先し、次に型別の `ICoreDeviceDeclarator` を使い、未対応は `unsupported_devices` として公開する。現行の declarator は7種で、全て同ファイル内に実装されコンストラクタで登録される。

| declarator | 対象 |
| --- | --- |
| Z80Declarator | Z80 CPU |
| Ay3891xDeclarator | AY-3-891x（PSG） |
| Ym2151Declarator | YM2151（OPM） |
| Hd46505Declarator | HD46505（CRTC） |
| X1IoBusVramDeclarator | X1 IOBUS VRAM |
| Z80DmaDeclarator | Z80 DMA |
| Mb8877Declarator | MB8877（FDC） |

## 5. 制御面 dump との形式対応・形式差

| 経路 | 出力 | decoder への接続 |
| --- | --- | --- |
| `catalog.dump`（MacDeviceCatalogController、`mac_cp_device_catalog.hpp`） | ReadOutcome と packed bytes を取り、decode 済み JSON を返信する。artifact 有効時は `.bin` と `.decoded.json`。読み上限は既定 256 KiB（`max_read_bytes`）。 | **接続済み**。同一 catalog の descriptor と bytes を `decode_semantic_region` / `decode_semantic_register` へ渡す唯一の live 経路。`device.dump` と `catalog.decode` は同じ入口の別名。 |
| `observe.memory`（MacObserveController、`mac_cp_observe.hpp`、読み上限 4 MiB） | 申告経由（source=semantic_declaration）では対象鍵・世代・digest・valid_ranges・sha256 つきで返す。raw 経路では生バイトと resolved_target を返す。 | 申告経由は、対象と同時点の完全な descriptor と digest の系統を確認できる場合に限り再生に再利用できる。現行の通常経路は `catalog.dump` を選ぶ。observe 側 digest は catalog 側の正規 digest と直接 join しない（算出範囲が異なる）。 |
| `dump.*`（MacControlPlane の `execute_dump_command`、`mac_cp_base.hpp`） | `.bin` と JSON サイドカー（target、resolved_target、offset、バイト数、SHA-256、frame/sequence）。サイドカーに論理長・ranges・descriptor は無い。 | **raw_only**。descriptor との対応が確定するまで decode へ渡さない。来歴として resolved_target を記録する。 |
| `observe.screenshot` | PNG と画像メタデータ。 | バイト列デコーダの入力対象外（画像観測として別参照）。 |

## 6. 接続点の確定

1. 取得と decode の接続点は `ISemanticProvider::read` / `describe` とし、live 経路は `catalog.dump` に一本化する（TEM-0110 の接続作業はこの前提で行う）。
2. decode の入口は `decode_semantic_region` / `decode_semantic_register`、公開形式は `serialize_decoded_dump_json` の出力とする。
3. 保存済み dump の再生は、同時採取の descriptor と packed bytes の組が揃う場合に限り、同じ C++ API へ渡すアダプタで行う。`dump.*` の raw は座標対応と来歴が確定するまで raw_only のまま保全する。
4. generation と catalog digest は取得時に明示し、応答で照合する。リセット等で generation が変わったら catalog を取り直し、失敗した refresh の旧 snapshot で decode を続行しない。
5. 初期接続は `read_effect=none` の対象に限る。AI から副作用許可や書き込みは発行しない。

## 7. 未確定として残すもの

- `observe.memory` の申告経由を再生に使うための、canonical catalog への来歴の結び付け（TEM-0110 以後の判断）。
- `dump.*` のうち意味付けを復活させる対象の raw 座標対応（対象の選定は監査者判断）。
- 取得 status と decode status の分離保持（現行 `catalog.dump` は部分 decode 時に provider の error detail を落とし得る。TEM-0111 の整形で扱う）。
