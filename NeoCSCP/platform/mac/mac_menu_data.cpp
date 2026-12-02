// The menu table of the Mac version.
//
// This file is generated.  Do not edit it by hand: the writer of
// the table is tools/neocscp/menu/generate_macos_menu.py, and the
// reproducer of the ticket runs the generator and compares the
// result with this file.
//
// source: persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json
// source sha256: 6198672c78729251a0bd48c4e789bfc9c79158000e05093cd90e101bd95ed190
// dataset: persistent/menu/draft-v7/menu-draft.json
// dataset sha256: b0e60741cf32452df8bb25de74efab07dab93b11390e336ad6659c947e85a7de

#include "mac_menu_data.hpp"

#include <vector>

namespace neo::mac {
namespace {

// The nodes of the menu, in the display order of the proposal: the
// roots first, then the children of every node in the ordinal order.
const MacMenuNodeData kMenuNodes[] = {
    {"android-menu-node:7ebcb079e3a5ce4787b451195e992d353bb862f709b3555847c165002d8c3575", "Control", MacMenuNodeKind::Popup, "", -1, 0, true},
    {"android-menu-node:4f0892ad68bfd34a07b8542db0648c4151421afbdbd797aeb69c28669673ece9", "Reset", MacMenuNodeKind::Command, "ID_RESET", 0, 0, true},
    {"android-menu-node:0faa082f538588273a1d1323d5bbcc67099f5ecdba11d986973366204b3099c0", "NMI", MacMenuNodeKind::Command, "ID_SPECIAL_RESET", 0, 1, false},
    {"android-menu-node:19fbec0d87fa5afcd72b70674e5fe21a63cb6b5973dd5f1ee8108bf6656f905a", "CPU x1", MacMenuNodeKind::Command, "ID_CPU_POWER0", 0, 2, true},
    {"android-menu-node:070a50cedbbb57f7feb32bc4197b3c0521efb3e92712c3e7436e138afb220e0a", "CPU x2", MacMenuNodeKind::Command, "ID_CPU_POWER1", 0, 3, true},
    {"android-menu-node:72fecb5b782d0073e4866b5ae0238ead36e23074b0a11dc44e742f8d54915a94", "CPU x4", MacMenuNodeKind::Command, "ID_CPU_POWER2", 0, 4, true},
    {"android-menu-node:05f5ee7b43a7fad70e00958bc8c576ad0277a10a7a861f11d642ec6c992f84ce", "CPU x8", MacMenuNodeKind::Command, "ID_CPU_POWER3", 0, 5, true},
    {"android-menu-node:90f92c7bf1cdc688df307afa9ae96135e604c3774f8c28a5bfe4c5b2e57c96f6", "CPU x16", MacMenuNodeKind::Command, "ID_CPU_POWER4", 0, 6, true},
    {"android-menu-node:e133feff0878cc94effcb5ac38d8b0bf296a63b74c472d62c3617a8fa475b043", "Full Speed", MacMenuNodeKind::Command, "ID_FULL_SPEED", 0, 7, true},
    {"android-menu-node:16d0ebfa621d758f0a1d7c93922d20c88faf4af6ccc26d10b67665627d65b793", "Drive VM in M1/R/W Cycle", MacMenuNodeKind::Command, "ID_DRIVE_VM_IN_OPECODE", 0, 8, true},
    {"android-menu-node:4a162d351ec46ea3e5fa32051c7c84f38c31030425a17e7ce01827b9f51906f3", "Paste", MacMenuNodeKind::Command, "ID_AUTOKEY_START", 0, 9, true},
    {"android-menu-node:7789034fd9096ddde348795de92e26cd66ea67b3edc47b20d5de3c40597a82d9", "Stop", MacMenuNodeKind::Command, "ID_AUTOKEY_STOP", 0, 10, true},
    {"android-menu-node:5078eb77162cfb011053bbebafbdd5a9ce7797d94be58970970f28ed4138eb04", "Romaji to Kana", MacMenuNodeKind::Command, "ID_ROMAJI_TO_KANA", 0, 11, true},
    {"android-menu-node:ff4a1809f8c4fccfaa6c72341b5e4443fc2e8cf1e9f1dd5ea674c417218fd706", "Save State", MacMenuNodeKind::Popup, "", 0, 12, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=0", "State 0", MacMenuNodeKind::Command, "ID_SAVE_STATE0", 13, 0, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=1", "State 1", MacMenuNodeKind::Command, "ID_SAVE_STATE1", 13, 1, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=2", "State 2", MacMenuNodeKind::Command, "ID_SAVE_STATE2", 13, 2, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=3", "State 3", MacMenuNodeKind::Command, "ID_SAVE_STATE3", 13, 3, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=4", "State 4", MacMenuNodeKind::Command, "ID_SAVE_STATE4", 13, 4, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=5", "State 5", MacMenuNodeKind::Command, "ID_SAVE_STATE5", 13, 5, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=6", "State 6", MacMenuNodeKind::Command, "ID_SAVE_STATE6", 13, 6, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=7", "State 7", MacMenuNodeKind::Command, "ID_SAVE_STATE7", 13, 7, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=8", "State 8", MacMenuNodeKind::Command, "ID_SAVE_STATE8", 13, 8, true},
    {"android-menu-node:812454edc451a6c06a7a77e85ac43955153ae6605d816aefc1882195566faa75@i=9", "State 9", MacMenuNodeKind::Command, "ID_SAVE_STATE9", 13, 9, true},
    {"android-menu-node:7986907e789cca6697bbc759e456194c0725f95e2bf1ae4081a9e0a617d9b2bd", "Load State", MacMenuNodeKind::Popup, "", 0, 13, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=0", "State 0", MacMenuNodeKind::Command, "ID_LOAD_STATE0", 24, 0, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=1", "State 1", MacMenuNodeKind::Command, "ID_LOAD_STATE1", 24, 1, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=2", "State 2", MacMenuNodeKind::Command, "ID_LOAD_STATE2", 24, 2, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=3", "State 3", MacMenuNodeKind::Command, "ID_LOAD_STATE3", 24, 3, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=4", "State 4", MacMenuNodeKind::Command, "ID_LOAD_STATE4", 24, 4, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=5", "State 5", MacMenuNodeKind::Command, "ID_LOAD_STATE5", 24, 5, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=6", "State 6", MacMenuNodeKind::Command, "ID_LOAD_STATE6", 24, 6, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=7", "State 7", MacMenuNodeKind::Command, "ID_LOAD_STATE7", 24, 7, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=8", "State 8", MacMenuNodeKind::Command, "ID_LOAD_STATE8", 24, 8, true},
    {"android-menu-node:0ccab44527a44e7c613812f98bce933b2841278619f23c7b677657140e7ce9a9@i=9", "State 9", MacMenuNodeKind::Command, "ID_LOAD_STATE9", 24, 9, true},
    {"android-menu-node:ba258afaf4d84e38ed5bbd6530f9486e11c62d7b80945a003a1fea6bafdc2ca4", "Debug Main CPU", MacMenuNodeKind::Command, "ID_OPEN_DEBUGGER0", 0, 14, true},
    {"android-menu-node:d4d66205f8339b7bdf9a80c17e2441074a0f59826bbfa01761e05bc25eb3a3a7", "Debug Sub CPU", MacMenuNodeKind::Command, "ID_OPEN_DEBUGGER1", 0, 15, true},
    {"android-menu-node:abb0ec8a1086abafaf5f75120bd0f7945a3df6243f84b2b0243505b4ff251e14", "Debug Keyboard CPU", MacMenuNodeKind::Command, "ID_OPEN_DEBUGGER2", 0, 16, true},
    {"android-menu-node:33a422b5d5a782a8c90701e338410b956f95524631d77e6c072e7d7d55001ccb", "Close Debugger", MacMenuNodeKind::Command, "ID_CLOSE_DEBUGGER", 0, 17, true},
    {"android-menu-node:42a4d328aaf6415efad725ad3f18b36d3a536f605698580c1c957dfd49cba705", "Exit", MacMenuNodeKind::Command, "ID_EXIT", 0, 18, true},
    {"android-menu-node:fa61e0cd9b0c035e79a4c34c30f46cf86cef58acb63d2bb5f4f5244b48a06481", "FD0", MacMenuNodeKind::Popup, "", -1, 1, true},
    {"android-menu-node:d26d111c3ca4fb91dd50f02e178cde90f1ccd17ff67c452d088805084a77365c", "Insert", MacMenuNodeKind::Command, "ID_OPEN_FD1", 40, 0, false},
    {"android-menu-node:a481bff2d21bd648ccfb071d0108a551368fac104708e794ca22cb29ef7c611b", "Eject", MacMenuNodeKind::Command, "ID_CLOSE_FD1", 40, 1, false},
    {"android-menu-node:de01805a84439d7d94c705aa08a79d2695ac77e96af088e270ff3c33816e0789", "Insert Blank 2D Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2D_FD1", 40, 2, false},
    {"android-menu-node:fb023bcf8bbcd5e6ad8437fc13585a61d525588dd22ccc7a3e0e12ec2cbf410d", "Insert Blank 2DD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2DD_FD1", 40, 3, false},
    {"android-menu-node:68184e0c84114a34d60dbf77e9fe9287972148e5b693adf94feb443b44ed65eb", "Insert Blank 2HD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2HD_FD1", 40, 4, false},
    {"android-menu-node:d2553cc68789b5622e1bc32c8d703d10d8edd5e3f4d79e6c01e0c5bcb41aa0f8", "Write Protected", MacMenuNodeKind::Command, "ID_WRITE_PROTECT_FD1", 40, 5, false},
    {"android-menu-node:f35047c6661cd1ce8a2da311ffab549b5235c57b6f1cc420323a00a138370264", "Correct Timing", MacMenuNodeKind::Command, "ID_CORRECT_TIMING_FD1", 40, 6, false},
    {"android-menu-node:22314e22631dab1df011bf8ed814101dba6c8aa61088ecc4f1b7e5300acef065", "Ignore CRC Errors", MacMenuNodeKind::Command, "ID_IGNORE_CRC_FD1", 40, 7, false},
    {"android-menu-node:7c6fd5a0494cc9eec27f7be81ec3b467a8fc241f19e6215b813f82d05cadf195", "Recent", MacMenuNodeKind::Command, "ID_RECENT_FD1", 40, 8, false},
    {"android-menu-node:bbcb9c6003def4b5a5986cc5f764f45e41e132e28d9b95cc2e9113f8b027e018", "FD1", MacMenuNodeKind::Popup, "", -1, 2, true},
    {"android-menu-node:95288eafe15a83eaa7495b2d7f1d1614437e5ed76f3599bfcdd23cf6e51112b6", "Insert", MacMenuNodeKind::Command, "ID_OPEN_FD2", 50, 0, false},
    {"android-menu-node:4c84102c2ef374b9c33c3bea1d4c4a31cd59c539b7c01f8c53965d7b1b06ff5f", "Eject", MacMenuNodeKind::Command, "ID_CLOSE_FD2", 50, 1, false},
    {"android-menu-node:9fc6807df9393ff760f36fb2b34920272743d27fda3b70a0f7035d2b1ba0af1c", "Insert Blank 2D Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2D_FD2", 50, 2, false},
    {"android-menu-node:24fe7e4c544883164f795b189bc6e5efc0453820850c8384bc51f536fa76536c", "Insert Blank 2DD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2DD_FD2", 50, 3, false},
    {"android-menu-node:c0f1a5bbbd866c3cdd88b23e274addea7c273050b034e6e5f42ed9be177f2a23", "Insert Blank 2HD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2HD_FD2", 50, 4, false},
    {"android-menu-node:c5581d0328a545ff617ff7d5af19d3abe29f1f5ce8e2af22b5067d1c113eb183", "Write Protected", MacMenuNodeKind::Command, "ID_WRITE_PROTECT_FD2", 50, 5, false},
    {"android-menu-node:4501504c70e83e0c850a50b5a87dc9a1f279a868fb3509c25f9374770a12e369", "Correct Timing", MacMenuNodeKind::Command, "ID_CORRECT_TIMING_FD2", 50, 6, false},
    {"android-menu-node:9e68a2b75d0269a2e329a7736facfcea14d9a993ab8e54d15a796f57c639ecd4", "Ignore CRC Errors", MacMenuNodeKind::Command, "ID_IGNORE_CRC_FD2", 50, 7, false},
    {"android-menu-node:bf4140a4dbd0e87bdc9c75b1b1a1e677370fad667b2108de9b886f4af9501fdc", "Recent", MacMenuNodeKind::Command, "ID_RECENT_FD2", 50, 8, false},
    {"android-menu-node:7d0cf258cc306bfef471c082b9bffea398246458454c880573778dfc320c33bf", "FD2", MacMenuNodeKind::Popup, "", -1, 3, true},
    {"android-menu-node:43d0809d9f64430e3d296537692cbe22e6edb86893a78cad7a6b15016c71c990", "Insert", MacMenuNodeKind::Command, "ID_OPEN_FD3", 60, 0, false},
    {"android-menu-node:b8a347f85c251738b5735141cf71b339f3617c462ce1e3b31871545ac990534e", "Eject", MacMenuNodeKind::Command, "ID_CLOSE_FD3", 60, 1, false},
    {"android-menu-node:41c37790bc0c31032d326fd66dcf1b954d65f5e9f2948e0f5a796d461617a449", "Insert Blank 2D Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2D_FD3", 60, 2, false},
    {"android-menu-node:8836794fa883ddd6b44b8bd513055cdb29374ea841d65eef2e6eb69256360de9", "Insert Blank 2DD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2DD_FD3", 60, 3, false},
    {"android-menu-node:e16ea2fd0ddcffe43049e9497ae9ea4b713a2403f43a6680e64867917808bb2b", "Insert Blank 2HD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2HD_FD3", 60, 4, false},
    {"android-menu-node:8977f9e860800713b5e126cda024e12043f2f446cc31a8c1218c79fec1c14be9", "Write Protected", MacMenuNodeKind::Command, "ID_WRITE_PROTECT_FD3", 60, 5, false},
    {"android-menu-node:223b70a0da73a9082193f821901a9c0d3a39db9e20c378d0848d071cb1a1e0ad", "Correct Timing", MacMenuNodeKind::Command, "ID_CORRECT_TIMING_FD3", 60, 6, false},
    {"android-menu-node:3edf423f7380c19914b23f6f9e6e13a4ba69073fa31ed2b272e3ed9f1252b22a", "Ignore CRC Errors", MacMenuNodeKind::Command, "ID_IGNORE_CRC_FD3", 60, 7, false},
    {"android-menu-node:5a07edb6fd0500b06cebe5e53e673f444caccfb4d6ceb023d5897c2b8fedabd4", "Recent", MacMenuNodeKind::Command, "ID_RECENT_FD3", 60, 8, false},
    {"android-menu-node:c710c0d765ba4fe00a26ad72472d3807f1a28e3dda1b893a2270d91099e58b88", "FD3", MacMenuNodeKind::Popup, "", -1, 4, true},
    {"android-menu-node:5365bfc0b5cc45e4ca077196bb5fd4f526a12a321a4a77c2aa4b56419e517ab0", "Insert", MacMenuNodeKind::Command, "ID_OPEN_FD4", 70, 0, false},
    {"android-menu-node:9b62710a6762a585c0405886588dd3bc7fb07ed18e735e063274e3a160379633", "Eject", MacMenuNodeKind::Command, "ID_CLOSE_FD4", 70, 1, false},
    {"android-menu-node:1b510af1bb74947eaf4466cb76957e66be6ce8e7fc4f3c9d16ce105285025b5a", "Insert Blank 2D Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2D_FD4", 70, 2, false},
    {"android-menu-node:88e9d4c6ead54b940c0d773362a53222db334ed4647144061f7fac7988fff665", "Insert Blank 2DD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2DD_FD4", 70, 3, false},
    {"android-menu-node:36f1306a833cbee5b636c98d415a07a940c4c02d158971b31385afa56816c158", "Insert Blank 2HD Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_2HD_FD4", 70, 4, false},
    {"android-menu-node:8b30dd73f30e41c4de2f2319756d5cdf661b1118f0e0b4c8bd75a2862026829a", "Write Protected", MacMenuNodeKind::Command, "ID_WRITE_PROTECT_FD4", 70, 5, false},
    {"android-menu-node:3316ab8823e08c515c5e060f0850b48fea054c8d5f956b2f5225e0a595f93044", "Correct Timing", MacMenuNodeKind::Command, "ID_CORRECT_TIMING_FD4", 70, 6, false},
    {"android-menu-node:24ba6f7c96d0de93f4a46ead99a14752e115f6dd2b0f741025ec0cf784fc50b0", "Ignore CRC Errors", MacMenuNodeKind::Command, "ID_IGNORE_CRC_FD4", 70, 7, false},
    {"android-menu-node:6f19c637d7b32210891502a01d8e64c54cfb0a05b3ed283eaedd391a3c7ea79e", "Recent", MacMenuNodeKind::Command, "ID_RECENT_FD4", 70, 8, false},
    {"android-menu-node:2716d69976c263ec43e03a525cb1aa83fb10f29f16ed32e586af547a7b9f57c8", "CMT", MacMenuNodeKind::Popup, "", -1, 5, true},
    {"android-menu-node:0004ed04172896749f4d286c47b65b1a289844cd6f1d75ccc15bf661321a1856", "Play", MacMenuNodeKind::Command, "ID_PLAY_TAPE1", 80, 0, false},
    {"android-menu-node:20ab9eed95d93d53c7dfb5cda0aa789e69423c70e7c688757dc210616b938da7", "Rec", MacMenuNodeKind::Command, "ID_REC_TAPE1", 80, 1, false},
    {"android-menu-node:7d7251172aae4a53cb61636cea02c4cf94975fe12594e4661484f9ee9335d33f", "Eject", MacMenuNodeKind::Command, "ID_CLOSE_TAPE1", 80, 2, false},
    {"android-menu-node:a5d7854a0f5963deaf18352925422a22272eb15c79f143819a2cd0357e1c8dc4", "Play Button", MacMenuNodeKind::Command, "ID_PLAY_BUTTON1", 80, 3, false},
    {"android-menu-node:3d2d90b747c619b8f7cb1965ab5dbd9723509f30f3ef7fd0ed2d350df08da957", "Stop Button", MacMenuNodeKind::Command, "ID_STOP_BUTTON1", 80, 4, false},
    {"android-menu-node:af3ad48852525fb6d2080c1991b1da05925aa67031f3eb2ad4c50be964116870", "Fast Forward", MacMenuNodeKind::Command, "ID_FAST_FORWARD1", 80, 5, false},
    {"android-menu-node:38e9f77946903949fb9edbd6fd75df79eafd75fa2be4cab1bfdf591436a78c7b", "Fast Rewind", MacMenuNodeKind::Command, "ID_FAST_REWIND1", 80, 6, false},
    {"android-menu-node:83c3ffa59af17fa6451268239ac6c928f19e02126b7ed20e9e00d811bdac73e0", "APSS Forward", MacMenuNodeKind::Command, "ID_APSS_FORWARD1", 80, 7, false},
    {"android-menu-node:78c4a875eae0cb44e485a9982f4f9622c15d830fe388752a34c0d1dfb0c1c128", "APSS Rewind", MacMenuNodeKind::Command, "ID_APSS_REWIND1", 80, 8, false},
    {"android-menu-node:862b8c72756c9b96da8a906f90f9dc72fd248e6b2313d436c32812820f206972", "Waveform Shaper", MacMenuNodeKind::Command, "ID_USE_WAVE_SHAPER1", 80, 9, false},
    {"android-menu-node:3902508f0037c42d52282dd1e65642c6ebb80f596bd569e4a1b3330065c8576f", "Recent", MacMenuNodeKind::Command, "ID_RECENT_TAPE1", 80, 10, false},
    {"android-menu-node:33f95c3124527e3bafdd745d192f2bc6d53ebe9bdf95b4d6bb7afcbd6f6ce79f", "HD0", MacMenuNodeKind::Popup, "", -1, 6, true},
    {"android-menu-node:f1db5f422072814555109deb4615a850315ca7a8d7254e96ddb9ef9e55ff63c6", "Mount", MacMenuNodeKind::Command, "ID_OPEN_HD1", 92, 0, false},
    {"android-menu-node:4f0227a45efdc4a530df4ea17a844dba75eb3bbbe3afbc96fa51ccd3af19bbd6", "Unmount", MacMenuNodeKind::Command, "ID_CLOSE_HD1", 92, 1, false},
    {"android-menu-node:4979c791fa35440d3e3e97381afd85f8fd20a5ef618230bdbe42439909b6f5cf", "Mount Blank 20MB Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_20MB_HD1", 92, 2, false},
    {"android-menu-node:c0b7eb2b6405de52b5fbb02fce53f8d431a9772e5f37253f69ddc484563f7eb1", "Recent", MacMenuNodeKind::Command, "ID_RECENT_HD1", 92, 3, false},
    {"android-menu-node:f140d7cfa014df708dfde71f9d19f70bc801dad28ad6efa5bcb3f3081ad5578c", "HD1", MacMenuNodeKind::Popup, "", -1, 7, true},
    {"android-menu-node:0e99a75ef99781c4627011aeac33609e6f20dc632ed921fe79313b017fce3d74", "Mount", MacMenuNodeKind::Command, "ID_OPEN_HD2", 97, 0, false},
    {"android-menu-node:d56426d3fd8f631f22b314e77274e38dc10a2b43c44f192633c21f4d2089d90f", "Unmount", MacMenuNodeKind::Command, "ID_CLOSE_HD2", 97, 1, false},
    {"android-menu-node:64e7e68f00b7bc956d713127932afe37ebba247d36a1759ee5afe79d656b4a35", "Mount Blank 20MB Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_20MB_HD2", 97, 2, false},
    {"android-menu-node:b01c4bee54cce655d06196adfdab5e6c6c6efd975a94e3977a21a2d71a7e9935", "Recent", MacMenuNodeKind::Command, "ID_RECENT_HD2", 97, 3, false},
    {"android-menu-node:6036bafe7704b39533d568ed34a4cfb4bd3518fb0853f365d64b1d00a9ec5da2", "HD2", MacMenuNodeKind::Popup, "", -1, 8, true},
    {"android-menu-node:414c6e224339e02018b8922815fe7fa661d1b4dabab53b3b70da3428f626b6eb", "Mount", MacMenuNodeKind::Command, "ID_OPEN_HD3", 102, 0, false},
    {"android-menu-node:9faa759da0a6cc8419a20db9d10d423a7decf984047a09a1b7b89d54fddf116c", "Unmount", MacMenuNodeKind::Command, "ID_CLOSE_HD3", 102, 1, false},
    {"android-menu-node:5052bf483b936fc27c782e1dac8b941515e2e6066a806a6f09cdd7989b1dcf19", "Mount Blank 20MB Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_20MB_HD3", 102, 2, false},
    {"android-menu-node:35ebb0b1340c0a4af73950e34e4a033f48c4f04dd8b711013736c296cb53831d", "Recent", MacMenuNodeKind::Command, "ID_RECENT_HD3", 102, 3, false},
    {"android-menu-node:542e7bd7bbbb112c4e8c622ae3a342009f0e090144d74e50701d3b39ebfb726e", "HD3", MacMenuNodeKind::Popup, "", -1, 9, true},
    {"android-menu-node:d1cfc9da3ba11a1e47aa48113cb12e46e44907aa0597e680772eb166acae58c0", "Mount", MacMenuNodeKind::Command, "ID_OPEN_HD4", 107, 0, false},
    {"android-menu-node:b1f8ed01b94f2972d433a7c73275e2a77658c6ac89f1363549fd438ebcbbac0c", "Unmount", MacMenuNodeKind::Command, "ID_CLOSE_HD4", 107, 1, false},
    {"android-menu-node:fdb1bdcaf34f789c8c5782fb20ff70a731ac5d9c590a82e41faa93cba5871c9b", "Mount Blank 20MB Disk", MacMenuNodeKind::Command, "ID_OPEN_BLANK_20MB_HD4", 107, 2, false},
    {"android-menu-node:51d67465783aa314883a7d5e6894e5d02a4f5d0ef66cf6d66546201198b0dadc", "Recent", MacMenuNodeKind::Command, "ID_RECENT_HD4", 107, 3, false},
    {"android-menu-node:020e06209f958a4e9a7b5adc1508d06736652bf82142c47082817e89e3db0315", "Device", MacMenuNodeKind::Popup, "", -1, 10, true},
    {"android-menu-node:ce348734b4f6b4fcaf2aaa409847167f605ccf49a2598d124b40af0445f17a7e", "Boot Device", MacMenuNodeKind::Popup, "", 112, 0, true},
    {"android-menu-node:4eb6ecc13bff6381c1a9bf9b0fc1700db1681f03ab6a75ab6e7c19c15ba03723", "5/3-inch 2D", MacMenuNodeKind::Command, "ID_VM_DRIVE_TYPE0", 113, 0, false},
    {"android-menu-node:8338d47cbc854fb5a6456bdfb319cbee3c3c3589795495b3678f0ca447378b30", "5/3-inch 2DD", MacMenuNodeKind::Command, "ID_VM_DRIVE_TYPE1", 113, 1, false},
    {"android-menu-node:6593a237b44540a95d79d0c1cd11c07dc492ceb0eeefbbb49a8f9a3cd6fd4235", "5/3-inch 2HD", MacMenuNodeKind::Command, "ID_VM_DRIVE_TYPE2", 113, 2, false},
    {"android-menu-node:4868bbb249d3b7a481459e31997ab65babea7353cddeb2003bec5f21cabf219b", "8-inch 1S", MacMenuNodeKind::Command, "ID_VM_DRIVE_TYPE6", 113, 3, false},
    {"android-menu-node:052eaf704938d316801e4092dca3d5a790c4b98354d1d9364393e5db4c0a71b0", "HARD DISK", MacMenuNodeKind::Command, "ID_VM_DRIVE_TYPE7", 113, 4, false},
    {"android-menu-node:450a9630bad56b54832cac103b452010e017ed10e6432a67cc335ecf42f6c2ea", "Keyboard", MacMenuNodeKind::Popup, "", 112, 1, true},
    {"android-menu-node:917f08e8d7742f54e3503ffe719d063047ae3b873bf3e67009c2d1b4006b80b3", "Keyboard Mode A", MacMenuNodeKind::Command, "ID_VM_KEYBOARD_TYPE0", 119, 0, false},
    {"android-menu-node:04313f6c119d7803338f3486ea938d65c9e42a2071c5d1d8a3ca02b407005400", "Keyboard Mode B", MacMenuNodeKind::Command, "ID_VM_KEYBOARD_TYPE1", 119, 1, false},
    {"android-menu-node:63fb98f61491cc06228bf74790220ee561413daf690e4dfbdda48ecb92d4ed42", "Sound", MacMenuNodeKind::Popup, "", 112, 2, true},
    {"android-menu-node:756808313877ec74e2e2da49190938c4913892a41b198017d719d2acb7d941c8", "PSG", MacMenuNodeKind::Command, "ID_VM_SOUND_TYPE0", 122, 0, false},
    {"android-menu-node:9369e4ea3d07fcdb63e31fe63c6856a97ed7e9a483bf33f2aec31bde3f902f27", "CZ-8BS1 x1", MacMenuNodeKind::Command, "ID_VM_SOUND_TYPE1", 122, 1, false},
    {"android-menu-node:0cf168a2c736c6e379e7d633f102c4746fb8a5437f642d3ae421b052c5438dfb", "CZ-8BS1 x2", MacMenuNodeKind::Command, "ID_VM_SOUND_TYPE2", 122, 2, false},
    {"android-menu-node:4ad9a48f59ef91595b7ed32fbb579df85678becb47cc9d9ee4f2421d122f4544", "Play FDD Noise", MacMenuNodeKind::Command, "ID_VM_SOUND_NOISE_FDD", 122, 3, false},
    {"android-menu-node:22c20bdf06b0787d34fe6e3753ac576613b3e426b03b82063f36f478c22e9b00", "Play CMT Noise", MacMenuNodeKind::Command, "ID_VM_SOUND_NOISE_CMT", 122, 4, false},
    {"android-menu-node:4e32c2a34bd85aac0164e7e0a68da7ff6b5bc58e69324c3a53894875c8f1f1b9", "Play CMT Signal", MacMenuNodeKind::Command, "ID_VM_SOUND_TAPE_SIGNAL", 122, 5, false},
    {"android-menu-node:3a58831077b38ac0b5139cfceda009c6efcf3294f388bf6ff7ba50d72368d024", "Play CMT Voice", MacMenuNodeKind::Command, "ID_VM_SOUND_TAPE_VOICE", 122, 6, false},
    {"android-menu-node:e1b4d40533e3bdaa25b779fd30b554cde8e400d7ca35f3a2c4f5232a05aef8bf", "Display", MacMenuNodeKind::Popup, "", 112, 3, true},
    {"android-menu-node:f72d5ba0c8f2df476277ea0f2aa857c90b7f755b1d2ba49940856cd1a2219e00", "High Resolution", MacMenuNodeKind::Command, "ID_VM_MONITOR_TYPE0", 130, 0, false},
    {"android-menu-node:66ab7eb71281b9c311088a79c3c4893e94d2fb9d90101ff8d89c3820f7d462fd", "Standard", MacMenuNodeKind::Command, "ID_VM_MONITOR_TYPE1", 130, 1, false},
    {"android-menu-node:63cbe6660d1bae20aa0e16cef29fbdfc7a76f9a354b7172832d41c5af9ab1423", "Scanline", MacMenuNodeKind::Command, "ID_VM_MONITOR_SCANLINE", 130, 2, true},
    {"android-menu-node:c0c40b6e5cd247f95e794d5ad9dccad1bbe6e17f2fed28e1a4a56d48201c6564", "Printer", MacMenuNodeKind::Popup, "", 112, 4, true},
    {"android-menu-node:7cb6a237ddddcd197bce8dafa1ea3c66be5c86d983a48aea05a7b957b3fe7b05", "Write Printer to File", MacMenuNodeKind::Command, "ID_VM_PRINTER_TYPE0", 134, 0, false},
    {"android-menu-node:0683d2e77d6ea78ab54d7837ee940376b5595fe1605e25425a0caf78aaac4463", "MZ-1P17", MacMenuNodeKind::Command, "ID_VM_PRINTER_TYPE1", 134, 1, false},
    {"android-menu-node:86df1050281bf0e90420ac87d56f6792dde35784076838419202780804570b15", "PC-PR201", MacMenuNodeKind::Command, "ID_VM_PRINTER_TYPE2", 134, 2, false},
    {"android-menu-node:a36ebef36571428c64bb51f70cf238d900d8229522b315cbc9373b70c0d3ee58", "JAST SOUND", MacMenuNodeKind::Command, "ID_VM_PRINTER_TYPE3", 134, 3, false},
    {"android-menu-node:c8a6f909526559abec09afff5dda4d4fbee86795cc782aeaf01240566120138a", "None", MacMenuNodeKind::Command, "ID_VM_PRINTER_TYPE4", 134, 4, false},
    {"android-menu-node:9307d64206a7c87423e1ff04f7a6d97f8f55dd2c44a68cad9d0ecc6af0cf8098", "Serial", MacMenuNodeKind::Popup, "", 112, 5, true},
    {"android-menu-node:cf90f2bcedab93f7a94ebde127d7233dba12907d38f72ecc29b257788eda2342", "Physical Comm Port", MacMenuNodeKind::Command, "ID_VM_SERIAL_TYPE0", 140, 0, false},
    {"android-menu-node:db618a36f04e5c3e514e42a5ae71de457a7a5b2531d5f5ea0e80674889c5f846", "Named Pipe", MacMenuNodeKind::Command, "ID_VM_SERIAL_TYPE1", 140, 1, false},
    {"android-menu-node:6d696e11045c3a5f6a2fea159d4413e35b56d23dc4ed71258403179857031419", "MIDI Device", MacMenuNodeKind::Command, "ID_VM_SERIAL_TYPE2", 140, 2, false},
    {"android-menu-node:0cb9b245f8d6a112f516c106b0ab631143a433ae27bc85bed556176db6584362", "None", MacMenuNodeKind::Command, "ID_VM_SERIAL_TYPE3", 140, 3, false},
    {"android-menu-node:bf67089ec73bf70931e1ea3c8670bbb7e5e125cca1a257d661126ed590a78e4f", "Host", MacMenuNodeKind::Popup, "", -1, 11, true},
    {"android-menu-node:1698b1c2150cea07a99954f9e463c399bf831bce4a9728c54dc91258786800e3", "Rec Movie", MacMenuNodeKind::Popup, "", 145, 0, true},
    {"android-menu-node:b94bdf75e983c208815aa35cfe515bbf6d0f03ebb0df4b14938b0e995f75f8fa", "60fps", MacMenuNodeKind::Command, "ID_HOST_REC_MOVIE_60FPS", 146, 0, true},
    {"android-menu-node:af92e00f46d397284e22bf6bf2a9d5ef3c258482070a82309832a914a638efd2", "30fps", MacMenuNodeKind::Command, "ID_HOST_REC_MOVIE_30FPS", 146, 1, true},
    {"android-menu-node:48408243fade96b6e21d5390e629433244998ec3e6e03db0129b8050af6e1c51", "15fps", MacMenuNodeKind::Command, "ID_HOST_REC_MOVIE_15FPS", 146, 2, true},
    {"android-menu-node:10e10deff803610a3c3fe3ccd67f643f853b1f30bfab32ab6f0ae9eae757ce98", "Rec Sound", MacMenuNodeKind::Command, "ID_HOST_REC_SOUND", 145, 1, true},
    {"android-menu-node:866096bfd04df9838222569c07d489eae3f029a9a9b1528703e2c53fcbe8984f", "Stop", MacMenuNodeKind::Command, "ID_HOST_REC_STOP", 145, 2, true},
    {"android-menu-node:99268d4bf111c8f4d38704f296e8eaf4bbe10cf99de4c8651526457f75665140", "Capture Screen", MacMenuNodeKind::Command, "ID_HOST_CAPTURE_SCREEN", 145, 3, true},
    {"android-menu-node:c56b4575ca252344a48936feb477a98b8f36dfbbe35a671eacbc9bd99f22d247", "Mouse", MacMenuNodeKind::Popup, "", 145, 4, true},
    {"android-menu-node:b716bf6937dbce418b0d05d46966455e715fcea74eec8fc2ff1eaf4e6a3e6ca0", "Mouse Sensitive 10", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_10", 153, 0, true},
    {"android-menu-node:5b8f6b7dc4a0cd739749041fc39701ca3e4d23d3c35e0434d818a76586dd1b05", "Mouse Sensitive 9", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_9", 153, 1, true},
    {"android-menu-node:6d132ba6af981ad14ccebbf4803ebe78380c4ce26d5652c7e0b60f8455072a13", "Mouse Sensitive 8", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_8", 153, 2, true},
    {"android-menu-node:5a3ac0ad33ff1c8d47cd20514334667ec505cb05d337e54b9dfdf7201cef7ded", "Mouse Sensitive 7", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_7", 153, 3, true},
    {"android-menu-node:2c64e9fa6a23667a4a55da9f981067226ffeb8890dfd97b577b6cdd31acfadff", "Mouse Sensitive 6", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_6", 153, 4, true},
    {"android-menu-node:2e2aa85079bc865b5ea26d7a499f0eaad6360f6d81d135f8695239c2c2aef13a", "Mouse Sensitive 5", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_5", 153, 5, true},
    {"android-menu-node:77b1e7ad5ab6df997ec4a9ce615150c66e56cb24f599079a235901aa2c764b0c", "Mouse Sensitive 4", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_4", 153, 6, true},
    {"android-menu-node:abe9531d11d4777382cd819c4ebbfab636a3fd8885cb1f0bcfca9ed4e1e281a5", "Mouse Sensitive 3", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_3", 153, 7, true},
    {"android-menu-node:40b579a74593fabf1ca75e22bf104974d7d4fa1786382abd71b0be77a535f109", "Mouse Sensitive 2", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_2", 153, 8, true},
    {"android-menu-node:f0a314890f5dcdff9405d443fb7fbd2cacd4f56ff20713654efe90cd8cf4b9f0", "Mouse Sensitive 1", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_1", 153, 9, true},
    {"android-menu-node:8ee90f24b07afc00d11cdacef07171f4364d9eaf7236bfd565e74b372d15695b", "Mouse Sensitive 0", MacMenuNodeKind::Command, "ID_MOUSE_SENSITIVE_0", 153, 10, true},
    {"android-menu-node:0f7705fae23d18dbf31208f102b21fec335d59302ec9f31d15b89961d0e55ca1", "Screen", MacMenuNodeKind::Popup, "", 145, 5, true},
    {"android-menu-node:fae85120324f8f38dd81ff6371f08601f5baf5e2b4f5952311d57e74ab6cf412", "Rotate 0deg", MacMenuNodeKind::Command, "ID_SCREEN_ROTATE_0", 165, 0, true},
    {"android-menu-node:78e8f065b34dd60320a6945202114961c7e80a05c963b647f0c6e192fcdde5b5", "Rotate +90deg", MacMenuNodeKind::Command, "ID_SCREEN_ROTATE_90", 165, 1, true},
    {"android-menu-node:89e341eb27922a5c9fbcadcc2de9dfdad7f4b4ee8bf6e8884ccd4ba493b9e077", "Rotate 180deg", MacMenuNodeKind::Command, "ID_SCREEN_ROTATE_180", 165, 2, true},
    {"android-menu-node:bfbb5807cc62eaaeb800d4e064628cb9b7e338f65bcd04aed8d7f2eba5babce1", "Rotate -90deg", MacMenuNodeKind::Command, "ID_SCREEN_ROTATE_270", 165, 3, true},
    {"android-menu-node:4a5ba8b2fd3689a6314057307ec6e243595edb9a4b8bdc47741b41b891df605e", "H System Icon Size", MacMenuNodeKind::Popup, "", 165, 4, true},
    {"android-menu-node:51ddf2e4366457a4802e532fb427d79ca8da2fa5b9b2b84aa5920873174cf361", "12", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_12", 170, 0, true},
    {"android-menu-node:9ccaf47aab3ef5439ec6b586b18b28b8db8bfe90830224f4aad87c42bb2826dc", "19", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_19", 170, 1, true},
    {"android-menu-node:7b98fc3221a91c386725db8403855c5d4f16c34afccfba5caa9b7d5e9abeccda", "26", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_26", 170, 2, true},
    {"android-menu-node:58633a28654e2cc493d823717e92b67df6301b4e2c35c74348fdddb302956229", "33", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_33", 170, 3, true},
    {"android-menu-node:2921db377c9d2bb342e3e35528074082801e93e54f0b4159a869b1cf3b24ea07", "40", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_40", 170, 4, true},
    {"android-menu-node:4deb2b93b0747a02a9e7caa3e659fe6ad0ac4759a738c525124633822a5cfcb1", "47", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_47", 170, 5, true},
    {"android-menu-node:a3ea34a35f9029ded0cac8dea51d86a6d74eef0ce9617927ca84db6f5542e5f9", "54", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_54", 170, 6, true},
    {"android-menu-node:95a51cdc7b5d534136501735ab8dc854194d1ab60483dd578f70fa7d9bc55429", "61", MacMenuNodeKind::Command, "ID_SCREEN_HS_ICON_SIZE_61", 170, 7, true},
    {"android-menu-node:e4d4e196a3121fdcb052d9121902b179ac5c1d74178ad54701f148d9bbab4f49", "H File Icon Size", MacMenuNodeKind::Popup, "", 165, 5, true},
    {"android-menu-node:425ef60f81740a7e4335d1ecda76d5e1f81e098ef7acd5279aca454a0185a189", "12", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_12", 179, 0, true},
    {"android-menu-node:e6597085c0fd86e0cc11c34252c8a20e461a365474c59bc25f94766777f52200", "19", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_19", 179, 1, true},
    {"android-menu-node:351842cf2d145a327beb5115caa073850ab9b2d722a1c4a02a4762618f450737", "26", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_26", 179, 2, true},
    {"android-menu-node:b16f66ca2bb3cb6bb3d53d5fa72df40bcf8600091b08e6bb09479d1af66c4436", "33", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_33", 179, 3, true},
    {"android-menu-node:d1c174739ced5e27abbae0c638ca95223d48635dbf4606b5ca6b3e5a200a9abd", "40", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_40", 179, 4, true},
    {"android-menu-node:100347c0818adc3406288bf92debfb2987185c0ed8c0f49c8d8fa2f5af5500aa", "47", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_47", 179, 5, true},
    {"android-menu-node:0804102217a0927f2f82a2d3f7acc1a1ebde9effa49146a17aa09f8d0f740b9c", "54", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_54", 179, 6, true},
    {"android-menu-node:ba1663acc898be6231cce4ba6b893a56253764962a15c00d9c2f111c9b97e1d0", "61", MacMenuNodeKind::Command, "ID_SCREEN_HF_ICON_SIZE_61", 179, 7, true},
    {"android-menu-node:f01ab8f5f7bd730f86244707ed28740ac551fd5d25505060435251dd018deab2", "V System Icon Size", MacMenuNodeKind::Popup, "", 165, 6, true},
    {"android-menu-node:df18b7c8f57762f1bed743bea41f0c710f4b746055fc9999b36d52373ea20429", "12", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_12", 188, 0, true},
    {"android-menu-node:a91c2621e55ed6b7ab1c56a52657b45b7e33fa163321222061a4db5df36518da", "19", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_19", 188, 1, true},
    {"android-menu-node:5aa3f6781b2d5a514f6d058a43136733b2829d287823fb25b3d8cbd9f4c2a858", "26", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_26", 188, 2, true},
    {"android-menu-node:e26c3799f5dc78f37bf9c669b468cd7ec67ccde339dc5324914681814cd10121", "33", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_33", 188, 3, true},
    {"android-menu-node:1fc3475be4b926fabbad14ffed614d80ed97556a65fddc1bab9ba814ac0afd02", "40", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_40", 188, 4, true},
    {"android-menu-node:8b5535583b80b2de714aff84556bab38a3978a274c94d84da987c1835390bb01", "47", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_47", 188, 5, true},
    {"android-menu-node:e678db072ae00f0482aac8e21d7e177ffa7f19c41d8cdf363b54fd8eaaf79d38", "54", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_54", 188, 6, true},
    {"android-menu-node:a11f0f6f182fc0ce829d1485b09e635e4f059bc8ec8defdc5c100b434653469b", "61", MacMenuNodeKind::Command, "ID_SCREEN_VS_ICON_SIZE_61", 188, 7, true},
    {"android-menu-node:8c6c17f364224f90efab774115bda977e04a440ca628547f891c8be32df141d5", "V File Icon Size", MacMenuNodeKind::Popup, "", 165, 7, true},
    {"android-menu-node:a72a9029be0c5dc1a6270c76b2046b8c9831753112dc3480085660b4fc2686e5", "12", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_12", 197, 0, true},
    {"android-menu-node:0176e47562773f26d21a131e4975fe7f08a8fb7f9959d01e88f8ecee69d715c7", "19", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_19", 197, 1, true},
    {"android-menu-node:2824c96aca119af70fd7a37904717cac644cb19728f0706f4d0415856d9b1843", "26", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_26", 197, 2, true},
    {"android-menu-node:53190343f97a8e8e2f644092565ecabc73eb008b20f10ba38a1ccd03728d9fed", "33", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_33", 197, 3, true},
    {"android-menu-node:5b1effbf9298eee90e9424274f756d1433adb0c08b4a096cb7a3ef5813d43e4f", "40", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_40", 197, 4, true},
    {"android-menu-node:4480aaf010f212cfe85f1c50ebbfd4d638d18cd25c3c98f8b6d5f0fe44864262", "47", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_47", 197, 5, true},
    {"android-menu-node:f1cfe338bac6f0615fa23130997fe83b887e36df68941c8ef30dbe816a2f2673", "54", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_54", 197, 6, true},
    {"android-menu-node:704cea47aa2c6f4d88ae2554099784b9a9b576e08a475a01c7c9284c2ab4a664", "61", MacMenuNodeKind::Command, "ID_SCREEN_VF_ICON_SIZE_61", 197, 7, true},
    {"android-menu-node:1f91c9f2b5a1314df0369ed5ae96280f741169b4068514a3a695bfdf0da34948", "Screen Top Margin", MacMenuNodeKind::Popup, "", 165, 8, true},
    {"android-menu-node:67d88ebbb11a1952f4e6d680f3b948b4edccbf99335d962af851903b46e13281", "0", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_0", 206, 0, true},
    {"android-menu-node:e151e8d77261b46399d7ee168a1da902165765f451a78d2b35f46dfb3978a11e", "30", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_30", 206, 1, true},
    {"android-menu-node:13c8887aaa3ed46a1508481d86b554aee357d7046e7e8fefd606d9a7125d85b8", "60", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_60", 206, 2, true},
    {"android-menu-node:871c681b0c44c5d050832fb99de4ee3a35a8a384cedfa3e3070ca38b21a491d8", "90", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_90", 206, 3, true},
    {"android-menu-node:3df662807a2ba38833f710d3fc29552cbf8e271e6c063ef35535ec5f245265a9", "120", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_120", 206, 4, true},
    {"android-menu-node:a08cfc9faffbf1f733611cb277ea6d329a9d838873ea0da1a7c44ab5fa68cf63", "150", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_150", 206, 5, true},
    {"android-menu-node:2437688440c2584c73cddc347ed76f5c42932dd86cb0e51fd67d9f97855d03e2", "180", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_180", 206, 6, true},
    {"android-menu-node:6d97e889a88640da87d3e9d1bcb77b7452e5e84498e39acbb4270037d5594e40", "210", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_210", 206, 7, true},
    {"android-menu-node:6eb06f35dfefaa130061f4f7ad3fe549772f9b25a1864dc24a29623c5411174b", "240", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_240", 206, 8, true},
    {"android-menu-node:46df32d315381bc22536b80142aaf56ca96401306234d3f7221116603ef5aecd", "270", MacMenuNodeKind::Command, "ID_SCREEN_TOP_MARGIN_270", 206, 9, true},
    {"android-menu-node:3f81947280a95606053aaba28185c3d6464cfbd2c9a845e5f0afef6b79441995", "Screen Bottom Margin", MacMenuNodeKind::Popup, "", 165, 9, true},
    {"android-menu-node:e4567a1984462bcfde8f98d7b14e7efc4ef37bcbcdae50915c2033f84294bd60", "0", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_0", 217, 0, true},
    {"android-menu-node:95b381173749481aaa4dec9fd809bc6014b5e9ca11b7708d6be6ad0bcbb29f5c", "30", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_30", 217, 1, true},
    {"android-menu-node:2b26a604309c8e24edc608e54ed934638c2d1dfeecef9eea6247c620b0857759", "60", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_60", 217, 2, true},
    {"android-menu-node:8e5cf593dcd8956406bfdb040b70ab590e8027eccea435b2db292fa2cced02a4", "90", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_90", 217, 3, true},
    {"android-menu-node:50351be5c5c741f2da8bc044805cb4fb6cf1300834ed29cc99d86c261a915b18", "120", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_120", 217, 4, true},
    {"android-menu-node:e40a4e86244ccfce8a190523ed0b6aa7ee644d9983148d5748ec55ed7452891f", "150", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_150", 217, 5, true},
    {"android-menu-node:8dbef950ec06bd97c8929acc7b73cd8ec7ab765016b08639b5c388975afe59a5", "180", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_180", 217, 6, true},
    {"android-menu-node:597169efba2045bf197cb834529cc518669c32b6aea3f2772007069d344c8da9", "210", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_210", 217, 7, true},
    {"android-menu-node:b2ac682cf107688a864800274ca08b5d37d1ac28b9d34a86fd4e7ccf967249a0", "240", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_240", 217, 8, true},
    {"android-menu-node:2bd5490264ef2495a45153896597eee7a319649964f5ecbd2222ac14a4a69470", "270", MacMenuNodeKind::Command, "ID_SCREEN_BOTTOM_MARGIN_270", 217, 9, true},
    {"android-menu-node:3afee9404aa866407bc6c797dbcefc5a33e86a34a60ce948200cddaea143dc96", "Filter", MacMenuNodeKind::Popup, "", 145, 6, true},
    {"android-menu-node:b59dac622bdc3b176afa197988b2344d1a464215a2bed1570b7d01f577eca5d7", "Green Filter", MacMenuNodeKind::Command, "ID_FILTER_GREEN", 228, 0, true},
    {"android-menu-node:9a6daab8e66a177b7e1e34ceee4d80d785576c46e811e97bb5f8a6ccf1068430", "RGB Filter", MacMenuNodeKind::Command, "ID_FILTER_RGB", 228, 1, true},
    {"android-menu-node:f399b3bccb1c3ab58334a21b80143cea626e1c545b11473d7d4caf296bc50359", "Blur Filter", MacMenuNodeKind::Command, "ID_FILTER_BLUR", 228, 2, true},
    {"android-menu-node:17fe93f968fab73786fd31b069175132aae9ded2f8f1ab86b219cb570f5a2c1f", "None", MacMenuNodeKind::Command, "ID_FILTER_NONE", 228, 3, true},
    {"android-menu-node:e62f0d485509a6bbcff18ad80d7980f58fd9f32f4cddd6fe2f950e0089601bad", "DOT Mode", MacMenuNodeKind::Command, "ID_FILTER_DOT", 228, 4, true},
    {"android-menu-node:42686c97373f90e4f962bcfe5eea1c45e6a0f168cd59940918565fc882f42a25", "SuperImpose Mode", MacMenuNodeKind::Command, "ID_FILTER_SUPERIMPOSE", 228, 5, true},
    {"android-menu-node:ef0665663a5c71c6b60e127d7ed136e65450ba9f9961277887524ad6249b7e66", "Sound", MacMenuNodeKind::Popup, "", 145, 7, true},
    {"android-menu-node:ac188e1c804195e46e776253dd6421cbc65b6a10ac24d59c53c582dea03619ff", "Switch On / Off", MacMenuNodeKind::Command, "ID_SOUND_ON", 235, 0, true},
    {"android-menu-node:33071d9cc1baa4b228476a9be4a4c90c68300dec0c8b2b73d3444dc27b116f89", "2000Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ0", 235, 1, true},
    {"android-menu-node:864cde4940589492b36c04d4febf3fe50df7ab3fd2cb1bf08532fcf862e8f853", "4000Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ1", 235, 2, true},
    {"android-menu-node:5d6a785f09a187a0c99cd432c1163638bdd14ac11cdc3975dd9604799126e04c", "8000Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ2", 235, 3, true},
    {"android-menu-node:73341aeb758bb16999ee2f229eee5b6165e428ebb46465fcd4f4704129b02815", "11025Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ3", 235, 4, true},
    {"android-menu-node:d98db2d1f12b9c1dbc26f5614866a2f7b4f16fedb7284c9059812fb81c655278", "22050Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ4", 235, 5, true},
    {"android-menu-node:05130efd28a797910db3061e0c7684c934360b20a57c0224d35ea472ec8bfcf8", "44100Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ5", 235, 6, true},
    {"android-menu-node:c8bd2a57a1d32edb3924867639ef2e8734189e0c0555bdd49946da29907475e8", "62500Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ6", 235, 7, true},
    {"android-menu-node:018ecc42da90b5f90e91f942df0c2ab27e80bc5d51d1b78984ff6ff9abcf0a99", "96000Hz", MacMenuNodeKind::Command, "ID_SOUND_FREQ7", 235, 8, true},
    {"android-menu-node:6728a2b736bc2c8f8040373ccf66aa5a04386040c1803da5c40c6b5799efcdb8", "50msec", MacMenuNodeKind::Command, "ID_SOUND_LATE0", 235, 9, true},
    {"android-menu-node:bd8bba5e318e20b36a57a0e60e61af5ba673883a2335b664699abd8649b36fcf", "100msec", MacMenuNodeKind::Command, "ID_SOUND_LATE1", 235, 10, true},
    {"android-menu-node:df8c020ca9f623b2525909fedf8e18940666378d6a8de3aa68d87fb19b55fe86", "200msec", MacMenuNodeKind::Command, "ID_SOUND_LATE2", 235, 11, true},
    {"android-menu-node:95e628938debfb02599d0b2fc3b8f75d80c9f0d6a5ae232b6ced7c328adc625a", "300msec", MacMenuNodeKind::Command, "ID_SOUND_LATE3", 235, 12, true},
    {"android-menu-node:5f79e170ef882e8209afa8d005063f7c1f4e37dc3bfe58571c52e084dec07f2b", "400msec", MacMenuNodeKind::Command, "ID_SOUND_LATE4", 235, 13, true},
    {"android-menu-node:1b53951aaadeef55171cc2977ba69767320e91eb9042d6fb6065b4dee986a8a7", "Realtime Mix", MacMenuNodeKind::Command, "ID_SOUND_STRICT_RENDER", 235, 14, true},
    {"android-menu-node:490e01f17b33d18bcaa639fe9e05b8a2620411a6e48420c5a12adf51547f43c7", "Light Weight Mix", MacMenuNodeKind::Command, "ID_SOUND_LIGHT_RENDER", 235, 15, true},
    {"android-menu-node:8f95a0e508fe263079997df36d82157bbc8404fcbec8c9c6c89f2f1914f31689", "Volume", MacMenuNodeKind::Command, "ID_SOUND_VOLUME", 235, 16, true},
    {"android-menu-node:d2aba422772fcd16c9740a3c839d00d2048dce974cd8da80946cde8027b093f8", "Input", MacMenuNodeKind::Popup, "", 145, 8, true},
    {"android-menu-node:e00b5b22db73a8cc14affacd3ad326616be7096a4c8bb589f895e50487bb0e33", "Joystick #1", MacMenuNodeKind::Command, "ID_INPUT_JOYSTICK0", 253, 0, true},
    {"android-menu-node:618ebe3c2e02e6b9dc76a5a2cc59736297203cd5214117aaefe8a2222554171f", "Joystick #2", MacMenuNodeKind::Command, "ID_INPUT_JOYSTICK1", 253, 1, true},
    {"android-menu-node:42c33f0f871f153abffa972298e08063161901f9e43ec786cf2723bbe1fc0b36", "Joystick To Keyboard", MacMenuNodeKind::Command, "ID_INPUT_JOYTOKEY", 253, 2, true},
    {"android-menu-node:61ffc32ae1f06fa0adbe262a7dccc668a5956882589e42e0f23242dcfd023792", "Wait Vsync", MacMenuNodeKind::Command, "ID_HOST_WAIT_VSYNC", 145, 9, true},
    {"android-menu-node:75a3e4a0da917896ba003133ac6a43a8b85f20969360014b7dbae25e0182a0f2", "Use DirectInput", MacMenuNodeKind::Command, "ID_HOST_USE_DINPUT", 145, 10, true},
    {"android-menu-node:5dadf208d85c76b54ec8e1fbd94c5f15fe9c9d44af9958e5d2c6e194c12613e8", "Disable Windows 8 DWM", MacMenuNodeKind::Command, "ID_HOST_DISABLE_DWM", 145, 11, true},
    {"android-menu-node:61aba929ef1c61295587af445aed1f94f43eb86dc5000c981fe3caa6200be830", "Show Status Bar", MacMenuNodeKind::Command, "ID_HOST_SHOW_STATUS_BAR", 145, 12, true},
};

const int kMenuRootIndices[] = {
    0, 40, 50, 60, 70, 80, 92, 97, 102, 107, 112, 145
};

} // namespace

const char* mac_platform_menu_name() {
#if defined(NEO_OLDMAC_BUILD)
  return "OldMac";
#else
  return "Mac";
#endif
}

const std::vector<MacMenuNodeData>& mac_menu_nodes() {
  static const std::vector<MacMenuNodeData> nodes = [] {
    std::vector<MacMenuNodeData> all(std::begin(kMenuNodes), std::end(kMenuNodes));
    // The platform top level (TEM-0161): the data holds the placeholder
    // "{platform}" and the display name is resolved by the platform build
    // through mac_platform_menu_name().  The root sits last in the bar,
    // after the machine and host groups.  Display > Filter is the first
    // group; TEM-0158 adds Draw Method under the same Display group.
    const std::int32_t platform_root = static_cast<std::int32_t>(all.size());
    all.push_back({"mac-menu-node:platform-root", "{platform}",
                   MacMenuNodeKind::Popup, "", -1, 12, true});
    all.push_back({"mac-menu-node:platform-display", "Display",
                   MacMenuNodeKind::Popup, "", platform_root, 0, true});
    const std::int32_t filter_group = static_cast<std::int32_t>(all.size());
    all.push_back({"mac-menu-node:platform-display-filter", "Filter",
                   MacMenuNodeKind::Popup, "", platform_root + 1, 0, true});
    all.push_back({"mac-menu-node:display-filter-bilinear", "Bilinear",
                   MacMenuNodeKind::Command, "display_filter_bilinear",
                   filter_group, 0, true});
    all.push_back({"mac-menu-node:display-filter-nearest", "Nearest",
                   MacMenuNodeKind::Command, "display_filter_nearest",
                   filter_group, 1, true});
    // Draw Method (TEM-0158): the second group under Display, a radio
    // group over the presentation backends. While Auto is the request,
    // the Auto row's label gains the active backend in parentheses
    // through the dynamic label of the command state hook.
    const std::int32_t draw_group = static_cast<std::int32_t>(all.size());
    all.push_back({"mac-menu-node:platform-display-draw-method", "Draw Method",
                   MacMenuNodeKind::Popup, "", platform_root + 1, 1, true});
    all.push_back({"mac-menu-node:draw-method-auto", "Auto",
                   MacMenuNodeKind::Command, "draw_method_auto", draw_group, 0,
                   true});
    all.push_back({"mac-menu-node:draw-method-metal", "Metal",
                   MacMenuNodeKind::Command, "draw_method_metal", draw_group, 1,
                   true});
    all.push_back({"mac-menu-node:draw-method-opengles30", "OpenGLES30",
                   MacMenuNodeKind::Command, "draw_method_opengles30",
                   draw_group, 2, true});
    all.push_back({"mac-menu-node:draw-method-opengles20", "OpenGLES20",
                   MacMenuNodeKind::Command, "draw_method_opengles20",
                   draw_group, 3, true});
    all.push_back({"mac-menu-node:draw-method-coregraphics", "CoreGraphics",
                   MacMenuNodeKind::Command, "draw_method_coregraphics",
                   draw_group, 4, true});
    all.push_back({"mac-menu-node:draw-method-direct", "Direct",
                   MacMenuNodeKind::Command, "draw_method_direct", draw_group,
                   5, true});
    // Language (TEM-0156): the UI locale switch, directly under the
    // platform root.  The Japanese row is labelled in kana (the menu
    // font atlas of the ja locale has no kanji glyphs).
    const std::int32_t language_group = static_cast<std::int32_t>(all.size());
    all.push_back({"mac-menu-node:platform-language", "Language",
                   MacMenuNodeKind::Popup, "", platform_root, 1, true});
    all.push_back({"mac-menu-node:ui-locale-system", "System Default",
                   MacMenuNodeKind::Command, "ui_locale_system",
                   language_group, 0, true});
    all.push_back({"mac-menu-node:ui-locale-ja", "にほんご",
                   MacMenuNodeKind::Command, "ui_locale_ja", language_group,
                   1, true});
    all.push_back({"mac-menu-node:ui-locale-en", "English",
                   MacMenuNodeKind::Command, "ui_locale_en", language_group,
                   2, true});
    for (auto& node : all) {
      if (node.label == "{platform}") node.label = mac_platform_menu_name();
    }
    // The special reset (the NMI) of the machine (TEM-0188).  The
    // generated table draws the item disabled, because the reference
    // handler of the command is guarded by the machine capability
    // USE_SPECIAL_RESET; the Mac host runs the X1 turbo, whose core VM
    // provides that capability (src/vm/x1), so the item is drawn enabled
    // here and the shell performs the special reset through it.
    for (auto& node : all) {
      if (node.command == "ID_SPECIAL_RESET") node.enabled = true;
    }
    // Mac-only shell command (TEM-0155): "Open Home Folder" at the
    // bottom of the Control popup (node index 0). It is not part
    // of the Android-derived table above; the shell handles the
    // command itself.
    all.push_back({"mac-menu-node:open-home-folder", "Open Home Folder",
                   MacMenuNodeKind::Command, "open_home_folder", 0, 999, true});
    return all;
  }();
  return nodes;
}

const std::vector<int>& mac_menu_root_indices() {
  static const std::vector<int> roots = [] {
    std::vector<int> all(std::begin(kMenuRootIndices), std::end(kMenuRootIndices));
    // The platform root is the first node mac_menu_nodes() appends after
    // the generated table (TEM-0161); it is the last root of the bar.
    all.push_back(static_cast<int>(std::size(kMenuNodes)));
    return all;
  }();
  return roots;
}

} // namespace neo::mac
