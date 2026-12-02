# TEM-0049 変換基盤

`python -m tools.neocscp.generate --help` が入口です。Python依存は `requirements.txt`、独立した JSON Schema は `schemas/` にあります。受理済み TEM-0026 と元ソースを変更せず、raw inventory、resource 属性化、機種binding、原文に忠実な config 派生を分けて保存します。既存ビルド対象への差替えは行いません。

## 入力と保存

`source.py` は指定 commit の全treeを列挙し、raw path/base64、mode、Git OID、SHA-256、byte sizeを保存します。symlinkはlink textのみ、gitlinkはOIDのみで、未登録ファイルはソース入力にしません。`syntax.py` と `ini_facts.py` は XML、Gradle、CMake、C/C++ directive・条件枝・macro、config/INI引数、RC参照の occurrence を原文span付きで保持します。同名定義・反復を消しません。`validate.py` は別のGit列挙・blob取得、ElementTreeと別lexerによるtuple/multiset、directive/条件枝/参照を照合します。

`persistent_datas/foundation/TEM-0049/` の4ファイルは凍結された部分構文調査です。状態は `inventory_partial` / `not_promotable` のままで、完全なMSBuild/SDK/Groovy/C++意味評価を主張しません。Windows実入力132件・VM dispatch130件などの現行tupleを正とし、M2との差分を `actual-crosscheck.json` に残します。

JSONはASCII canonical規則（key sort、control/nonASCIIはUnicode escape、整数のみ、末尾LF、duplicate key拒否）に従います。入力inventoryのparser/schema/dependency closureと後段producerのhashを分離し、145MBの同一inventoryを後段変更ごとに複製しません。入力と生成producer双方のhashをmanifestに残します。

## resource裁定

rawの単一ラベルセットは `persistent/resource-labels/labels.json`、裁定済み入口は `finalized/catalog.json` です。後者は前者のhashを参照する小さいoverlayで、競合原定義を消しません。`adjudication-mint-20261122.md` のpath/hash/節を固定し、Android filter8定義とWin32由来RF、Medamap64を採用、APSTUDIO5はorigin保持・出力除外にします。RF41402→41405だけが明示された例外で、他の番号を割り当てません。

`resources.py` はcontiguous group、数値suffix系列、min/max/step/mod10を観測し、一律にalignmentを丸めません。`resource_validation.py` は別boolean oracleと出力tuple/multiset/provenanceを照合します。用途参照の観測をTEM-0053の使用前提安全認証とはしません。

```sh
python -m tools.neocscp.generate finalize-resource persistent_datas/foundation/TEM-0049 --labels persistent/resource-labels/labels.json
python -m tools.neocscp.generate prepare-target persistent_datas/foundation/TEM-0049 --profile persistent/resource-labels/finalized/profiles/wasm/gui/x1turbo.json
python -m tools.neocscp.generate render-resource persistent_datas/foundation/TEM-0049 --labels persistent/resource-labels/labels.json --profile persistent/resource-labels/finalized/profiles/wasm/gui/x1turbo.json --platform wasm --frontend gui --machine x1turbo
```

初回resource保存は新規machine directoryのみです。既存directory、stale入力、symlink、lockを拒否します。profileがない実入力は未裁定箇所を具体的に報告して停止します。fixture-only方針は製品経路に入りません。

## 完全config派生

`targets.py` はliteral build定義→vm.h dispatch→VM headerをbindingし、99 field、48 default、196 INI call/宣言と引数を原文付きで抽出します。従来の `config-profile.json` は正定義だけを集めた調査段階の履歴として保持します。`render-config` はその限定scalar projectorの診断コマンドです。完全生成には次を使います。

```sh
python -m tools.neocscp.generate complete-config persistent_datas/foundation/TEM-0049 \
  --target-facts persistent_datas/neo/wasm/gui/x1turbo \
  --resource-profile persistent/resource-labels/finalized/profiles/wasm/gui/x1turbo.json \
  --expected-resource-manifest-sha256 <既存resource-generation-manifest.jsonの実測SHA-256>
```

`closed_profile.py` はQ4で指定された新しいwasm/gui/x1turbo用に、7つのローカルprovider、選択VMと非選択VM、明示compile引数、候補clangの実測predefine、外部macro-provider契約を閉じます。Qt/Agar/sharedDLLの旧frontend providerをこの新しいNeo GUI profileに継承せず、その根拠を裁定・設計・ソースへ結びます。条件で消費される全identifierと全definition候補、無視される条件も記録します。閉じたproviderに不在であることを証明した名前だけを明示undefinedとし、未設定profileのmissing keyは推測falseにしません。旧14 unknown profileは変更しません。

clang wasm32 C++17の実測predefineは435件です。operatorのC probe369件とは言語入力が異なります。外部system headerはpreprocessingのmacro実験でのみ中立stubを使い、その契約を明記します。型やSDK実装を補ったわけではなく、実生成sourceのhost依存includeは保持します。compile/link/wasm ABI/文字encoding/runtimeの検証を主張しません。

`guarded_config.py` はconfig.h/cppの全45,457 byteをtokenに分割し、原文span、guard、function/control/statement構造を保存します。設定された条件だけを除去し、関数・helper・load/save・loopの位置と引数を保持します。include guardはpragma once、解決済みquoted includeは派生先からの相対参照に変換し、各出力byteを原文tokenまたは明示変換へ対応付けます。field/default/INI ledgerはselected/deselected双方のtoken集合と結合します。原blobの無変更コピーやloop外への代入の平坦化は行いません。

独立したclang前処理は、同一の明示providerで原文と派生文の展開後token列全体を順序付きで照合します。INI keyの同数置換・loop更新式の改変も拒否します。新しいdatasetは `persistent_datas/neo/wasm/gui/x1turbo/config-complete-v1/`、生成物は `NeoCSCP/src/wasm/x1turbo/src/config.cpp|h` です。元の調査dataset・resource manifestは保持します。

既存resource treeへconfigを加えるときは、期待manifest hash・header hash・GUI identityを検査し、必要な2regular filesとsrc/src/res以外の全nodeをlstatで拒否します。FIFO/socket/device/symlink/無関係な空directoryは開いたり削除したりしません。resourceをbyte単位で保持したstaging treeをfsyncし、入力と既存treeを再確認して、native atomic directory exchangeを一度だけ行います。交換APIがなければ安全に拒否します。変更済みtarget・再実行は拒否し、独立datasetだけ保存された場合は完全一致時に限り再利用します。電源断・協調lockを無視する悪意ある同時改変の完全耐性は実証していません。

identityはplatform×frontend×machineで、今回の生成はgui限定です。headlessはschema上の将来モデルのみで、同じ出力pathへ混入させません。

## 検証と境界

```sh
python -m unittest discover -s tools/neocscp/tests -v
python -m tools.neocscp.generate validate persistent_datas/foundation/TEM-0049
```

temp Git履歴・transaction treeはfixture-onlyです。実repositoryのcommitは作りません。sampling primitiveは明示synthetic寸法だけを使い、拡大はnearest、bilinearは縮小のみです。製品icon寸法/frame/platform方針は未裁定で、実assetを変更しません。

235 symbol/1278 semantic rows/priority223/14 historical unknown、Q-CONFIGの将来owner/range/migration、Q-COREは未解決です。sourceにある初期値の選択は新しい製品方針の承認を意味しません。HAS_TENKEYの意味、GLES2/3の実行時自動判別方針は変更しません。core/.rc/既存build targetへの採用、TEM-0027以降、自己intake/review/archiveは実施しません。

## 機種名の導出

`resolve_machine_name.py` は `vc++2017/{machine}.vcxproj` のプリプロセッサ定義、`src/vm/vm.h` の分岐、機種ヘッダをたどり、`DEVICE_NAME` と `CONFIG_NAME` を機械的に導出して JSON で出力します。`--root` にリポジトリのルートを指定し、`--machine` で単一機種、`--all` で全ターゲットを調べます。

```sh
python3 tools/neocscp/resolve_machine_name.py --root . --machine x1turbo
python3 tools/neocscp/resolve_machine_name.py --root . --all
```
