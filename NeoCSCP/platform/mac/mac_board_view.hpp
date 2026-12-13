#pragma once

// Mac frontend wiring for one-board microcomputer board_view rendering
// (TEM-0308).
//
// Bridges neo::gui::parse_board_document / build_board_view /
// compose_board_transform and neo::mac::make_board_object with:
//   - Bundle / machine-home / checkout board asset path resolution
//     (matching mac_icons_wallpaper.cpp and mac_assets_appkit.mm TEM-0242)
//   - MacScreen (IVmFrameSource) and MacRenderSwitch / screenshots
//     (IMacFrameProvider)
//   - MacIconsWallpaperLayer (BoardTransform placement & board sampling rules)
//   - MacMainHost / MacEventRouter (WsObject board hit regions)
//
// The static board background and button assets are decoded, SHA-256 verified,
// and composited once through neo::gui::build_board_view() at initialization;
// each subsequent frame copies the static board canvas and overlays only the
// active "vm-screen-buffer" regions from the core VM framebuffer (honouring
// dynamic VM::max_draw_ranges() on machines such as tk80bs and ex80bs).

#include "gui/board_view.hpp"
#include "mac_events.hpp"
#include "mac_events_gui.hpp"
#include "mac_vm.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <map>
#include <string>
#include <vector>

namespace neo::mac {

// Resolved paths for a one-board machine's BoardDocument JSON and asset root.
struct MacBoardAssetPaths {
  // Absolute or relative path to persistent_datas/neo/boards/{variant}.json.
  std::string document_path;
  // Directory against which BoardAsset::path (e.g. "src/res/tk80bs/board.png")
  // is resolved by neo::gui::build_board_view().
  std::string asset_root;
  // Human-readable label of which search tier matched ("home", "bundle",
  // "env", "cwd", "executable").
  std::string source;
};

// Resolves a one-board machine's board document and asset root following the
// Mac frontend's resource/home conventions:
//   1. Machine home folder override (when both JSON and board PNG exist there)
//   2. Running .app bundle Contents/Resources (TEM-0242 self-contained bundle)
//   3. NEOCSCP_BOARD_ROOT environment variable
//   4. Current working directory / executable directory ancestors (checkout)
Result<MacBoardAssetPaths> resolve_mac_board_paths(const std::string& variant,
                                                   const std::string& home_folder);

// Mac board_view layer for ONE_BOARD_MICRO_COMPUTER targets.
//
// Wraps an underlying IMacVm as both IVmFrameSource and IMacFrameProvider so
// MacScreen, MacRenderSwitch, MacObserveController, MacStateController, and
// MacShell::take_screenshot() all observe the composed board canvas (static
// board + button layers from neo::gui::build_board_view + live VM LED/CRT
// regions).
class MacBoardViewLayer final : public IVmFrameSource, public IMacFrameProvider {
 public:
  MacBoardViewLayer() = default;
  ~MacBoardViewLayer() override = default;
  MacBoardViewLayer(const MacBoardViewLayer&) = delete;
  MacBoardViewLayer& operator=(const MacBoardViewLayer&) = delete;

  // Loads and parses the board JSON for `variant`, verifies and composes the
  // static board + button layers via neo::gui::build_board_view(), and binds
  // `vm` as the live source for "vm-screen-buffer" regions.
  //
  // A missing/corrupted asset or SHA-256 mismatch is returned as an error with
  // diagnostics preserved in diagnostics(); this layer never silently falls
  // back to a generic screen.
  Status initialize(const std::string& variant,
                    const std::string& home_folder,
                    IMacVm* vm);

  // Explicit path overload used by unit tests and custom harnesses.
  Status initialize_with_paths(const MacBoardAssetPaths& paths, IMacVm* vm);

  // Detaches from the VM and releases cached pixel buffers.
  void reset();

  bool ready() const { return ready_; }
  const std::string& variant() const { return variant_; }
  const MacBoardAssetPaths& paths() const { return paths_; }
  const gui::BoardDocument& document() const { return document_; }
  const std::vector<gui::BoardDiagnostic>& diagnostics() const { return diagnostics_; }
  const std::vector<std::string>& static_drawn_layers() const { return static_drawn_layers_; }
  const std::string& last_error() const { return last_error_; }

  std::uint32_t canvas_width() const { return document_.canvas_width; }
  std::uint32_t canvas_height() const { return document_.canvas_height; }
  const ByteBuffer& static_canvas_rgba() const { return static_canvas_rgba_; }

  // Computes and caches the single affine BoardTransform for placing the board
  // inside `available_rect` on `surface` using neo::gui::compose_board_transform
  // (Orientation::Portrait = 0 degree desktop orientation).
  Result<gui::BoardTransform> update_transform(const SurfaceMetrics& surface,
                                               const Rect& available_rect);

  const gui::BoardTransform& transform() const { return transform_; }
  bool has_transform() const { return has_transform_; }
  Generation transform_generation() const { return transform_generation_; }

  // Selects sampling according to board_view policy: upscaling is always
  // Nearest; downscaling may use Bilinear only when both axes downscale,
  // backend supports bilinear, and requested sampling is Bilinear.
  static Sampling select_board_sampling(const Rect& dest,
                                        std::uint32_t source_width,
                                        std::uint32_t source_height,
                                        Sampling requested_sampling,
                                        bool backend_supports_bilinear);

  // Builds the software-window-system WsObject subtree for this board via
  // neo::mac::make_board_object() using the current BoardTransform.
  std::unique_ptr<WsObject> build_ws_object(IWsActionSink* sink);

  // Composites `vm_rgba` (tightly packed RGBA8888 of size `vm_width x vm_height`)
  // into `out` over the cached static board canvas, applying only enabled
  // "vm-screen-buffer" layers whose region index is < active_draw_ranges
  // (or all enabled VM layers when active_draw_ranges < 0).
  Status compose_canvas_rgba(const ByteBuffer& vm_rgba,
                             std::uint32_t vm_width,
                             std::uint32_t vm_height,
                             int active_draw_ranges,
                             ByteBuffer* out) const;

  // Visual state fingerprint incorporating readiness, active draw ranges, and
  // transform generation for MacShell::visual_state_hash().
  std::uint64_t state_fingerprint() const;

  // IVmFrameSource implementation.
  Result<ScreenGeometry> query_geometry() const override;
  Status copy_rows(int first_row, int row_count, ByteBuffer* out) const override;
  PixelFormat native_format() const override;

  // IMacFrameProvider implementation.
  Result<FramePacket> frame() const override;
  std::uint64_t layout_generation() const override;
  std::uint64_t frame_sequence() const override;

 private:
  struct ButtonImage {
    std::string placement;
    int index = 0;
    Rect control{};
    gui::DecodedAsset image;
  };
  bool button_pointer(const std::string& placement,
                      const MacPointerEvent& event, bool inside);
  void paint_button(ByteBuffer* canvas, const ButtonImage& button, bool pressed) const;
  std::vector<ButtonImage> buttons_;
  ByteBuffer board_background_rgba_;
  std::map<std::uint64_t, std::string> pointer_buttons_;
  std::map<std::uint64_t, bool> pointer_inside_;
  std::uint64_t visual_generation_ = 0;

  struct VmRegionLayer {
    std::string id;
    int region_index = 0;
    Rect source{};
    Rect destination{};
    std::int32_t pivot_x = 0;
    std::int32_t pivot_y = 0;
    std::int32_t z = 0;
    bool enabled = true;
  };

  Status ensure_composed_frame() const;

  bool ready_ = false;
  std::string variant_;
  MacBoardAssetPaths paths_{};
  IMacVm* vm_ = nullptr;
  gui::BoardDocument document_{};
  ByteBuffer static_canvas_rgba_;
  std::vector<gui::BoardDiagnostic> diagnostics_;
  std::vector<std::string> static_drawn_layers_;
  std::vector<VmRegionLayer> vm_layers_;
  std::string last_error_;

  gui::BoardTransform transform_{};
  bool has_transform_ = false;
  Generation transform_generation_ = 0;

  mutable ByteBuffer composed_rgba_;
  mutable std::uint64_t composed_vm_sequence_ = 0;
  mutable int composed_draw_ranges_ = -2;
  mutable bool has_composed_frame_ = false;
};

}  // namespace neo::mac
