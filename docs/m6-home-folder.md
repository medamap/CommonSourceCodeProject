# ホームフォルダの判定と初回ウィザード（TEM-0155）

Mac 版の「ホーム」を正式化した。ホームはロムとフォントの置き場で、DISK/ CART/ TAPE/ CD/ がメディアの置き場になる。実装は Mac シェルと起動ラッパーで閉じ、コアには触らない。

## ini の置き場（ラッパーが決めて --home-ini で渡す）

| アプリの場所 | ini |
| --- | --- |
| /Applications 配下 | ~/Library/Application Support/NeoCSCP/{machine}.ini |
| それ以外 | {machine}.app と同じフォルダの {machine}.ini |

ini の中身は `[home]` セクションの `folder = <パス>` の1項目だけ。

## 解決と初回ウィザード

- ini があり、記録されたホームが実在すればそれを使う（通常起動）。ini が無い、または記録されたホームが消えていれば初回扱い。ini を消せば次回は初回になる。
- 初回は3択のウィザードを出す: (1) ~/Documents/NeoCSCP/{machine}ROM/（推奨の既定）、(2) ~/Library/Application Support/NeoCSCP/{machine}ROM/、(3) 自分でフォルダを選ぶ（選択ダイアログの開始位置は .app の場所。ただし /Applications 配下ではユーザーのホーム側）。
- どの選択でもフォルダ一式（ホーム本体、CommonSourceCodeProject/、DISK/、CART/、TAPE/、CD/）を自動作成し、ini へ記録し、完了案内でホームのパスを示す。ロムは CommonSourceCodeProject/ へ、ディスクは DISK/ へ入れる。
- フォルダ選択で Cancel すると「You must choose home folder」の趣旨の Alert を出し、OK で終了する。ホームが決まるまでエミュレータ画面は出ない。
- 決まったホームは起動時に NEO_CSCP_X1_ROM_HOME として VM へ渡る。2回目以降はフロッピーピッカーの初期表示がホームの DISK/ になる。

## ホームフォルダを Finder で開く（Mac 版だけ）

- ウィザードの完了案内に「Open in Finder」ボタンを置く。
- メニューの Control グループの一番下に「Open Home Folder」を置く（シェル側で処理する Mac 専用コマンド。共通層には持ち込まない）。

## 検証の縫い目

- NEO_CSCP_HOME_CHOICE（documents / appsupport / custom:<パス> / cancel）: ウィザードの選択をダイアログなしで再現する。NEO_CSCP_HOME_ROOT: ユーザーホームの差し替え。どちらも検証専用で、通常起動では未設定。

## 旧方式（NeoCSCP/home シンボリックリンク）からの移行手順

常駐アプリの配置が壊れない順序:

1. 新しい常駐アプリを配備する（ラッパーが --home-ini を渡すようになる）。
2. 初回起動でウィザードが出る。「自分でフォルダを選ぶ」を選び、既存の NeoCSCP/home を選ぶ。これで ini に既存ホームが記録され、ロム配置はそのまま使える。
   - 代替: 起動前に ini を先に書いておくこともできる（ini の置き場に `[home]` と `folder = <NeoCSCP/home の絶対パス>`）。
3. 以後は ini で解決する。NeoCSCP/home のシンボリックリンク自体は、ホームとして記録されている間は実体として使われ続けるので消さない。別ホームへ移す場合は、移した後にリンクを外す。
