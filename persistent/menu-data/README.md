# 機種別メニュー予行演習（pc8801ma / mz700）

2026-12-05、冬木昭典が手動 LLM で実施した予行演習の登録データであるね。
状態: **未確定**。2026-12-05 の淳ちゃんの所感は「概ねあってるような気がする」。ここの観察と分類はこのあと何度かリトライが入る前提で、確定扱いしない。生成器はまだ繋がない。

## 方式（淳ちゃんの設計、2026-12-05 口述）

**（Win 版 − Win 特有）機種別ベース ＋ プラットフォーム特有 ＋ NeoCSCP 特有**

1. ベースは Windows 版。`src/res/{machine}.rc` の IDR_MENU1 が機種ごとの原典。
2. Windows 特有メニューを除去する（DirectDraw/Direct3D/DirectInput/DWM 等。実測では両機種とも Host 末尾の6項目＋Screen のウィンドウ／フルスクリーン伸縮系）。
3. `src/Android/menu/{machine}.cpp` は淳ちゃんが1機種ずつ手で Android 版に合わせたもの。.rc に無い追加分（Mouse 感度、Screen のアイコンサイズ／マージン、Filter の Green/Blur/DOT/SuperImpose、Sound の Switch On/Off）が、だいたい NeoCSCP で追加されるものになる。
4. プラットフォーム特有の追加は、今回は Mac 層。現行 draft-v7 の `mac_product_menu`（Display>Filter/Draw Method、Language、Process Priority）をそのまま全機種共通の `{platform}` ポップアップとして付けた。
5. 抽出結果は固有データとしてここ（追跡されるパス）に登録する。AI の解釈が入った成果物はコミットプッシュしないと安定しない（人によって違うものが生まれる）ため、`persistent/menu/` のような除外ゾーンには置かない。純粋に機械生成できる部分だけが除外対象。

## 登録データ

- `pc8801ma.json` … コマンド総数 226（検証済み）
- `mz700.json` … コマンド総数 201（検証済み）
- 各ノードに `origin`（rc / android / mac）と原典コマンド名（ID_…）を付けた。
- 冒頭の `sources` に原典ファイルの SHA-256 を記録した。原典が更新されたらハッシュが変わるので、いつでも差分の発生を観察できる。仕組み化の際は、このハッシュ照合を抽出の前段に機械的に置く。

## 現行の共有メニュー（draft-v7 由来、全機種同一）との主な差

- pc8801ma: Device>Sound の PSG / CZ-8BS1 x1 / CZ-8BS1 x2（X1 の物）が消え、OPNA/OPN の6組み合わせ＋HMB-20/GSX-8800/PCG-8100/CMD SING になる。Device に Boot（N88-V1(S)/V1(H)/V2/N/V2(CD)）、CPU（Z80 8/4MHz）、DIP Switch、Drive、Printer、Special Features が入る。メディアは 5inch-FD×2、8inch-FD×2、CMT、CD-ROM。
- mz700: メディアは CMT（テープボタン一式つき）、QD、FD×2。Device>Option に MZ-1E05/1E14/1R12/1R18/1R23/1R24、PCG-700、PIO-3034。Device>Sound に CMU-800 とテンポ群。Joystick は MZ-1X03/JOY-700/AM7J。
- 両機種とも Control の形は原典どおり（pc8801ma は Debug Sub CPU あり、mz700 は無し）。

## 判定ポイント（淳ちゃんの判断待ち）

- **J1（pc8801ma の ID 名前空間）**: .rc では HMB-20=ID_VM_OPTION_SWITCH1、GSX-8800=同2、PCG-8100=同3、M88 DiskDrv=同8、Drive の 5inch FD=同6（GRAYED）/8inch FD=同7/CD-ROM=同11。Android はこれらを ID_VM_DIPSWITCH1/2/3/8/6/7 に振り直し、Drive の CD-ROM を落とし、ポップアップ名も Floppy Drive に変えている。予行演習では原典 .rc を正として登録し、Android 側 ID を note に併記した。NeoCSCP のディスパッチがどちらの ID で config に繋がるかは、仕組み化の前に config.cpp の対応で決める話。
- **J2（mz700 Option の欠落）**: Android は MZ-1R18（RAM File）/MZ-1R23（漢字ROM）/MZ-1R24（辞書ROM）/PIO-3034（EMM）を落とし、残りも短い名前＋DIPSWITCH 振り直し。予行演習では .rc の8項目フルセットを正とした。
- **J3（mz700 CMU-800）**: Android は Device>Sound から CMU-800 とテンポ群（8項目）を丸ごと落としている。予行演習では .rc を正として残した。
- **J4（Screen のウィンドウ系）**: .rc の Window x1／Fullscreen／Stretch 群は Windows のウィンドウモードとして除去し、Android の形（Rotate＋レイアウト追加）を採った。Mac のウィンドウ倍率は既存の別設定（TEM-0193）があるので、ここには入れていない。
- **J5（境界線上）**: Wait Vsync と Show Status Bar は概念自体は他プラットフォームでもあり得るが、原典では Win 特有ブロック（Direct 系と同列）に並ぶため、予行演習では除去側に入れた。
- **J6（色覚変換）**: .rc にも Android メニューにもノードは無い。原典 Android ではシェーダ＋config キー（ShaderColorBlindness）の機能で、Mac には既に実装がある。メニューへの出し方は機種別でなく共通層の話なので、この予行演習の機種別データには含めていない。

## 次（合格後）

仕組み化: .rc と Android メニューの機械抽出 → ハッシュ照合で原典ドリフト検出 → 解釈が要る差分だけ LLM が判定し登録データを更新 → 登録データから機種別メニューを生成。 CSCPF の TSK-1251（Apple Menu Source Inventory）の成果物が見つかれば、その棚卸し形式に合わせる。
