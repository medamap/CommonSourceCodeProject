#pragma once

#include "mac_layout.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace neo::mac {

// Geometry of the emulator surface. The first pair is the size of the VM
// framebuffer, the second pair the size the framebuffer is shown at, and the
// third pair the aspect corrected size used by the fullscreen stretch modes.
// The meaning is the one of src/win32/osd_screen.cpp.
struct ScreenGeometry {
  std::uint32_t screen_width = 0, screen_height = 0;
  std::uint32_t window_width = 0, window_height = 0;
  std::uint32_t window_width_aspect = 0, window_height_aspect = 0;
};

// Host presentation mode. Window shows the frame inside a fixed size host
// window, Fullscreen fills the host surface.
enum class WindowMode { Window, Fullscreen };

// Fullscreen placement of the frame. The values are the ones of the core's
// config.fullscreen_stretch_type.
enum class FullscreenStretch { DotByDot = 0, Stretch = 1, StretchAspect = 2, Fill = 3 };

// Computes the VM destination rectangle inside `available` according to `mode`
// (TEM-0195), using the same 4-mode geometry rules as compute_draw_size().
Rect compute_stretched_vm_rect(const Rect& available,
                               std::uint32_t window_w, std::uint32_t window_h,
                               std::uint32_t aspect_w, std::uint32_t aspect_h,
                               FullscreenStretch mode);

// The emulator core framebuffer as seen by the Mac screen layer.
//
// The Mac layer never reads core memory directly and never depends on the
// core's build flags. The host owns the buffer the core draws into and copies
// its rows into this interface. This is the seam that keeps the core code
// untouched while the frame still originates in the VM.
class IVmFrameSource {
 public:
  virtual ~IVmFrameSource() = default;

  // Current framebuffer geometry. A zero screen size means the core has not
  // produced a frame yet.
  virtual Result<ScreenGeometry> query_geometry() const = 0;

  // Copies `row_count` rows starting at `first_row` into `out`. The rows use
  // the core's native pixel encoding and are tightly packed: one row is
  // `screen_width` pixels of `native_format()`. `out` is resized by the callee.
  virtual Status copy_rows(int first_row, int row_count, ByteBuffer* out) const = 0;

  // Native pixel encoding of the copied rows.
  virtual PixelFormat native_format() const = 0;
};

// The provider of the draw list of the GUI of the port.
//
// The Mac version has no native GUI: the menu of the emulator is drawn on
// the surface of the render chain, so the screen layer asks its provider for
// the draw list of the GUI and hands it to the backend with the frame of the
// VM.  The list is drawn over the frame of the VM, in the order of the
// commands.  The provider is called after the backend is open, so it can
// upload the textures of the GUI.
using MacGuiProvider = std::function<Result<std::shared_ptr<const DrawList>>(Generation)>;

// Optional GUI-layer frame composer (TEM-0090: wallpaper z=0, VM screen z=1,
// lower VM-width progress bar z=2, media/system icon bands z=3..4).
// When unset, MacScreen uses the built-in TEM-0089 layout path unchanged.
using MacFrameComposer = std::function<Result<std::shared_ptr<const DrawList>>(
    Generation surface_generation, const SurfaceMetrics& metrics,
    TextureKey vm_texture, std::uint32_t vm_width, std::uint32_t vm_height,
    Sampling vm_sampling, MacColorVisionMode color_vision, bool ui_color_vision)>;

// Per-frame timing breakdown (microseconds) captured on each presented draw.
struct MacScreenFrameTimings {
  std::uint64_t copy_us = 0;
  std::uint64_t upload_us = 0;
  std::uint64_t compose_us = 0;
  std::uint64_t render_us = 0;
  std::uint64_t present_us = 0;
  std::uint64_t total_us = 0;
};

// Configuration of the Mac screen layer.
struct ScreenConfig {
  // Required. The source of the VM framebuffer.
  IVmFrameSource* source = nullptr;
  // Required. The render abstraction backend that receives the frames.
  IRenderBackend* backend = nullptr;
  // Required. The surface the backend presents to.
  ISurfacePort* surface = nullptr;
  WindowMode mode = WindowMode::Window;
  FullscreenStretch fullscreen_stretch = FullscreenStretch::DotByDot;
  // Host surface size in pixels. Used as the presented size in window mode.
  std::uint32_t host_window_width = 0, host_window_height = 0;
  Orientation orientation = Orientation::LandscapeLeft;
  // Set for an already-open path whose lifetime is managed by the switch.
  std::optional<SurfaceMetrics> borrowed_metrics;
  // Optional. The provider of the draw list of the GUI of the port.
  MacGuiProvider gui_provider;
  // Optional. Composes z=0..4 (wallpaper, VM quad, lower progress bar, icon bands).
  MacFrameComposer frame_composer;
  // Optional. Returns a hash/token representing the current VM frame + GUI/overlay
  // visual state. When present and unchanged while clean, draw_screen_if_dirty()
  // omits redundant framebuffer copy, composition, upload, render, and present.
  std::function<std::uint64_t()> visual_state_hash;
  // Optional. Resizes the owned surface port before reopening the backend on
  // a host window resize (when not using borrowed_metrics).
  std::function<Status(std::uint32_t, std::uint32_t)> surface_resizer;
  // When true, applies the TEM-0033 layout specification (margins, icon bands,
  // progress bar, VM screen quad, scaling filter selection, and color-vision
  // application point) to every presented frame.
  bool apply_layout = false;
  // Layout policy (TEM-0033 §4). If digest is empty and icon bands are 0 when
  // apply_layout is true, make_default_layout_policy() is injected.
  LayoutPolicy layout_policy{};
  // Mac surface policy (retina scale, safe area insets, orientation lock, §8).
  MacSurfacePolicy surface_policy{};
  // Requested presentation filters (Nearest/Bilinear sampling, effect,
  // color-vision mode C/P/PA/D/DA, and ui_color_vision flag).
  FilterSettings filter_settings{};
  // Number of file and system icons to lay out in the icon bands (§6).
  std::uint32_t file_icon_count = 0;
  std::uint32_t system_icon_count = kDefaultSystemIconCount;
  // Tape progress bar visibility and progress 0..100 (§3.3 / §7).
  bool progress_visible = false;
  std::uint32_t progress_percent = 0;
  // When true, draws clipped placeholder rects for the icon bands in the
  // presented DrawList so layout band positions are directly observable.
  bool draw_layout_placeholders = false;
};

// Mac implementation of the core's osd_screen.
//
// The layer owns the path from the VM framebuffer to the render abstraction:
// it reads the framebuffer through IVmFrameSource, opens the backend against
// the surface at the size the frame is presented at, hands the frame over as a
// FrameLease, and presents it.
//
// Presentation size rules are the ones of src/win32/osd_screen.cpp. The CRT
// filter and the rotation are not implemented here: filters belong to the
// render abstraction (FilterSettings) and rotation to the layout (Orientation).
class MacScreen {
 public:
  MacScreen() = default;
  ~MacScreen();
  MacScreen(const MacScreen&) = delete;
  MacScreen& operator=(const MacScreen&) = delete;

  // Validates the configuration and prepares the layer. The backend is opened
  // on the first draw, once the framebuffer geometry is known.
  Status initialize(const ScreenConfig& config);

  // Closes the backend and forgets the configuration.
  Status release();

  // Core entry point. -1 means "keep the current value". The window sizes
  // only change together with the screen size, as in the core's OSD.
  Status set_vm_screen_size(int screen_width, int screen_height, int window_width,
                             int window_height, int window_width_aspect, int window_height_aspect);

  // Core entry point. Changes the host window size and the presentation mode.
  Status set_host_window_size(int window_width, int window_height, WindowMode mode);

  // Changes host window size in logical points and backing scale (§8.1).
  Status set_host_window_points(std::uint32_t width_pt, std::uint32_t height_pt,
                                std::uint32_t retina_scale, WindowMode mode);

  // Updates TEM-0033 layout policy, Mac surface policy, filters, progress bar,
  // or icon counts at runtime.
  Status set_layout_policy(const LayoutPolicy& policy);
  Status set_surface_policy(const MacSurfacePolicy& policy);
  Status set_filter_settings(const FilterSettings& settings);
  void set_progress(bool visible, std::uint32_t percent);
  void set_icon_counts(std::uint32_t file_count, std::uint32_t system_count);
  void set_frame_composer(MacFrameComposer composer);
  FullscreenStretch fullscreen_stretch() const { return config_.fullscreen_stretch; }
  void set_fullscreen_stretch(FullscreenStretch stretch) {
    config_.fullscreen_stretch = stretch;
    dirty_ = true;
    has_last_visual_hash_ = false;
  }
  Rect last_vm_screen_rect() const { return last_vm_screen_rect_; }
  void set_last_vm_screen_rect(const Rect& rect) { last_vm_screen_rect_ = rect; }

  // Explicitly recalculates the TEM-0033 layout for the current host window
  // and VM geometry without waiting for the next draw.  On rejection (§5.9),
  // retains the previous valid snapshot and returns the error status.
  Result<std::shared_ptr<const MacLayoutState>> update_layout();

  // Current published valid TEM-0033 layout state (null if layout not active).
  std::shared_ptr<const MacLayoutState> layout_state() const {
    return layout_controller_.current();
  }
  Generation layout_generation() const { return layout_controller_.generation(); }
  std::uint64_t layout_resize_count() const { return layout_controller_.resize_count(); }
  std::uint64_t layout_rejected_count() const { return layout_controller_.rejected_updates(); }
  const Status& last_layout_status() const { return last_layout_status_; }

  // Hit-tests against the current published layout snapshot (§6.4 / §8.4).
  Result<std::optional<Placement>> hit_test_layout(Generation expected_generation,
                                                   std::int32_t x, std::int32_t y) const {
    return layout_controller_.hit_test(expected_generation, x, y);
  }

  // Last negotiated effective filters and probed backend capabilities.
  const FilterSelection& effective_filters() const { return effective_filters_; }
  const Capabilities& backend_capabilities() const { return backend_capabilities_; }

  // Reads the current VM frame, hands it to the render abstraction, and
  // presents it.
  Status draw_screen();

  // Marks the screen visually dirty so the next draw_screen_if_dirty() will
  // redraw and present even if the visual state hash did not change.
  void mark_dirty() { dirty_ = true; }

  // Presents the frame only when the screen is dirty or visual_state_hash()
  // changed since the last present. When unchanged and clean, skips
  // framebuffer copy, upload, composition, render, and present.
  Status draw_screen_if_dirty(bool* presented_out = nullptr);

  // Number of idle frames where draw/present was skipped.
  std::uint64_t idle_skipped_presents() const { return idle_skipped_presents_; }

  // Timing breakdown of the most recent presented draw_screen() call.
  const MacScreenFrameTimings& last_draw_timings() const { return last_draw_timings_; }

  // Metrics of the surface the backend was opened with.
  Result<SurfaceMetrics> metrics() const;

  // The size the layer presents at, in pixels.
  //
  // The layer presents at the size of the host window in window mode and at
  // the size of the stretched frame in fullscreen mode.
  Status draw_size(std::uint32_t* width, std::uint32_t* height) const;

  // Adopts a new render path at runtime.
  //
  // The path of a switch is a backend that is already open on its own
  // surface: the layer takes the backend, the surface and the metrics of the
  // path as they are and presents the next frame through them. The switch
  // owns the adopted path.
  Status adopt_render_path(IRenderBackend* backend, ISurfacePort* surface,
                            const SurfaceMetrics& metrics);
  void detach_render_path(const IRenderBackend* backend);
  bool initialized() const { return initialized_; }

  // Geometry in use, after the core's screen size rules were applied.
  const ScreenGeometry& geometry() const { return geometry_; }

  // Uploads a texture on the backend of the screen.
  //
  // The texture of the font atlas of the menu is uploaded here, because the
  // backend owns the textures and the screen layer owns the backend.  The
  // texture is bound to the generation of the backend: a texture of an older
  // generation is stale and has to be uploaded again.
  Result<TextureKey> upload_texture(const ImageView& image);
  void release_gui_texture(TextureKey key);

  // Number of frames presented so far.
  std::uint64_t presented_frames() const { return presented_frames_; }

  // Generation of the current surface configuration. It advances whenever the
  // backend is reopened.
  Generation generation() const { return generation_; }

 private:
  Status adopt_core_screen_size(int screen_width, int screen_height, int window_width,
                                 int window_height, int window_width_aspect, int window_height_aspect);
  Status adopt_source_geometry(const ScreenGeometry& geometry);
  Status compute_draw_size(std::uint32_t* width, std::uint32_t* height) const;
  Status reopen_backend();
  Status refresh_backend_capabilities();
  Status build_frame(std::shared_ptr<const ByteBuffer>* storage, FrameLease* lease);
  Status draw_screen_with_layout(const FrameLease& lease,
                                 const std::shared_ptr<const MacLayoutState>& layout);

  ScreenConfig config_{};
  ScreenGeometry geometry_{};
  SurfaceMetrics metrics_{};
  MacLayoutController layout_controller_{};
  Capabilities backend_capabilities_{};
  FilterSelection effective_filters_{};
  Status last_layout_status_{};
  Generation generation_ = 0;
  std::uint64_t sequence_ = 0;
  std::uint64_t presented_frames_ = 0;
  std::uint64_t idle_skipped_presents_ = 0;
  bool dirty_ = true;
  bool has_last_visual_hash_ = false;
  std::uint64_t last_visual_hash_ = 0;
  Generation last_presented_generation_ = 0;
  MacScreenFrameTimings last_draw_timings_{};
  Rect last_vm_screen_rect_{};
  bool initialized_ = false;
  bool backend_open_ = false;
};

} // namespace neo::mac
