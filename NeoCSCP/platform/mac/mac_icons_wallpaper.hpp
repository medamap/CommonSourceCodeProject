#pragma once

// Mac frontend wiring for Neo's GUI-layer icons, wallpaper, progress bar, and
// tap/click hit-testing (TEM-0090).
//
// Bridges neo::gui::IconsWallpaperController with:
//   - MacScreen / Metal -> CoreGraphics -> Direct render chain (no GLES, no native GUI)
//   - MacEventRouter / WsObject software window system (tap/click hit-testing)
//   - MacLayout / MacColorVisionMode / MacMenuActions
//
// Movie background and superimpose remain explicitly out of scope and are
// rejected through the underlying gui controller.

#include "gui/icons_wallpaper.hpp"
#include "mac_events.hpp"
#include "mac_events_gui.hpp"
#include "mac_layout.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

class MacBoardViewLayer;
class MacScreen;

// Optional host/machine callback receiving icon tap/click actions from the
// GUI icon bands.
class IMacIconActionTarget {
 public:
  virtual ~IMacIconActionTarget() = default;
  virtual void on_icon_action(const gui::OverlayActionEvent& action) = 0;
};

// Mac wiring layer owning neo::gui::IconsWallpaperController, backend-generation-
// tracked atlas/wallpaper textures, DrawList composition, and WsObject pointer
// routing.
class MacIconsWallpaperLayer final : public IWsObjectHandler {
 public:
  MacIconsWallpaperLayer() = default;
  ~MacIconsWallpaperLayer() override = default;
  MacIconsWallpaperLayer(const MacIconsWallpaperLayer&) = delete;
  MacIconsWallpaperLayer& operator=(const MacIconsWallpaperLayer&) = delete;

  // Configures machine-dependent system and media icons.
  Status configure_machine(const gui::MachineIconCapabilities& capabilities);

  // Access to the underlying portable Neo GUI controller.
  gui::IconsWallpaperController& controller() { return controller_; }
  const gui::IconsWallpaperController& controller() const { return controller_; }

  // Convenience pass-throughs for media, system toggles, wallpaper, progress,
  // and explicit movie/superimpose exclusions.
  Status set_media_state(gui::MediaIconKind kind, std::uint32_t drive_index,
                         bool inserted, bool loading, bool indicator_green = true,
                         media::MediaLampTone lamp_tone = media::MediaLampTone::Legacy);
  Status set_system_toggle(gui::SystemIconKind kind, bool on);

  // TEM-0255: the explicit color of a system icon.
  //
  // The GUI layer decides the color of a toggle from its own state, so an
  // icon whose color is decided by something else (the joystick icon, whose
  // color follows its mode and the connection state of the joypad) needs an
  // explicit color.  The color is applied to the composed draw list of the
  // layer, so the GUI layer stays untouched.
  Status set_system_color(gui::SystemIconKind kind, PackedRgba8 color);
  void clear_system_colors();
  Status set_static_wallpaper(const ImageView& image);
  void clear_wallpaper();
  Status set_movie_background(const std::string& movie_path);
  Status set_superimpose_mode(std::int32_t mode);
  void set_progress(bool visible, std::uint32_t percent);
  Status set_layout_policy(const LayoutPolicy& policy);
  void set_surface_policy(const MacSurfacePolicy& surface_policy);

  // Target notified on icon tap/click activation.
  void set_action_target(IMacIconActionTarget* target) { action_target_ = target; }
  IMacIconActionTarget* action_target() const { return action_target_; }

  // Optional one-board view layer (TEM-0308). When attached and ready,
  // compose_frame() places the board quad through neo::gui::compose_board_transform
  // and applies board_view's sampling policy.
  void set_board_view(MacBoardViewLayer* board_view) { board_view_ = board_view; }
  MacBoardViewLayer* board_view() const { return board_view_; }

  // Action history recorded for verification and diagnostics.
  const std::vector<gui::OverlayActionEvent>& action_history() const { return action_history_; }
  void clear_action_history() { action_history_.clear(); }

  // TEM-0255: a fingerprint of the states of the system icons.
  //
  // The icons are drawn into the surface of the VM, so a change of the state
  // of a toggle (the mouse, the PCG) has to be part of the fingerprint of the
  // presented picture: without it the frame that shows the new state would be
  // skipped.
  std::uint64_t state_fingerprint() const;

  // Syncs the GUI overlay layout snapshot with physical surface and VM geometry.
  Result<std::shared_ptr<const gui::OverlayLayout>> update_layout(
      std::uint32_t surface_width_px, std::uint32_t surface_height_px,
      std::uint32_t vm_width, std::uint32_t vm_height);

  std::shared_ptr<const gui::OverlayLayout> layout() const { return controller_.layout(); }
  Generation layout_generation() const { return controller_.layout_generation(); }

  // Pure half-open hit-test against the current published LayoutSnapshot.
  Result<std::optional<gui::OverlayHitResult>> hit_test(
      Generation expected_generation, std::int32_t x, std::int32_t y) const;

  // Builds a WsObject subtree from the current LayoutSnapshot using
  // make_layout_objects() (MacEventRouter / IWsActionSink integration).
  std::unique_ptr<WsObject> build_snapshot_ws_tree(IWsActionSink* sink) const;

  // Cancels active pointer captures (called on resize / focus loss).
  std::size_t cancel_captures() { return controller_.cancel_captures(); }

  // Composes z=0..4 DrawList (wallpaper, VM screen, lower VM-width progress bar,
  // media icons, system icons) and manages atlas/wallpaper texture uploads on
  // the active MacScreen backend (Metal -> CoreGraphics -> Direct).
  Result<std::shared_ptr<const DrawList>> compose_frame(
      MacScreen& screen,
      Generation surface_generation,
      const SurfaceMetrics& metrics,
      TextureKey vm_texture,
      std::uint32_t vm_width,
      std::uint32_t vm_height,
      Sampling vm_sampling,
      MacColorVisionMode color_vision,
      bool ui_color_vision);

  // Resets cached texture keys (e.g. on backend detach or shutdown).
  void reset_gpu_textures();

  // IWsObjectHandler implementation: receives MacPointerEvent from MacEventRouter
  // and routes tap/click hit-testing through neo::gui::IconsWallpaperController.
  bool pointer(const MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override;
  void focus(const std::string& object_id, bool focused) override;

 private:
  Status ensure_textures(MacScreen& screen, Generation surface_generation);

  gui::IconsWallpaperController controller_{};
  MacSurfacePolicy surface_policy_{};
  IMacIconActionTarget* action_target_ = nullptr;
  MacBoardViewLayer* board_view_ = nullptr;
  std::vector<gui::OverlayActionEvent> action_history_;
  // TEM-0255: the explicit colors of the system icons.
  std::map<gui::SystemIconKind, PackedRgba8> system_colors_;

  bool icon_assets_loaded_ = false;
  Generation atlas_generation_ = 0;
  std::optional<TextureKey> atlas_texture_;

  Generation wallpaper_generation_ = 0;
  std::uint64_t uploaded_wallpaper_version_ = 0;
  std::optional<TextureKey> wallpaper_texture_;
};

// Attaches `layer` as the frame composer of `screen` so every draw_screen()
// renders wallpaper, VM screen, lower VM-width progress bar, and icon bands
// across Metal -> CoreGraphics -> Direct.
void attach_icons_wallpaper_to_screen(MacScreen& screen, MacIconsWallpaperLayer* layer);

} // namespace neo::mac
