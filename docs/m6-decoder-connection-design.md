# TEM-0102 decoder 接続設計

C級設計。調査基準は `milestone/M6` の `b4729e9aa8359ca17a07c6d1bfa3ea97ea64a5e3`。M5 親ゲート TEM-0035 は kk 上で `accepted`。最終監査は外部 spool から実 VM を観測し、保存済み証拠には宣言付きメモリ、raw フォールバック、レジスタの decode が含まれる。以下ではこれらを既存経路の証拠として扱う。M6 の対象機種・観測項目は §6 の監査者判断に委ねる。

## 1. 実体と経路

指示書が挙げる `src/decoder` は作業ツリーと HEAD に存在せず、手元の Git ref の同パスにも履歴が見つからなかった。実体は `NeoCSCP/src/semantic/semantic_decoder.cpp` と `NeoCSCP/include/neo/semantic_decoder.hpp`。`a50f35b`（TEM-0098）が導入し、`tools/neocscp/mac_app_bundle.py` の `MAC_NEO_SOURCES` が組み込む。`src/debugger.cpp` は `USE_DEBUGGER` 下の既存コンソール・実行系で、このバイト列入力 API とは別の入口を持つ。別チェックアウト由来の decoder が意図されていた場合、その参照元と契約は監査者確認事項とする。

```text
外部クライアント / コンソール → 差し替え可能な制御面輸送 → MacStepper の inbox
  dump.*                    → MacControlPlane → IMacVmMemory → raw バイト + sidecar
  observe.memory            → MacObserveController → 申告経由または raw → バイト + 範囲情報
  catalog.dump              → MacDeviceCatalogController → ISemanticProvider::read
                               ↓ 同じ catalog から解決した descriptor + packed bytes
                          decode_semantic_region / decode_semantic_register
                               ↓ DecodedDump → serialize_decoded_dump_json
                           outbox / .decoded.json + 任意の .bin
                               ↓ 来歴と状態を検証する制御面クライアント
                           AI-assisted debugger が観測 JSON を読む
```

初期接続は、すでに実装されている `catalog.dump` の取得・decode・公開を利用する。`device.dump` と `catalog.decode` は同じ live read 入口の別名であり、任意のファイルを受け取る API は存在しない。保存済み dump の再生は、§2 の条件を満たす組に限り同じ C++ API に渡す制御面アダプターとして設計する。VM からの取得は既存の同期点に置き、再生は固定済みのバイト列と descriptor だけで行う。コンソールと AI クライアントは制御面を利用し、VM スレッドに直接アクセスしない。

`mac_shell.cpp` の `on_frame_begin/end` が各コントローラを呼ぶ。`dump.*` は frame begin で読む。`catalog.dump` と `observe.memory` は frame begin で要求を取り込み frame end で実行し、同じ frame index の begin と end も別の観測時点になる。M5 の外部 spool 統合 fixture は catalog/observe の handler を `MacControlPlane::register_handler` で明示登録し、各 controller の `dispatch_message` を呼ぶ。この橋渡しは base の frame begin で実行される。`MacControlPlane` 単体の transport は未登録 topic を shell inbox へ転送しない。AI の初期接続は shell inbox/outbox を入口とし、外部輸送を使う段階では同じ frame end の意味を保つ橋渡しと実測を必要とする。要求 ID・輸送 sequence（存在時）・取得境界で応答を対応づけ、generation をフレームの同一性の証拠に使わない。

## 2. 制御面出力と decoder 入力の対応

| 経路 | 実コードの出力 | decoder へ渡す情報と判定 |
| --- | --- | --- |
| `catalog.dump`（region） | `ReadOutcome` と packed bytes。`catalog.dump.reply` は decode 済み JSON、artifact 有効時は `.bin` と同内容の `.decoded.json`。 | 同一 catalog の `RegionDescriptor`、`Bytes`、対象内 `effective_offset`、取得窓の `effective_len`、`valid_ranges`。長さ 0 の要求は残量と上限から計算。既定の領域読み上限は 256 KiB。 |
| `catalog.dump`（register） | 同じ応答形式。`offset_bytes=0`、取得窓は `ceil(width_bits / 8)`。 | 同一 catalog の `RegisterDescriptor`、`Bytes`、`valid_ranges`。長さ 0 はレジスタ全体を指定。`width_bits` は 1～64。 |
| `observe.memory` / `memory.read`（宣言経由） | `source=semantic_declaration`、対象鍵、世代、observe 側 digest、`offset_bytes/logical_length_bytes/byte_count/valid_ranges/sha256`。オプションで Base64 または `.bin` と `.json`。`semantic` は概要。 | Base64 または `.bin` を packed bytes に変換。対象と同時点の完全な descriptor、digest の系統、範囲契約を確認できる場合に region/register API を再利用。現状の通常経路は `catalog.dump` を選ぶ。 |
| `observe.memory`（`explicit_raw` / `raw_fallback`） | 上記の生データと `resolved_target`。現行 raw backend は実取得分を `{offset:0,length:byte_count}` で表す。`semantic` は null。 | `raw_only`。再生を有効にするには解決済み raw アドレス空間と descriptor 間の対応、座標変換、来歴を監査済みの定義から得る。`device_key` や `catalog_digest` の存在だけで型を割り当てない。 |
| `dump.main/vram/cgrom/ipl/pcg/psg/opm/crtc/regs` | `execute_dump_command` が `.bin` と JSON sidecar を出す。`target`、`resolved_target`、`offset_bytes`、実バイト数、SHA-256、frame/sequence。generation は外側の envelope にあり、sidecar に論理長、ranges、descriptor はない。解決・読み取り失敗時は `main` を試す。 | `raw_only`。`resolved_target` を取得元として記録。元要求と採取時の上限で実効長を証明し、解決先と descriptor の対応が確定するまで decode へ渡さない。`dump.regs` 等の名前からレジスタ集合と判断しない。 |
| `observe.screenshot` | PNG、画像サイズ、縮尺、frame 情報、SHA-256。 | 画像観測として別の参照を保つ。byte range decoder の入力対象外。 |

取得窓は target 内の `offset_bytes` と `logical_length_bytes`。`valid_ranges` は窓先頭からの相対オフセットで、昇順・非重複、各長さは正、全範囲が窓内。packed bytes は range 順に連結し、`size = byte_count = sum(length)` を満たす。領域の座標は `base_bit + Σ(coords[i] × stride_bits[i])`。窓の外や穴を読む field は `valid=false`、表示は `<unavailable>`。ゼロ充填は禁止。レジスタと領域いずれも descriptor の endian／field をそのまま渡す。`little` と `packed-lsb0` は LSB0、`big` は decoder の big-endian 解釈に従う。符号、倍率・バイアス、列挙、単位は descriptor を正本とする。PNG、JSON、Base64 文字列を `Bytes` に直接渡さない。

再生は artifact root 下の相対参照とバイト数・SHA-256 を照合する。両経路で同時に提供されたインラインと artifact の内容は一致を要求する。現行 `dump.*` の絶対 `bin_path` は来歴として扱い、取り込むときは既知の artifact root 内の保管ファイルへ解決する。`raw_only` は読めたバイトの来歴を表す。転送欠落、digest 不一致、世代不一致、不正 range、読み取り禁止はエラーとして理由を残す。再要求が必要な場合は新規観測として扱い、先行 dump の同一内容を仮定しない。

## 3. M5 DEVICE 申告との接続

- `MacX1Vm` → `VmTemplateDeviceCatalog::collect_from_vm` が `VM_TEMPLATE::first_device` と `DEVICE::next_device` を走査する。`INeoSemanticDevice` の自己申告を優先し、次に型別 `ICoreDeviceDeclarator` を使い、未対応を `unsupported_devices` として公開する。現行 Mac 側の declarator は Z80、AY-3-891x、YM2151、HD46505、X1 IOBUS VRAM、Z80DMA、MB8877。これは現行実装の境界で、M6 の採用リストは §6 に委ねる。旧 DEVICE の読み出し・整形は declarator に閉じ、`decode_semantic_*` はデバイス型で分岐しない。
- `ISemanticProvider::describe`／`read` を接続点とする。`catalog.devices` は catalog 全体、`catalog.describe` はデバイス単位、`catalog.dump` は `instance_key + target_kind + target_key` で一意に解決する。`MachineKey(platform, variant, configuration)`、catalog generation、digest、`DeviceDescriptor.schema_version` を保存し、リセット・状態ロード等で generation が変わったら取り直す。失敗した refresh の旧 snapshot で decode を続行しない。`expected_generation` は取得時に明示し、digest も応答で照合する。保存済みデータは同時採取の descriptor で再生できる。新しい VM 状態との混用を拒否する。
- `MacObserveController::set_semantic_provider` は開始時等に独自 catalog を構築し、現行 observe digest は field・axis の詳細等を含まない。`compute_semantic_catalog_digest` を使う `MacDeviceCatalogController` の digest と直接 join しない。observe 再生を有効にする段階で同一 snapshot に結びつく来歴を追加する。旧 sidecar に後から canonical digest を付け替えない。
- `readable` と `read_effect` を確認し、初期接続は `read_effect=none`。AI から `permit_side_effects=true` や書き込みは発行しない。`USE_DEBUGGER` 無効等による `Unsupported` は取得不可と記録する。M5 の契約上、短い有効データには provider の非 OK status が付く。一方、現行 `catalog.dump` は `reply.status` と serializer が見る `DecodedDump.status` が異なり、部分 decode 時に JSON が provider の error detail を落とし得る。取得 status と decode status を別々に保持する対応を §5 の公開ゲートに含める。旧資料では取得理由が失われていれば unknown とする。

## 4. AI-assisted debugger の観測形式

UTF-8 のバージョン付き JSON オブジェクトを一回の観測単位とする。外側の `schema` は `cscp.debug.observation/v1`。既存の `protocol_version:1` の outbox を直接変更せず、制御面クライアントが正規化する。以下の欄を持つ。

| 欄 | 内容 |
| --- | --- |
| `schema`, `request_id` | 形式識別と要求照合。クライアントが要求 ID を観測ごとに割り当てる。 |
| `capture` | `source_command`, `sequence`, `frame_index`, `phase`, `machine`, `generation`, `catalog_digest`。確認できない値は null。既存 catalog payload は frame index を持たないため、その値には採取境界の実測または輸送からの明示的な付与が必要。 |
| `target` | `device_key`, `kind`, `key`, `resolved_target`, `descriptor_version`。機種名や観測項目は実際の申告・解決結果から入れる。 |
| `status`, `acquisition`, `decode_error` | `status` は `ok / partial / raw_only / error`。`acquisition` は観測できた取得 status の `code/detail` または null。`decode_error` は decode エラーの `code/detail` または null。`partial` は取得窓に欠損があり、有効バイトが 1 以上で descriptor と範囲契約が有効な観測。個々の field が読めたかは `valid` に従う。意味付けを検証できないがバイトを取得した場合は `raw_only` とし、`acquisition` に元の取得状態を残す。 |
| `raw` | `offset_bytes`, `logical_length_bytes`, `byte_count`, `valid_ranges`, `sha256`, `artifact_ref`。未記録値は null。artifact があれば root 相対パス。生バイト列は既定で AI 入力に埋め込まない。 |
| `decoded` | 宣言による decode ができた場合は `serialize_decoded_dump_json` の JSON オブジェクト。`raw_only` と `error` では null。クライアントが AI 向けに出すときはホスト絶対パスを除去し、`sidecar_path` は null にする。64-bit 整数は精度を保つパーサで処理して `entries[].fields[].raw_unsigned/raw_signed` を十進文字列として渡す。 |

`decoded.device_meaning` と `decoded.target_meaning` はそれぞれ申告の説明を保持する。値は `axes`、`entries[].coords/bit_origin/valid`、`fields[].key/meaning/value_kind/unit/bit_offset/bit_width/valid` に結び付けて読む。`valid=false` の数値欄は null に正規化。`has_scaled_value=false` の `scaled_value` は null。数値と `enum_meaning`・`formatted` は同じ field の異なる表現で、AI が説明する際の根拠は要求 ID・範囲または座標・field key・raw SHA-256 とする。部分取得 `partial` と出力制限 `truncated` は独立。`truncated=true` 時の `total_matching_entries` は現行 decoder が途中で打ち切るため下限として扱う。現行 API の `max_entries` は領域で既定 4096、要求値で上書きできる。AI クライアントは取得長と entry 数を明示して予算内に収める。追加情報が必要なら小さい範囲を再要求し、別フレームの結果は別観測として保持する。

## 5. 復活の段階と判定条件

| 段階 | 復活範囲 | 次段へ進む条件 |
| --- | --- | --- |
| 1. 実体・入力の確認 | 現行 decoder とビルド入口を確定。監査者が指定した、宣言済みで副作用のない対象について標準 `catalog.dump` を入口にする。 | M5 accepted、選定した取得元で要求・descriptor・バイトの照合が通る。`src/decoder` 表記の解決を監査者が確認する。 |
| 2. 取得と再生 | live `catalog.dump` の既存接続を利用し、同時採取の descriptor と packed bytes の再生を追加。従来 raw dump は読取可能な証拠として保全。 | 同じバイト・descriptor から同じ entry、欠損と上限を区別。意図的な artifact 改変・stale・不正 range・未申告はそれぞれ拒否または raw 表示となる。 |
| 3. AI 向け整形 | 取得と decode の status を保持し、§4 の JSON を read-only で公開する。 | 既存 outbox 互換性、欠損・打切り・精度・来歴を固定 fixture で検証。AI が観測値を指定フィールドと証拠へ追跡できる。 |
| 4. AI-assisted debugger | 制御面クライアントから観測を要求し、AI が説明と次の観測候補を提示する。コンソールも制御面のクライアントとして使う。 | 確定した最小観測シナリオを実 VM で採取し、AI の説明から元の outbox と SHA-256 まで追跡。`MacDebuggerCore` の pause/step は状態・フレーム予算、breakpoint は登録状態が確認できる範囲。実停止、命令単位 step、breakpoint hit は VM 実効性を別途確認してから対象にする。 |

機種横展開、未申告領域の意味付け、状態を変える操作、自動実行、既存の `src/debugger.cpp` の移植は今回の設計成果の延長で自動的に開始しない。コアや `.rc` の変更を要する論点は監査者判断に戻す。

## 6. 未確定論点と検証の範囲

- M6 の対象機種・構成、初回観測対象と必須項目、その取得長・比較条件、および復活の対象とする debugger 操作。監査者の spawn 指示で確定する。TEM-0035 の実測対象や既存 DEVICE の一覧は根拠資料として使用する。
- `src/decoder` の指示書表記に別実体がある場合の参照先と対応契約。現行チェックアウトの接続案は実在する NeoCSCP decoder を使用する。
- 旧 `dump.*` のうち意味付けを復活させる対象の raw 座標対応と来歴。`observe.memory` の canonical catalog への拘束、正規化レイヤの出力予算と再要求粒度は、採用する観測を確定したうえで実装段階で検証する。
- 今回の再現検証は保護パス差分、製品設計書の SHA-256、既存 decoder の単体コンパイルと合成 fixture、M5 保存成果物のバイト照合を対象とする。実 VM 起動や AI クライアントの実装・動作確認は各復活段階の判定条件とする。
