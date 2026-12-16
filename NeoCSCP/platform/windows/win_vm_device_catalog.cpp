// Per-chip semantic declarators of the Windows port (TEM-0420 slice 3).
//
// A direct port of `NeoCSCP/platform/mac/mac_vm_device_catalog.cpp`
// (namespace `neo::mac` -> `neo::win`, bridge/layout headers swapped,
// `is_x1_family_machine` accepts the `windows` platform key). The chip logic
// itself is unchanged from the mac original.
//
// Neutral translation unit (through `win_core_bridge.hpp`).

#include "win_vm_device_catalog.hpp"

#include "win_core_bridge.hpp"
#include "win_x1_text_layout.hpp"

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wheader-guard"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#endif
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "vm/device.h"
#include "vm/vm_template.h"
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
#include "vm/ay_3_891x.h"
#endif
#if defined(NEO_MACHINE_DEVICE_HD46505)
#include "vm/hd46505.h"
#endif
#if defined(NEO_MACHINE_DEVICE_MB8877)
#include "vm/mb8877_compat.h"
#endif
#if defined(NEO_MACHINE_DEVICE_X1_IOBUS)
#include "vm/x1/iobus.h"
#endif
#if defined(NEO_MACHINE_DEVICE_YM2151)
#include "vm/ym2151.h"
#endif
#if defined(NEO_MACHINE_DEVICE_Z80)
#include "vm/z80.h"
#endif
#if defined(NEO_MACHINE_DEVICE_Z80DMA)
#include "vm/z80dma.h"
#endif

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace neo::win {
namespace {

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

ReadOutcome fail_read(Status status) {
  ReadOutcome out;
  out.status = std::move(status);
  return out;
}

ReadOutcome ok_bytes(MutableBytes dst, const std::uint8_t* src, std::size_t n) {
  if (dst.data == nullptr || dst.size < n) {
    return fail_read(invalid("packed_output buffer smaller than requested read length"));
  }
  if (n > 0u) {
    std::memcpy(dst.data, src, n);
  }
  ReadOutcome out;
  out.status = Status{};
  out.byte_count = n;
  out.valid_ranges = {ValidRange{0u, n}};
  return out;
}

ReadOutcome ok_u8(MutableBytes dst, std::uint8_t v) {
  return ok_bytes(dst, &v, 1u);
}

ReadOutcome ok_u16_le(MutableBytes dst, std::uint16_t v) {
  const std::uint8_t b[2] = {
      static_cast<std::uint8_t>(v & 0xFFu),
      static_cast<std::uint8_t>((v >> 8u) & 0xFFu),
  };
  return ok_bytes(dst, b, 2u);
}

ReadOutcome ok_u16_be(MutableBytes dst, std::uint16_t v) {
  const std::uint8_t b[2] = {
      static_cast<std::uint8_t>((v >> 8u) & 0xFFu),
      static_cast<std::uint8_t>(v & 0xFFu),
  };
  return ok_bytes(dst, b, 2u);
}

bool find_hex_after(const std::string& text, const char* token, std::uint32_t* out) {
  if (token == nullptr || out == nullptr) return false;
  const std::size_t pos = text.find(token);
  if (pos == std::string::npos) return false;
  const char* p = text.c_str() + pos + std::strlen(token);
  while (*p == ' ' || *p == '\t') ++p;
  char* end = nullptr;
  const unsigned long val = std::strtoul(p, &end, 16);
  if (end == p) return false;
  *out = static_cast<std::uint32_t>(val);
  return true;
}

bool find_dec_after(const std::string& text, const char* token, std::int64_t* out) {
  if (token == nullptr || out == nullptr) return false;
  const std::size_t pos = text.find(token);
  if (pos == std::string::npos) return false;
  const char* p = text.c_str() + pos + std::strlen(token);
  while (*p == ' ' || *p == '\t') ++p;
  char* end = nullptr;
  const long long val = std::strtoll(p, &end, 10);
  if (end == p) return false;
  *out = static_cast<std::int64_t>(val);
  return true;
}

SemanticField make_field(const std::string& key,
                         const std::string& meaning,
                         const std::string& value_kind,
                         std::uint64_t bit_offset,
                         std::uint32_t bit_width,
                         const std::string& unit = "",
                         std::int64_t scale_num = 1,
                         std::uint64_t scale_den = 1,
                         std::int64_t bias = 0,
                         std::vector<EnumValue> enumeration = {}) {
  SemanticField f;
  f.key = key;
  f.meaning = meaning;
  f.value_kind = value_kind;
  f.unit = unit;
  f.bit_offset = bit_offset;
  f.bit_width = bit_width;
  f.scale_num = scale_num;
  f.scale_den = scale_den;
  f.bias = bias;
  f.enumeration = std::move(enumeration);
  return f;
}

bool is_x1_family_machine(const MachineKey& machine) {
  if (machine.platform != "windows" && machine.platform != "mac") return false;
  return machine.variant == "x1" || machine.variant == "x1turbo" ||
         machine.variant == "x1twin" || machine.variant == "x1turboz";
}

void append_x1_text_region(DeviceDescriptor& descriptor,
                           const std::string& key,
                           const std::string& meaning,
                           const std::string& field_key,
                           const std::string& field_meaning) {
  RegionDescriptor region;
  region.key = key;
  region.meaning = meaning;
  region.byte_length = kX1TextVramBytes;
  region.base_bit = 0;
  region.endian = Endian::Little;
  region.read_effect = ReadEffect::None;
  region.readable = true;
  region.writable = false;
  region.axes.push_back(Axis{"byte", kX1TextVramBytes, 8u});
  region.fields.push_back(make_field(field_key, field_meaning, "hex", 0, 8, "byte"));
  descriptor.regions.push_back(std::move(region));
}

void append_x1_text_regions(DeviceDescriptor& descriptor) {
  append_x1_text_region(
      descriptor,
      "text.characters",
      "X1 2 KiB character-code plane at CPU 0x3000..0x37ff. Read offset 0 follows the current CRTC R12/R13 display start and wraps at 0x7ff; visible columns/rows/character height follow R1/R6/R9 at read time.",
      "code",
      "Raw X1 character-code byte for the corresponding displayed cell");
  append_x1_text_region(
      descriptor,
      "text.attributes",
      "X1 2 KiB attribute plane at CPU 0x2000..0x27ff, paired by cell with text.characters. Read offset 0 follows the current CRTC R12/R13 display start and wraps at 0x7ff; visible columns/rows/character height follow R1/R6/R9 at read time.",
      "attribute",
      "Raw X1 attribute byte for the corresponding displayed cell");
}

void append_x1_crtc_register_details(DeviceDescriptor& descriptor) {
  static const char* const meanings[] = {
      "Horizontal total character periods minus one. X1 usual 40-column value: 55; 80-column value: 111.",
      "Horizontal displayed characters per line. X1 usual values: 40 columns = 40; 80 columns = 80.",
      "Horizontal sync position in character periods minus one. X1 usual 40/80-column values: 45/89.",
      "Sync pulse widths: low nibble is horizontal width in characters; high nibble is vertical width in rasters. X1 40/80-column table values: 0x34/0x38; the reference gives 8 rasters for turbo high-resolution mode.",
      "Vertical total character rows minus one. X1 usual value: 31 in both 40- and 80-column modes.",
      "Vertical total adjustment in raster lines. X1 usual value: 2 in both 40- and 80-column modes.",
      "Vertical displayed character rows. X1 usual value: 25 in both 40- and 80-column modes.",
      "Vertical sync position in character rows minus one. X1 usual value: 28 in both 40- and 80-column modes.",
      "Interlace/raster-scan selection and DISPTMG/CUDISP signal skew. X1 ordinary 40/80-column setting: 0.",
      "Maximum raster address: scanlines per character row minus one. Standard X1 uses 8 rasters (7); turbo supports 7 or 15, and underline modes 9 or 19.",
      "Cursor start raster and cursor shape/display mode. The X1 reference states that R10 and R11 are not used by X1.",
      "Cursor end raster. The X1 reference states that R10 and R11 are not used by X1.",
      "High byte of the display start address, paired with R13. X1 text VRAM is 2 KiB, so only the low three bits of R12 affect its address.",
      "Low byte of the display start address, paired with R12; this selects the character shown at screen coordinate (0,0).",
      "High byte of the cursor display address. The X1 reference states that R14 and R15 are not used by X1.",
      "Low byte of the cursor display address. The X1 reference states that R14 and R15 are not used by X1.",
      "High byte of the latched light-pen address. The X1 reference states that R16 and R17 are not used by X1.",
      "Low byte of the latched light-pen address. The X1 reference states that R16 and R17 are not used by X1.",
  };

  for (std::uint32_t index = 0; index < 18u; ++index) {
    RegisterDescriptor reg;
    reg.key = "r" + std::to_string(index);
    reg.meaning = meanings[index];
    reg.width_bits = 8;
    reg.endian = Endian::Little;
    reg.read_effect = ReadEffect::None;
    reg.readable = true;
    reg.writable = false;
    reg.fields.push_back(make_field("value", "Raw HD46505 register byte", "hex", 0, 8));
    descriptor.registers.push_back(std::move(reg));
  }
}

// ---------------------------------------------------------------------------
// 1. Z80 CPU Declarator (chip.z80)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_Z80)
class Z80Declarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<Z80*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "z80_"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* z80 = dynamic_cast<Z80*>(device);
    if (z80 == nullptr || out == nullptr) return invalid("null Z80 device");

    DeviceDescriptor d;
    d.type_key = "chip.z80";
    d.instance_key = instance_key;
    d.meaning = z80->get_device_name() != nullptr ? std::string(z80->get_device_name())
                                                  : std::string("Z80 CPU");
    d.schema_version = "1";

    // Region: 64 KB main memory address space
    {
      RegionDescriptor r;
      r.key = "memory.bus";
      r.meaning = "Z80 64 KB linear memory bus address space (0x0000..0xFFFF)";
      r.byte_length = 0x10000u;
      r.base_bit = 0;
      r.endian = Endian::Little;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = true;
      r.axes.push_back(Axis{"byte", 0x10000u, 8u});
      r.fields.push_back(make_field("value", "Memory byte at address", "hex", 0, 8, "byte"));
      d.regions.push_back(std::move(r));
    }

    // Region: IPL / reset vector page (first 256 bytes)
    {
      RegionDescriptor r;
      r.key = "ipl.page0";
      r.meaning = "Z80 zero-page / IPL bootstrap vector region (0x0000..0x00FF)";
      r.byte_length = 256u;
      r.base_bit = 0;
      r.endian = Endian::Little;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"byte", 256u, 8u});
      r.fields.push_back(make_field("opcode", "Instruction or vector byte", "hex", 0, 8, "byte"));
      d.regions.push_back(std::move(r));
    }

    auto add_reg16 = [&](const std::string& key, const std::string& meaning,
                         const std::string& hi_key, const std::string& lo_key,
                         bool writable) {
      RegisterDescriptor g;
      g.key = key;
      g.meaning = meaning;
      g.width_bits = 16;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = writable;
      g.allowed_write_mask = writable ? 0xFFFFu : 0u;
      g.fields.push_back(make_field("value", meaning, "hex", 0, 16));
      if (!lo_key.empty()) {
        g.fields.push_back(make_field(lo_key, "Low 8-bit register " + lo_key, "hex", 0, 8));
      }
      if (!hi_key.empty()) {
        g.fields.push_back(make_field(hi_key, "High 8-bit register " + hi_key, "hex", 8, 8));
      }
      d.registers.push_back(std::move(g));
    };

    add_reg16("pc", "Executed instruction program counter (prevpc)", "", "", false);
    add_reg16("next_pc", "Next instruction fetch program counter (PC)", "", "", true);
    add_reg16("sp", "Stack pointer (SP)", "", "", true);
    add_reg16("bc", "BC register pair", "b", "c", true);
    add_reg16("de", "DE register pair", "d", "e", true);
    add_reg16("hl", "HL register pair", "h", "l", true);
    add_reg16("ix", "IX index register", "ixh", "ixl", true);
    add_reg16("iy", "IY index register", "iyh", "iyl", true);

    // AF register with individual Z80 status flag bitfields
    {
      RegisterDescriptor g;
      g.key = "af";
      g.meaning = "Accumulator (A) and Z80 condition flags (F)";
      g.width_bits = 16;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0xFFFFu;
      g.fields.push_back(make_field("flag_c", "Carry flag (CF)", "bool", 0, 1));
      g.fields.push_back(make_field("flag_n", "Add/Subtract flag (NF)", "bool", 1, 1));
      g.fields.push_back(make_field("flag_pv", "Parity/Overflow flag (PF)", "bool", 2, 1));
      g.fields.push_back(make_field("flag_h", "Half-Carry flag (HF)", "bool", 4, 1));
      g.fields.push_back(make_field("flag_z", "Zero flag (ZF)", "bool", 6, 1));
      g.fields.push_back(make_field("flag_s", "Sign flag (SF)", "bool", 7, 1));
      g.fields.push_back(make_field("f", "Full flags byte (F)", "hex", 0, 8));
      g.fields.push_back(make_field("a", "Accumulator byte (A)", "hex", 8, 8));
      d.registers.push_back(std::move(g));
    }

    // I and R pair
    {
      RegisterDescriptor g;
      g.key = "ir";
      g.meaning = "Interrupt vector base (I) and memory refresh counter (R)";
      g.width_bits = 16;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = false;
      g.fields.push_back(make_field("r", "Memory refresh counter (R)", "hex", 0, 8));
      g.fields.push_back(make_field("i", "Interrupt page address (I)", "hex", 8, 8));
      d.registers.push_back(std::move(g));
    }

    // Interrupt flip-flops
    {
      RegisterDescriptor g;
      g.key = "interrupt_state";
      g.meaning = "Z80 maskable interrupt flip-flops (IFF1 / IFF2)";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = false;
      g.fields.push_back(make_field(
          "iff1", "Primary maskable interrupt enable (IFF1)", "enum", 0, 1, "", 1, 1, 0,
          {{"0", "DI"}, {"1", "EI"}}));
      g.fields.push_back(make_field(
          "iff2", "NMI-saved interrupt enable copy (IFF2)", "enum", 1, 1, "", 1, 1, 0,
          {{"0", "disabled"}, {"1", "enabled"}}));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* z80 = dynamic_cast<Z80*>(device);
    if (z80 == nullptr) return fail_read(invalid("Z80 declarator target mismatch"));

#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region) {
      const std::uint64_t limit =
          (req.target.target_key == "ipl.page0") ? 256u : 0x10000u;
      if (req.target.target_key != "memory.bus" && req.target.target_key != "ipl.page0") {
        return fail_read(Status{Status::Unavailable, "unknown Z80 region: " + req.target.target_key});
      }
      if (req.target.offset_bytes >= limit ||
          req.target.length_bytes > limit - req.target.offset_bytes ||
          packed_output.size < req.target.length_bytes) {
        return fail_read(invalid("Z80 region read out of bounds or short buffer"));
      }
      for (std::uint64_t i = 0; i < req.target.length_bytes; ++i) {
        packed_output.data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
            z80->read_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i)) & 0xFFu);
      }
      ReadOutcome out;
      out.status = Status{};
      out.byte_count = req.target.length_bytes;
      out.valid_ranges = {ValidRange{0u, req.target.length_bytes}};
      return out;
    }

    // Registers
    if (req.target.target_key == "pc") {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(z80->get_pc() & 0xFFFFu));
    }
    if (req.target.target_key == "next_pc") {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(z80->get_next_pc() & 0xFFFFu));
    }

    _TCHAR info_buf[1024];
    std::memset(info_buf, 0, sizeof(info_buf));
    if (!z80->get_debug_regs_info(info_buf, sizeof(info_buf) / sizeof(info_buf[0]))) {
      return fail_read(Status{Status::Unavailable, "Z80::get_debug_regs_info failed"});
    }
    const std::string info(info_buf);

    std::uint32_t val = 0;
    if (req.target.target_key == "sp" && find_hex_after(info, "SP = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "bc" && find_hex_after(info, "BC = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "de" && find_hex_after(info, "DE = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "hl" && find_hex_after(info, "HL = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "ix" && find_hex_after(info, "IX = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "iy" && find_hex_after(info, "IY = ", &val)) {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(val & 0xFFFFu));
    }
    if (req.target.target_key == "af") {
      std::uint32_t a_val = 0;
      if (!find_hex_after(info, "A = ", &a_val)) {
        return fail_read(Status{Status::Unavailable, "failed to parse Z80 A register"});
      }
      std::uint8_t f_val = 0;
      const std::size_t fpos = info.find("F = [");
      if (fpos == std::string::npos || fpos + 13u > info.size()) {
        return fail_read(Status{Status::Unavailable, "failed to parse Z80 F flags"});
      }
      const std::string flags = info.substr(fpos + 5u, 8u);
      if (flags[0] == 'C') f_val |= 0x01u;
      if (flags[1] == 'N') f_val |= 0x02u;
      if (flags[2] == 'P') f_val |= 0x04u;
      if (flags[3] == 'X') f_val |= 0x08u;
      if (flags[4] == 'H') f_val |= 0x10u;
      if (flags[5] == 'Y') f_val |= 0x20u;
      if (flags[6] == 'Z') f_val |= 0x40u;
      if (flags[7] == 'S') f_val |= 0x80u;
      const std::uint16_t af =
          static_cast<std::uint16_t>(((a_val & 0xFFu) << 8u) | f_val);
      return ok_u16_le(packed_output, af);
    }
    if (req.target.target_key == "ir") {
      std::uint32_t i_val = 0, r_val = 0;
      if (!find_hex_after(info, "I = ", &i_val) || !find_hex_after(info, "R = ", &r_val)) {
        return fail_read(Status{Status::Unavailable, "failed to parse Z80 I/R registers"});
      }
      const std::uint16_t ir =
          static_cast<std::uint16_t>(((i_val & 0xFFu) << 8u) | (r_val & 0xFFu));
      return ok_u16_le(packed_output, ir);
    }
    if (req.target.target_key == "interrupt_state") {
      std::uint8_t state = 0;
      if (info.find("EI:IFF2=") != std::string::npos) {
        state |= 0x01u;
      }
      std::int64_t iff2 = 0;
      if (find_dec_after(info, "IFF2=", &iff2) && iff2 != 0) {
        state |= 0x02u;
      }
      return ok_u8(packed_output, state);
    }
    return fail_read(Status{Status::Unavailable, "unknown Z80 register: " + req.target.target_key});
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }

  Status write(DEVICE* device, const WriteRequest& req) const override {
    auto* z80 = dynamic_cast<Z80*>(device);
    if (z80 == nullptr) return invalid("Z80 declarator target mismatch");
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region &&
        req.target.target_key == "memory.bus") {
      if (req.target.offset_bytes >= 0x10000u ||
          req.data.size() > 0x10000u - req.target.offset_bytes) {
        return invalid("Z80 memory.bus write out of bounds");
      }
      for (std::size_t i = 0; i < req.data.size(); ++i) {
        z80->write_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i), req.data[i]);
      }
      return Status{};
    }
    if (req.target.kind == SemanticTargetKind::Register && req.data.size() == 2u) {
      const std::uint32_t v =
          static_cast<std::uint32_t>(req.data[0]) |
          (static_cast<std::uint32_t>(req.data[1]) << 8u);
      const char* reg_name = nullptr;
      if (req.target.target_key == "next_pc") reg_name = "PC";
      else if (req.target.target_key == "sp") reg_name = "SP";
      else if (req.target.target_key == "af") reg_name = "AF";
      else if (req.target.target_key == "bc") reg_name = "BC";
      else if (req.target.target_key == "de") reg_name = "DE";
      else if (req.target.target_key == "hl") reg_name = "HL";
      else if (req.target.target_key == "ix") reg_name = "IX";
      else if (req.target.target_key == "iy") reg_name = "IY";
      if (reg_name != nullptr && z80->write_debug_reg(reg_name, v)) {
        return Status{};
      }
    }
    return Status{Status::Unsupported, "Z80 target is read-only or unsupported for write"};
#else
    (void)req;
    return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
  }
};
#endif

// ---------------------------------------------------------------------------
// 2. AY-3-891X PSG Declarator (chip.ay_3_891x)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
class Ay3891xDeclarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<AY_3_891X*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "psg"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* psg = dynamic_cast<AY_3_891X*>(device);
    if (psg == nullptr || out == nullptr) return invalid("null AY_3_891X device");

    DeviceDescriptor d;
    d.type_key = "chip.ay_3_891x";
    d.instance_key = instance_key;
    d.meaning = psg->get_device_name() != nullptr ? std::string(psg->get_device_name())
                                                  : std::string("AY-3-891X PSG");
    d.schema_version = "1";

    // Region 1: 16 raw PSG registers R0..R15
    {
      RegionDescriptor r;
      r.key = "registers.raw";
      r.meaning = "AY-3-891X 16-byte register file (R0..R15)";
      r.byte_length = 16;
      r.base_bit = 0;
      r.endian = Endian::Little;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = true;
      r.axes.push_back(Axis{"reg", 16, 8});
      r.fields.push_back(make_field("value", "Raw register byte", "hex", 0, 8));
      d.regions.push_back(std::move(r));
    }

    // Region 2: 3 tone generator channels (R0..R5) with 12-bit period bitfields
    {
      RegionDescriptor r;
      r.key = "tone_channels";
      r.meaning = "PSG 3-channel 12-bit tone period generators (R0..R5, Ch A/B/C)";
      r.byte_length = 6;
      r.base_bit = 0;
      r.endian = Endian::PackedLsb0;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"channel", 3, 16});
      r.fields.push_back(make_field("fine_tune", "Fine tone period low 8 bits", "uint", 0, 8));
      r.fields.push_back(make_field("coarse_tune", "Coarse tone period high 4 bits", "uint", 8, 4));
      r.fields.push_back(make_field("period_12bit", "Combined 12-bit tone divider", "uint", 0, 12, "ticks"));
      d.regions.push_back(std::move(r));
    }

    // Region 3: 3 channel amplitude registers (R8..R10)
    {
      RegionDescriptor r;
      r.key = "channel_amplitudes";
      r.meaning = "PSG 3-channel amplitude and envelope mode (R8..R10, Ch A/B/C)";
      r.byte_length = 3;
      r.base_bit = 0;
      r.endian = Endian::PackedLsb0;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"channel", 3, 8});
      r.fields.push_back(make_field("level", "Fixed 4-bit volume level (0..15)", "uint", 0, 4, "step"));
      r.fields.push_back(make_field(
          "mode", "Amplitude source selector", "enum", 4, 1, "", 1, 1, 0,
          {{"0", "fixed_level"}, {"1", "envelope_controlled"}}));
      d.regions.push_back(std::move(r));
    }

    // Register: R7 Mixer & I/O control
    {
      RegisterDescriptor g;
      g.key = "mixer_control";
      g.meaning = "PSG R7 mixer enable and I/O port direction control";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0xFFu;
      const std::vector<EnumValue> dis_enum = {{"0", "enabled"}, {"1", "disabled"}};
      const std::vector<EnumValue> dir_enum = {{"0", "input"}, {"1", "output"}};
      g.fields.push_back(make_field("tone_a", "Channel A tone output", "enum", 0, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("tone_b", "Channel B tone output", "enum", 1, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("tone_c", "Channel C tone output", "enum", 2, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("noise_a", "Channel A noise output", "enum", 3, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("noise_b", "Channel B noise output", "enum", 4, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("noise_c", "Channel C noise output", "enum", 5, 1, "", 1, 1, 0, dis_enum));
      g.fields.push_back(make_field("port_a_dir", "I/O port A direction", "enum", 6, 1, "", 1, 1, 0, dir_enum));
      g.fields.push_back(make_field("port_b_dir", "I/O port B direction", "enum", 7, 1, "", 1, 1, 0, dir_enum));
      d.registers.push_back(std::move(g));
    }

    // Register: R6 Noise Period
    {
      RegisterDescriptor g;
      g.key = "noise_period";
      g.meaning = "PSG R6 5-bit noise generator period";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0x1Fu;
      g.fields.push_back(make_field("period", "5-bit noise frequency divider", "uint", 0, 5, "ticks"));
      d.registers.push_back(std::move(g));
    }

    // Register: R11..R12 Envelope Period (16-bit)
    {
      RegisterDescriptor g;
      g.key = "envelope_period";
      g.meaning = "PSG R11..R12 16-bit envelope generator period";
      g.width_bits = 16;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0xFFFFu;
      g.fields.push_back(make_field("period", "16-bit envelope divider", "uint", 0, 16, "ticks"));
      d.registers.push_back(std::move(g));
    }

    // Register: R13 Envelope Shape
    {
      RegisterDescriptor g;
      g.key = "envelope_shape";
      g.meaning = "PSG R13 envelope waveform shape control";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0x0Fu;
      g.fields.push_back(make_field("hold", "Hold final level", "bool", 0, 1));
      g.fields.push_back(make_field("alternate", "Alternate ramp direction", "bool", 1, 1));
      g.fields.push_back(make_field("attack", "Initial rising ramp", "bool", 2, 1));
      g.fields.push_back(make_field("continue_flag", "Continue after first cycle", "bool", 3, 1));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* psg = dynamic_cast<AY_3_891X*>(device);
    if (psg == nullptr) return fail_read(invalid("AY_3_891X target mismatch"));
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region) {
      std::uint32_t base_reg = 0;
      std::uint64_t limit = 0;
      if (req.target.target_key == "registers.raw") {
        base_reg = 0;
        limit = 16;
      } else if (req.target.target_key == "tone_channels") {
        base_reg = 0;
        limit = 6;
      } else if (req.target.target_key == "channel_amplitudes") {
        base_reg = 8;
        limit = 3;
      } else {
        return fail_read(Status{Status::Unavailable, "unknown PSG region: " + req.target.target_key});
      }
      if (req.target.offset_bytes >= limit ||
          req.target.length_bytes > limit - req.target.offset_bytes ||
          packed_output.size < req.target.length_bytes) {
        return fail_read(invalid("PSG region read out of bounds or short buffer"));
      }
      for (std::uint64_t i = 0; i < req.target.length_bytes; ++i) {
        packed_output.data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
            psg->read_debug_data8(base_reg + static_cast<uint32_t>(req.target.offset_bytes + i)) & 0xFFu);
      }
      ReadOutcome out;
      out.status = Status{};
      out.byte_count = req.target.length_bytes;
      out.valid_ranges = {ValidRange{0u, req.target.length_bytes}};
      return out;
    }

    if (req.target.target_key == "mixer_control") {
      return ok_u8(packed_output, static_cast<std::uint8_t>(psg->read_debug_data8(7) & 0xFFu));
    }
    if (req.target.target_key == "noise_period") {
      return ok_u8(packed_output, static_cast<std::uint8_t>(psg->read_debug_data8(6) & 0xFFu));
    }
    if (req.target.target_key == "envelope_period") {
      const std::uint16_t v =
          static_cast<std::uint16_t>(psg->read_debug_data8(11) & 0xFFu) |
          static_cast<std::uint16_t>((psg->read_debug_data8(12) & 0xFFu) << 8u);
      return ok_u16_le(packed_output, v);
    }
    if (req.target.target_key == "envelope_shape") {
      return ok_u8(packed_output, static_cast<std::uint8_t>(psg->read_debug_data8(13) & 0xFFu));
    }
    return fail_read(Status{Status::Unavailable, "unknown PSG register: " + req.target.target_key});
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }

  Status write(DEVICE* device, const WriteRequest& req) const override {
    auto* psg = dynamic_cast<AY_3_891X*>(device);
    if (psg == nullptr) return invalid("AY_3_891X target mismatch");
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region &&
        req.target.target_key == "registers.raw") {
      if (req.target.offset_bytes >= 16u || req.data.size() > 16u - req.target.offset_bytes) {
        return invalid("PSG registers.raw write out of bounds");
      }
      for (std::size_t i = 0; i < req.data.size(); ++i) {
        psg->write_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i), req.data[i]);
      }
      return Status{};
    }
    if (req.target.kind == SemanticTargetKind::Register) {
      if (req.target.target_key == "mixer_control" && req.data.size() == 1u) {
        psg->write_debug_data8(7, req.data[0]);
        return Status{};
      }
      if (req.target.target_key == "noise_period" && req.data.size() == 1u) {
        psg->write_debug_data8(6, req.data[0] & 0x1Fu);
        return Status{};
      }
      if (req.target.target_key == "envelope_period" && req.data.size() == 2u) {
        psg->write_debug_data8(11, req.data[0]);
        psg->write_debug_data8(12, req.data[1]);
        return Status{};
      }
      if (req.target.target_key == "envelope_shape" && req.data.size() == 1u) {
        psg->write_debug_data8(13, req.data[0] & 0x0Fu);
        return Status{};
      }
    }
    return Status{Status::Unsupported, "PSG target is read-only or unsupported for write"};
#else
    (void)req;
    return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
  }
};
#endif

// ---------------------------------------------------------------------------
// 3. YM2151 OPM Declarator (chip.ym2151)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_YM2151)
class Ym2151Declarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<YM2151*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "opm"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* opm = dynamic_cast<YM2151*>(device);
    if (opm == nullptr || out == nullptr) return invalid("null YM2151 device");

    DeviceDescriptor d;
    d.type_key = "chip.ym2151";
    d.instance_key = instance_key;
    d.meaning = opm->get_device_name() != nullptr ? std::string(opm->get_device_name())
                                                  : std::string("YM2151 OPM");
    d.schema_version = "1";

    // Region 1: full 256-byte OPM register map
    {
      RegionDescriptor r;
      r.key = "registers.raw";
      r.meaning = "YM2151 OPM 256-byte register file (0x00..0xFF)";
      r.byte_length = 256;
      r.base_bit = 0;
      r.endian = Endian::Little;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = true;
      r.axes.push_back(Axis{"reg", 256, 8});
      r.fields.push_back(make_field("value", "Raw OPM register byte", "hex", 0, 8));
      d.regions.push_back(std::move(r));
    }

    // Region 2: 8-channel Pan/Feedback/Connection (0x20..0x27)
    {
      RegionDescriptor r;
      r.key = "channel_pan_fb_con";
      r.meaning = "YM2151 per-channel stereo pan, feedback, and FM algorithm (0x20..0x27)";
      r.byte_length = 8;
      r.base_bit = 0;
      r.endian = Endian::PackedLsb0;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"channel", 8, 8});
      r.fields.push_back(make_field("connection", "FM connection algorithm (0..7)", "uint", 0, 3));
      r.fields.push_back(make_field("feedback", "Operator 1 self-feedback (0..7)", "uint", 3, 3));
      r.fields.push_back(make_field("right_enable", "Right channel output enable", "bool", 6, 1));
      r.fields.push_back(make_field("left_enable", "Left channel output enable", "bool", 7, 1));
      d.regions.push_back(std::move(r));
    }

    // Region 3: 4 operators x 8 channels Total Level attenuation (0x60..0x7F)
    // Hardware step is 0.75 dB = 3/4 dB (scale_num=3, scale_den=4).
    {
      RegionDescriptor r;
      r.key = "operator_tl";
      r.meaning = "YM2151 4x8 FM operator Total Level attenuation (0x60..0x7F, 0.75 dB/step)";
      r.byte_length = 32;
      r.base_bit = 0;
      r.endian = Endian::PackedLsb0;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"operator", 4, 64});
      r.axes.push_back(Axis{"channel", 8, 8});
      r.fields.push_back(make_field("attenuation", "Operator total level attenuation", "uint",
                                    0, 7, "dB", 3, 4, 0));
      d.regions.push_back(std::move(r));
    }

    // Register: 0x14 Timer & IRQ control
    {
      RegisterDescriptor g;
      g.key = "timer_irq_control";
      g.meaning = "YM2151 register 0x14 timer load, IRQ enable, and CSM mode";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0xBFu;
      g.fields.push_back(make_field("load_a", "Timer A load/run", "bool", 0, 1));
      g.fields.push_back(make_field("load_b", "Timer B load/run", "bool", 1, 1));
      g.fields.push_back(make_field("irq_en_a", "Timer A IRQ enable", "bool", 2, 1));
      g.fields.push_back(make_field("irq_en_b", "Timer B IRQ enable", "bool", 3, 1));
      g.fields.push_back(make_field("csm", "CSM key-on mode", "bool", 7, 1));
      d.registers.push_back(std::move(g));
    }

    // Register: 0x1B LFO waveform & CT outputs
    {
      RegisterDescriptor g;
      g.key = "lfo_waveform";
      g.meaning = "YM2151 register 0x1B LFO waveform and CT1/CT2 outputs";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.writable = true;
      g.allowed_write_mask = 0xC3u;
      g.fields.push_back(make_field(
          "waveform", "LFO modulation waveform", "enum", 0, 2, "", 1, 1, 0,
          {{"0", "sawtooth"}, {"1", "square"}, {"2", "triangle"}, {"3", "noise"}}));
      g.fields.push_back(make_field("ct1", "Control output CT1", "bool", 6, 1));
      g.fields.push_back(make_field("ct2", "Control output CT2", "bool", 7, 1));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* opm = dynamic_cast<YM2151*>(device);
    if (opm == nullptr) return fail_read(invalid("YM2151 target mismatch"));
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region) {
      std::uint32_t base_reg = 0;
      std::uint64_t limit = 0;
      if (req.target.target_key == "registers.raw") {
        base_reg = 0x00;
        limit = 256;
      } else if (req.target.target_key == "channel_pan_fb_con") {
        base_reg = 0x20;
        limit = 8;
      } else if (req.target.target_key == "operator_tl") {
        base_reg = 0x60;
        limit = 32;
      } else {
        return fail_read(Status{Status::Unavailable, "unknown YM2151 region: " + req.target.target_key});
      }
      if (req.target.offset_bytes >= limit ||
          req.target.length_bytes > limit - req.target.offset_bytes ||
          packed_output.size < req.target.length_bytes) {
        return fail_read(invalid("YM2151 region read out of bounds or short buffer"));
      }
      for (std::uint64_t i = 0; i < req.target.length_bytes; ++i) {
        packed_output.data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
            opm->read_debug_data8(base_reg + static_cast<uint32_t>(req.target.offset_bytes + i)) & 0xFFu);
      }
      ReadOutcome out;
      out.status = Status{};
      out.byte_count = req.target.length_bytes;
      out.valid_ranges = {ValidRange{0u, req.target.length_bytes}};
      return out;
    }

    if (req.target.target_key == "timer_irq_control") {
      return ok_u8(packed_output, static_cast<std::uint8_t>(opm->read_debug_data8(0x14) & 0xFFu));
    }
    if (req.target.target_key == "lfo_waveform") {
      return ok_u8(packed_output, static_cast<std::uint8_t>(opm->read_debug_data8(0x1B) & 0xFFu));
    }
    return fail_read(Status{Status::Unavailable, "unknown YM2151 register: " + req.target.target_key});
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }

  Status write(DEVICE* device, const WriteRequest& req) const override {
    auto* opm = dynamic_cast<YM2151*>(device);
    if (opm == nullptr) return invalid("YM2151 target mismatch");
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region &&
        req.target.target_key == "registers.raw") {
      if (req.target.offset_bytes >= 256u || req.data.size() > 256u - req.target.offset_bytes) {
        return invalid("YM2151 registers.raw write out of bounds");
      }
      for (std::size_t i = 0; i < req.data.size(); ++i) {
        opm->write_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i), req.data[i]);
      }
      return Status{};
    }
    if (req.target.kind == SemanticTargetKind::Register && req.data.size() == 1u) {
      if (req.target.target_key == "timer_irq_control") {
        opm->write_debug_data8(0x14, req.data[0] & 0xBFu);
        return Status{};
      }
      if (req.target.target_key == "lfo_waveform") {
        opm->write_debug_data8(0x1B, req.data[0] & 0xC3u);
        return Status{};
      }
    }
    return Status{Status::Unsupported, "YM2151 target is read-only or unsupported for write"};
#else
    (void)req;
    return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
  }
};
#endif

// ---------------------------------------------------------------------------
// 4. HD46505 CRTC Declarator (chip.hd46505)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_HD46505)
class Hd46505Declarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<HD46505*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "crtc"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* crtc = dynamic_cast<HD46505*>(device);
    if (crtc == nullptr || out == nullptr) return invalid("null HD46505 device");

    DeviceDescriptor d;
    d.type_key = "chip.hd46505";
    d.instance_key = instance_key;
    d.meaning = crtc->get_device_name() != nullptr ? std::string(crtc->get_device_name())
                                                   : std::string("HD46505 CRTC");
    d.schema_version = "1";

    // Region: 18 CRTC timing/address registers (R0..R17)
    {
      RegionDescriptor r;
      r.key = "crtc.regs";
      r.meaning = "HD46505 CRTC 18-byte register array (R0..R17)";
      r.byte_length = 18;
      r.base_bit = 0;
      r.endian = Endian::Little;
      r.read_effect = ReadEffect::None;
      r.readable = true;
      r.writable = false;
      r.axes.push_back(Axis{"reg", 18, 8});
      r.fields.push_back(make_field("value", "CRTC register raw byte", "uint", 0, 8));
      d.regions.push_back(std::move(r));
    }

    // Registers with hardware bias (+1) and Big-Endian 14-bit start address
    {
      RegisterDescriptor g;
      g.key = "h_total";
      g.meaning = "R0 horizontal total character periods (raw + 1)";
      g.width_bits = 8;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("chars", "Total horizontal characters", "uint", 0, 8, "chars", 1, 1, 1));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "h_displayed";
      g.meaning = "R1 horizontal displayed characters per line";
      g.width_bits = 8;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("chars", "Displayed horizontal characters", "uint", 0, 8, "chars"));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "sync_width";
      g.meaning = "R3 horizontal and vertical sync pulse widths";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("h_sync_width", "Horizontal sync width", "uint", 0, 4, "chars"));
      g.fields.push_back(make_field("v_sync_width", "Vertical sync width", "uint", 4, 4, "lines"));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "v_total";
      g.meaning = "R4 vertical total character rows (raw + 1)";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("rows", "Total vertical character rows", "uint", 0, 7, "rows", 1, 1, 1));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "v_displayed";
      g.meaning = "R6 vertical displayed character rows";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("rows", "Displayed vertical character rows", "uint", 0, 7, "rows"));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "max_scanline";
      g.meaning = "R9 scanlines per character row (raw + 1)";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("scanlines", "Scanlines per character row", "uint", 0, 5, "lines", 1, 1, 1));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "start_address";
      g.meaning = "R12 (high) / R13 (low) 14-bit big-endian display start address";
      g.width_bits = 16;
      g.endian = Endian::Big;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("address", "14-bit display refresh start address", "hex", 0, 14, "addr"));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* crtc = dynamic_cast<HD46505*>(device);
    if (crtc == nullptr) return fail_read(invalid("HD46505 target mismatch"));
    const uint8_t* regs = crtc->get_regs();
    if (regs == nullptr) {
      return fail_read(Status{Status::Unavailable, "HD46505::get_regs() returned null"});
    }

    if (req.target.kind == SemanticTargetKind::Region) {
      if (req.target.target_key != "crtc.regs") {
        return fail_read(Status{Status::Unavailable, "unknown CRTC region: " + req.target.target_key});
      }
      if (req.target.offset_bytes >= 18u ||
          req.target.length_bytes > 18u - req.target.offset_bytes) {
        return fail_read(invalid("CRTC crtc.regs read out of bounds"));
      }
      return ok_bytes(packed_output,
                      regs + static_cast<std::size_t>(req.target.offset_bytes),
                      static_cast<std::size_t>(req.target.length_bytes));
    }

    if (req.target.target_key == "h_total") return ok_u8(packed_output, regs[0]);
    if (req.target.target_key == "h_displayed") return ok_u8(packed_output, regs[1]);
    if (req.target.target_key == "sync_width") return ok_u8(packed_output, regs[3]);
    if (req.target.target_key == "v_total") return ok_u8(packed_output, regs[4]);
    if (req.target.target_key == "v_displayed") return ok_u8(packed_output, regs[6]);
    if (req.target.target_key == "max_scanline") return ok_u8(packed_output, regs[9]);
    if (req.target.target_key == "start_address") {
      const std::uint16_t addr_be =
          static_cast<std::uint16_t>((static_cast<std::uint16_t>(regs[12]) << 8u) | regs[13]);
      return ok_u16_be(packed_output, addr_be);
    }
    if (req.target.kind == SemanticTargetKind::Register) {
      for (std::uint32_t index = 0; index < 18u; ++index) {
        if (req.target.target_key == "r" + std::to_string(index)) {
          return ok_u8(packed_output, regs[index]);
        }
      }
    }
    return fail_read(Status{Status::Unavailable, "unknown CRTC register: " + req.target.target_key});
  }
};
#endif

#if defined(NEO_MACHINE_DEVICE_Z80) && defined(NEO_MACHINE_DEVICE_HD46505) && defined(USE_DEBUGGER)
ReadOutcome read_x1_text_region(VM_TEMPLATE* vm,
                                HD46505* crtc,
                                const ReadRequest& request,
                                MutableBytes packed_output) {
  if (vm == nullptr || crtc == nullptr) {
    return fail_read(Status{Status::Unavailable, "X1 text region requires a VM and HD46505"});
  }
  const std::uint8_t* registers = crtc->get_regs();
  const auto layout = derive_x1_text_layout(registers, 18u);
  if (!layout.has_value()) {
    return fail_read(Status{Status::Unavailable, "X1 CRTC has no visible text rectangle"});
  }

  const bool attributes = request.target.target_key == "text.attributes";
  if (!attributes && request.target.target_key != "text.characters") {
    return fail_read(Status{Status::Unavailable, "unknown X1 text region: " + request.target.target_key});
  }
  const std::uint64_t visible_extent =
      layout->visible_cells < kX1TextVramBytes ? layout->visible_cells : kX1TextVramBytes;
  if (request.target.offset_bytes > visible_extent ||
      request.target.length_bytes > visible_extent - request.target.offset_bytes ||
      packed_output.size < request.target.length_bytes ||
      (request.target.length_bytes != 0u && packed_output.data == nullptr)) {
    return fail_read(invalid("X1 text region read exceeds the current CRTC-visible extent"));
  }

  const char* raw_region_name = attributes ? "attribute_vram" : "text_vram";
  const std::uint64_t raw_generation = vm->get_raw_catalog_generation();
  std::uint32_t raw_slot_count = 0;
  if (vm->get_raw_slot_count(raw_generation, &raw_slot_count) != RAW_TRANSFER_OK) {
    return fail_read(Status{Status::Unavailable, "X1 Display raw catalog is unavailable"});
  }

  std::string raw_slot_id;
  for (std::uint32_t index = 0; index < raw_slot_count; ++index) {
    raw_region_metadata_t metadata{};
    if (vm->get_raw_header(raw_generation, index, &metadata) != RAW_TRANSFER_OK) continue;
    if (metadata.readable != 0u && std::strcmp(metadata.device_name, "Display") == 0 &&
        std::strcmp(metadata.region_name, raw_region_name) == 0 &&
        metadata.size_bytes >= kX1TextVramBytes) {
      raw_slot_id = metadata.slot_id;
      break;
    }
  }
  if (raw_slot_id.empty()) {
    return fail_read(Status{Status::Unavailable,
                            std::string("X1 Display raw region is unavailable: ") + raw_region_name});
  }

  std::uint64_t copied = 0;
  while (copied < request.target.length_bytes) {
    const std::uint64_t logical_offset = request.target.offset_bytes + copied;
    const std::uint16_t raw_offset = x1_text_vram_offset(*layout, logical_offset);
    const std::uint64_t bytes_to_boundary =
        static_cast<std::uint64_t>(kX1TextVramBytes - raw_offset);
    const std::uint64_t chunk_bytes =
        std::min(request.target.length_bytes - copied, bytes_to_boundary);
    const std::size_t chunk_size = static_cast<std::size_t>(chunk_bytes);
    const std::size_t output_offset = static_cast<std::size_t>(copied);
    const raw_transfer_result_t result = vm->copy_raw_out(
        raw_generation, raw_slot_id.c_str(), raw_offset,
        packed_output.data + output_offset, chunk_size,
        packed_output.size - output_offset);
    if (result.status != RAW_TRANSFER_OK || result.bytes_transferred != chunk_bytes) {
      return fail_read(Status{Status::Unavailable,
                              "X1 Display raw region read failed (status " +
                                  std::to_string(static_cast<int>(result.status)) + ")"});
    }
    copied += chunk_bytes;
  }

  ReadOutcome out;
  out.status = Status{};
  out.byte_count = request.target.length_bytes;
  out.valid_ranges = {ValidRange{0u, request.target.length_bytes}};
  return out;
}
#endif

// ---------------------------------------------------------------------------
// 5. X1 IOBUS Graphics VRAM Declarator (chip.x1_iobus_vram)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_X1_IOBUS)
class X1IoBusVramDeclarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<IOBUS*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "vram"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* iobus = dynamic_cast<IOBUS*>(device);
    if (iobus == nullptr || out == nullptr) return invalid("null IOBUS device");

    DeviceDescriptor d;
    d.type_key = "chip.x1_iobus_vram";
    d.instance_key = instance_key;
    d.meaning = iobus->get_device_name() != nullptr ? std::string(iobus->get_device_name())
                                                    : std::string("I/O Bus (VRAM)");
    d.schema_version = "1";

#ifdef USE_DEBUGGER
    const std::uint64_t total_bytes = iobus->get_debug_data_addr_space();
#else
    const std::uint64_t total_bytes = 0x18000u;
#endif
    const std::uint64_t plane_bytes = 0x4000u;
    const std::uint64_t plane_count = std::max<std::uint64_t>(1u, total_bytes / plane_bytes);

    RegionDescriptor r;
    r.key = "vram.planes";
    r.meaning = "X1 graphics VRAM planar bitmaps (16 KB per B/R/G plane)";
    r.byte_length = total_bytes;
    r.base_bit = 0;
    r.endian = Endian::Little;
    r.read_effect = ReadEffect::None;
    r.readable = true;
    r.writable = true;
    r.axes.push_back(Axis{"plane", plane_count, plane_bytes * 8u});
    r.axes.push_back(Axis{"byte", plane_bytes, 8u});
    r.fields.push_back(make_field("pixels", "8 monochrome pixels in plane byte", "hex", 0, 8));
    d.regions.push_back(std::move(r));

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* iobus = dynamic_cast<IOBUS*>(device);
    if (iobus == nullptr) return fail_read(invalid("IOBUS target mismatch"));
#ifdef USE_DEBUGGER
    if (req.target.kind != SemanticTargetKind::Region ||
        req.target.target_key != "vram.planes") {
      return fail_read(Status{Status::Unavailable, "unknown VRAM target: " + req.target.target_key});
    }
    const std::uint64_t limit = iobus->get_debug_data_addr_space();
    if (req.target.offset_bytes >= limit ||
        req.target.length_bytes > limit - req.target.offset_bytes ||
        packed_output.size < req.target.length_bytes) {
      return fail_read(invalid("VRAM read out of bounds or short buffer"));
    }
    for (std::uint64_t i = 0; i < req.target.length_bytes; ++i) {
      packed_output.data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
          iobus->read_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i)) & 0xFFu);
    }
    ReadOutcome out;
    out.status = Status{};
    out.byte_count = req.target.length_bytes;
    out.valid_ranges = {ValidRange{0u, req.target.length_bytes}};
    return out;
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }

  Status write(DEVICE* device, const WriteRequest& req) const override {
    auto* iobus = dynamic_cast<IOBUS*>(device);
    if (iobus == nullptr) return invalid("IOBUS target mismatch");
#ifdef USE_DEBUGGER
    if (req.target.kind == SemanticTargetKind::Region &&
        req.target.target_key == "vram.planes") {
      const std::uint64_t limit = iobus->get_debug_data_addr_space();
      if (req.target.offset_bytes >= limit || req.data.size() > limit - req.target.offset_bytes) {
        return invalid("VRAM write out of bounds");
      }
      for (std::size_t i = 0; i < req.data.size(); ++i) {
        iobus->write_debug_data8(static_cast<uint32_t>(req.target.offset_bytes + i), req.data[i]);
      }
      return Status{};
    }
    return Status{Status::Unsupported, "unknown VRAM target for write"};
#else
    (void)req;
    return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
  }
};
#endif

// ---------------------------------------------------------------------------
// 6. Z80DMA Declarator (chip.z80dma)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_Z80DMA)
class Z80DmaDeclarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<Z80DMA*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "dma"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* dma = dynamic_cast<Z80DMA*>(device);
    if (dma == nullptr || out == nullptr) return invalid("null Z80DMA device");

    DeviceDescriptor d;
    d.type_key = "chip.z80dma";
    d.instance_key = instance_key;
    d.meaning = dma->get_device_name() != nullptr ? std::string(dma->get_device_name())
                                                  : std::string("Z80 DMA");
    d.schema_version = "1";

    {
      RegisterDescriptor g;
      g.key = "port_a_addr";
      g.meaning = "Z80DMA Port A current 16-bit address";
      g.width_bits = 16;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("addr", "Port A address", "hex", 0, 16, "addr"));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "port_b_addr";
      g.meaning = "Z80DMA Port B current 16-bit address";
      g.width_bits = 16;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("addr", "Port B address", "hex", 0, 16, "addr"));
      d.registers.push_back(std::move(g));
    }
    {
      RegisterDescriptor g;
      g.key = "control_status";
      g.meaning = "Z80DMA synthesized channel control & status bitfields";
      g.width_bits = 16;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("status_byte", "DMA status register (RR0)", "hex", 0, 8));
      g.fields.push_back(make_field("enabled", "DMA transfer enabled", "bool", 8, 1));
      g.fields.push_back(make_field("ready", "DMA ready line state", "bool", 9, 1));
      g.fields.push_back(make_field(
          "port_a_space", "Port A bus type", "enum", 10, 1, "", 1, 1, 0,
          {{"0", "io"}, {"1", "memory"}}));
      g.fields.push_back(make_field(
          "port_b_space", "Port B bus type", "enum", 11, 1, "", 1, 1, 0,
          {{"0", "io"}, {"1", "memory"}}));
      g.fields.push_back(make_field(
          "direction", "Transfer direction", "enum", 12, 1, "", 1, 1, 0,
          {{"0", "port_b_to_port_a"}, {"1", "port_a_to_port_b"}}));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* dma = dynamic_cast<Z80DMA*>(device);
    if (dma == nullptr) return fail_read(invalid("Z80DMA target mismatch"));
#ifdef USE_DEBUGGER
    if (req.target.kind != SemanticTargetKind::Register) {
      return fail_read(Status{Status::Unavailable, "Z80DMA declares registers only"});
    }
    _TCHAR buf[512];
    std::memset(buf, 0, sizeof(buf));
    if (!dma->get_debug_regs_info(buf, sizeof(buf) / sizeof(buf[0]))) {
      return fail_read(Status{Status::Unavailable, "Z80DMA::get_debug_regs_info failed"});
    }
    const std::string info(buf);

    char space_a[16] = {};
    char space_b[16] = {};
    char dir[8] = {};
    unsigned int addr_a = 0, addr_b = 0, stat = 0;
    int cnt = 0, blk = 0, en = 0, rdy = 0;
    const int matched = std::sscanf(
        info.c_str(),
        "PORT-A(%15[^,],%X)%2[^P]PORT-B(%15[^,],%X) CNT=%d BLK=%d STAT=%X ENABLE=%d READY=%d",
        space_a, &addr_a, dir, space_b, &addr_b, &cnt, &blk, &stat, &en, &rdy);
    if (matched < 10) {
      return fail_read(Status{Status::Unavailable, "failed to parse Z80DMA debug info: " + info});
    }
    if (req.target.target_key == "port_a_addr") {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(addr_a & 0xFFFFu));
    }
    if (req.target.target_key == "port_b_addr") {
      return ok_u16_le(packed_output, static_cast<std::uint16_t>(addr_b & 0xFFFFu));
    }
    if (req.target.target_key == "control_status") {
      std::uint16_t word = static_cast<std::uint16_t>(stat & 0xFFu);
      if (en != 0) word |= (1u << 8u);
      if (rdy != 0) word |= (1u << 9u);
      if (std::strcmp(space_a, "MEM") == 0) word |= (1u << 10u);
      if (std::strcmp(space_b, "MEM") == 0) word |= (1u << 11u);
      if (std::strcmp(dir, "->") == 0) word |= (1u << 12u);
      return ok_u16_le(packed_output, word);
    }
    return fail_read(Status{Status::Unavailable, "unknown Z80DMA register: " + req.target.target_key});
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }
};
#endif

// ---------------------------------------------------------------------------
// 7. MB8877 FDC Declarator (chip.mb8877)
// ---------------------------------------------------------------------------

#if defined(NEO_MACHINE_DEVICE_MB8877)
class Mb8877Declarator final : public ICoreDeviceDeclarator {
 public:
  bool matches(DEVICE* device) const override {
    return dynamic_cast<MB8877*>(device) != nullptr;
  }

  std::string default_instance_prefix() const override { return "fdc"; }

  Status declare(DEVICE* device,
                 const std::string& instance_key,
                 DeviceDescriptor* out) const override {
    auto* fdc = dynamic_cast<MB8877*>(device);
    if (fdc == nullptr || out == nullptr) return invalid("null MB8877 device");

    DeviceDescriptor d;
    d.type_key = "chip.mb8877";
    d.instance_key = instance_key;
    d.meaning = fdc->get_device_name() != nullptr ? std::string(fdc->get_device_name())
                                                  : std::string("MB8877 FDC");
    d.schema_version = "1";

    auto add_u8_reg = [&](const std::string& key, const std::string& meaning,
                          const std::string& kind, const std::string& unit) {
      RegisterDescriptor g;
      g.key = key;
      g.meaning = meaning;
      g.width_bits = 8;
      g.endian = Endian::Little;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("value", meaning, kind, 0, 8, unit));
      d.registers.push_back(std::move(g));
    };

    add_u8_reg("cmdreg", "MB8877 command register", "hex", "");
    add_u8_reg("datareg", "MB8877 data register", "hex", "");
    add_u8_reg("trkreg", "MB8877 track register", "uint", "track");
    add_u8_reg("secreg", "MB8877 sector register", "uint", "sector");

    {
      RegisterDescriptor g;
      g.key = "drive_select";
      g.meaning = "MB8877 active floppy drive and head side selection";
      g.width_bits = 8;
      g.endian = Endian::PackedLsb0;
      g.read_effect = ReadEffect::None;
      g.readable = true;
      g.fields.push_back(make_field("drive", "Selected drive unit (0..3)", "uint", 0, 2));
      g.fields.push_back(make_field("side", "Selected disk head side", "uint", 2, 1));
      d.registers.push_back(std::move(g));
    }

    *out = std::move(d);
    return Status{};
  }

  ReadOutcome read(DEVICE* device,
                   const ReadRequest& req,
                   MutableBytes packed_output) const override {
    auto* fdc = dynamic_cast<MB8877*>(device);
    if (fdc == nullptr) return fail_read(invalid("MB8877 target mismatch"));
#ifdef USE_DEBUGGER
    if (req.target.kind != SemanticTargetKind::Register) {
      return fail_read(Status{Status::Unavailable, "MB8877 declares registers only"});
    }
    _TCHAR buf[2048];
    std::memset(buf, 0, sizeof(buf));
    if (!fdc->get_debug_regs_info(buf, sizeof(buf) / sizeof(buf[0]))) {
      return fail_read(Status{Status::Unavailable, "MB8877::get_debug_regs_info failed"});
    }
    const std::string info(buf);

    std::uint32_t v = 0;
    if (req.target.target_key == "cmdreg" && find_hex_after(info, "CMDREG=", &v)) {
      return ok_u8(packed_output, static_cast<std::uint8_t>(v & 0xFFu));
    }
    if (req.target.target_key == "datareg" && find_hex_after(info, "DATAREG=", &v)) {
      return ok_u8(packed_output, static_cast<std::uint8_t>(v & 0xFFu));
    }
    if (req.target.target_key == "trkreg" && find_hex_after(info, "TRKREG=", &v)) {
      return ok_u8(packed_output, static_cast<std::uint8_t>(v & 0xFFu));
    }
    if (req.target.target_key == "secreg" && find_hex_after(info, "SECREG=", &v)) {
      return ok_u8(packed_output, static_cast<std::uint8_t>(v & 0xFFu));
    }
    if (req.target.target_key == "drive_select") {
      std::uint32_t drv = 0;
      std::int64_t side = 0;
      if (!find_hex_after(info, "DRVREG=", &drv) || !find_dec_after(info, "SIDEREG=", &side)) {
        return fail_read(Status{Status::Unavailable, "failed to parse MB8877 drive/side"});
      }
      const std::uint8_t packed =
          static_cast<std::uint8_t>((drv & 0x03u) | ((side != 0 ? 1u : 0u) << 2u));
      return ok_u8(packed_output, packed);
    }
    return fail_read(Status{Status::Unavailable, "unknown MB8877 register: " + req.target.target_key});
#else
    (void)req;
    (void)packed_output;
    return fail_read(Status{Status::Unsupported, "core built without USE_DEBUGGER"});
#endif
  }
};
#endif

} // namespace

// ---------------------------------------------------------------------------
// VmTemplateDeviceCatalog
// ---------------------------------------------------------------------------

VmTemplateDeviceCatalog::VmTemplateDeviceCatalog() {
  register_builtin_declarators();
}

void VmTemplateDeviceCatalog::register_builtin_declarators() {
#if defined(NEO_MACHINE_DEVICE_Z80)
  declarators_.push_back(std::make_shared<Z80Declarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
  declarators_.push_back(std::make_shared<Ay3891xDeclarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_YM2151)
  declarators_.push_back(std::make_shared<Ym2151Declarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_HD46505)
  declarators_.push_back(std::make_shared<Hd46505Declarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_X1_IOBUS)
  declarators_.push_back(std::make_shared<X1IoBusVramDeclarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_Z80DMA)
  declarators_.push_back(std::make_shared<Z80DmaDeclarator>());
#endif
#if defined(NEO_MACHINE_DEVICE_MB8877)
  declarators_.push_back(std::make_shared<Mb8877Declarator>());
#endif
}

void VmTemplateDeviceCatalog::register_declarator(
    std::shared_ptr<const ICoreDeviceDeclarator> declarator) {
  if (declarator != nullptr) {
    declarators_.insert(declarators_.begin(), std::move(declarator));
  }
}

Status VmTemplateDeviceCatalog::collect_from_vm(VM_TEMPLATE* vm,
                                                const MachineKey& machine,
                                                Generation generation) {
  if (vm == nullptr) {
    return invalid("VM_TEMPLATE pointer is null");
  }
  vm_ = vm;
  machine_key_ = machine;
  generation_ = generation > 0u ? generation : 1u;
  bound_devices_.clear();
  index_by_key_.clear();
  unsupported_devices_.clear();

  SemanticCatalogBuilder builder(machine_key_, generation_);
  std::unordered_map<std::string, std::uint32_t> prefix_counters;

  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    // Priority 1: Native Neo self-declaring DEVICE (no core header edits needed).
    if (const auto* native = dynamic_cast<const INeoSemanticDevice*>(dev)) {
      const std::string key = "dev" + std::to_string(dev->this_device_id);
      DeviceDescriptor desc;
      const Status st = native->declare_semantic_device(key, &desc);
      if (!st.ok()) return st;
      const Status added = builder.declare_device(desc);
      if (!added.ok()) return added;

      BoundDevice bound;
      bound.instance_key = desc.instance_key;
      bound.device = dev;
      bound.native_device = native;
      bound.descriptor = std::move(desc);
      index_by_key_[bound.instance_key] = bound_devices_.size();
      bound_devices_.push_back(std::move(bound));
      continue;
    }

    // Priority 2: Self-contained per-chip declarator matched against DEVICE*.
    std::shared_ptr<const ICoreDeviceDeclarator> matched;
    for (const auto& decl : declarators_) {
      if (decl != nullptr && decl->matches(dev)) {
        matched = decl;
        break;
      }
    }

    if (matched != nullptr) {
      const std::string prefix = matched->default_instance_prefix();
      const std::uint32_t ordinal = prefix_counters[prefix]++;
      const std::string instance_key = prefix + std::to_string(ordinal);

      DeviceDescriptor desc;
      const Status st = matched->declare(dev, instance_key, &desc);
      if (!st.ok()) return st;
      if (is_x1_family_machine(machine_key_)) {
        if (desc.type_key == "chip.z80") append_x1_text_regions(desc);
        if (desc.type_key == "chip.hd46505") append_x1_crtc_register_details(desc);
      }
      const Status added = builder.declare_device(desc);
      if (!added.ok()) return added;

      BoundDevice bound;
      bound.instance_key = desc.instance_key;
      bound.device = dev;
      bound.declarator = matched;
      bound.descriptor = std::move(desc);
      index_by_key_[bound.instance_key] = bound_devices_.size();
      bound_devices_.push_back(std::move(bound));
    } else {
      // Priority 3: Transparent unsupported_devices inventory (TEM-0026 §6).
      const char* raw_name = dev->get_device_name();
      const std::string label =
          (raw_name != nullptr && raw_name[0] != '\0' ? std::string(raw_name)
                                                      : std::string("Device")) +
          "#" + std::to_string(dev->this_device_id);
      unsupported_devices_.push_back(label);
      builder.record_unsupported_device(label);
    }
  }

  snapshot_ = builder.build();
  return Status{};
}

void VmTemplateDeviceCatalog::set_generation(Generation generation) {
  generation_ = generation > 0u ? generation : 1u;
  SemanticCatalogBuilder builder(machine_key_, generation_);
  for (const BoundDevice& bound : bound_devices_) {
    (void)builder.declare_device(bound.descriptor);
  }
  for (const std::string& label : unsupported_devices_) {
    builder.record_unsupported_device(label);
  }
  snapshot_ = builder.build();
}

Status VmTemplateDeviceCatalog::describe(ISemanticSink& sink) const {
  for (const BoundDevice& bound : bound_devices_) {
    const Status st = sink.declare_device(bound.descriptor);
    if (!st.ok()) return st;
  }
  return Status{};
}

ReadOutcome VmTemplateDeviceCatalog::read(const ReadRequest& request,
                                          MutableBytes packed_output) const {
  if (request.generation != 0u && request.generation != generation_) {
    return fail_read(Status{Status::StaleGeneration, "VM device catalog generation mismatch"});
  }
  const auto it = index_by_key_.find(request.target.device_key);
  if (it == index_by_key_.end()) {
    return fail_read(Status{Status::Unavailable,
                            "unknown declared device_key: " + request.target.device_key});
  }
  const BoundDevice& bound = bound_devices_[it->second];
#if defined(NEO_MACHINE_DEVICE_Z80) && defined(NEO_MACHINE_DEVICE_HD46505) && defined(USE_DEBUGGER)
  if (is_x1_family_machine(machine_key_) && bound.descriptor.type_key == "chip.z80" &&
      request.target.kind == SemanticTargetKind::Region &&
      (request.target.target_key == "text.characters" ||
       request.target.target_key == "text.attributes")) {
    HD46505* crtc = nullptr;
    for (const BoundDevice& candidate : bound_devices_) {
      if (auto* candidate_crtc = dynamic_cast<HD46505*>(candidate.device)) {
        crtc = candidate_crtc;
        break;
      }
    }
    return read_x1_text_region(vm_, crtc, request, packed_output);
  }
#endif
  if (bound.native_device != nullptr) {
    return bound.native_device->read_semantic_target(request, packed_output);
  }
  if (bound.declarator != nullptr) {
    return bound.declarator->read(bound.device, request, packed_output);
  }
  return fail_read(Status{Status::Unavailable, "device binding has no reader"});
}

Status VmTemplateDeviceCatalog::write(const WriteRequest& request) {
  if (request.generation != 0u && request.generation != generation_) {
    return Status{Status::StaleGeneration, "VM device catalog generation mismatch"};
  }
  const auto it = index_by_key_.find(request.target.device_key);
  if (it == index_by_key_.end()) {
    return Status{Status::Unavailable,
                  "unknown declared device_key: " + request.target.device_key};
  }
  const BoundDevice& bound = bound_devices_[it->second];
  if (bound.native_device != nullptr) {
    return const_cast<INeoSemanticDevice*>(bound.native_device)->write_semantic_target(request);
  }
  if (bound.declarator != nullptr) {
    return bound.declarator->write(bound.device, request);
  }
  return Status{Status::Unsupported, "device binding has no writer"};
}

} // namespace neo::win

#ifdef __clang__
#pragma clang diagnostic pop
#endif
#ifdef _MSC_VER
#pragma warning(pop)
#endif
