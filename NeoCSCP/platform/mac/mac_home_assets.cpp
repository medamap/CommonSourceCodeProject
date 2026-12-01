#include "platform/mac/mac_home_assets.hpp"

#include <filesystem>

namespace neo::mac {

std::string mac_assets_ipl_file(const std::string& machine) {
  return machine == "x1" ? "IPLROM.X1" : "IPLROM.X1T";
}

std::vector<std::string> mac_assets_required_files(
    const std::string& machine) {
  return {mac_assets_ipl_file(machine), "FNT0808.X1", "FNT0816.X1",
          "FNT1616.X1"};
}

std::vector<std::string> mac_assets_missing_files(
    const std::string& home, const std::string& machine) {
  std::vector<std::string> missing;
  const std::filesystem::path dir =
      std::filesystem::path(home) / "CommonSourceCodeProject";
  for (const std::string& name : mac_assets_required_files(machine)) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(dir / name, ec);
    if (ec || size == 0) missing.push_back(name);
  }
  return missing;
}

}  // namespace neo::mac
