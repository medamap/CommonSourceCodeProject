#pragma once
// Board view: renders a BoardDocument (one-board machine) onto the GUI
// foundation.  The board's own pixel space is the single source of truth:
// exactly one affine transform maps board pixels onto the surface.
//
// This header is GUI-local.  It deliberately does not become a public ABI and
// it does not invent product values: every placement, pivot and rect comes
// from the BoardDocument, and the surface/safe rect/orientation come from the
// caller (SurfaceMetrics).
//
// Constraints honoured here (one-board design §4/§8 and m4-board-view):
//   * upscaling is nearest only; bilinear is permitted for downscale only,
//     and never when the two axes disagree or when the backend lacks the
//     capability;
//   * an alpha hit mask is only honoured when the document names an explicit
//     asset for it -- the meaning of transparent pixels is never inferred;
//   * a failed asset decode is a diagnostic, never a silent generic screen;
//   * product values (pivot, margin, seekbar placement) stay behind the
//     Q-ORAL-A-H gate and are never synthesised here.

#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::gui {

// ---------------------------------------------------------------------------
// BoardDocument (read-only projection of persistent_datas/neo/boards/*.json)
// ---------------------------------------------------------------------------

struct BoardAsset {
  std::string key;
  std::string path;              // repository-relative, as written in the document
  std::string sha256;            // as written in the document (hex, lowercase)
  std::uint32_t width = 0;       // intrinsic PNG width
  std::uint32_t height = 0;      // intrinsic PNG height
  bool source_has_alpha = false;
  std::string canonical_format;  // e.g. "RGBA8-premultiplied"
};

struct BoardLayer {
  std::string id;
  std::string asset_key;         // asset key, or "vm-screen-buffer" for a VM region
  Rect source;                   // source rect in the asset (or the VM region itself)
  Rect destination;              // destination rect in board pixels
  std::int32_t z = 0;
  std::int32_t pivot_x = 0, pivot_y = 0;
  std::optional<std::string> command;
  std::optional<std::string> held_virtual_key;
  bool enabled = false;
};

struct BoardHitRegion {
  std::string id;
  std::string placement_id;
  std::string legacy_code_literal;  // evidence only; never an effective binding
  std::optional<std::string> virtual_key;
};

struct BoardDocument {
  std::string variant;
  std::uint32_t canvas_width = 0, canvas_height = 0;
  std::vector<BoardAsset> assets;
  std::vector<BoardLayer> layers;
  std::vector<BoardHitRegion> hit_regions;
  std::string policy_status;
  std::string schema_version;
};

// Parses a BoardDocument from its JSON text.  The parser is deliberately
// strict about the members it consumes and ignores everything else, so that a
// document that grew new members does not silently change the rendering.
Result<BoardDocument> parse_board_document(const std::string& json_text);

// ---------------------------------------------------------------------------
// Asset decoding
// ---------------------------------------------------------------------------

// Upper bounds the decoder enforces.  A file that exceeds them is rejected
// instead of being decoded (decompression bomb defence).
struct PngLimits {
  std::uint32_t max_width = 8192;
  std::uint32_t max_height = 8192;
  std::uint64_t max_encoded_bytes = 64ull * 1024ull * 1024ull;
  std::uint64_t max_decoded_bytes = 64ull * 1024ull * 1024ull;
};

struct DecodedAsset {
  std::uint32_t width = 0, height = 0;
  bool has_transparency = false;
  // Canonical premultiplied RGBA8, top-left row major.
  ByteBuffer rgba;
};

// Decodes a PNG file.  The decoder validates the PNG signature, the IHDR
// geometry, every chunk CRC, the declared dimensions against the byte-size
// upper bounds, and rejects a decompressed stream that would overflow the
// decoded-size bound.  A failure is reported as a diagnostic; the caller must
// not substitute a generic screen for it.
Result<DecodedAsset> decode_png_file(const std::string& absolute_path,
                                      const PngLimits& limits = PngLimits());

// ---------------------------------------------------------------------------
// View composition
// ---------------------------------------------------------------------------

// The single affine transform that maps board pixels onto the surface.
// It is the composition, in this order:
//   board pixels -> aspect-preserving fit inside the safe rect
//                 -> safe-inset / layout placement of the fitted box
//                 -> orientation
struct BoardTransform {
  // surface_x = (xx * board_x + xy * board_y) / denominator + tx
  // surface_y = (yx * board_x + yy * board_y) / denominator + ty
  std::int64_t xx = 1, xy = 0, yx = 0, yy = 1, tx = 0, ty = 0;
  std::uint32_t denominator = 1;
  // The fitted (oriented) board box inside the safe rect.
  Rect viewport{};
};

enum class BoardSampling { Nearest, Bilinear };

// Supplies the emulation screen buffer that the VM dynamic regions are
// composited from.  The board_view owns no emulation state: the provider
// hands over the pixels of one region and the view places them through the
// single transform.
class IVmRegionSource {
 public:
  virtual ~IVmRegionSource() = default;
  // Returns the canonical premultiplied RGBA8 pixels of the board-space
  // region, or an empty optional when the region has no content yet.
  virtual std::optional<ByteBuffer> region(const std::string& layer_id,
                                            std::uint32_t board_width,
                                            std::uint32_t board_height) = 0;
};

// Everything the view needs that is not in the document.
struct BoardViewRequest {
  BoardDocument document;
  SurfaceMetrics surface;
  // Directory that the document's relative asset paths are resolved against
  // (normally the repository root).
  std::string asset_root;
  // Absolute path of the document's JSON file, used only for diagnostics.
  std::string document_path;
  // Allows the caller to inject a different repository root per board.
  std::string board_root;
  PngLimits png_limits{};
  // When false the VM dynamic regions are not composited.  They are on by
  // default; the toggle exists so that a fixture can compare the two.
  bool compose_vm_regions = true;
  // Provider of the emulation screen buffer.  When it is absent the VM
  // regions are recorded as unavailable instead of being drawn with a
  // placeholder: the view never invents the region's content.
  IVmRegionSource* vm_regions = nullptr;
};

// One decoded, ready to draw board asset.
struct BoardTexture {
  std::string asset_key;
  TextureKey texture{};
  // The size of the uploaded texture.  For a quarter turn this is the turned
  // size, which is the transpose of the asset's intrinsic size.
  std::uint32_t width = 0, height = 0;
  // The asset's intrinsic (unturned) size, as the document declares it.
  std::uint32_t source_width = 0, source_height = 0;
};

// A diagnostic raised while the view was built.  A non-empty list means the
// board was NOT reproduced as-is; it is never a success.
struct BoardDiagnostic {
  enum class Kind { AssetDecodeFailed, AssetMissing, AssetHashMismatch,
                    AssetSizeMismatch, LayerSkipped, VmRegionUnavailable };
  Kind kind = Kind::LayerSkipped;
  std::string subject;   // asset key or layer id
  std::string detail;
};

struct BoardView {
  Generation generation = 0;
  DrawList draw_list;
  BoardTransform transform;
  std::vector<BoardTexture> textures;
  std::vector<BoardDiagnostic> diagnostics;
  // Layer ids that were actually drawn, in z order.
  std::vector<std::string> drawn_layers;
  // The board's own pixel size, copied from the document.
  std::uint32_t document_canvas_width = 0, document_canvas_height = 0;
};

// Builds the board view.  `backend` receives the decoded assets through
// IRenderBackend::upload and owns the resulting textures.  The returned
// DrawList references those texture keys; releasing them is the backend
// owner's business, not the view's.
//
// The view never invents a placement: a layer whose asset failed to decode is
// skipped and recorded as a diagnostic.
Result<BoardView> build_board_view(const BoardViewRequest& request,
                                   IRenderBackend& backend);

// Maps a board-space point onto the surface through the single transform.
// This is the inverse of the transform used for drawing and exists so that
// the follow-up input ticket can reuse exactly the same mapping.
bool map_board_point_to_surface(const BoardTransform& transform,
                                std::int32_t board_x, std::int32_t board_y,
                                std::int32_t* surface_x, std::int32_t* surface_y);

bool map_surface_point_to_board(const BoardTransform& transform,
                                std::int32_t surface_x, std::int32_t surface_y,
                                std::int32_t* board_x, std::int32_t* board_y);

// Maps a board-space rect onto the surface through the single transform.
// The returned rect is the axis aligned bounding box of the mapped corners.
bool map_board_rect_to_surface(const BoardTransform& transform,
                               const Rect& board_rect, Rect* surface_rect);

// Computes the single transform for a board of the given pixel size.
Result<BoardTransform> compose_board_transform(const SurfaceMetrics& surface,
                                                std::uint32_t board_width,
                                                std::uint32_t board_height);

} // namespace neo::gui
