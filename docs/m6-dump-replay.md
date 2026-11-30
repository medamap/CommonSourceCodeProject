# 制御面 dump と decoder の接続、保存済み dump の再生（TEM-0110）

[TEM-0109 の棚卸し](m6-decoder-inventory.md)で確定した接続点の実装。設計は [TEM-0102 decoder 接続設計](m6-decoder-connection-design.md) の段階2（取得と再生）に従う。

## 接続の形

外部クライアント（ファイルスプール）から `catalog.*` を使うには、制御面へ転送ハンドラの登録が要る。制御面のトランスポートは未登録のコマンドを `unknown_command` で返すため、スプールのメッセージはそのままではカタログコントローラへ届かない。登録は M5 のゲートと同じ形で、対象トピックは `MacDeviceCatalogController::is_catalog_topic` の10件（catalog.devices／catalog.list／device.catalog／catalog.describe／device.describe／catalog.dump／device.dump／catalog.decode／catalog.refresh／device.catalog.refresh）で、各ハンドラがコントローラの `dispatch_message` へ転送する。

この配線での `catalog.dump` が、dump → decode の一続きの流れである。取得（ISemanticProvider::read）と decode（decode_semantic_region／decode_semantic_register）はコントローラの中で既に接続済みで、返信は decode 済み JSON そのものになる。`write_artifact=true` を付けると、packed bytes の `.bin` と decode 済み `.decoded.json`（返信と同一内容）が artifact ディレクトリへ残る。artifact ディレクトリは `set_artifact_dir` で指定し、ディレクトリ自体は呼び出し側が先に作る（コントローラは作らない）。

dump の要求パラメータは `device_key`（デバイスの instance_key）、`target_kind`（region／register）、`target_key`（対象の key）。対象の key は `catalog.devices` の返信で分かる。未知の device_key はエラーで拒否される。

## 取得バンドル（再生の入力）

再生は、同時採取の descriptor と packed bytes の組が揃う場合に限る。その組を次の4ファイルのバンドルとして保存する（`smoke_dump` シナリオが採取する形式）。

| ファイル | 内容 |
| --- | --- |
| catalog.json | `catalog.devices` の返信そのもの（descriptor と digest を含む） |
| dump.bin | dump の packed bytes（`.bin` artifact の複写） |
| decoded-live.json | live の dump 返信（decode 済み JSON） |
| acquisition.json | request_id、generation、catalog_digest、対象、offset、logical_length、valid_ranges、raw_sha256、rel_bin、sidecar_path |

## 再生ツール

`tools/neocscp/decoder_replay/replay_dump.cpp`（実行方法は `run_replay_dump.sh <バンドル>`）。

1. バンドルの整合を先に検証する。`acquisition.json` の catalog_digest が `catalog.json` の digest と違う場合は古いカタログとして拒否する。`dump.bin` の SHA-256 が `raw_sha256` と違う場合は改変として拒否する。どちらも decode は行わない。
2. catalog.json から対象の descriptor を復元し、`decode_semantic_region`／`decode_semantic_register` へ packed bytes と valid_ranges を渡す。
3. live と同じ引数（request_id、generation、catalog_digest、rel_bin、sidecar_path）で `serialize_decoded_dump_json` し、標準出力へ出す。live と同一の入力からは同一の JSON が返る（smoke_dump のランナーが2件のバンドルでバイト一致まで確認する）。

制限: digest の検証はバンドル内の文字列の一致までで、カタログ全体からの digest 再計算は行わない（descriptor の復元は対象分のみ）。`dump.*` 系の raw は descriptor を欠くため、従来どおり再生の対象外（raw_only）。
