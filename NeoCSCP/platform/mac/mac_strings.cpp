// The UI string table of the Mac shell (TEM-0156): data only.
// See mac_strings.hpp for the lookup and fallback rules.

#include "mac_strings.hpp"

#include <algorithm>
#include <vector>

namespace neo::mac {
namespace {

struct UiString {
  const char* id;
  const char* en;
  const char* ja;
};

// The shell's own UI strings.  The {name} placeholders are filled by
// the caller.  TEM-0253: the Japanese of the table is proofread (the
// texts of the wizard of the app's own GUI are written in kanji, like
// the older texts of the native wizard); the kanji they need is added
// to the charset of the font atlas by `mac_ui_ja_extra_charset`, so
// every text of the table renders in the canvas.
//
// TEM-0249: the rule of the kana writing is abolished.  Every Japanese
// text of the table is ordinary Japanese now: a word that has a kanji
// spelling is written with it (「使う」, 「入れる」, 「決定する」...), and the
// words that have no kanji spelling (the loanwords and the particles)
// stay as they are.
const UiString kUiStrings[] = {
    {"toast.color_vision", "Color Vision: {mode}", "色覚フィルタ: {mode}"},
    // TEM-0255: the joystick system icon reports its mode and the
    // connection state of the joypad with a toast.
    {"toast.joystick.mode", "Joystick: {mode}", "ジョイスティック: {mode}"},
    {"toast.joystick.connection", "Joystick: {state}", "ジョイスティック: {state}"},
    {"joystick.mode.not_permitted.en", "Not permitted", "使用不可"},
    {"joystick.mode.not_permitted.ja", "使用不可", "使用不可"},
    {"joystick.mode.permitted.en", "Permitted", "使用可能"},
    {"joystick.mode.permitted.ja", "使用可能", "使用可能"},
    {"joystick.mode.joykey.en", "JoyKey", "JoyKey"},
    {"joystick.mode.joykey.ja", "JoyKey", "JoyKey"},
    {"joystick.state.connected.en", "Connected", "接続済み"},
    {"joystick.state.connected.ja", "接続済み", "接続済み"},
    {"joystick.state.disconnected.en", "Not connected", "未接続"},
    {"joystick.state.disconnected.ja", "未接続", "未接続"},
    {"toast.mouse", "Mouse: {state}", "マウス: {state}"},
    {"toast.sound", "Sound: {state}", "サウンド: {state}"},
    {"mouse.state.on.en", "On", "ON"},
    {"mouse.state.on.ja", "ON", "ON"},
    {"mouse.state.off.en", "Off", "OFF"},
    {"mouse.state.off.ja", "OFF", "OFF"},
    {"sound.state.on.en", "On", "ON"},
    {"sound.state.on.ja", "ON", "ON"},
    {"sound.state.off.en", "Muted", "ミュート"},
    {"sound.state.off.ja", "ミュート", "ミュート"},
    {"toast.pcg", "PCG: {state}", "PCG: {state}"},
    {"pcg.state.on.en", "On", "ON"},
    {"pcg.state.on.ja", "ON", "ON"},
    {"pcg.state.off.en", "Off", "OFF"},
    {"pcg.state.off.ja", "OFF", "OFF"},
    {"toast.screenshot_saved", "Screenshot saved: {file}",
     "スクリーンショットを保存しました: {file}"},
    {"toast.screenshot_failed", "Screenshot failed",
     "スクリーンショットに失敗しました"},
    // TEM-0323: unimplemented system icons (Keyboard / Wallpaper / Midi)
    // remain gray from startup and show a localized not-implemented toast.
    {"toast.keyboard.unimplemented", "Keyboard: Not implemented yet",
     "キーボード: 現在未実装です"},
    {"toast.wallpaper.unimplemented", "Wallpaper: Not implemented yet",
     "壁紙: 現在未実装です"},
    {"toast.midi.unimplemented", "MIDI: Not implemented yet",
     "MIDI: 現在未実装です"},
    {"wizard.ask.title", "Choose the home folder for {machine}",
     "{machine} のホームフォルダを選んでください"},
    {"wizard.done.info",
     "Put your ROM and disk files in this folder:\n\n{home}\n\n"
     "ROM files go directly into it; disks go in DISK/.",
     "ROMファイルとディスクをこのフォルダに置いてください:\n\n{home}\n\n"
     "ROMファイルはこのフォルダに直接、ディスクは DISK/ へ置きます。"},
    {"wizard.ask.info",
     "The home folder holds this machine's ROM files and disks. "
     "You can change it later from the menu.",
     "ホームフォルダには、この機種のROMファイルとディスクを置きます。"
     "後からメニューから変更できます。"},
    {"wizard.ask.documents", "Use Documents Folder (Recommended)",
     "ドキュメントフォルダを使う (推奨)"},
    {"wizard.ask.app_support", "Use Application Support Folder",
     "Application Support フォルダを使う"},
    {"wizard.ask.choose", "Choose Folder...", "フォルダを選ぶ..."},
    {"wizard.panel.prompt", "Choose", "選ぶ"},
    {"wizard.done.title", "Your home folder is ready",
     "ホームフォルダの準備ができました"},
    {"wizard.done.open", "Open in Finder", "Finder で開く"},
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
    // are drawn into the overlay of the canvas, so their Japanese is
    // written in kanji (the charset of the font atlas carries the kanji
    // the table needs: see `mac_ui_ja_extra_charset`).
    {"wizard.title", "Home folder: {machine}", "ホームフォルダ選択 : {machine}"},
    // TEM-0253: the explanation of the first run (the wording of the
    // boss, the {machine} is the machine of the app).
    {"wizard.first_run.info",
     "{machine}.app has no {machine}.ini beside it, so one is created and "
     "the standard home folder is decided. Please choose one of the options "
     "below: the home folder holds the ROM files, the fonts and the disk "
     "images.",
     "{machine}.app と同一パスに {machine}.ini が無いため、生成及び、規定の"
     "ホームフォルダを決定します、下記の選択肢から選んでください、"
     "ホームフォルダには、ロムやフォント、ディスクイメージ等を配置します"},
    // TEM-0253: the legend of the keys.  It sits inside the panel, at its
    // bottom, and it is drawn as large as the content of the dialog.
    {"wizard.legend",
     "[↑] [↓] Choose a folder  [Enter] Confirm the home folder",
     "[↑] [↓] フォルダの選択  [Enter] ホームフォルダの決定"},
    {"wizard.list.use_current", "Use this folder", "このフォルダを使う"},
    {"wizard.list.documents", "Documents folder", "ドキュメントフォルダ"},
    {"wizard.list.app_support", "Application Support folder",
     "Application Support フォルダ"},
    // TEM-0253: the two texts the instruction named.  The row of the typed
    // path is not offered at the first run any more (the shape of the boss),
    // but the coinages are gone: the texts are proper Japanese now.
    {"wizard.list.custom_path", "Type another path", "別のパスを入力する"},
    {"wizard.list.use_path", "Use the typed path", "入力したパスを使う"},
    {"wizard.list.back", "Choose another folder", "別のフォルダを選ぶ"},
    {"wizard.list.open", "Open in Finder", "Finder で開く"},
    {"wizard.list.continue", "Continue", "続ける"},
    {"wizard.list.check_again", "Check again", "もう一度調べる"},
    {"wizard.list.retry", "Try again", "もう一度試す"},
    {"wizard.list.quit", "Quit", "終了する"},
    {"wizard.missing.info",
     "The ROM/FONT files of {machine} are missing. Put the files you "
     "dumped from your own {machine} into this folder.",
     "{machine} の ROM/FONT ファイルがありません。自分の {machine} から"
     "吸い出したファイルをこのフォルダに入れてください。"},
    {"wizard.missing.generic",
     "{machine} needs a ROM. Put the ROM/FONT files you dumped from your "
     "own {machine} into this folder.",
     "{machine} の ROM が必要です。自分の {machine} から吸い出した "
     "ROM/FONT ファイルをこのフォルダに入れてください。"},
    {"wizard.done.message",
     "The home folder is set. The machine starts from it.",
     "ホームフォルダを決定しました。マシンはこのフォルダから始まります。"},
    // TEM-0253: the quit confirmation of the app's own GUI (the same
    // drawing path as the wizard).
    {"quit.title", "Quit the application?", "アプリケーションを終了しますか?"},
    {"quit.cancel", "Keep Running", "続行する"},
    {"quit.confirm", "Quit", "終了する"},
    {"quit.legend",
     "[↑] [↓] Choose  [Enter] Decide  [Esc] Cancel",
     "[↑] [↓] 選択  [Enter] 決定  [Esc] キャンセル"},
    // TEM-0290: blank-disk creation dialog and overwrite warning dialog.
    {"create.title.floppy", "Create Blank Floppy Disk",
     "ブランク・フロッピーディスクの作成"},
    {"create.title.hard_disk", "Create Blank Hard Disk",
     "ブランク・ハードディスクの作成"},
    {"create.label.name", "Name:", "名前:"},
    {"create.button.create", "Create", "作成"},
    {"create.error.name_required",
     "Enter a file name (folders are selected from the list)",
     "ファイル名を入力してください（フォルダはリストから選びます）"},
    {"create.error.folder_exists", "A folder already uses that name",
     "同じ名前のフォルダが既に存在します"},
    {"create.overwrite.title", "A file with that name already exists",
     "同じ名前のファイルが既に存在します"},
    {"create.overwrite.message",
     "Overwrite {name} and create a blank disk?",
     "{name} を上書きしてブランクディスクを作りますか？"},
    {"create.overwrite.overwrite", "Overwrite", "上書きする"},
    {"create.overwrite.cancel", "Cancel", "キャンセル"},
    {"create.overwrite.legend",
     "[↑] [↓] Choose  [Enter] Confirm  [Esc] Cancel",
     "[↑] [↓] 選択  [Enter] 決定  [Esc] キャンセル"},
    // TEM-0291: the in-app dialogs of the Host > Input items (the shape of
    // the dialogs IDD_JOYTOKEY and IDD_JOYSTICK of the Windows original).
    {"joyto_key.title", "Joystick To Keyboard", "ジョイスティックをキーボードへ"},
    {"joyto_key.enable", "Enable Joystick To Keyboard",
     "ジョイスティックをキーボードに換算する"},
    {"joyto_key.type_cursor", "Cursor Key", "カーソルキー"},
    {"joyto_key.type_numpad4", "NumPad Key (4-Directions)", "テンキー (4方向)"},
    {"joyto_key.type_numpad8", "NumPad Key (8-Directions)", "テンキー (8方向)"},
    {"joyto_key.numpad5", "Press NumPad 5 To Release Stick",
     "テンキー5でスティックを解除する"},
    {"joyto_key.button", "Button #{n}", "ボタン #{n}"},
    {"joyto_key.ok", "OK", "OK"},
    {"joyto_key.reset", "Reset", "リセット"},
    {"joyto_key.none", "(None)", "(なし)"},
    {"joyto_key.capture", "Press a key", "キーを押してください"},
    {"volume.title", "Volume", "音量"},
    {"volume.reset", "Reset", "リセット"},
    {"volume.error", "Save failed. Press OK to retry.", "保存失敗。OKで再試行。"},
    {"mouse.settings.title", "Mouse Settings", "マウス設定"},
    {"mouse.settings.mouse", "Mouse sensitivity", "マウス感度"},
    {"mouse.settings.wheel", "Wheel sensitivity", "ホイール感度"},
    {"margin.title", "Screen Margin", "画面マージン"},
    {"margin.top", "Top", "上"},
    {"margin.bottom", "Bottom", "下"},
    {"margin.left", "Left", "左"},
    {"margin.right", "Right", "右"},
    {"margin.ok", "OK", "OK"},
    {"margin.cancel", "Cancel", "キャンセル"},
    {"settings.legend", "[HTAB] Switch [↑] [↓] Choose [Enter] Decide [Esc] Cancel",
     "[HTAB] 切替 [↑] [↓] 選択 [Enter] 決定 [Esc] キャンセル"},
    {"joyto_key.legend", "[↑] [↓] Choose  [Enter] Decide  [Esc] Cancel",
     "[↑] [↓] 選択  [Enter] 決定  [Esc] キャンセル"},
    {"joystick.title1", "Joystick #1", "ジョイスティック #1"},
    {"joystick.title2", "Joystick #2", "ジョイスティック #2"},
    {"joystick.button", "Button #{n}", "ボタン #{n}"},
    {"joystick.legend", "[↑] [↓] Choose  [Enter] Decide  [Esc] Cancel",
     "[↑] [↓] 選択  [Enter] 決定  [Esc] キャンセル"},
};

// The Japanese labels of the menu, keyed by the English label.
//
// TEM-0249: the rule of the kana writing is abolished.  The labels are
// ordinary Japanese now: a word that has a kanji spelling is written with
// it (「終了」, 「挿入」, 「再生」...), and the loanwords and the words that
// have no kanji spelling stay as they are (「コントロール」, 「リセット」...).
// The labels are drawn into the menu of the canvas, and the charset of
// the atlas of the menu carries the kanji of the labels (the blocks of the
// ideographs, TEM-0249).  Labels that read the same in Japanese (proper
// nouns, numbers, units) are not listed.
const std::map<std::string, std::string> kMenuLabelsJa = {
    {"Control", "コントロール"},
    {"Reset", "リセット"},
    {"Full Speed", "フルスピード"},
    {"Drive VM in M1/R/W Cycle", "M1/R/WサイクルでVMを動かす"},
    {"Paste", "ペースト"},
    {"Stop", "ストップ"},
    {"Romaji to Kana", "ローマ字からかなへ"},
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
    {"Close Debugger", "デバッガを閉じる"},
    {"Exit", "終了"},
    {"Insert", "挿入"},
    {"Eject", "イジェクト"},
    {"Insert Blank 2D Disk", "ブランク2Dディスクを挿入"},
    {"Insert Blank 2DD Disk", "ブランク2DDディスクを挿入"},
    {"Insert Blank 2HD Disk", "ブランク2HDディスクを挿入"},
    {"Write Protected", "ライトプロテクト"},
    {"Correct Timing", "タイミングを調整する"},
    {"Ignore CRC Errors", "CRCエラーを無視する"},
    {"Recent", "最近"},
    {"Play", "再生"},
    {"Rec", "録音"},
    {"Play Button", "再生ボタン"},
    {"Stop Button", "ストップボタン"},
    {"Fast Forward", "早送り"},
    {"Fast Rewind", "巻き戻し"},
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
    {"Volume", "音量"},
    {"Play FDD Noise", "FDDノイズを鳴らす"},
    {"Play CMT Noise", "CMTノイズを鳴らす"},
    {"Play CMT Signal", "CMTシグナルを鳴らす"},
    {"Play CMT Voice", "CMTボイスを鳴らす"},
    {"Display", "ディスプレイ"},
    {"High Resolution", "ハイレゾ"},
    {"Standard", "スタンダード"},
    {"Scanline", "スキャンライン"},
    {"Printer", "プリンタ"},
    {"Write Printer to File", "プリンタをファイルへ"},
    {"None", "なし"},
    {"Serial", "シリアル"},
    {"Physical Comm Port", "Commポート"},
    {"Named Pipe", "ネームドパイプ"},
    {"MIDI Device", "MIDIデバイス"},
    {"Host", "ホスト"},
    {"Rec Movie", "ムービー録画"},
    {"Rec Sound", "サウンド録音"},
    {"Capture Screen", "スクリーンキャプチャ"},
    {"Mouse", "マウス"},
    {"Mouse Sensitive 0", "マウス感度 0"},
    {"Mouse Sensitive 1", "マウス感度 1"},
    {"Mouse Sensitive 2", "マウス感度 2"},
    {"Mouse Sensitive 3", "マウス感度 3"},
    {"Mouse Sensitive 4", "マウス感度 4"},
    {"Mouse Sensitive 5", "マウス感度 5"},
    {"Mouse Sensitive 6", "マウス感度 6"},
    {"Mouse Sensitive 7", "マウス感度 7"},
    {"Mouse Sensitive 8", "マウス感度 8"},
    {"Mouse Sensitive 9", "マウス感度 9"},
    {"Mouse Sensitive 10", "マウス感度 10"},
    {"Screen", "スクリーン"},
    {"Rotate 0deg", "回転 0度"},
    {"Rotate +90deg", "回転 +90度"},
    {"Rotate 180deg", "回転 180度"},
    {"Rotate -90deg", "回転 -90度"},
    {"H System Icon Size", "システムアイコンサイズ (横)"},
    {"H File Icon Size", "ファイルアイコンサイズ (横)"},
    {"V System Icon Size", "システムアイコンサイズ (縦)"},
    {"V File Icon Size", "ファイルアイコンサイズ (縦)"},
    {"Screen Top Margin", "スクリーン上マージン"},
    {"Screen Bottom Margin", "スクリーン下マージン"},
    {"Screen Left Margin", "スクリーン左マージン"},
    {"Screen Right Margin", "スクリーン右マージン"},
    {"Mouse Settings", "マウス設定"},
    {"Screen Margin", "画面マージン"},
    {"Maximize Screen", "画面最大化描画"},
    {"Filter", "フィルタ"},
    {"Green Filter", "グリーンフィルタ"},
    {"RGB Filter", "RGBフィルタ"},
    {"Blur Filter", "ブラーフィルタ"},
    {"DOT Mode", "DOTモード"},
    {"SuperImpose Mode", "スーパーインポーズモード"},
    {"Switch On / Off", "オン/オフ"},
    {"Realtime Mix", "リアルタイムミックス"},
    {"Light Weight Mix", "軽量ミックス"},
    {"Volume", "ボリューム"},
    {"Input", "入力"},
    {"Joystick #1", "ジョイスティック #1"},
    {"Joystick #2", "ジョイスティック #2"},
    {"Joystick To Keyboard", "ジョイスティックをキーボードに"},
    {"Wait Vsync", "Vsync待ち"},
    {"Use DirectInput", "DirectInputを使う"},
    {"Disable Windows 8 DWM", "Windows 8 DWMを無効にする"},
    {"Show Status Bar", "ステータスバーを表示する"},
    {"Bilinear", "バイリニア"},
    {"Nearest", "ニアレスト"},
    {"Draw Method", "描画方式"},
    {"Auto", "オート"},
    {"Direct", "ダイレクト"},
    {"Open Home Folder", "ホームフォルダを開く"},
    {"Language", "言語"},
    {"System Default", "システム標準"},
    // TEM-0249: the base label of the radio of the Japanese language is
    // written in kana in the menu data (it is the label of the language
    // itself, so the data of the menu names it in Japanese), and the
    // Japanese locale shows the ordinary spelling of it.
    {"にほんご", "日本語"},
};

const std::map<std::string, std::string> kMenuLabelsNone;

// The codepoints of a UTF-8 text.
std::vector<std::uint32_t> decode_utf8(const std::string& text) {
  std::vector<std::uint32_t> out;
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t codepoint = 0;
    std::size_t length = 0;
    if (lead < 0x80) {
      codepoint = lead;
      length = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      codepoint = lead & 0x1Fu;
      length = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      codepoint = lead & 0x0Fu;
      length = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      codepoint = lead & 0x07u;
      length = 4;
    } else {
      codepoint = lead;
      length = 1;
    }
    if (index + length > text.size()) break;
    for (std::size_t i = 1; i < length; ++i) {
      codepoint = (codepoint << 6) |
                  (static_cast<unsigned char>(text[index + i]) & 0x3Fu);
    }
    out.push_back(codepoint);
    index += length;
  }
  return out;
}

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

std::vector<std::string> mac_ui_string_ids() {
  std::vector<std::string> ids;
  ids.reserve(sizeof(kUiStrings) / sizeof(kUiStrings[0]));
  for (const UiString& entry : kUiStrings) ids.push_back(entry.id);
  return ids;
}

// The codepoints the Japanese texts of the table need beyond the
// charset of the atlas of the menu (the kanji).  TEM-0253: the texts of
// the dialogs of the app's own GUI are written in kanji, so the atlas
// has to carry them.
std::vector<std::uint32_t> mac_ui_ja_extra_charset() {
  std::vector<std::uint32_t> out;
  for (const UiString& entry : kUiStrings) {
    for (const std::uint32_t codepoint : decode_utf8(entry.ja)) {
      if (codepoint <= 0x7E) continue;
      if (codepoint >= 0x3000 && codepoint <= 0x30FF) continue;
      if (std::find(out.begin(), out.end(), codepoint) == out.end()) {
        out.push_back(codepoint);
      }
    }
  }
  return out;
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
