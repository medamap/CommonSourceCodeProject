# 独立メニューパイプライン v1

TEM-0027 の新規実装。旧 source/core/.rc/build、受理済み 0026/0049/0053 と既存 Neo config/resource 5 ファイルは読み取り専用。

```
/tmp/tem0049-validation-venv/bin/python -m tools.neocscp.menu.cli inventory --inventory-directory persistent_datas/menu/inventory-v2
/tmp/tem0049-validation-venv/bin/python -m tools.neocscp.menu.cli verify
/tmp/tem0049-validation-venv/bin/python -m tools.neocscp.menu.cli actual-checks
/tmp/tem0049-validation-venv/bin/python -m unittest discover -s tools/neocscp/menu/tests -v
```

`inventory-v2` は全枝 raw RC IR と Android constructor 呼出しの候補台帳で、製品の effective menu ではない。127 RC の原文全バイト、M2 typed tuple 形式の occurrence ID、親・兄弟順・flags・条件・言語/code_page 宣言・blob/hash/span を保持する。TEXTINCLUDE、コメント、dialog/accelerator は menu に混入させない。ASCII はバイト等価、非 ASCII は明示 authoring profile の code page と証拠を要求し、不正な変換は原文を残して拒否する。全ての source 条件は未知のまま保持でき、profile の key 欠落は false にしない。

`raw-review` は全枝の観測用 plain C++ データ。条件 ID をデータとして保持し、実行 permission を付けない。`selected-review` は source hash、明示 macro 状態/evidence、必要時 code page/evidence を持つ `rc-authoring-profile-v1` を入力する。target runtime macro profile と authoring profile は別物。新規 profile の例を製品承認として置かない。`authoring-include-diagnostics.json` は一次includeのresource.hとafxres.hがlocalに解決する事実をspan/hash付きで記録する。afxres.hの推移的なwindows.h依存は別のauthoring derivationで調査する。製品 profile には `authoring_include_evidence` を要求する。

```
/tmp/tem0049-validation-venv/bin/python -m tools.neocscp.menu.cli generate \
  --source src/res/x1turbo.rc --platform source --frontend gui \
  --machine all-branches-review --mode raw-review \
  --output persistent_datas/menu/review/x1turbo
```

出力は `src/menu.h`、`src/menu.cpp`、`menu-generation-manifest.json`。新規整数を割り当てず symbolic CommandKey と resource alias を保持する。全 127 RC の生成データを独立 parser で読み戻し、原文→IR の独立 oracle と合わせて全 occurrence・親・順序・label・flags・guards を照合する。MENUEX は popup の ID/type/state/help と command expression を fields に損失なく保存する。現在の production command key は単一 symbolic identifier に限定し、未解決式は具体的に拒否する。観測 corpus の全 grammar は対応済みで、将来の未対応構文は診断として保持する。

overlay は RC→machine→neo-common の固定順序。同一nodeへのreplaceは層をまたいでも競合し、ordinalはboolを許さない安全整数。base digest、identity、exact target、source SHA256、anchor、reason、evidence を検査する。replace は node ID と位置を保持、insert は before/after/child-end、remove は独立した承認参照を要求する。label や整数で merge しない。Android の loop/addNode は原式・引数・全原文を保全し、raw candidate と RC の字句的差を出す。C++ の runtime 実行や extra adoption と混同しない。

`product` には明示 target・承認 authoring profile・machine と common の overlay・Q-MENU-01 policy（採用品目、machine extra adoption、全 command query/invoke の証拠）が必要。初回target wasm/gui/x1turboは2026-11-23裁定で確定。未提供なのはQ-MENU本体の具体項目・query/invoke仕様である。`authority.py` の認識済み裁定storeは空で、入力JSONのapprovedや仮のapproval_ref/query/invoke文字列では解除できない。裁定path/hash・target scope・policy/profile/overlay内容digestを固定する検証器を実装し、fixtureのtrust recordは製品storeに追加しない。headless は未承認。空 overlay を製品方針と扱わない。生成器には VM/OS 呼出しを置かず、runtime bridge の実装と動作証明は含まない。fixture consumer は受理済み宣言と C++17 で整合を確認し、Unavailable query/invoke は明示 Unsupported を返す。

公開処理は expected-hash exact-tree と入力再確認、symlink/special node/無関係 file/directory/lock の拒否、staging fsync、native atomic exchange を使う。既存製品 tree を更新する場合は config/resource 5 ファイル全てを明示 expected tree に含め、元 bytes を保持する。旧 manifest は更新しない。失敗時は target を保持する。製品出力はまだ行っていない。

38 未解決条件、235 symbols、1,278 意味行（優先223）、14 unknown、Q-CONFIG/Q-CORE を維持。旧 Win32 filter radio の整数範囲を Neo に移植しない。resource の裁定は command semantics の裁定ではない。

Inventory v1 と review v4 は履歴として変更せず保存する。v2 は入力・dependency・producer のbytes/hashを最初の読取りで固定し、全JSONをメモリで組み立て、独立oracle/schema検証後にbundle全体をatomic publishする。再実行時は新しい `--inventory-directory` を指定するか、対象bundleの全file SHA256を記した `--expected-tree` を明示する。既存成功snapshotを削除して作り直す手順は不要。デフォルトの既存bundleは暗黙更新しない。最新review corpus v6/<producer digest>も全381fileを1回のtransactionで保存する。

profile/overlay/policy/expected-treeは最初にraw bytesとdigestを固定し、その同じdigestをmanifestと最終publish再検査に使う。producer closureも生成開始時に固定する。既存treeのkey・node種類・全directory/file集合を検査してから既存bytesを読むため、FIFO/socket/symlinkを開かない。

2026-11-23 の追加調査: 実 afxres provider は追跡済み `src/res/afxres.h`（52 bytes、`#include <windows.h>` と `IDC_STATIC (-1)`）である。古い報告の「afxres.h 自体が未解決」は誤りで、旧台帳のlocal解決事実は維持する。`authoring.py` は実providerを辿り、未解決includeを越えたmacroはunknownへ戻し、その後の無条件define/undefで証明できる事実だけを回復する。compilerの実測predefineとRCのmacro状態をprogram point別に保持する。未解決providerが残るとconsumable profileへの変換は拒否し、空SDKやdummy headerを補わない。新データ・証跡・再現手順は `datastore/m4/TEM-0027/restart-20261123/` と新規 `rc-authoring-v1` / `inventory-v3` へ置く。監査者がtarget wasm/gui/x1turboを承認したことと、Q-MENU本体の承認は別である。

検証venvが電源喪失で失われた場合は一時venvにこのmoduleのrequirementsを入れて利用する。Codex/session/global環境は変更しない。全実コーパスの再検証を別stagingへ保存する場合、`actual-checks --inventory-directory <new bundle> --result-directory <new staging>` を使い、旧検査索引を更新しない。
