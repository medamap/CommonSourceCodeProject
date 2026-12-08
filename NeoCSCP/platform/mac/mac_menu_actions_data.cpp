// The menu action table of the Mac version.
//
// This file is generated.  Do not edit it by hand: the writer of
// the table is tools/neocscp/menu/generate_macos_menu_actions.py,
// and the reproducer of the ticket runs the generator and compares
// the result with this file.
//
// source: persistent/menu/draft-v7/menu-draft.json
// source sha256: 6d6df8d6a9caac7c2700d7dae1b46babe9458b52a2dcaa357f549b2f83fe5d3d
// dataset: persistent/resource-labels/labels.json
// dataset sha256: c7a6ed332effa2cc21406a00b729c4e7509bd91188efa590155a8971b0d1c3e1
// dataset: persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json
// dataset sha256: 6198672c78729251a0bd48c4e789bfc9c79158000e05093cd90e101bd95ed190

#include "mac_menu_actions_data.hpp"

namespace neo::mac {
namespace {

// The radio groups of the menu: the members of a group are the commands
// of the contiguous range of the numeric identifiers of the group, and
// the value of the configuration selects the checked member.
const neo::MenuActionGroup kMenuActionGroups[] = {
    {0, "cpu_power:ID_CPU_POWER0", "cpu_power", 40011, 40015, {"ID_CPU_POWER0", "ID_CPU_POWER1", "ID_CPU_POWER2", "ID_CPU_POWER3", "ID_CPU_POWER4"}},
    {1, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", "mouse_sensitivity", 45520, 45530, {"ID_MOUSE_SENSITIVE_0", "ID_MOUSE_SENSITIVE_1", "ID_MOUSE_SENSITIVE_2", "ID_MOUSE_SENSITIVE_3", "ID_MOUSE_SENSITIVE_4", "ID_MOUSE_SENSITIVE_5", "ID_MOUSE_SENSITIVE_6", "ID_MOUSE_SENSITIVE_7", "ID_MOUSE_SENSITIVE_8", "ID_MOUSE_SENSITIVE_9", "ID_MOUSE_SENSITIVE_10"}},
    {2, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", "screen_bottom_margin", 45170, 45179, {"ID_SCREEN_BOTTOM_MARGIN_0", "ID_SCREEN_BOTTOM_MARGIN_30", "ID_SCREEN_BOTTOM_MARGIN_60", "ID_SCREEN_BOTTOM_MARGIN_90", "ID_SCREEN_BOTTOM_MARGIN_120", "ID_SCREEN_BOTTOM_MARGIN_150", "ID_SCREEN_BOTTOM_MARGIN_180", "ID_SCREEN_BOTTOM_MARGIN_210", "ID_SCREEN_BOTTOM_MARGIN_240", "ID_SCREEN_BOTTOM_MARGIN_270"}},
    {3, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", "screen_horizontal_file_iconsize", 45300, 45307, {"ID_SCREEN_HF_ICON_SIZE_12", "ID_SCREEN_HF_ICON_SIZE_19", "ID_SCREEN_HF_ICON_SIZE_26", "ID_SCREEN_HF_ICON_SIZE_33", "ID_SCREEN_HF_ICON_SIZE_40", "ID_SCREEN_HF_ICON_SIZE_47", "ID_SCREEN_HF_ICON_SIZE_54", "ID_SCREEN_HF_ICON_SIZE_61"}},
    {4, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", "screen_horizontal_system_iconsize", 45200, 45207, {"ID_SCREEN_HS_ICON_SIZE_12", "ID_SCREEN_HS_ICON_SIZE_19", "ID_SCREEN_HS_ICON_SIZE_26", "ID_SCREEN_HS_ICON_SIZE_33", "ID_SCREEN_HS_ICON_SIZE_40", "ID_SCREEN_HS_ICON_SIZE_47", "ID_SCREEN_HS_ICON_SIZE_54", "ID_SCREEN_HS_ICON_SIZE_61"}},
    {5, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", "screen_top_margin", 45190, 45199, {"ID_SCREEN_TOP_MARGIN_0", "ID_SCREEN_TOP_MARGIN_30", "ID_SCREEN_TOP_MARGIN_60", "ID_SCREEN_TOP_MARGIN_90", "ID_SCREEN_TOP_MARGIN_120", "ID_SCREEN_TOP_MARGIN_150", "ID_SCREEN_TOP_MARGIN_180", "ID_SCREEN_TOP_MARGIN_210", "ID_SCREEN_TOP_MARGIN_240", "ID_SCREEN_TOP_MARGIN_270"}},
    {6, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", "screen_vertical_file_iconsize", 45500, 45507, {"ID_SCREEN_VF_ICON_SIZE_12", "ID_SCREEN_VF_ICON_SIZE_19", "ID_SCREEN_VF_ICON_SIZE_26", "ID_SCREEN_VF_ICON_SIZE_33", "ID_SCREEN_VF_ICON_SIZE_40", "ID_SCREEN_VF_ICON_SIZE_47", "ID_SCREEN_VF_ICON_SIZE_54", "ID_SCREEN_VF_ICON_SIZE_61"}},
    {7, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", "screen_vertical_system_iconsize", 45400, 45407, {"ID_SCREEN_VS_ICON_SIZE_12", "ID_SCREEN_VS_ICON_SIZE_19", "ID_SCREEN_VS_ICON_SIZE_26", "ID_SCREEN_VS_ICON_SIZE_33", "ID_SCREEN_VS_ICON_SIZE_40", "ID_SCREEN_VS_ICON_SIZE_47", "ID_SCREEN_VS_ICON_SIZE_54", "ID_SCREEN_VS_ICON_SIZE_61"}},
    {8, "shader_type:ID_FILTER_NONE", "shader_type", 41401, 41404, {"ID_FILTER_NONE", "ID_FILTER_BLUR", "ID_FILTER_RGB", "ID_FILTER_GREEN"}},
    {9, "sound_frequency:ID_SOUND_FREQ0", "sound_frequency", 41501, 41508, {"ID_SOUND_FREQ0", "ID_SOUND_FREQ1", "ID_SOUND_FREQ2", "ID_SOUND_FREQ3", "ID_SOUND_FREQ4", "ID_SOUND_FREQ5", "ID_SOUND_FREQ6", "ID_SOUND_FREQ7"}},
    {10, "sound_latency:ID_SOUND_LATE0", "sound_latency", 41511, 41515, {"ID_SOUND_LATE0", "ID_SOUND_LATE1", "ID_SOUND_LATE2", "ID_SOUND_LATE3", "ID_SOUND_LATE4"}},
    {11, "sound_strict_rendering:ID_SOUND_STRICT_RENDER", "sound_strict_rendering", 41521, 41522, {"ID_SOUND_STRICT_RENDER", "ID_SOUND_LIGHT_RENDER"}},
};

// The commands of the menu of the Mac version.
const neo::MenuActionSpec kMenuActionSpecs[] = {
    {"ID_RESET", 40001, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kReset, 0, {MenuEffect::kNone}},
    {"ID_CPU_POWER0", 40011, MenuActionKind::kRadio, "cpu_power:ID_CPU_POWER0", 0, "cpu_power", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_CPU_POWER1", 40012, MenuActionKind::kRadio, "cpu_power:ID_CPU_POWER0", 1, "cpu_power", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_CPU_POWER2", 40013, MenuActionKind::kRadio, "cpu_power:ID_CPU_POWER0", 2, "cpu_power", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_CPU_POWER3", 40014, MenuActionKind::kRadio, "cpu_power:ID_CPU_POWER0", 3, "cpu_power", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_CPU_POWER4", 40015, MenuActionKind::kRadio, "cpu_power:ID_CPU_POWER0", 4, "cpu_power", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_FULL_SPEED", 40016, MenuActionKind::kCheck, "", 0, "full_speed", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_DRIVE_VM_IN_OPECODE", 40017, MenuActionKind::kCheck, "", 0, "drive_vm_in_opecode", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_AUTOKEY_START", 40021, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kAutoKeyStart, 0, {MenuEffect::kNone}},
    {"ID_AUTOKEY_STOP", 40022, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kAutoKeyStop, 0, {MenuEffect::kNone}},
    {"ID_ROMAJI_TO_KANA", 40023, MenuActionKind::kCheck, "", 0, "romaji_to_kana", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kSetAutoKeyChar}},
    {"ID_SAVE_STATE0", 40051, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 0, {MenuEffect::kNone}},
    {"ID_SAVE_STATE1", 40052, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 1, {MenuEffect::kNone}},
    {"ID_SAVE_STATE2", 40053, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 2, {MenuEffect::kNone}},
    {"ID_SAVE_STATE3", 40054, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 3, {MenuEffect::kNone}},
    {"ID_SAVE_STATE4", 40055, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 4, {MenuEffect::kNone}},
    {"ID_SAVE_STATE5", 40056, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 5, {MenuEffect::kNone}},
    {"ID_SAVE_STATE6", 40057, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 6, {MenuEffect::kNone}},
    {"ID_SAVE_STATE7", 40058, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 7, {MenuEffect::kNone}},
    {"ID_SAVE_STATE8", 40059, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 8, {MenuEffect::kNone}},
    {"ID_SAVE_STATE9", 40060, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kSaveState, 9, {MenuEffect::kNone}},
    {"ID_LOAD_STATE0", 40061, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 0, {MenuEffect::kNone}},
    {"ID_LOAD_STATE1", 40062, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 1, {MenuEffect::kNone}},
    {"ID_LOAD_STATE2", 40063, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 2, {MenuEffect::kNone}},
    {"ID_LOAD_STATE3", 40064, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 3, {MenuEffect::kNone}},
    {"ID_LOAD_STATE4", 40065, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 4, {MenuEffect::kNone}},
    {"ID_LOAD_STATE5", 40066, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 5, {MenuEffect::kNone}},
    {"ID_LOAD_STATE6", 40067, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 6, {MenuEffect::kNone}},
    {"ID_LOAD_STATE7", 40068, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 7, {MenuEffect::kNone}},
    {"ID_LOAD_STATE8", 40069, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 8, {MenuEffect::kNone}},
    {"ID_LOAD_STATE9", 40070, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kLoadState, 9, {MenuEffect::kNone}},
    {"ID_OPEN_DEBUGGER0", 40031, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kOpenDebugger, 0, {MenuEffect::kNone}},
    {"ID_OPEN_DEBUGGER1", 40032, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kOpenDebugger, 1, {MenuEffect::kNone}},
    {"ID_OPEN_DEBUGGER2", 40033, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kOpenDebugger, 2, {MenuEffect::kNone}},
    {"ID_CLOSE_DEBUGGER", 40039, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kCloseDebugger, 0, {MenuEffect::kNone}},
    {"ID_EXIT", 40040, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kExit, 0, {MenuEffect::kNone}},
    {"ID_VM_MONITOR_SCANLINE", 41139, MenuActionKind::kCheck, "", 0, "scan_line", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_HOST_REC_MOVIE_60FPS", 41201, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kRecordMovie, 0, {MenuEffect::kNone}},
    {"ID_HOST_REC_MOVIE_30FPS", 41202, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kRecordMovie, 1, {MenuEffect::kNone}},
    {"ID_HOST_REC_MOVIE_15FPS", 41203, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kRecordMovie, 2, {MenuEffect::kNone}},
    {"ID_HOST_REC_SOUND", 41204, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kRecordSound, 0, {MenuEffect::kNone}},
    {"ID_HOST_REC_STOP", 41205, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kRecordStop, 0, {MenuEffect::kNone}},
    {"ID_HOST_CAPTURE_SCREEN", 41206, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kCaptureScreen, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_10", 45530, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 10, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_9", 45529, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 9, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_8", 45528, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 8, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_7", 45527, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 7, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_6", 45526, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 6, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_5", 45525, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 5, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_4", 45524, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 4, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_3", 45523, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 3, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_2", 45522, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 2, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_1", 45521, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 1, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_MOUSE_SENSITIVE_0", 45520, MenuActionKind::kRadio, "mouse_sensitivity:ID_MOUSE_SENSITIVE_0", 0, "mouse_sensitivity", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_ROTATE_0", 41367, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_ROTATE_90", 41368, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_ROTATE_180", 41369, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_ROTATE_270", 41370, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_12", 45200, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 0, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_19", 45201, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 1, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_26", 45202, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 2, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_33", 45203, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 3, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_40", 45204, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 4, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_47", 45205, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 5, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_54", 45206, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 6, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HS_ICON_SIZE_61", 45207, MenuActionKind::kRadio, "screen_horizontal_system_iconsize:ID_SCREEN_HS_ICON_SIZE_12", 7, "screen_horizontal_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_12", 45300, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 0, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_19", 45301, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 1, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_26", 45302, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 2, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_33", 45303, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 3, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_40", 45304, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 4, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_47", 45305, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 5, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_54", 45306, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 6, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_HF_ICON_SIZE_61", 45307, MenuActionKind::kRadio, "screen_horizontal_file_iconsize:ID_SCREEN_HF_ICON_SIZE_12", 7, "screen_horizontal_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_12", 45400, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 0, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_19", 45401, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 1, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_26", 45402, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 2, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_33", 45403, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 3, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_40", 45404, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 4, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_47", 45405, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 5, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_54", 45406, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 6, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VS_ICON_SIZE_61", 45407, MenuActionKind::kRadio, "screen_vertical_system_iconsize:ID_SCREEN_VS_ICON_SIZE_12", 7, "screen_vertical_system_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_12", 45500, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 0, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_19", 45501, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 1, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_26", 45502, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 2, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_33", 45503, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 3, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_40", 45504, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 4, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_47", 45505, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 5, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_54", 45506, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 6, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_VF_ICON_SIZE_61", 45507, MenuActionKind::kRadio, "screen_vertical_file_iconsize:ID_SCREEN_VF_ICON_SIZE_12", 7, "screen_vertical_file_iconsize", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SCREEN_TOP_MARGIN_0", 45190, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 0, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_30", 45191, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 30, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_60", 45192, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 60, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_90", 45193, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 90, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_120", 45194, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 120, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_150", 45195, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 150, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_180", 45196, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 180, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_210", 45197, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 210, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_240", 45198, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 240, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_TOP_MARGIN_270", 45199, MenuActionKind::kRadio, "screen_top_margin:ID_SCREEN_TOP_MARGIN_0", 270, "screen_top_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_0", 45170, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 0, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_30", 45171, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 30, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_60", 45172, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 60, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_90", 45173, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 90, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_120", 45174, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 120, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_150", 45175, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 150, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_180", 45176, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 180, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_210", 45177, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 210, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_240", 45178, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 240, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_SCREEN_BOTTOM_MARGIN_270", 45179, MenuActionKind::kRadio, "screen_bottom_margin:ID_SCREEN_BOTTOM_MARGIN_0", 270, "screen_bottom_margin", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kClearScreen}},
    {"ID_FILTER_GREEN", 41404, MenuActionKind::kRadio, "shader_type:ID_FILTER_NONE", 3, "shader_type", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_FILTER_RGB", 41403, MenuActionKind::kRadio, "shader_type:ID_FILTER_NONE", 2, "shader_type", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_FILTER_BLUR", 41402, MenuActionKind::kRadio, "shader_type:ID_FILTER_NONE", 1, "shader_type", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_FILTER_NONE", 41401, MenuActionKind::kRadio, "shader_type:ID_FILTER_NONE", 0, "shader_type", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_FILTER_DOT", 41410, MenuActionKind::kCheck, "", 0, "shader_dot", MenuCheckPredicate::kEqualsOne, MenuCheckRule::kFlip, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_FILTER_SUPERIMPOSE", 41411, MenuActionKind::kCheck, "", 0, "shader_superimpose", MenuCheckPredicate::kGreaterZero, MenuCheckRule::kCycle, 3, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SOUND_ON", 45510, MenuActionKind::kCheck, "", 0, "sound_on", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_SOUND_FREQ0", 41501, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 0, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ1", 41502, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 1, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ2", 41503, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 2, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ3", 41504, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 3, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ4", 41505, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 4, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ5", 41506, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 5, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ6", 41507, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 6, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_FREQ7", 41508, MenuActionKind::kRadio, "sound_frequency:ID_SOUND_FREQ0", 7, "sound_frequency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LATE0", 41511, MenuActionKind::kRadio, "sound_latency:ID_SOUND_LATE0", 0, "sound_latency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LATE1", 41512, MenuActionKind::kRadio, "sound_latency:ID_SOUND_LATE0", 1, "sound_latency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LATE2", 41513, MenuActionKind::kRadio, "sound_latency:ID_SOUND_LATE0", 2, "sound_latency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LATE3", 41514, MenuActionKind::kRadio, "sound_latency:ID_SOUND_LATE0", 3, "sound_latency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LATE4", 41515, MenuActionKind::kRadio, "sound_latency:ID_SOUND_LATE0", 4, "sound_latency", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_STRICT_RENDER", 41521, MenuActionKind::kRadio, "sound_strict_rendering:ID_SOUND_STRICT_RENDER", 1, "sound_strict_rendering", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_LIGHT_RENDER", 41522, MenuActionKind::kRadio, "sound_strict_rendering:ID_SOUND_STRICT_RENDER", 0, "sound_strict_rendering", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_SOUND_VOLUME", 41523, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    // TEM-0291: the three items of the Host > Input popup are wired.
    // "Joystick To Keyboard" is a check item: its check mark follows
    // `use_joy_to_key` of the core config, and the click opens the in-app
    // dialog of the conversion (the shape of the original, which opens the
    // dialog IDD_JOYTOKEY).
    {"ID_INPUT_JOYSTICK0", 41601, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_INPUT_JOYSTICK1", 41602, MenuActionKind::kCommand, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_INPUT_JOYTOKEY", 41609, MenuActionKind::kCheck, "", 0, "use_joy_to_key", MenuCheckPredicate::kNonZero, MenuCheckRule::kToggle, 0, MenuCommandAction::kNone, 0, {MenuEffect::kUpdateConfig}},
    {"ID_HOST_WAIT_VSYNC", 41209, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_HOST_USE_DINPUT", 41210, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_HOST_DISABLE_DWM", 41211, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
    {"ID_HOST_SHOW_STATUS_BAR", 41212, MenuActionKind::kUnsupported, "", 0, "", MenuCheckPredicate::kNonZero, MenuCheckRule::kNone, 0, MenuCommandAction::kNone, 0, {MenuEffect::kNone}},
};

} // namespace

const std::vector<neo::MenuActionSpec>& mac_menu_action_specs() {
  static const std::vector<MenuActionSpec> specs(
      std::begin(kMenuActionSpecs), std::end(kMenuActionSpecs));
  return specs;
}

const std::vector<neo::MenuActionGroup>& mac_menu_action_groups() {
  static const std::vector<MenuActionGroup> groups(
      std::begin(kMenuActionGroups), std::end(kMenuActionGroups));
  return groups;
}

} // namespace neo::mac
