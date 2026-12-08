#pragma once

#include <string>

namespace neo::mac {

// The first preferred language of the system, as a BCP-47 string
// such as "ja-JP" or "en-US" ("" when unknown).  Used to resolve the
// UI locale of the shell (TEM-0156).
std::string mac_system_preferred_language();

}  // namespace neo::mac
