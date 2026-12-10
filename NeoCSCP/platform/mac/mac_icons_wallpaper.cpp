#include "mac_icons_wallpaper.hpp"

#include "mac_board_view.hpp"
#include "osd_screen.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>

#include <filesystem>
#include <limits.h>
#include <utility>

namespace neo::mac {
namespace {

constexpr auto kIconSize = gui::kCanonicalIconTilePx;

std::filesystem::path icon_assets_directory() {
  const auto bundle = CFBundleGetMainBundle();
  if (bundle != nullptr) {
    const auto url = CFBundleCopyResourceURL(bundle, CFSTR("exit"), CFSTR("png"),
                                             CFSTR("icons"));
    if (url != nullptr) {
      UInt8 path[PATH_MAX];
      const bool resolved = CFURLGetFileSystemRepresentation(url, true, path, sizeof(path));
      CFRelease(url);
      if (resolved) return std::filesystem::path(reinterpret_cast<const char*>(path)).parent_path();
    }
  }
  return "persistent/icons";
}

Result<ByteBuffer> load_icon_png(const std::filesystem::path& path) {
  auto provider = CGDataProviderCreateWithFilename(path.c_str());
  if (provider == nullptr) {
    return {{Status::Unavailable, "cannot read icon PNG: " + path.string()}, std::nullopt};
  }
  auto image = CGImageCreateWithPNGDataProvider(provider, nullptr, false, kCGRenderingIntentDefault);
  CGDataProviderRelease(provider);
  if (image == nullptr) {
    return {{Status::InvalidArgument, "cannot decode icon PNG: " + path.string()}, std::nullopt};
  }
  if (CGImageGetWidth(image) != kIconSize || CGImageGetHeight(image) != kIconSize) {
    CGImageRelease(image);
    return {{Status::InvalidArgument, "expected a 64x64 icon PNG: " + path.string()}, std::nullopt};
  }
  ByteBuffer pixels(kIconSize * kIconSize * 4);
  auto rgb = CGColorSpaceCreateDeviceRGB();
  auto context = CGBitmapContextCreate(pixels.data(), kIconSize, kIconSize, 8,
                                      kIconSize * 4, rgb,
                                      kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
  CGColorSpaceRelease(rgb);
  if (context == nullptr) {
    CGImageRelease(image);
    return {{Status::Unavailable, "cannot allocate icon decode context"}, std::nullopt};
  }
  CGContextSetBlendMode(context, kCGBlendModeCopy);
  CGContextDrawImage(context, CGRectMake(0, 0, kIconSize, kIconSize), image);
  CGContextRelease(context);
  CGImageRelease(image);
  return {Status{}, std::move(pixels)};
}

gui::OverlayOrientationLock to_overlay_lock(MacOrientationLock lock) {
  switch (lock) {
    case MacOrientationLock::Auto: return gui::OverlayOrientationLock::Auto;
    case MacOrientationLock::Portrait: return gui::OverlayOrientationLock::Portrait;
    case MacOrientationLock::Landscape: return gui::OverlayOrientationLock::Landscape;
    case MacOrientationLock::PortraitInverted: return gui::OverlayOrientationLock::PortraitInverted;
  }
  return gui::OverlayOrientationLock::Auto;
}

gui::OverlayPointerPhase to_overlay_phase(MacPointerPhase phase) {
  switch (phase) {
    case MacPointerPhase::Down: return gui::OverlayPointerPhase::Down;
    case MacPointerPhase::Move: return gui::OverlayPointerPhase::Move;
    case MacPointerPhase::Up: return gui::OverlayPointerPhase::Up;
    case MacPointerPhase::Cancel: return gui::OverlayPointerPhase::Cancel;
  }
  return gui::OverlayPointerPhase::Move;
}

bool same_rect(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// TEM-0255: the explicit color of a system icon in the composed draw list.
//
// The GUI layer emits the icon of the system band as a glyph run (and a
// backing rectangle) or, when no atlas is loaded, as a filled rectangle.  The
// color of the glyph is the one that decides the color of the icon, so the
// override replaces it.  The backing rectangle keeps its own color.
//
// The destination of a glyph run command is empty (the geometry of the icon
// sits in the glyphs), so the glyphs carry the rectangle of the icon.
bool override_system_icon_color(const gui::OverlayLayout& layout,
                                 gui::SystemIconKind kind,
                                 PackedRgba8 color,
                                 DrawList* list) {
  if (list == nullptr) return false;
  bool found = false;
  Rect target{};
  for (const gui::OverlayIconPlacement& placement : layout.icons) {
    if (placement.band != gui::IconBandKind::System) continue;
    if (placement.system_kind != kind) continue;
    if (!placement.visible) continue;
    target = placement.clipped_rect;
    found = true;
    break;
  }
  if (!found) return false;

  bool patched = false;
  for (DrawCommand& command : list->commands) {
    if (command.kind != DrawKind::GlyphRun) continue;
    for (Glyph& glyph : command.glyphs) {
      if (!same_rect(glyph.destination, target)) continue;
      glyph.premultiplied_rgba = color;
      command.premultiplied_rgba = color;
      patched = true;
    }
  }
  if (patched) return true;

  // No atlas: the icon is one filled rectangle with the color of the icon.
  for (DrawCommand& command : list->commands) {
    if (command.kind != DrawKind::FillRect) continue;
    if (!same_rect(command.destination, target)) continue;
    command.premultiplied_rgba = color;
    patched = true;
  }
  return patched;
}

} // namespace

Status MacIconsWallpaperLayer::configure_machine(
    const gui::MachineIconCapabilities& capabilities) {
  if (!icon_assets_loaded_) {
    const auto directory = icon_assets_directory();
    const auto loaded = controller_.load_icon_assets([&](const char* filename) {
      return load_icon_png(directory / filename);
    });
    if (!loaded.ok()) return loaded;
    icon_assets_loaded_ = true;
    reset_gpu_textures();
  }
  return controller_.configure_machine(capabilities);
}

Status MacIconsWallpaperLayer::set_media_state(
    gui::MediaIconKind kind, std::uint32_t drive_index,
    bool inserted, bool loading, bool indicator_green,
    media::MediaLampTone lamp_tone) {
  return controller_.set_media_state(kind, drive_index, inserted, loading,
                                     indicator_green, lamp_tone);
}

Status MacIconsWallpaperLayer::set_system_toggle(gui::SystemIconKind kind, bool on) {
  return controller_.set_system_toggle(kind, on);
}

Status MacIconsWallpaperLayer::set_system_color(gui::SystemIconKind kind,
                                                 PackedRgba8 color) {
  system_colors_[kind] = color;
  return Status{};
}

void MacIconsWallpaperLayer::clear_system_colors() { system_colors_.clear(); }

// The fingerprint of the states of the system icons (TEM-0255).
std::uint64_t MacIconsWallpaperLayer::state_fingerprint() const {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&h](std::uint64_t value) {
    h ^= value;
    h *= 1099511628211ull;
  };
  for (const gui::SystemIconState& icon : controller_.system_icons()) {
    mix(static_cast<std::uint64_t>(icon.kind));
    mix(icon.is_toggle ? 1u : 0u);
    mix(icon.toggle_on ? 1u : 0u);
  }
  return h;
}

Status MacIconsWallpaperLayer::set_static_wallpaper(const ImageView& image) {
  return controller_.set_static_wallpaper(image);
}

void MacIconsWallpaperLayer::clear_wallpaper() {
  controller_.clear_wallpaper();
  wallpaper_texture_.reset();
  wallpaper_generation_ = 0;
  uploaded_wallpaper_version_ = 0;
}

Status MacIconsWallpaperLayer::set_movie_background(const std::string& movie_path) {
  return controller_.set_movie_background(movie_path);
}

Status MacIconsWallpaperLayer::set_superimpose_mode(std::int32_t mode) {
  return controller_.set_superimpose_mode(mode);
}

void MacIconsWallpaperLayer::set_progress(bool visible, std::uint32_t percent) {
  controller_.set_progress(visible, percent);
}

Status MacIconsWallpaperLayer::set_layout_policy(const LayoutPolicy& policy) {
  return controller_.set_policy(policy);
}

void MacIconsWallpaperLayer::set_surface_policy(const MacSurfacePolicy& surface_policy) {
  surface_policy_ = surface_policy;
}

Result<std::shared_ptr<const gui::OverlayLayout>> MacIconsWallpaperLayer::update_layout(
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height) {
  gui::OverlaySurfaceInput input;
  input.surface_width_px = surface_width_px;
  input.surface_height_px = surface_height_px;
  input.retina_scale = surface_policy_.retina_scale > 0 ? surface_policy_.retina_scale : 1u;
  input.orientation_lock = to_overlay_lock(surface_policy_.orientation_lock);
  input.profile_rejects_portrait_inverted = surface_policy_.profile_rejects_portrait_inverted;
  if (surface_policy_.safe_inset_left != 0 || surface_policy_.safe_inset_top != 0 ||
      surface_policy_.safe_inset_right != 0 || surface_policy_.safe_inset_bottom != 0) {
    const std::int64_t sw = static_cast<std::int64_t>(surface_width_px) -
                            surface_policy_.safe_inset_left - surface_policy_.safe_inset_right;
    const std::int64_t sh = static_cast<std::int64_t>(surface_height_px) -
                            surface_policy_.safe_inset_top - surface_policy_.safe_inset_bottom;
    input.safe_rect_px = Rect{surface_policy_.safe_inset_left, surface_policy_.safe_inset_top,
                              static_cast<std::int32_t>(sw > 0 ? sw : 0),
                              static_cast<std::int32_t>(sh > 0 ? sh : 0)};
  }
  return controller_.update_layout(input, vm_width, vm_height);
}

Result<std::optional<gui::OverlayHitResult>> MacIconsWallpaperLayer::hit_test(
    Generation expected_generation, std::int32_t x, std::int32_t y) const {
  if (surface_policy_.maximized) {
    return {Status{}, std::nullopt};
  }
  return controller_.hit_test(expected_generation, x, y);
}

std::unique_ptr<WsObject> MacIconsWallpaperLayer::build_snapshot_ws_tree(
    IWsActionSink* sink) const {
  const auto lay = controller_.layout();
  if (!lay) return nullptr;
  return make_layout_objects(lay->snapshot, sink);
}

void MacIconsWallpaperLayer::reset_gpu_textures() {
  atlas_generation_ = 0;
  atlas_texture_.reset();
  wallpaper_generation_ = 0;
  uploaded_wallpaper_version_ = 0;
  wallpaper_texture_.reset();
}

Status MacIconsWallpaperLayer::ensure_textures(MacScreen& screen,
                                               Generation surface_generation) {
  if (atlas_generation_ != surface_generation || !atlas_texture_.has_value()) {
    const gui::IconAtlasImage& atlas = controller_.icon_atlas();
    ImageView atlas_view{
        PixelFormat::Rgba8888, atlas.width, atlas.height, atlas.width * 4u,
        Bytes{atlas.premultiplied_rgba8.data(), atlas.premultiplied_rgba8.size()}};
    const auto uploaded = screen.upload_texture(atlas_view);
    if (!uploaded.status.ok() || !uploaded.value.has_value()) {
      return uploaded.status.ok()
                 ? Status{Status::Unavailable, "icon atlas upload returned no key"}
                 : uploaded.status;
    }
    atlas_texture_ = *uploaded.value;
    atlas_generation_ = surface_generation;
  }

  const gui::WallpaperImage* wp = controller_.wallpaper();
  if (wp == nullptr) {
    wallpaper_texture_.reset();
    wallpaper_generation_ = 0;
    uploaded_wallpaper_version_ = 0;
    return Status{};
  }
  if (wallpaper_generation_ != surface_generation ||
      uploaded_wallpaper_version_ != wp->version ||
      !wallpaper_texture_.has_value()) {
    ImageView wp_view{
        PixelFormat::Rgba8888, wp->width, wp->height, wp->stride_bytes,
        Bytes{wp->premultiplied_rgba8.data(), wp->premultiplied_rgba8.size()}};
    const auto uploaded = screen.upload_texture(wp_view);
    if (!uploaded.status.ok() || !uploaded.value.has_value()) {
      return uploaded.status.ok()
                 ? Status{Status::Unavailable, "wallpaper texture upload returned no key"}
                 : uploaded.status;
    }
    wallpaper_texture_ = *uploaded.value;
    wallpaper_generation_ = surface_generation;
    uploaded_wallpaper_version_ = wp->version;
  }
  return Status{};
}

Result<std::shared_ptr<const DrawList>> MacIconsWallpaperLayer::compose_frame(
    MacScreen& screen,
    Generation surface_generation,
    const SurfaceMetrics& metrics,
    TextureKey vm_texture,
    std::uint32_t vm_width,
    std::uint32_t vm_height,
    Sampling vm_sampling,
    MacColorVisionMode color_vision,
    bool ui_color_vision) {
  if (surface_policy_.maximized) {
    // TEM-0256: maximized rendering inside the window draws only the guest
    // screen filling the interior minus all four margins (no media icons, no
    // system icons, no progress bar).
    const auto mac_layout = screen.layout_state();
    if (!mac_layout) {
      return {Status{Status::Unavailable, "mac layout is not available"}, std::nullopt};
    }
    const Status tex_ok = ensure_textures(screen, surface_generation);
    if (!tex_ok.ok()) return {tex_ok, std::nullopt};

    DrawList list;
    list.layout_generation = surface_generation;
    // The background of the whole surface first (the wallpaper when one is
    // loaded, the default opaque blue otherwise), so the margin area of the
    // window carries the background and never the pixels of the frame before.
    const gui::WallpaperImage* wallpaper = controller_.wallpaper();
    if (wallpaper != nullptr && wallpaper_texture_.has_value() &&
        wallpaper_texture_->slot != 0) {
      DrawCommand wallpaper_cmd;
      wallpaper_cmd.kind = DrawKind::Image;
      wallpaper_cmd.destination = Rect{0, 0, static_cast<std::int32_t>(metrics.width_px),
                                       static_cast<std::int32_t>(metrics.height_px)};
      wallpaper_cmd.source = Rect{0, 0, static_cast<std::int32_t>(wallpaper->width),
                                  static_cast<std::int32_t>(wallpaper->height)};
      wallpaper_cmd.texture = *wallpaper_texture_;
      wallpaper_cmd.sampling = Sampling::Nearest;
      list.commands.push_back(std::move(wallpaper_cmd));
    } else {
      // The default opaque blue background of the shared GUI layer
      // (Android glClearColor(0.0, 0.0, 0.5, 1.0), TEM-0033 / TEM-0128).
      constexpr PackedRgba8 kDefaultBackgroundBlue{0x000080FFu};
      DrawCommand background_cmd;
      background_cmd.kind = DrawKind::FillRect;
      background_cmd.destination = Rect{0, 0, static_cast<std::int32_t>(metrics.width_px),
                                       static_cast<std::int32_t>(metrics.height_px)};
      background_cmd.sampling = Sampling::Nearest;
      background_cmd.premultiplied_rgba = kDefaultBackgroundBlue;
      list.commands.push_back(std::move(background_cmd));
    }
    DrawCommand vm_cmd;
    vm_cmd.kind = DrawKind::Image;
    vm_cmd.texture = vm_texture;
    vm_cmd.source = Rect{0, 0, static_cast<std::int32_t>(vm_width),
                         static_cast<std::int32_t>(vm_height)};
    const Rect available{
        mac_layout->safe_rect_px.x,
        mac_layout->safe_rect_px.y +
            static_cast<std::int32_t>(mac_layout->top_offset_system),
        mac_layout->safe_rect_px.width,
        std::max<std::int32_t>(
            1, mac_layout->safe_rect_px.height -
                   static_cast<std::int32_t>(mac_layout->top_offset_system) -
                   static_cast<std::int32_t>(mac_layout->bottom_offset_system))};
    if (board_view_ != nullptr && board_view_->ready()) {
      const auto tr = board_view_->update_transform(metrics, available);
      if (tr.status.ok() && tr.value.has_value()) {
        vm_cmd.destination = tr.value->viewport;
      } else {
        vm_cmd.destination = mac_layout->vm_screen_rect;
      }
      vm_cmd.sampling = MacBoardViewLayer::select_board_sampling(
          vm_cmd.destination, vm_width, vm_height, vm_sampling,
          screen.backend_capabilities().bilinear);
    } else {
      if (screen.fullscreen_stretch() == FullscreenStretch::Stretch) {
        vm_cmd.destination = mac_layout->vm_screen_rect;
      } else {
        const auto& geom = screen.geometry();
        vm_cmd.destination = compute_stretched_vm_rect(
            available, geom.window_width, geom.window_height,
            geom.window_width_aspect, geom.window_height_aspect,
            screen.fullscreen_stretch());
      }
      vm_cmd.sampling = vm_sampling;
    }
    screen.set_last_vm_screen_rect(vm_cmd.destination);
    list.commands.push_back(std::move(vm_cmd));
    return {Status{}, std::make_shared<const DrawList>(std::move(list))};
  }

  auto lay_res = update_layout(metrics.width_px, metrics.height_px, vm_width, vm_height);
  if (!lay_res.status.ok() && !controller_.layout()) {
    return {lay_res.status, std::nullopt};
  }
  const Status tex_ok = ensure_textures(screen, surface_generation);
  if (!tex_ok.ok()) {
    return {tex_ok, std::nullopt};
  }

  gui::IconsWallpaperController::DrawInputs inputs;
  inputs.surface_generation = surface_generation;
  inputs.wallpaper_texture = wallpaper_texture_;
  inputs.vm_texture = vm_texture;
  inputs.vm_source_width = vm_width;
  inputs.vm_source_height = vm_height;
  inputs.vm_sampling = vm_sampling;
  inputs.icon_atlas_texture = atlas_texture_;
  if (ui_color_vision && color_vision != MacColorVisionMode::C) {
    inputs.ui_color_transform = [color_vision](PackedRgba8 color) {
      return apply_color_vision_packed(color, color_vision);
    };
  }

  auto built = controller_.build_draw_list(inputs);
  if (!built.status.ok() || !built.value.has_value()) {
    return {built.status, std::nullopt};
  }
  DrawList list = std::move(*built.value);

  // TEM-0255: the explicit colors of the system icons are applied to the
  // composed list.  The GUI layer decides the color of a toggle from its own
  // state, so an icon whose color comes from somewhere else needs this.
  const auto layout = controller_.layout();
  if (layout) {
    for (const auto& entry : system_colors_) {
      PackedRgba8 color = entry.second;
      if (ui_color_vision && color_vision != MacColorVisionMode::C) {
        color = apply_color_vision_packed(color, color_vision);
      }
      (void)override_system_icon_color(*layout, entry.first, color, &list);
    }
  }
  // TEM-0195 / TEM-0308: apply board_view's single affine BoardTransform for
  // one-board machines, or the selected stretch mode for generic machines, and
  // record the effective destination rectangle for measurement/observation.
  const auto mac_layout = screen.layout_state();
  for (DrawCommand& cmd : list.commands) {
    if (cmd.kind == DrawKind::Image && cmd.texture.slot == vm_texture.slot) {
      if (mac_layout &&
          ((board_view_ != nullptr && board_view_->ready()) ||
           screen.fullscreen_stretch() != FullscreenStretch::Stretch)) {
        const std::int32_t left_inset =
            mac_layout->is_landscape ? static_cast<std::int32_t>(mac_layout->file_band.band_px) : 0;
        const std::int32_t right_inset =
            mac_layout->is_landscape ? static_cast<std::int32_t>(mac_layout->system_band.band_px) : 0;
        const std::int32_t top_inset =
            static_cast<std::int32_t>(mac_layout->top_offset_system) +
            (mac_layout->is_landscape ? 0
                                      : static_cast<std::int32_t>(mac_layout->system_band.band_px));
        const std::int32_t bottom_inset =
            static_cast<std::int32_t>(mac_layout->bottom_offset_system) +
            (mac_layout->is_landscape ? 0
                                      : static_cast<std::int32_t>(mac_layout->file_band.band_px));
        const Rect available{
            mac_layout->safe_rect_px.x + left_inset,
            mac_layout->safe_rect_px.y + top_inset,
            std::max<std::int32_t>(
                1, mac_layout->safe_rect_px.width - left_inset - right_inset),
            std::max<std::int32_t>(
                1, mac_layout->safe_rect_px.height - top_inset - bottom_inset)};
        if (board_view_ != nullptr && board_view_->ready()) {
          // Use the overlay layout's actual non-overlapping VM rect (which
          // accounts for both media_band and system_band widths on Retina).
          const Rect board_available =
              (layout && layout->vm_screen_rect.width > 0 &&
               layout->vm_screen_rect.height > 0)
                  ? layout->vm_screen_rect
                  : available;
          const auto tr = board_view_->update_transform(metrics, board_available);
          if (tr.status.ok() && tr.value.has_value()) {
            cmd.destination = tr.value->viewport;
          }
          cmd.sampling = MacBoardViewLayer::select_board_sampling(
              cmd.destination, vm_width, vm_height, vm_sampling,
              screen.backend_capabilities().bilinear);
        } else {
          const auto& geom = screen.geometry();
          cmd.destination = compute_stretched_vm_rect(
              available, geom.window_width, geom.window_height,
              geom.window_width_aspect, geom.window_height_aspect,
              screen.fullscreen_stretch());
        }
      }
      screen.set_last_vm_screen_rect(cmd.destination);
      break;
    }
  }
  return {Status{}, std::make_shared<const DrawList>(std::move(list))};
}

bool MacIconsWallpaperLayer::pointer(const MacPointerEvent& event,
                                     const std::string& object_id,
                                     const std::string& region) {
  (void)object_id;
  (void)region;
  if (surface_policy_.maximized) return false;
  const Generation gen = controller_.layout_generation();
  if (gen == 0) return false;

  gui::OverlayPointerEvent pe;
  pe.pointer_id = event.pointer_id;
  pe.x = event.x;
  pe.y = event.y;
  pe.phase = to_overlay_phase(event.phase);
  pe.layout_generation = gen;

  const auto keyboard_before =
      controller_.system_state(gui::SystemIconKind::Keyboard);

  const auto outcome = controller_.handle_pointer(pe);
  if (!outcome.status.ok() || !outcome.value.has_value()) return false;
  if (outcome.value->action.has_value()) {
    gui::OverlayActionEvent action = *outcome.value->action;
    // TEM-0323: Keyboard is not yet implemented on Mac; tapping it must not
    // flip its toggle state in the controller or in the emitted action.
    if (action.band == gui::IconBandKind::System &&
        action.system_kind == gui::SystemIconKind::Keyboard &&
        keyboard_before.has_value() && keyboard_before->is_toggle) {
      (void)controller_.set_system_toggle(gui::SystemIconKind::Keyboard,
                                          keyboard_before->toggle_on);
      action.toggle_on = keyboard_before->toggle_on;
    }
    action_history_.push_back(action);
    if (action_target_ != nullptr) {
      action_target_->on_icon_action(action);
    }
  }
  return outcome.value->consumed;
}

void MacIconsWallpaperLayer::focus(const std::string& object_id, bool focused) {
  (void)object_id;
  if (!focused) {
    (void)controller_.cancel_captures();
  }
}

void attach_icons_wallpaper_to_screen(MacScreen& screen, MacIconsWallpaperLayer* layer) {
  if (layer == nullptr) {
    screen.set_frame_composer({});
    return;
  }
  screen.set_frame_composer(
      [&screen, layer](Generation surface_generation, const SurfaceMetrics& metrics,
                       TextureKey vm_texture, std::uint32_t vm_width, std::uint32_t vm_height,
                       Sampling vm_sampling, MacColorVisionMode color_vision,
                       bool ui_color_vision) {
        return layer->compose_frame(screen, surface_generation, metrics, vm_texture,
                                    vm_width, vm_height, vm_sampling, color_vision,
                                    ui_color_vision);
      });
}

} // namespace neo::mac
