// The UI string table of the Mac shell (TEM-0156): data only.
// See mac_strings.hpp for the lookup and fallback rules.

#include "mac_strings.hpp"

#include <vector>

namespace neo::mac {
namespace {

struct UiString {
  const char* id;
  const char* en;
  const char* ja;
};

// The shell's own UI strings.  The {name} placeholders are filled by
// the caller.  The toast texts render through the menu font atlas,
// so their Japanese is kana; the wizard texts are native dialogs and
// use ordinary Japanese.
const UiString kUiStrings[] = {
    {"toast.color_vision", "Color Vision: {mode}", "色覚フィルタ: {mode}"},
    {"toast.screenshot_saved", "Screenshot saved: {file}",
     "スクリーンショットをほぞんした: {file}"},
    {"toast.screenshot_failed", "Screenshot failed",
     "スクリーンショットにしっぱいした"},
    {"wizard.ask.title", "Choose the home folder for {machine}",
     "{machine} のホームフォルダを選んでください"},
    {"wizard.done.info",
     "Put your ROM and disk files in this folder:\n\n{home}\n\n"
     "ROM files go directly into it; disks go in DISK/.",
     "ROMファイルとディスクはこのフォルダに置いてください:\n\n{home}\n\n"
     "ROMファイルはこのフォルダに直接、ディスクは DISK/ へ置きます。"},
    {"wizard.ask.info",
     "The home folder holds this machine's ROM files and disks. "
     "You can change it later from the menu.",
     "ホームフォルダには、この機種のROMファイルとディスクを置きます。"
     "あとでメニューから変更できます。"},
    {"wizard.ask.documents", "Use Documents Folder (Recommended)",
     "ドキュメントフォルダを使う「おすすめ」"},
    {"wizard.ask.app_support", "Use Application Support Folder",
     "Application Supportフォルダを使う"},
    {"wizard.ask.choose", "Choose Folder...", "フォルダを選ぶ..."},
    {"wizard.panel.prompt", "Choose", "選ぶ"},
    {"wizard.done.title", "Your home folder is ready",
     "ホームフォルダの準備ができました"},
    {"wizard.done.open", "Open in Finder", "Finderで開く"},
    {"wizard.done.ok", "OK", "OK"},
    {"wizard.must.title", "You must choose home folder",
     "ホームフォルダを選んでください"},
    {"wizard.must.info",
     "NeoCSCP needs a home folder for ROM files and disks, so it "
     "will now quit. Start it again to choose one.",
     "NeoCSCPにはROMファイルとディスクのためのホームフォルダが"
     "必要なので、終了します。もう一度起動して選んでください。"},
    {"wizard.must.ok", "OK", "OK"},
    {"assets.ask.title", "Some required files are missing",
     "必要なファイルが足りません"},
    {"assets.ask.info",
     "NeoCSCP needs these files in {folder}:\n\n{files}\n\n"
     "Download the compatible ROM and fonts now?",
     "次のファイルを {folder} に置く必要があります:\n\n{files}\n\n"
     "互換ROM/FONTをダウンロードしますか？"},
    {"assets.ask.download", "Download", "ダウンロードする"},
    {"assets.ask.cancel", "Cancel", "キャンセル"},
    {"assets.progress.title", "Downloading", "ダウンロード中"},
    {"assets.progress.info", "Downloading the compatible ROM and fonts...",
     "互換ROM/FONTをダウンロードしています..."},
    {"assets.need.title", "Required files", "必要なファイル"},
    {"assets.need.info",
     "Put these files in {folder} and start again:\n\n{files}",
     "次のファイルを {folder} に入れて、もう一度起動してください:\n\n{files}"},
    {"assets.need.generic",
     "{machine} needs a ROM.\n\nPut the ROM/FONT files you dumped from "
     "your own {machine} into {folder} and start again.",
     "{machine} の ROM が必要です。\n\n"
     "自分が所有する実機から吸い出した ROM/FONT ファイルを {folder} に"
     "入れて、もう一度起動してください。"},
    {"assets.need.ok", "OK", "OK"},
    // TEM-0241: the home folder wizard of the app's own GUI.  These texts
    // are drawn into the overlay of the canvas, so their Japanese is kana
    // only (the atlas of the menu font carries no kanji).
    {"wizard.title", "Home folder: {machine}", "ホームフォルダ: {machine}"},
    {"wizard.legend",
     "Arrow keys: choose | Enter: decide | Double-click: decide | Esc: cancel",
     "カーソルキー: せんたく   Enter: けってい   "
     "ダブルクリック: けってい   Esc: キャンセル"},
    {"wizard.list.use_current", "Use this folder", "このフォルダをつかう"},
    {"wizard.list.documents", "Documents folder", "ドキュメントフォルダ"},
    {"wizard.list.app_support", "Application Support folder",
     "Application Support フォルダ"},
    {"wizard.list.parent", "Parent folder", "おやのフォルダ"},
    {"wizard.list.custom_path", "Type another path", "べつのパスを うちゅうする"},
    {"wizard.list.use_path", "Use the typed path", "うちゅうしたパスをつかう"},
    {"wizard.list.back", "Choose another folder", "べつのフォルダを えらぶ"},
    {"wizard.list.open", "Open in Finder", "Finderでひらく"},
    {"wizard.list.continue", "Continue", "つづける"},
    {"wizard.list.check_again", "Check again", "もういちど しらべる"},
    {"wizard.list.retry", "Try again", "もういちど"},
    {"wizard.list.quit", "Quit", "おわる"},
    {"wizard.missing.info",
     "The ROM/FONT files of {machine} are missing. Put the files you "
     "dumped from your own {machine} into this folder.",
     "{machine} の ROM/FONT ファイルが ありません。 自分の {machine} から "
     "吸い出した ファイルを このフォルダに いれてください。"},
    {"wizard.missing.generic",
     "{machine} needs a ROM. Put the ROM/FONT files you dumped from your "
     "own {machine} into this folder.",
     "{machine} の ROM が ひつようです。 自分の {machine} から 吸い出した "
     "ROM/FONT ファイルを このフォルダに いれてください。"},
    {"wizard.done.message",
     "The home folder is set. The machine starts from it.",
     "ホームフォルダを けっていしました。 マシンは このフォルダから はじまります。"},
};

// The Japanese labels of the menu, keyed by the English label.
// Kana only (the atlas charset has no kanji).  Labels that read the
// same in Japanese (proper nouns, numbers, units) are not listed.
const std::map<std::string, std::string> kMenuLabelsJa = {
    {"Control", "コントロール"},
    {"Reset", "リセット"},
    {"Full Speed", "フルスピード"},
    {"Drive VM in M1/R/W Cycle", "M1/R/WサイクルでVMをうごかす"},
    {"Paste", "ペースト"},
    {"Stop", "ストップ"},
    {"Romaji to Kana", "ローマじから かなへ"},
    {"Save State", "ステートセーブ"},
    {"State 0", "ステート 0"},
    {"State 1", "ステート 1"},
    {"State 2", "ステート 2"},
    {"State 3", "ステート 3"},
    {"State 4", "ステート 4"},
    {"State 5", "ステート 5"},
    {"State 6", "ステート 6"},
    {"State 7", "ステート 7"},
    {"State 8", "ステート 8"},
    {"State 9", "ステート 9"},
    {"Load State", "ステートロード"},
    {"Debug Main CPU", "メインCPUデバッグ"},
    {"Debug Sub CPU", "サブCPUデバッグ"},
    {"Debug Keyboard CPU", "キーボードCPUデバッグ"},
    {"Close Debugger", "デバッガをとじる"},
    {"Exit", "おわる"},
    {"Insert", "いれる"},
    {"Eject", "イジェクト"},
    {"Insert Blank 2D Disk", "ブランク2Dディスクをいれる"},
    {"Insert Blank 2DD Disk", "ブランク2DDディスクをいれる"},
    {"Insert Blank 2HD Disk", "ブランク2HDディスクをいれる"},
    {"Write Protected", "ライトプロテクト"},
    {"Correct Timing", "タイミングをあわせる"},
    {"Ignore CRC Errors", "CRCエラーをむしする"},
    {"Recent", "さいきん"},
    {"Play", "さいせい"},
    {"Rec", "ろくおん"},
    {"Play Button", "さいせいボタン"},
    {"Stop Button", "ストップボタン"},
    {"Fast Forward", "はやおくり"},
    {"Fast Rewind", "まきもどし"},
    {"APSS Forward", "APSSフォワード"},
    {"APSS Rewind", "APSSリワインド"},
    {"Waveform Shaper", "ウェーブフォームシェイパー"},
    {"Mount", "マウント"},
    {"Unmount", "アンマウント"},
    {"Mount Blank 20MB Disk", "ブランク20MBディスクをマウント"},
    {"Boot Device", "ブートデバイス"},
    {"Keyboard", "キーボード"},
    {"Keyboard Mode A", "キーボードモード A"},
    {"Keyboard Mode B", "キーボードモード B"},
    {"Sound", "サウンド"},
    {"Play FDD Noise", "FDDノイズをならす"},
    {"Play CMT Noise", "CMTノイズをならす"},
    {"Play CMT Signal", "CMTシグナルをならす"},
    {"Play CMT Voice", "CMTボイスをならす"},
    {"Display", "ディスプレイ"},
    {"High Resolution", "ハイレゾ"},
    {"Standard", "スタンダード"},
    {"Scanline", "スキャンライン"},
    {"Printer", "プリンタ"},
    {"Write Printer to File", "プリンタをファイルへ"},
    {"None", "なし"},
    {"Serial", "シリアル"},
    {"Physical Comm Port", "Commポート「ぶつり」"},
    {"Named Pipe", "ネームドパイプ"},
    {"MIDI Device", "MIDIデバイス"},
    {"Host", "ホスト"},
    {"Rec Movie", "ムービーろくが"},
    {"Rec Sound", "サウンドろくおん"},
    {"Capture Screen", "スクリーンキャプチャ"},
    {"Mouse", "マウス"},
    {"Mouse Sensitive 0", "マウスかんど 0"},
    {"Mouse Sensitive 1", "マウスかんど 1"},
    {"Mouse Sensitive 2", "マウスかんど 2"},
    {"Mouse Sensitive 3", "マウスかんど 3"},
    {"Mouse Sensitive 4", "マウスかんど 4"},
    {"Mouse Sensitive 5", "マウスかんど 5"},
    {"Mouse Sensitive 6", "マウスかんど 6"},
    {"Mouse Sensitive 7", "マウスかんど 7"},
    {"Mouse Sensitive 8", "マウスかんど 8"},
    {"Mouse Sensitive 9", "マウスかんど 9"},
    {"Mouse Sensitive 10", "マウスかんど 10"},
    {"Screen", "スクリーン"},
    {"Rotate 0deg", "かいてん 0ど"},
    {"Rotate +90deg", "かいてん +90ど"},
    {"Rotate 180deg", "かいてん 180ど"},
    {"Rotate -90deg", "かいてん -90ど"},
    {"H System Icon Size", "システムアイコンサイズ「よこ」"},
    {"H File Icon Size", "ファイルアイコンサイズ「よこ」"},
    {"V System Icon Size", "システムアイコンサイズ「たて」"},
    {"V File Icon Size", "ファイルアイコンサイズ「たて」"},
    {"Screen Top Margin", "スクリーンうえマージン"},
    {"Screen Bottom Margin", "スクリーンしたマージン"},
    {"Filter", "フィルタ"},
    {"Green Filter", "グリーンフィルタ"},
    {"RGB Filter", "RGBフィルタ"},
    {"Blur Filter", "ブラーフィルタ"},
    {"DOT Mode", "DOTモード"},
    {"SuperImpose Mode", "スーパーインポーズモード"},
    {"Switch On / Off", "オン/オフ"},
    {"Realtime Mix", "リアルタイムミックス"},
    {"Light Weight Mix", "ライトミックス"},
    {"Volume", "ボリューム"},
    {"Input", "インプット"},
    {"Joystick #1", "ジョイスティック #1"},
    {"Joystick #2", "ジョイスティック #2"},
    {"Joystick To Keyboard", "ジョイスティックをキーボードに"},
    {"Wait Vsync", "Vsyncまち"},
    {"Use DirectInput", "DirectInputをつかう"},
    {"Disable Windows 8 DWM", "Windows 8 DWMをむこうにする"},
    {"Show Status Bar", "ステータスバーをみせる"},
    {"Bilinear", "バイリニア"},
    {"Nearest", "ニアレスト"},
    {"Draw Method", "えがきかた"},
    {"Auto", "オート"},
    {"Direct", "ダイレクト"},
    {"Open Home Folder", "ホームフォルダをひらく"},
    {"Language", "げんご"},
    {"System Default", "システムのきてい"},
};

const std::map<std::string, std::string> kMenuLabelsNone;

}  // namespace

std::string mac_ui_string(const std::string& id, const std::string& locale) {
  const UiString* en_entry = nullptr;
  for (const UiString& entry : kUiStrings) {
    if (id != entry.id) continue;
    if (locale == "ja") return entry.ja;
    return entry.en;
  }
  (void)en_entry;
  // Unknown id: the en text does not exist either.  Return the id
  // only as a last resort; the unit checks keep the table complete,
  // so a shipping string never reaches this line.
  return id;
}

const std::map<std::string, std::string>& mac_menu_label_overrides(
    const std::string& locale) {
  if (locale == "ja") return kMenuLabelsJa;
  return kMenuLabelsNone;
}

std::string mac_resolve_ui_locale(const std::string& system_language,
                                  const std::string& setting) {
  if (setting == "ja" || setting == "en") return setting;
  if (system_language == "ja" || system_language.rfind("ja-", 0) == 0 ||
      system_language.rfind("ja_", 0) == 0) {
    return "ja";
  }
  return "en";
}

}  // namespace neo::mac
