# draft-v7 メニューデータセットの分割保全

元の単一ファイル menu-draft.json は 105262378 バイトで、GitLab の単一 blob 上限（100 MiB）を超えるため、そのままではコミット・push できない。boss 裁定（2026-12-08「分割しろ、適宜分割しろ」）により、20 MiB ごとに分割して保全する。

- 元ファイル: persistent/menu/draft-v7/menu-draft.json
- 元サイズ: 105262378 バイト
- 元 SHA-256: 6d6df8d6a9caac7c2700d7dae1b46babe9458b52a2dcaa357f549b2f83fe5d3d

## 分割片

- part-aa: 20971520 バイト, SHA-256 efd9d2069abd5fcd4856ca2ce42b40461f538bfff1a22991d112571aa298f584
- part-ab: 20971520 バイト, SHA-256 0a5ecd50b031ea551cb5da280c2b10f2b87e358667b9141af71ea612233e89a5
- part-ac: 20971520 バイト, SHA-256 931456abd8bd095cae4538196422ba832b77e017818fb35aac92607c34167be6
- part-ad: 20971520 バイト, SHA-256 06ceec04d750f00ef083ef785bcd0510facad99ea238aea187daa1d0ec367f9b
- part-ae: 20971520 バイト, SHA-256 89a00bde24261edd405d671d18a390661d2893e347018b5d321e1fb8618f195a
- part-af: 404778 バイト, SHA-256 50cb2b9fbb2ab35582499524eae9c22d385ec4151831e3da54bb4c8407a856ab

## 復元

このフォルダで `cat part-* > ../menu-draft.json` とし、SHA-256 が上記の元ハッシュと一致することを確認する。
