// Unit and integration tests for TEM-0308 MacBoardViewLayer wiring.
//
// Verifies:
//  1. All 10 one-board machines load, SHA-256-verify, decode, and composite
//     their board + button assets via neo::gui::build_board_view() with zero
//     diagnostics.
//  2. MacBoardViewLayer::compose_canvas_rgba() matches a full
//     neo::gui::build_board_view(..., compose_vm_regions = true) bit-for-bit.
//  3. Dynamic board_active_draw_ranges() masking (tk80bs / ex80bs) preserves
//     the board PNG under the CRT when active_draw_ranges == 8 and draws the
//     CRT when active_draw_ranges == 9.
//  4. update_transform(), select_board_sampling(), and build_ws_object()
//     (make_board_object()) agree on geometry and sampling policy.
//  5. Negative case: missing or hash-mismatched asset fails with diagnostics
//     rather than silently substituting a generic screen.
//  6. Path resolution honours home-folder override before checkout fallback.

#include "mac_board_view.hpp"
#include "gui/board_view.hpp"
#include "mac_events.hpp"

#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace neo;
using namespace neo::mac;

int g_failures = 0;

void check(bool cond, const std::string& msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg.c_str());
    ++g_failures;
  }
}

class FakeOneBoardVm final : public IMacVm {
 public:
  FakeOneBoardVm(std::string variant, std::uint32_t w, std::uint32_t h, int draw_ranges)
      : variant_(std::move(variant)), width_(w), height_(h), draw_ranges_(draw_ranges) {
    pixels_.assign(static_cast<std::size_t>(w) * h * 4u, 0u);
  }

  void fill_rect(int rx, int ry, int rw, int rh,
                 std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    for (int y = ry; y < ry + rh; ++y) {
      if (y < 0 || y >= static_cast<int>(height_)) continue;
      for (int x = rx; x < rx + rw; ++x) {
        if (x < 0 || x >= static_cast<int>(width_)) continue;
        const std::size_t idx =
            (static_cast<std::size_t>(y) * width_ + static_cast<std::size_t>(x)) * 4u;
        pixels_[idx] = r;
        pixels_[idx + 1] = g;
        pixels_[idx + 2] = b;
        pixels_[idx + 3] = a;
      }
    }
    ++sequence_;
  }

  void set_draw_ranges(int r) { draw_ranges_ = r; }
  Status press_board_button(int index) override {
    clicks.push_back(index);
    return {};
  }
  std::vector<int> clicks;

  Status step() override {
    ++sequence_;
    return Status{};
  }
  bool is_one_board_computer() const override { return true; }
  std::string board_variant_name() const override { return variant_; }
  int board_active_draw_ranges() const override { return draw_ranges_; }

  Result<ScreenGeometry> query_geometry() const override {
    ScreenGeometry g{width_, height_, width_, height_, width_, height_};
    return {Status{}, g};
  }
  Status copy_rows(int first_row, int row_count, ByteBuffer* out) const override {
    const std::size_t stride = static_cast<std::size_t>(width_) * 4u;
    const std::size_t begin = static_cast<std::size_t>(first_row) * stride;
    const std::size_t end = static_cast<std::size_t>(first_row + row_count) * stride;
    out->assign(pixels_.begin() + static_cast<std::ptrdiff_t>(begin),
                pixels_.begin() + static_cast<std::ptrdiff_t>(end));
    return Status{};
  }
  PixelFormat native_format() const override { return PixelFormat::Rgba8888; }

  Result<FramePacket> frame() const override {
    FramePacket p;
    auto lease = std::make_shared<FrameLease>();
    lease->storage = std::make_shared<const ByteBuffer>(pixels_);
    lease->format = PixelFormat::Rgba8888;
    lease->width = width_;
    lease->height = height_;
    lease->stride_bytes = width_ * 4u;
    lease->sequence = sequence_;
    p.vm_frame = lease;
    return {Status{}, p};
  }
  std::uint64_t layout_generation() const override { return 0; }
  std::uint64_t frame_sequence() const override { return sequence_; }

  const ByteBuffer& pixels() const { return pixels_; }

 private:
  std::string variant_;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  int draw_ranges_ = -1;
  std::uint64_t sequence_ = 0;
  ByteBuffer pixels_;
};

class RefCaptureBackend final : public IRenderBackend {
 public:
  ProbeResult probe(const SurfaceMetrics&) const override {
    ProbeResult r;
    r.status = Status{};
    r.capabilities.bilinear = true;
    r.capabilities.alpha = true;
    r.capabilities.max_texture_width = 8192u;
    r.capabilities.max_texture_height = 8192u;
    return r;
  }
  Status open(ISurfacePort&, const SurfaceMetrics&, Generation) override { return Status{}; }
  Result<TextureKey> upload(ImageView image) override {
    canvas.assign(image.bytes.data, image.bytes.data + image.bytes.size);
    return {Status{}, TextureKey{1u, 1u}};
  }
  Status release_texture(TextureKey) override { return Status{}; }
  Result<PresentToken> render(const FramePacket&) override { return {Status{}, PresentToken{}}; }
  Status present(PresentToken) override { return Status{}; }
  bool completed(PresentToken) const override { return true; }
  Status close() override { return Status{}; }
  ByteBuffer canvas;
};

class DirectRegionSource final : public gui::IVmRegionSource {
 public:
  DirectRegionSource(const gui::BoardDocument& doc, const ByteBuffer& vm_rgba,
                     std::uint32_t vm_w)
      : doc_(doc), vm_rgba_(vm_rgba), vm_w_(vm_w) {}

  std::optional<ByteBuffer> region(const std::string& layer_id,
                                   std::uint32_t w,
                                   std::uint32_t h) override {
    for (const auto& layer : doc_.layers) {
      if (layer.id != layer_id) continue;
      ByteBuffer out(static_cast<std::size_t>(w) * h * 4u, 0u);
      for (std::uint32_t y = 0; y < h; ++y) {
        const std::size_t src_off =
            (static_cast<std::size_t>(layer.source.y + static_cast<std::int32_t>(y)) * vm_w_ +
             static_cast<std::size_t>(layer.source.x)) * 4u;
        const std::size_t dst_off = static_cast<std::size_t>(y) * w * 4u;
        std::memcpy(&out[dst_off], &vm_rgba_[src_off], static_cast<std::size_t>(w) * 4u);
      }
      return out;
    }
    return std::nullopt;
  }

 private:
  const gui::BoardDocument& doc_;
  const ByteBuffer& vm_rgba_;
  std::uint32_t vm_w_;
};

void test_all_ten_machines(const std::string& repo_root) {
  struct Expected {
    const char* name;
    std::uint32_t w;
    std::uint32_t h;
    std::size_t hits;
  };
  const Expected machines[] = {
      {"babbage2nd", 640, 483, 21},
      {"bx1", 1280, 576, 100},
      {"crc80", 768, 512, 25},
      {"ex80bs", 960, 670, 25},
      {"mp85", 784, 523, 25},
      {"smb80te", 768, 512, 25},
      {"tk80bs", 784, 428, 25},
      {"tk85", 784, 534, 26},
      {"trnjr", 768, 512, 25},
      {"ys6464a", 640, 357, 21},
  };

  for (const auto& m : machines) {
    FakeOneBoardVm vm(m.name, m.w, m.h, -1);
    MacBoardAssetPaths paths;
    paths.document_path = repo_root + "/persistent_datas/neo/boards/" + m.name + ".json";
    paths.asset_root = repo_root;
    paths.source = "test";

    MacBoardViewLayer layer;
    const Status st = layer.initialize_with_paths(paths, &vm);
    check(st.ok(), std::string(m.name) + ": initialize_with_paths failed: " + st.detail);
    check(layer.ready(), std::string(m.name) + ": layer not ready");
    check(layer.diagnostics().empty(), std::string(m.name) + ": expected 0 diagnostics");
    check(layer.canvas_width() == m.w && layer.canvas_height() == m.h,
          std::string(m.name) + ": canvas dimensions mismatch");
    check(!layer.static_drawn_layers().empty(),
          std::string(m.name) + ": static_drawn_layers empty");

    // Verify non-black pixels exist on the static board canvas.
    std::size_t non_black = 0;
    const ByteBuffer& static_px = layer.static_canvas_rgba();
    for (std::size_t i = 0; i + 3 < static_px.size(); i += 4) {
      if (static_px[i] != 0 || static_px[i + 1] != 0 || static_px[i + 2] != 0) {
        ++non_black;
      }
    }
    check(non_black > static_cast<std::size_t>(m.w) * m.h / 4u,
          std::string(m.name) + ": static board canvas has too few non-black pixels");

    // Verify BoardTransform and make_board_object() WsObject subtree.
    SurfaceMetrics surf{};
    surf.width_px = 1280;
    surf.height_px = 800;
    surf.safe_rect_px = Rect{0, 0, 1280, 800};
    surf.orientation = Orientation::Portrait;
    const auto tr = layer.update_transform(surf, Rect{64, 0, 1152, 800});
    check(tr.status.ok() && tr.value.has_value(),
          std::string(m.name) + ": update_transform failed");
    auto ws = layer.build_ws_object(nullptr);
    check(ws != nullptr, std::string(m.name) + ": build_ws_object returned null");
    if (ws != nullptr) {
      check(ws->children().size() == m.hits,
            std::string(m.name) + ": hit region child count mismatch");
    }

    // Real router/capture path with a frozen VM frame: visual changes must
    // invalidate the cache independently of emulation progress.
    MacEventRouter router;
    router.set_root(ws.get());
    const WsObject* first = ws->child("hit-button00");
    check(first != nullptr, "missing first button hit object");
    if (!first) continue;
    MacPointerEvent event;
    event.pointer_id = 17;
    event.x = first->bounds().x + first->bounds().width / 2;
    event.y = first->bounds().y + first->bounds().height / 2;
    event.buttons = 1;
    event.phase = MacPointerPhase::Down;
    ByteBuffer released, held, restored;
    check(layer.copy_rows(0, m.h, &released).ok(), "released frame");
    const auto sequence = layer.frame_sequence();
    const auto fingerprint = layer.state_fingerprint();
    check(router.pointer(event).ok(), "router down");
    check(layer.copy_rows(0, m.h, &held).ok() && held != released,
          std::string(m.name) + ": held button must change the rendered frame");
    check(layer.frame_sequence() > sequence && layer.state_fingerprint() != fingerprint,
          "pressed visual must invalidate frame and visual fingerprint");
    check(vm.clicks.empty(), "Windows click activates on release, not down");

    // Inspect the PNG's source pixel at the Windows normal and pressed origins.
    const auto& control = *std::find_if(layer.document().layers.begin(),
        layer.document().layers.end(), [](const auto& l) { return l.id == "button00"; });
    const auto& asset = *std::find_if(layer.document().assets.begin(),
        layer.document().assets.end(), [&](const auto& a) { return a.key == control.asset_key; });
    const auto png = gui::decode_png_file(repo_root + "/" + asset.path);
    const auto pixel = [&](int x, int y) {
      return (static_cast<std::size_t>(control.destination.y + y) * m.w +
              control.destination.x + x) * 4u;
    };
    check(std::memcmp(released.data() + pixel(1, 1), png.value->rgba.data(), 4) == 0,
          "released PNG starts at control +1,+1 without stretching");
    check(std::memcmp(held.data() + pixel(2, 2), png.value->rgba.data(), 4) == 0,
          "pressed PNG starts at control +2,+2");
    // A pixel near the far edge proves the full PNG is scaled into width-2.
    const int tx = static_cast<int>(png.value->width) - 3;
    const int ty = static_cast<int>(png.value->height) - 3;
    const auto source = (static_cast<std::size_t>(png.value->height - 1) * png.value->width +
                         png.value->width - 1) * 4u;
    check(std::memcmp(held.data() + pixel(tx + 2, ty + 2),
                      png.value->rgba.data() + source, 4) == 0,
          "pressed PNG scales the full source into dimensions minus two");
    event.phase = MacPointerPhase::Up;
    event.buttons = 0;
    check(router.pointer(event).ok(), "router up");
    check(layer.copy_rows(0, m.h, &restored).ok() && restored == released,
          "release must restore the exact frame");
    check(vm.clicks == std::vector<int>{0}, "completed click must deliver table index zero");

    event.phase = MacPointerPhase::Down;
    event.buttons = 1;
    (void)router.pointer(event);
    event.phase = MacPointerPhase::Move;
    const auto saved_x = event.x;
    event.x = -20;
    (void)router.pointer(event);
    check(layer.copy_rows(0, m.h, &restored).ok() && restored == released,
          "drag out restores normal image");
    event.x = saved_x;
    (void)router.pointer(event);
    check(layer.copy_rows(0, m.h, &restored).ok() && restored == held,
          "drag back restores pressed image");
    check(router.cancel().ok(), "focus loss / resize cancels capture");
    check(layer.copy_rows(0, m.h, &restored).ok() && restored == released,
          "cancel restores normal image");
    check(vm.clicks.size() == 1, "cancel must not activate button");
    event.phase = MacPointerPhase::Down;
    (void)router.pointer(event);
    event.phase = MacPointerPhase::Up;
    event.x = -20;
    event.buttons = 0;
    (void)router.pointer(event);
    check(vm.clicks.size() == 1, "release outside must not activate button");

    // All 318 controls, including reset and BX-1's final key, must deliver
    // their resource/table index through the same hit tree.
    for (std::size_t i = 0; i < ws->children().size(); ++i) {
      const auto& bounds = ws->children()[i]->bounds();
      event.x = bounds.x + bounds.width / 2;
      event.y = bounds.y + bounds.height / 2;
      event.phase = MacPointerPhase::Down;
      event.buttons = 1;
      (void)router.pointer(event);
      event.phase = MacPointerPhase::Up;
      event.buttons = 0;
      (void)router.pointer(event);
      check(vm.clicks.size() == i + 2 && vm.clicks.back() == static_cast<int>(i),
            std::string(m.name) + ": every control must deliver its table index");
    }
    const auto before_right = layer.frame_sequence();
    event.phase = MacPointerPhase::Down;
    event.buttons = 2;
    (void)router.pointer(event);
    check(layer.frame_sequence() == before_right, "right button must not press board control");
    (void)router.cancel();
  }
}

void test_bit_exact_and_dynamic_ranges(const std::string& repo_root) {
  FakeOneBoardVm vm("tk80bs", 784, 428, 9);
  // Paint bright red into LED 0 (461, 28, 33, 46) and bright green into CRT (4, 158, 512, 256).
  vm.fill_rect(461, 28, 33, 46, 255, 16, 16, 255);
  vm.fill_rect(4, 158, 512, 256, 0, 220, 40, 255);

  MacBoardAssetPaths paths;
  paths.document_path = repo_root + "/persistent_datas/neo/boards/tk80bs.json";
  paths.asset_root = repo_root;
  paths.source = "test";

  MacBoardViewLayer layer;
  const Status st = layer.initialize_with_paths(paths, &vm);
  check(st.ok(), "tk80bs bit-exact init failed: " + st.detail);

  // Full reference build_board_view with compose_vm_regions = true.
  DirectRegionSource region_src(layer.document(), vm.pixels(), 784);
  gui::BoardViewRequest req;
  req.document = layer.document();
  // Independent GUI compositor reference with Windows released image geometry.
  for (auto& button : req.document.layers) {
    if (button.id.compare(0, 6, "button") != 0) continue;
    button.destination.x += 1;
    button.destination.y += 1;
    button.destination.width = button.source.width;
    button.destination.height = button.source.height;
  }
  req.asset_root = repo_root;
  req.document_path = paths.document_path;
  req.surface.width_px = 784;
  req.surface.height_px = 428;
  req.surface.safe_rect_px = Rect{0, 0, 784, 428};
  req.surface.orientation = Orientation::Portrait;
  req.surface.generation = 1u;
  req.compose_vm_regions = true;
  req.vm_regions = &region_src;

  RefCaptureBackend ref_backend;
  auto ref_view = gui::build_board_view(req, ref_backend);
  check(ref_view.status.ok() && ref_view.value.has_value(), "reference build_board_view failed");
  check(ref_view.value->diagnostics.empty(), "reference build_board_view had diagnostics");

  ByteBuffer actual;
  const Status copied = layer.copy_rows(0, 428, &actual);
  check(copied.ok(), "layer.copy_rows failed");
  check(actual == ref_backend.canvas,
        "MacBoardViewLayer composed canvas must match gui::build_board_view bit-for-bit");

  // Dynamic draw_ranges masking: switch to 8 ranges (CRT off, LEDs on).
  vm.set_draw_ranges(8);
  ByteBuffer masked;
  check(layer.copy_rows(0, 428, &masked).ok(), "masked copy_rows failed");
  // Inside LED 0 (470, 40): still red from VM.
  const std::size_t led_idx = (static_cast<std::size_t>(40) * 784 + 470) * 4u;
  check(masked[led_idx] == 255 && masked[led_idx + 1] == 16 && masked[led_idx + 2] == 16,
        "LED 0 must still reflect VM pixels when draw_ranges == 8");
  // Inside CRT (100, 200): must match static board PNG, NOT green VM pixels.
  const std::size_t crt_idx = (static_cast<std::size_t>(200) * 784 + 100) * 4u;
  const ByteBuffer& static_px = layer.static_canvas_rgba();
  check(masked[crt_idx] == static_px[crt_idx] &&
            masked[crt_idx + 1] == static_px[crt_idx + 1] &&
            masked[crt_idx + 2] == static_px[crt_idx + 2],
        "CRT region must preserve static board pixels when draw_ranges == 8");
  check(actual[crt_idx] == 0 && actual[crt_idx + 1] == 220 && actual[crt_idx + 2] == 40,
        "CRT region must show VM pixels when draw_ranges == 9");
}

void test_sampling_policy() {
  check(MacBoardViewLayer::select_board_sampling(
            Rect{0, 0, 1568, 856}, 784, 428, Sampling::Bilinear, true) == Sampling::Nearest,
        "upscale must force Nearest");
  check(MacBoardViewLayer::select_board_sampling(
            Rect{0, 0, 392, 214}, 784, 428, Sampling::Bilinear, true) == Sampling::Bilinear,
        "pure downscale with bilinear enabled should use Bilinear");
  check(MacBoardViewLayer::select_board_sampling(
            Rect{0, 0, 392, 214}, 784, 428, Sampling::Bilinear, false) == Sampling::Nearest,
        "downscale without backend bilinear must use Nearest");
  check(MacBoardViewLayer::select_board_sampling(
            Rect{0, 0, 392, 428}, 784, 428, Sampling::Bilinear, true) == Sampling::Nearest,
        "mixed axis scale must use Nearest");
}

void test_tk85_black_rectangle(const std::string& root) {
  FakeOneBoardVm vm("tk85", 784, 534, 8);
  vm.fill_rect(0, 0, 784, 534, 0, 0, 0, 255);
  MacBoardViewLayer layer;
  check(layer.initialize_with_paths(
      {root + "/persistent_datas/neo/boards/tk85.json", root, "test"}, &vm).ok(),
      "TK85 black-region initialization");
  ByteBuffer pixels;
  check(layer.copy_rows(0, 534, &pixels).ok(), "TK85 black-region composition");
  const auto old_led = (static_cast<std::size_t>(28) * 784 + 461) * 4u;
  const auto correct_led = (static_cast<std::size_t>(130) * 784 + 446) * 4u;
  check(std::memcmp(pixels.data() + old_led,
                    layer.static_canvas_rgba().data() + old_led, 4) == 0,
        "TK85 old TK80BS LED location must preserve the board photo");
  check(pixels[correct_led] == 0 && pixels[correct_led + 1] == 0 &&
            pixels[correct_led + 2] == 0 && pixels[correct_led + 3] == 255,
        "TK85 correct LED location must receive VM output");
}

void test_negative_missing_asset(const std::string& repo_root) {
  FakeOneBoardVm vm("tk80bs", 784, 428, 8);
  MacBoardAssetPaths bad;
  bad.document_path = repo_root + "/persistent_datas/neo/boards/tk80bs.json";
  bad.asset_root = repo_root + "/persistent_datas/neo/boards";  // wrong root: missing PNGs
  bad.source = "negative-test";

  MacBoardViewLayer layer;
  const Status st = layer.initialize_with_paths(bad, &vm);
  check(!st.ok(), "missing assets must fail initialization");
  check(!layer.ready(), "failed board_view must not be ready");
  check(!layer.diagnostics().empty(), "missing assets must populate diagnostics");
}

void test_home_resolution_override(const std::string& repo_root) {
  const auto resolved_cwd = resolve_mac_board_paths("tk80bs", "");
  check(resolved_cwd.status.ok() && resolved_cwd.value.has_value(),
        "resolve_mac_board_paths from checkout must succeed");

  // Passing repo_root explicitly as home_folder must hit tier "home".
  const auto resolved_home = resolve_mac_board_paths("tk80bs", repo_root);
  check(resolved_home.status.ok() && resolved_home.value.has_value() &&
            resolved_home.value->source == "home",
        "resolve_mac_board_paths must prefer home override when assets exist there");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string repo_root = (argc >= 2 && argv[1][0] != '\0') ? argv[1] : ".";
  test_all_ten_machines(repo_root);
  test_bit_exact_and_dynamic_ranges(repo_root);
  test_sampling_policy();
  test_tk85_black_rectangle(repo_root);
  test_negative_missing_asset(repo_root);
  test_home_resolution_override(repo_root);
  if (g_failures != 0) {
    std::fprintf(stderr, "mac_board_view_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("PASS: mac_board_view_test (all 10 one-board machines + bit-exact + dynamic ranges + sampling + negative + resolution)\n");
  return 0;
}
