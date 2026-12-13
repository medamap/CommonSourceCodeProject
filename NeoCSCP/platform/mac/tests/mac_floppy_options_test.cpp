#include "mac_menu_actions.hpp"
#include "mac_vm.hpp"
#include <cassert>
#include <iostream>
#include <unordered_map>
using namespace neo;
using namespace neo::mac;
struct Core : IMacVmConfig {
  bool inserted = false;
  mutable int saves = 0;
  std::unordered_map<std::string, int32_t> values{
    {"floppy_write_protected_0", 0}, {"floppy_write_protected_1", 0},
    {"correct_disk_timing_0", 1}, {"correct_disk_timing_1", 0},
    {"ignore_disk_crc_0", 0}, {"ignore_disk_crc_1", 0}};
  std::string config_name() const override { return "fixture"; }
  bool uses_generated_config() const override { return true; }
  std::string config_file_path() const override { return ""; }
  Status load_core_config(const std::string&) override { return {}; }
  Status save_core_config(const std::string&) const override { ++saves; return {}; }
  bool read_core_config_int(const std::string& field, int32_t* value) const override {
    if (field.rfind("floppy_write_protected_", 0) == 0 && !inserted) return false;
    const auto it = values.find(field);
    if (it == values.end()) return false;
    *value = it->second; return true;
  }
  bool write_core_config_int(const std::string& field, int32_t value) override {
    int32_t old;
    if (!read_core_config_int(field, &old)) return false;
    values[field] = value; return true;
  }
  bool read_core_config_string(const std::string&, std::string*) const override { return false; }
  bool write_core_config_string(const std::string&, const std::string&) override { return false; }
  Status apply_core_config() override { assert(false); return {}; }
};
int main(int argc, char** argv) {
  assert(argc == 2);
  Core core;
  std::vector<MacMenuNodeData> rows;
  for (const char* prefix : {"ID_WRITE_PROTECT_FD", "ID_CORRECT_TIMING_FD", "ID_IGNORE_CRC_FD"}) {
    for (int d = 1; d <= 2; ++d)
      rows.push_back({"", "", MacMenuNodeKind::Command, prefix + std::to_string(d), 0, 0, true});
  }
  rows.push_back({"", "", MacMenuNodeKind::Command, "ID_IGNORE_CRC_FD3", 0, 0, false});
  auto actions = MacMenuActions::create(argv[1], &core, &rows);
  assert(actions);
  assert(!actions->floppy_option_enabled("ID_WRITE_PROTECT_FD1"));
  assert(!actions->click("ID_WRITE_PROTECT_FD1", nullptr).ok());
  assert(actions->floppy_option_enabled("ID_CORRECT_TIMING_FD1"));
  assert(actions->checked("ID_CORRECT_TIMING_FD1"));
  assert(!actions->floppy_option_enabled("ID_IGNORE_CRC_FD3"));
  assert(!actions->click_id(42208, nullptr).ok());
  core.inserted = true;
  for (int d = 0; d < 2; ++d) {
    for (int opt = 0; opt < 3; ++opt) {
      const char* prefixes[] = {"ID_WRITE_PROTECT_FD", "ID_CORRECT_TIMING_FD", "ID_IGNORE_CRC_FD"};
      const std::string command = prefixes[opt] + std::to_string(d + 1);
      const auto* spec = actions->engine().find(command);
      assert(spec && spec->kind == MenuActionKind::kCheck);
      assert(!actions->engine().is_radio(command));
      const bool before = actions->checked(command);
      const int saves = core.saves;
      assert(actions->click_id(42006 + d * 100 + opt, nullptr).ok());
      assert(actions->checked(command) != before);
      assert(core.saves == saves + (opt == 0 ? 0 : 1));
      assert(actions->click(command, nullptr).ok());
      assert(actions->checked(command) == before);
    }
  }
  core.values["floppy_write_protected_0"] = 1;
  assert(actions->checked("ID_WRITE_PROTECT_FD1"));
  core.inserted = false;
  assert(!actions->checked("ID_WRITE_PROTECT_FD1"));
  assert(!actions->click("ID_WRITE_PROTECT_FD1", nullptr).ok());
  assert(actions->floppy_option_enabled("ID_IGNORE_CRC_FD1"));
  std::cout << "PASS: FDD checks, numeric dispatch, drive isolation, unavailable rows, live WP state, persistence ownership\n";
}
