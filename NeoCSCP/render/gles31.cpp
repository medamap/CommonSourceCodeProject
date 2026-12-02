#include "gles31.hpp"

#include "gles31_dispatch.hpp"
#include "pixel.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace neo::gles31 {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }
Status ok() { return Status{}; }

bool positive_rect(const Rect& r) {
  if (r.width <= 0 || r.height <= 0) return false;
  const auto right = static_cast<std::int64_t>(r.x) + r.width;
  const auto bottom = static_cast<std::int64_t>(r.y) + r.height;
  return right <= std::numeric_limits<std::int32_t>::max() + 1LL &&
         bottom <= std::numeric_limits<std::int32_t>::max() + 1LL;
}

bool source_rect(const Rect& r) { return positive_rect(r) && r.x >= 0 && r.y >= 0; }

struct Clip {
  std::int64_t left = 0, top = 0, right = 0, bottom = 0;
};

Clip intersect(Clip a, const Rect& r) {
  a.left = std::max(a.left, static_cast<std::int64_t>(r.x));
  a.top = std::max(a.top, static_cast<std::int64_t>(r.y));
  a.right = std::min(a.right, static_cast<std::int64_t>(r.x) + r.width);
  a.bottom = std::min(a.bottom, static_cast<std::int64_t>(r.y) + r.height);
  return a;
}

bool valid_image_shape(std::uint32_t width, std::uint32_t height,
                       std::uint32_t stride, std::size_t bytes,
                       std::size_t bpp) {
  if (width == 0 || height == 0 || stride < width * bpp ||
      (bpp != 1 && stride % bpp != 0)) return false;
  const std::size_t last = static_cast<std::size_t>(height - 1) * stride;
  const std::size_t row = static_cast<std::size_t>(width) * bpp;
  return last <= bytes && row <= bytes - last;
}

// Canonicalisation of an uploaded image. The rules are the ones of the common
// pixel contract (neo/render.hpp and pixel.hpp): the result is always
// premultiplied RGBA8, top-left, row-major.
Result<ByteBuffer> canonical(ImageView image) {
  if (image.format == PixelFormat::Rgb565LE || image.format == PixelFormat::Rgb555LE) {
    return pixel::convert_little_endian(image);
  }
  if (image.format == PixelFormat::LegacyArgb8888Value) {
    if (image.bytes.data == nullptr || image.bytes.size % sizeof(std::uint32_t) != 0 ||
        image.stride_bytes % sizeof(std::uint32_t) != 0) {
      return Result<ByteBuffer>{status(Status::InvalidArgument, "legacy image is not a numeric value array"), std::nullopt};
    }
    const std::size_t value_count = image.bytes.size / sizeof(std::uint32_t);
    std::vector<std::uint32_t> values;
    try { values.resize(value_count); }
    catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "legacy image staging allocation failed"), std::nullopt}; }
    for (std::size_t i = 0; i < value_count; ++i) {
      std::memcpy(&values[i], image.bytes.data + i * sizeof(std::uint32_t), sizeof(std::uint32_t));
    }
    return pixel::convert_legacy_argb8888_values(values.data(), value_count,
                                                  image.width, image.height,
                                                  image.stride_bytes / sizeof(std::uint32_t));
  }
  if (image.format != PixelFormat::Rgba8888) {
    return Result<ByteBuffer>{status(Status::UnsupportedFormat, "unsupported or malformed image"), std::nullopt};
  }
  if (!valid_image_shape(image.width, image.height, image.stride_bytes,
                         image.bytes.size, 4)) {
    return Result<ByteBuffer>{status(Status::InvalidArgument, "malformed Rgba8888 image"), std::nullopt};
  }
  ByteBuffer out;
  try { out.resize(static_cast<std::size_t>(image.width) * image.height * 4); }
  catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "image allocation failed"), std::nullopt}; }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto* row = image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
      const std::size_t j = static_cast<std::size_t>(x) * 4;
      if (row[j] > row[j + 3] || row[j + 1] > row[j + 3] || row[j + 2] > row[j + 3]) {
        return Result<ByteBuffer>{status(Status::InvalidArgument, "Rgba8888 is not premultiplied"), std::nullopt};
      }
      std::copy_n(row + j, 4, out.begin() + static_cast<std::ptrdiff_t>(i));
    }
  }
  return Result<ByteBuffer>{ok(), std::move(out)};
}

// ---------------------------------------------------------------------------
// Runtime loader
// ---------------------------------------------------------------------------

// The OpenGL ES 3.1 runtime is loaded at runtime. There is no build option
// that selects GLES3.1 (nor GLES2 or GLES3): the code is always compiled in
// and the runtime is looked up in the process image when the backend is probed
// or opened.
class Runtime {
 public:
  Runtime() = default;
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  ~Runtime() {
    if (handle_ != nullptr) dlclose(handle_);
  }

  bool open(std::string& error) {
    static const char* const candidates[] = {
      "libGLESv3.so",        // Android, Linux
      "libGLESv3.so.1",      // Linux
      "libGLESv3.dylib",     // macOS, only present with a GLES3 runtime
      "libGLESv3.1.dylib",   // macOS, an ES 3.1 specific runtime
      "libGLESv3.2.dylib",   // macOS
      "libANGLE.dylib",      // macOS ANGLE (OpenGL ES 3.1 capable)
      "GLESv3.dll",          // Windows ANGLE
      "libGLESv3.dll"        // Windows
    };
    for (const char* name : candidates) {
      void* handle = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
      if (handle != nullptr) {
        handle_ = handle;
        library_ = name;
        return true;
      }
    }
    error = "no OpenGL ES 3.1 runtime found (tried:";
    for (const char* name : candidates) {
      error += ' ';
      error += name;
    }
    error += ")";
    return false;
  }

  void* handle() const { return handle_; }
  const std::string& library() const { return library_; }

 private:
  void* handle_ = nullptr;
  std::string library_;
};

// GL entry points used by the backend. The table is filled at runtime; a
// missing entry point is a missing capability, never a silent fallback.
struct GlApi {
  const unsigned char* (*GetString)(unsigned int) = nullptr;
  void (*GetIntegerv)(unsigned int, int*) = nullptr;
  void (*Viewport)(int, int, int, int) = nullptr;
  void (*Scissor)(int, int, int, int) = nullptr;
  void (*Enable)(unsigned int) = nullptr;
  void (*Disable)(unsigned int) = nullptr;
  void (*BlendFunc)(unsigned int, unsigned int) = nullptr;
  void (*BlendFuncSeparate)(unsigned int, unsigned int, unsigned int, unsigned int) = nullptr;
  void (*ClearColor)(float, float, float, float) = nullptr;
  void (*Clear)(unsigned int) = nullptr;
  unsigned int (*GetError)(void) = nullptr;
  void (*GenTextures)(int, unsigned int*) = nullptr;
  void (*DeleteTextures)(int, const unsigned int*) = nullptr;
  void (*BindTexture)(unsigned int, unsigned int) = nullptr;
  void (*ActiveTexture)(unsigned int) = nullptr;
  void (*TexImage2D)(unsigned int, int, int, int, int, int, unsigned int,
                     unsigned int, const void*) = nullptr;
  void (*TexSubImage2D)(unsigned int, int, int, int, int, int, unsigned int,
                        unsigned int, const void*) = nullptr;
  void (*TexParameteri)(unsigned int, unsigned int, int) = nullptr;
  void (*PixelStorei)(unsigned int, int) = nullptr;
  void (*GenVertexArrays)(int, unsigned int*) = nullptr;
  void (*DeleteVertexArrays)(int, const unsigned int*) = nullptr;
  void (*BindVertexArray)(unsigned int) = nullptr;
  void (*GenBuffers)(int, unsigned int*) = nullptr;
  void (*BindBuffer)(unsigned int, unsigned int) = nullptr;
  void (*DeleteBuffers)(int, const unsigned int*) = nullptr;
  void (*BufferData)(unsigned int, std::size_t, const void*, unsigned int) = nullptr;
  void (*VertexAttribPointer)(int, int, unsigned int, unsigned char, std::size_t, const void*) = nullptr;
  void (*EnableVertexAttribArray)(unsigned int) = nullptr;
  void (*DrawArrays)(unsigned int, int, int) = nullptr;
  void (*ReadPixels)(int, int, int, int, unsigned int, unsigned int, void*) = nullptr;
  unsigned int (*CreateShader)(unsigned int) = nullptr;
  void (*ShaderSource)(unsigned int, int, const char* const*, const int*) = nullptr;
  void (*CompileShader)(unsigned int) = nullptr;
  void (*GetShaderiv)(unsigned int, unsigned int, int*) = nullptr;
  void (*GetShaderInfoLog)(unsigned int, int, int*, char*) = nullptr;
  void (*DeleteShader)(unsigned int) = nullptr;
  unsigned int (*CreateProgram)(void) = nullptr;
  void (*AttachShader)(unsigned int, unsigned int) = nullptr;
  void (*BindAttribLocation)(unsigned int, unsigned int, const char*) = nullptr;
  void (*LinkProgram)(unsigned int) = nullptr;
  void (*GetProgramiv)(unsigned int, unsigned int, int*) = nullptr;
  void (*GetProgramInfoLog)(unsigned int, int, int*, char*) = nullptr;
  void (*UseProgram)(unsigned int) = nullptr;
  void (*DeleteProgram)(unsigned int) = nullptr;
  int (*GetUniformLocation)(unsigned int, const char*) = nullptr;
  void (*Uniform1i)(int, int) = nullptr;
  void (*Uniform4f)(int, float, float, float, float) = nullptr;
  void (*GenFramebuffers)(int, unsigned int*) = nullptr;
  void (*BindFramebuffer)(unsigned int, unsigned int) = nullptr;
  void (*FramebufferTexture2D)(unsigned int, unsigned int, unsigned int, unsigned int, int) = nullptr;
  unsigned int (*CheckFramebufferStatus)(unsigned int) = nullptr;
  void (*DeleteFramebuffers)(int, const unsigned int*) = nullptr;
};

// Names of the entry points the backend needs. A runtime that does not export
// all of them cannot drive the backend and is reported as missing capability.
const char* const kRequiredSymbols[] = {
  "glGetString", "glGetIntegerv", "glViewport", "glScissor", "glEnable",
  "glDisable", "glBlendFunc", "glClearColor", "glClear", "glGetError",
  "glGenTextures", "glDeleteTextures", "glBindTexture", "glActiveTexture",
  "glTexImage2D", "glTexSubImage2D", "glTexParameteri", "glPixelStorei",
  "glGenVertexArrays", "glDeleteVertexArrays", "glBindVertexArray",
  "glGenBuffers", "glBindBuffer", "glDeleteBuffers", "glBufferData",
  "glVertexAttribPointer", "glEnableVertexAttribArray", "glDrawArrays",
  "glReadPixels", "glCreateShader", "glShaderSource", "glCompileShader",
  "glGetShaderiv", "glGetShaderInfoLog", "glDeleteShader", "glCreateProgram",
  "glAttachShader", "glBindAttribLocation", "glLinkProgram", "glGetProgramiv",
  "glGetProgramInfoLog", "glUseProgram", "glDeleteProgram",
  "glGetUniformLocation", "glUniform1i", "glUniform4f", "glGenFramebuffers",
  "glBindFramebuffer", "glFramebufferTexture2D", "glCheckFramebufferStatus",
  "glDeleteFramebuffers"
};

template <typename T>
void bind_symbol(void* handle, const char* name, T& target) {
  target = reinterpret_cast<T>(dlsym(handle, name));
}

// Fills the API table. Returns false and lists the missing entry points when
// the runtime cannot drive the backend.
bool bind_api(void* handle, GlApi& api, std::vector<std::string>& missing) {
  for (const char* name : kRequiredSymbols) {
    if (dlsym(handle, name) == nullptr) missing.emplace_back(name);
  }
  bind_symbol(handle, "glGetString", api.GetString);
  bind_symbol(handle, "glGetIntegerv", api.GetIntegerv);
  bind_symbol(handle, "glViewport", api.Viewport);
  bind_symbol(handle, "glScissor", api.Scissor);
  bind_symbol(handle, "glEnable", api.Enable);
  bind_symbol(handle, "glDisable", api.Disable);
  bind_symbol(handle, "glBlendFunc", api.BlendFunc);
  bind_symbol(handle, "glBlendFuncSeparate", api.BlendFuncSeparate);
  bind_symbol(handle, "glClearColor", api.ClearColor);
  bind_symbol(handle, "glClear", api.Clear);
  bind_symbol(handle, "glGetError", api.GetError);
  bind_symbol(handle, "glGenTextures", api.GenTextures);
  bind_symbol(handle, "glDeleteTextures", api.DeleteTextures);
  bind_symbol(handle, "glBindTexture", api.BindTexture);
  bind_symbol(handle, "glActiveTexture", api.ActiveTexture);
  bind_symbol(handle, "glTexImage2D", api.TexImage2D);
  bind_symbol(handle, "glTexSubImage2D", api.TexSubImage2D);
  bind_symbol(handle, "glTexParameteri", api.TexParameteri);
  bind_symbol(handle, "glPixelStorei", api.PixelStorei);
  bind_symbol(handle, "glGenVertexArrays", api.GenVertexArrays);
  bind_symbol(handle, "glDeleteVertexArrays", api.DeleteVertexArrays);
  bind_symbol(handle, "glBindVertexArray", api.BindVertexArray);
  bind_symbol(handle, "glGenBuffers", api.GenBuffers);
  bind_symbol(handle, "glBindBuffer", api.BindBuffer);
  bind_symbol(handle, "glDeleteBuffers", api.DeleteBuffers);
  bind_symbol(handle, "glBufferData", api.BufferData);
  bind_symbol(handle, "glVertexAttribPointer", api.VertexAttribPointer);
  bind_symbol(handle, "glEnableVertexAttribArray", api.EnableVertexAttribArray);
  bind_symbol(handle, "glDrawArrays", api.DrawArrays);
  bind_symbol(handle, "glReadPixels", api.ReadPixels);
  bind_symbol(handle, "glCreateShader", api.CreateShader);
  bind_symbol(handle, "glShaderSource", api.ShaderSource);
  bind_symbol(handle, "glCompileShader", api.CompileShader);
  bind_symbol(handle, "glGetShaderiv", api.GetShaderiv);
  bind_symbol(handle, "glGetShaderInfoLog", api.GetShaderInfoLog);
  bind_symbol(handle, "glDeleteShader", api.DeleteShader);
  bind_symbol(handle, "glCreateProgram", api.CreateProgram);
  bind_symbol(handle, "glAttachShader", api.AttachShader);
  bind_symbol(handle, "glBindAttribLocation", api.BindAttribLocation);
  bind_symbol(handle, "glLinkProgram", api.LinkProgram);
  bind_symbol(handle, "glGetProgramiv", api.GetProgramiv);
  bind_symbol(handle, "glGetProgramInfoLog", api.GetProgramInfoLog);
  bind_symbol(handle, "glUseProgram", api.UseProgram);
  bind_symbol(handle, "glDeleteProgram", api.DeleteProgram);
  bind_symbol(handle, "glGetUniformLocation", api.GetUniformLocation);
  bind_symbol(handle, "glUniform1i", api.Uniform1i);
  bind_symbol(handle, "glUniform4f", api.Uniform4f);
  bind_symbol(handle, "glGenFramebuffers", api.GenFramebuffers);
  bind_symbol(handle, "glBindFramebuffer", api.BindFramebuffer);
  bind_symbol(handle, "glFramebufferTexture2D", api.FramebufferTexture2D);
  bind_symbol(handle, "glCheckFramebufferStatus", api.CheckFramebufferStatus);
  bind_symbol(handle, "glDeleteFramebuffers", api.DeleteFramebuffers);
  return missing.empty();
}

// ---------------------------------------------------------------------------
// Version detection
// ---------------------------------------------------------------------------

constexpr unsigned int kGlVersion = 0x1F02;
constexpr unsigned int kGlShadingLanguageVersion = 0x8B8C;

// Parses the "<major>.<minor>" prefix of an OpenGL ES version string.
bool parse_version(const char* text, int& major, int& minor) {
  if (text == nullptr) return false;
  char* end = nullptr;
  const long first = std::strtol(text, &end, 10);
  if (end == text) return false;
  if (*end != '.') return false;
  const char* minor_text = end + 1;
  const long second = std::strtol(minor_text, &end, 10);
  if (end == minor_text) return false;
  major = static_cast<int>(first);
  minor = static_cast<int>(second);
  return true;
}

// True only when the runtime really reports OpenGL ES 3.1 or newer.
//
// The check is deliberately strict. A runtime that offers only ES 3.0 or
// ES 2.0 does NOT satisfy this backend: the GLES30 question (Q-GLES-01) is
// unresolved and an ES 3.0 runtime must never be accepted in place of ES 3.1.
bool runtime_is_es31(const char* version_string, int& major, int& minor) {
  if (version_string == nullptr) return false;
  // The version string must name OpenGL ES. A desktop OpenGL string is not
  // an OpenGL ES runtime.
  if (std::strstr(version_string, "OpenGL ES") == nullptr) return false;
  if (!parse_version(version_string, major, minor)) return false;
  if (major > 3) return true;
  return major == 3 && minor >= 1;
}

// ---------------------------------------------------------------------------
// GLES3.1 dispatch
// ---------------------------------------------------------------------------

constexpr unsigned int kGlTexture2D = 0x0DE1;
constexpr unsigned int kGlRgba = 0x1908;
constexpr unsigned int kGlUnsignedByte = 0x1401;
constexpr unsigned int kGlTextureMinFilter = 0x2801;
constexpr unsigned int kGlTextureMagFilter = 0x2800;
constexpr unsigned int kGlTextureWrapS = 0x2802;
constexpr unsigned int kGlTextureWrapT = 0x2803;
constexpr unsigned int kGlNearest = 0x2600;
constexpr unsigned int kGlLinear = 0x2601;
constexpr unsigned int kGlClampToEdge = 0x812F;
constexpr unsigned int kGlBlend = 0x0BE2;
constexpr unsigned int kGlOne = 1;
constexpr unsigned int kGlOneMinusSrcAlpha = 0x0303;
constexpr unsigned int kGlColorBufferBit = 0x00004000;
constexpr unsigned int kGlScissorTest = 0x0C11;
constexpr unsigned int kGlDepthTest = 0x0B71;
constexpr unsigned int kGlFramebuffer = 0x8D40;
constexpr unsigned int kGlColorAttachment0 = 0x8CE0;
constexpr unsigned int kGlFramebufferComplete = 0x8CD5;
constexpr unsigned int kGlVertexShader = 0x8B31;
constexpr unsigned int kGlFragmentShader = 0x8B30;
constexpr unsigned int kGlCompileStatus = 0x8B81;
constexpr unsigned int kGlLinkStatus = 0x8B82;
constexpr unsigned int kGlArrayBuffer = 0x8892;
constexpr unsigned int kGlStaticDraw = 0x88E4;
constexpr unsigned int kGlFloat = 0x1406;
constexpr unsigned int kGlTexture0 = 0x84C0;
constexpr unsigned int kGlTriangleStrip = 0x0005;
constexpr unsigned int kGlUnpackAlignment = 0x0CF5;

// GLSL ES 3.00 shaders. The ES 3.1 core does not change the shader language
// level that the backend needs; it only raises the API version, which the
// version check above enforces.
constexpr const char* kVertexShaderSource =
    "#version 300 es\n"
    "layout(location = 0) in vec2 a_position;\n"
    "layout(location = 1) in vec2 a_texcoord;\n"
    "out vec2 v_texcoord;\n"
    "void main() {\n"
    "  v_texcoord = a_texcoord;\n"
    "  gl_Position = vec4(a_position, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kFragmentShaderSource =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D u_texture;\n"
    "uniform vec4 u_tint;\n"
    "uniform int u_shade;\n"
    "in vec2 v_texcoord;\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "  vec4 texel = texture(u_texture, v_texcoord);\n"
    "  vec4 colour;\n"
    "  if (u_shade == 0) { colour = texel; }\n"
    "  else if (u_shade == 1) { colour = u_tint * texel.a; }\n"
    "  else { colour = u_tint; }\n"
    "  o_colour = colour;\n"
    "}\n";

struct Vertex {
  float x = 0.0f;
  float y = 0.0f;
  float u = 0.0f;
  float v = 0.0f;
};

// The OpenGL ES 3.1 dispatch. The host is expected to have made an ES 3.1
// context current before the backend is opened; the dispatch never creates a
// context itself and never falls back to another drawing path.
//
// The texture coordinates of a nearest sampled quad are offset by half a
// destination texel so that the sampled source texel is
//   floor(source.x + (d + 0.5) * source_extent / destination_extent
//                - 0.5 / destination_extent)
// which is the canonical pixel-centre mapping with the exact tie resolved
// towards the lower source index. Without that offset a plain GL_NEAREST
// quad would select the upper texel on an exact tie.
class GlDispatch final : public dispatch::IGlesDispatch {
 public:
  ~GlDispatch() override {
    if (api_.DeleteProgram != nullptr && program_ != 0) api_.DeleteProgram(program_);
    if (api_.DeleteBuffers != nullptr && buffer_ != 0) api_.DeleteBuffers(1, &buffer_);
    if (api_.DeleteVertexArrays != nullptr && vertex_array_ != 0) {
      api_.DeleteVertexArrays(1, &vertex_array_);
    }
    if (api_.DeleteFramebuffers != nullptr && framebuffer_ != 0) {
      api_.DeleteFramebuffers(1, &framebuffer_);
    }
    if (api_.DeleteTextures != nullptr) {
      if (color_texture_ != 0) api_.DeleteTextures(1, &color_texture_);
      if (white_texture_ != 0) api_.DeleteTextures(1, &white_texture_);
    }
  }

  bool initialise(Runtime& runtime, std::string& error) {
    GlApi api;
    std::vector<std::string> missing;
    if (!bind_api(runtime.handle(), api, missing)) {
      error = "the OpenGL ES 3.1 runtime does not export the required entry points:";
      for (const auto& name : missing) {
        error += ' ';
        error += name;
      }
      return false;
    }
    api_ = api;

    int major = 0, minor = 0;
    const char* version = reinterpret_cast<const char*>(
        api_.GetString != nullptr ? api_.GetString(kGlVersion) : nullptr);
    version_ = version != nullptr ? version : "";
    if (!runtime_is_es31(version_.c_str(), major, minor)) {
      error = "the runtime does not provide OpenGL ES 3.1 (reported version: " +
              (version_.empty() ? std::string("none") : version_) + ")";
      return false;
    }
    major_ = major;
    minor_ = minor;

    const char* shading = reinterpret_cast<const char*>(
        api_.GetString != nullptr ? api_.GetString(kGlShadingLanguageVersion) : nullptr);
    shading_language_ = shading != nullptr ? shading : "";

    return build_program(error);
  }

  Status begin_frame(std::uint32_t width, std::uint32_t height) override {
    if (width == 0 || height == 0) {
      return status(Status::InvalidArgument, "frame size is zero");
    }
    if (width != width_ || height != height_) {
      auto s = create_target(width, height);
      if (!s.ok()) return s;
      width_ = width;
      height_ = height;
    }
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_);
    api_.Viewport(0, 0, static_cast<int>(width_), static_cast<int>(height_));
    api_.Disable(kGlScissorTest);
    api_.Disable(kGlDepthTest);
    api_.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    api_.Clear(kGlColorBufferBit);
    api_.Enable(kGlBlend);
    if (api_.BlendFuncSeparate != nullptr) {
      api_.BlendFuncSeparate(kGlOne, kGlOneMinusSrcAlpha, kGlOne, kGlOneMinusSrcAlpha);
    } else {
      api_.BlendFunc(kGlOne, kGlOneMinusSrcAlpha);
    }
    return ok();
  }

  Status set_clip(const dispatch::RectI& rect) override {
    const int width = rect.width > 0 ? rect.width : 0;
    const int height = rect.height > 0 ? rect.height : 0;
    const int top = static_cast<int>(height_) - (rect.y + rect.height);
    api_.Enable(kGlScissorTest);
    api_.Scissor(rect.x, top, width, height);
    return ok();
  }

  Status clear_clip() override {
    api_.Disable(kGlScissorTest);
    return ok();
  }

  Status create_texture(dispatch::TextureId& id, std::uint32_t width,
                        std::uint32_t height) override {
    if (width == 0 || height == 0) {
      return status(Status::InvalidArgument, "texture size is zero");
    }
    unsigned int name = 0;
    api_.GenTextures(1, &name);
    if (name == 0) {
      return status(Status::DeviceLost, "the OpenGL ES 3.1 runtime did not create a texture");
    }
    api_.BindTexture(kGlTexture2D, name);
    api_.TexParameteri(kGlTexture2D, kGlTextureMinFilter, static_cast<int>(kGlNearest));
    api_.TexParameteri(kGlTexture2D, kGlTextureMagFilter, static_cast<int>(kGlNearest));
    api_.TexParameteri(kGlTexture2D, kGlTextureWrapS, static_cast<int>(kGlClampToEdge));
    api_.TexParameteri(kGlTexture2D, kGlTextureWrapT, static_cast<int>(kGlClampToEdge));
    api_.TexImage2D(kGlTexture2D, 0, static_cast<int>(kGlRgba),
                    static_cast<int>(width), static_cast<int>(height), 0,
                    kGlRgba, kGlUnsignedByte, nullptr);
    textures_.emplace(static_cast<dispatch::TextureId>(name),
                      std::make_pair(width, height));
    id = static_cast<dispatch::TextureId>(name);
    return ok();
  }

  Status upload_texture(dispatch::TextureId id, const std::uint8_t* pixels,
                        std::size_t size, std::uint32_t stride_bytes) override {
    if (id == dispatch::kInvalidTexture) {
      return status(Status::InvalidArgument, "the texture handle is invalid");
    }
    if (pixels == nullptr) return status(Status::InvalidArgument, "the texture pixels are absent");
    const auto entry = textures_.find(id);
    if (entry == textures_.end()) {
      return status(Status::InvalidArgument, "unknown texture handle");
    }
    const std::uint32_t width = entry->second.first;
    const std::uint32_t height = entry->second.second;
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4;
    if (stride_bytes < row_bytes ||
        static_cast<std::size_t>(height) * stride_bytes > size) {
      return status(Status::InvalidArgument, "the texture upload is truncated");
    }
    api_.BindTexture(kGlTexture2D, id);
    api_.PixelStorei(kGlUnpackAlignment, 1);
    for (std::uint32_t y = 0; y < height; ++y) {
      api_.TexSubImage2D(kGlTexture2D, 0, 0, static_cast<int>(y),
                         static_cast<int>(width), 1, kGlRgba, kGlUnsignedByte,
                         pixels + static_cast<std::size_t>(y) * stride_bytes);
    }
    return ok();
  }

  Status delete_texture(dispatch::TextureId id) override {
    if (id == dispatch::kInvalidTexture) return ok();
    textures_.erase(id);
    const unsigned int name = id;
    api_.DeleteTextures(1, &name);
    return ok();
  }

  Status draw(const dispatch::DrawOp& op) override {
    if (op.destination.width <= 0 || op.destination.height <= 0) {
      return status(Status::InvalidArgument, "the draw rectangle is empty");
    }
    if (op.shade != dispatch::ShadeMode::Solid) {
      if (op.texture == dispatch::kInvalidTexture ||
          textures_.find(op.texture) == textures_.end()) {
        return status(Status::InvalidArgument, "the draw refers to an unknown texture");
      }
    }
    if (width_ == 0 || height_ == 0) {
      return status(Status::NoSurface, "no frame has been started");
    }

    const float left = static_cast<float>(op.destination.x);
    const float top = static_cast<float>(op.destination.y);
    const float right = static_cast<float>(op.destination.x + op.destination.width);
    const float bottom = static_cast<float>(op.destination.y + op.destination.height);
    const float clip_left = left * 2.0f / static_cast<float>(width_) - 1.0f;
    const float clip_right = right * 2.0f / static_cast<float>(width_) - 1.0f;
    const float clip_top = 1.0f - top * 2.0f / static_cast<float>(height_);
    const float clip_bottom = 1.0f - bottom * 2.0f / static_cast<float>(height_);

    const float u0 = texcoord_left(op);
    const float u1 = texcoord_right(op);
    const float v0 = texcoord_top(op);
    const float v1 = texcoord_bottom(op);

    const Vertex vertices[4] = {
      Vertex{clip_left, clip_top, u0, v0},
      Vertex{clip_right, clip_top, u1, v0},
      Vertex{clip_left, clip_bottom, u0, v1},
      Vertex{clip_right, clip_bottom, u1, v1}
    };

    api_.UseProgram(program_);
    api_.ActiveTexture(kGlTexture0);
    const unsigned int texture = op.shade == dispatch::ShadeMode::Solid
                                     ? white_texture_
                                     : static_cast<unsigned int>(op.texture);
    api_.BindTexture(kGlTexture2D, texture);
    const int filter = op.filter == dispatch::FilterMode::Bilinear
                           ? static_cast<int>(kGlLinear)
                           : static_cast<int>(kGlNearest);
    api_.TexParameteri(kGlTexture2D, kGlTextureMinFilter, filter);
    api_.TexParameteri(kGlTexture2D, kGlTextureMagFilter, filter);
    api_.Uniform1i(texture_uniform_, 0);
    api_.Uniform4f(tint_uniform_,
                   static_cast<float>(op.tint.red()) / 255.0f,
                   static_cast<float>(op.tint.green()) / 255.0f,
                   static_cast<float>(op.tint.blue()) / 255.0f,
                   static_cast<float>(op.tint.alpha()) / 255.0f);
    api_.Uniform1i(shade_uniform_, static_cast<int>(op.shade));

    if (api_.BindVertexArray != nullptr) api_.BindVertexArray(vertex_array_);
    api_.BindBuffer(kGlArrayBuffer, buffer_);
    api_.BufferData(kGlArrayBuffer, sizeof(vertices), vertices, kGlStaticDraw);
    api_.EnableVertexAttribArray(0);
    api_.EnableVertexAttribArray(1);
    api_.VertexAttribPointer(0, 2, kGlFloat, 0, sizeof(Vertex),
                             reinterpret_cast<const void*>(0));
    api_.VertexAttribPointer(1, 2, kGlFloat, 0, sizeof(Vertex),
                             reinterpret_cast<const void*>(sizeof(float) * 2));
    api_.DrawArrays(kGlTriangleStrip, 0, 4);
    return ok();
  }

  Status read_frame(std::vector<std::uint8_t>& pixels, std::uint32_t& width,
                    std::uint32_t& height) override {
    if (width_ == 0 || height_ == 0) {
      return status(Status::NoSurface, "no frame has been started");
    }
    const std::size_t count = static_cast<std::size_t>(width_) * height_ * 4;
    std::vector<std::uint8_t> raw;
    try { raw.assign(count, 0); }
    catch (...) { return status(Status::OutOfMemory, "frame readback allocation failed"); }
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_);
    api_.Disable(kGlScissorTest);
    api_.ReadPixels(0, 0, static_cast<int>(width_), static_cast<int>(height_),
                    kGlRgba, kGlUnsignedByte, raw.data());
    const std::size_t row = static_cast<std::size_t>(width_) * 4;
    pixels.assign(count, 0);
    for (std::uint32_t y = 0; y < height_; ++y) {
      const std::size_t from = static_cast<std::size_t>(height_ - 1 - y) * row;
      std::memcpy(pixels.data() + static_cast<std::size_t>(y) * row,
                  raw.data() + from, row);
    }
    width = width_;
    height = height_;
    return ok();
  }

 private:
  // Nearest sampling offsets the texcoord by half a destination texel so that
  // an exact pixel-centre tie selects the lower source texel. Bilinear
  // sampling uses the ordinary texel-centre coordinate.
  static float texcoord_left(const dispatch::DrawOp& op) {
    return static_cast<float>(op.source.x) - offset(op);
  }
  static float texcoord_right(const dispatch::DrawOp& op) {
    return static_cast<float>(op.source.x + op.source.width) - offset(op);
  }
  static float texcoord_top(const dispatch::DrawOp& op) {
    return static_cast<float>(op.source.y) - offset(op);
  }
  static float texcoord_bottom(const dispatch::DrawOp& op) {
    return static_cast<float>(op.source.y + op.source.height) - offset(op);
  }
  static float offset(const dispatch::DrawOp& op) {
    if (op.filter == dispatch::FilterMode::Bilinear) return 0.5f;
    return 0.5f / static_cast<float>(op.destination.width);
  }

  Status create_target(std::uint32_t width, std::uint32_t height) {
    if (framebuffer_ != 0) {
      api_.DeleteFramebuffers(1, &framebuffer_);
      framebuffer_ = 0;
    }
    if (color_texture_ != 0) {
      api_.DeleteTextures(1, &color_texture_);
      color_texture_ = 0;
    }
    api_.GenTextures(1, &color_texture_);
    if (color_texture_ == 0) {
      return status(Status::DeviceLost, "the OpenGL ES 3.1 runtime did not create the render target");
    }
    api_.BindTexture(kGlTexture2D, color_texture_);
    api_.TexParameteri(kGlTexture2D, kGlTextureMinFilter, static_cast<int>(kGlNearest));
    api_.TexParameteri(kGlTexture2D, kGlTextureMagFilter, static_cast<int>(kGlNearest));
    api_.TexParameteri(kGlTexture2D, kGlTextureWrapS, static_cast<int>(kGlClampToEdge));
    api_.TexParameteri(kGlTexture2D, kGlTextureWrapT, static_cast<int>(kGlClampToEdge));
    api_.TexImage2D(kGlTexture2D, 0, static_cast<int>(kGlRgba),
                    static_cast<int>(width), static_cast<int>(height), 0,
                    kGlRgba, kGlUnsignedByte, nullptr);
    api_.GenFramebuffers(1, &framebuffer_);
    if (framebuffer_ == 0) {
      return status(Status::DeviceLost, "the OpenGL ES 3.1 runtime did not create a framebuffer");
    }
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_);
    api_.FramebufferTexture2D(kGlFramebuffer, kGlColorAttachment0, kGlTexture2D,
                              color_texture_, 0);
    if (api_.CheckFramebufferStatus(kGlFramebuffer) != kGlFramebufferComplete) {
      return status(Status::DeviceLost, "the OpenGL ES 3.1 render target is incomplete");
    }
    return ok();
  }

  bool build_program(std::string& error) {
    const unsigned int vertex = api_.CreateShader(kGlVertexShader);
    const unsigned int fragment = api_.CreateShader(kGlFragmentShader);
    if (vertex == 0 || fragment == 0) {
      error = "the OpenGL ES 3.1 runtime did not create a shader";
      return false;
    }
    api_.ShaderSource(vertex, 1, &kVertexShaderSource, nullptr);
    api_.CompileShader(vertex);
    api_.ShaderSource(fragment, 1, &kFragmentShaderSource, nullptr);
    api_.CompileShader(fragment);
    int compiled = 0;
    api_.GetShaderiv(vertex, kGlCompileStatus, &compiled);
    if (compiled == 0) {
      error = "the OpenGL ES 3.1 vertex shader did not compile";
      return false;
    }
    api_.GetShaderiv(fragment, kGlCompileStatus, &compiled);
    if (compiled == 0) {
      error = "the OpenGL ES 3.1 fragment shader did not compile";
      return false;
    }
    program_ = api_.CreateProgram();
    if (program_ == 0) {
      error = "the OpenGL ES 3.1 runtime did not create a program";
      return false;
    }
    api_.AttachShader(program_, vertex);
    api_.AttachShader(program_, fragment);
    api_.BindAttribLocation(program_, 0, "a_position");
    api_.BindAttribLocation(program_, 1, "a_texcoord");
    api_.LinkProgram(program_);
    int linked = 0;
    api_.GetProgramiv(program_, kGlLinkStatus, &linked);
    if (linked == 0) {
      error = "the OpenGL ES 3.1 program did not link";
      return false;
    }
    api_.DeleteShader(vertex);
    api_.DeleteShader(fragment);
    texture_uniform_ = api_.GetUniformLocation(program_, "u_texture");
    tint_uniform_ = api_.GetUniformLocation(program_, "u_tint");
    shade_uniform_ = api_.GetUniformLocation(program_, "u_shade");
    api_.GenBuffers(1, &buffer_);
    if (api_.GenVertexArrays != nullptr) api_.GenVertexArrays(1, &vertex_array_);
    api_.GenTextures(1, &white_texture_);
    if (white_texture_ != 0) {
      api_.BindTexture(kGlTexture2D, white_texture_);
      const std::uint8_t white[4] = {255, 255, 255, 255};
      api_.TexParameteri(kGlTexture2D, kGlTextureMinFilter, static_cast<int>(kGlNearest));
      api_.TexParameteri(kGlTexture2D, kGlTextureMagFilter, static_cast<int>(kGlNearest));
      api_.TexParameteri(kGlTexture2D, kGlTextureWrapS, static_cast<int>(kGlClampToEdge));
      api_.TexParameteri(kGlTexture2D, kGlTextureWrapT, static_cast<int>(kGlClampToEdge));
      api_.TexImage2D(kGlTexture2D, 0, static_cast<int>(kGlRgba), 1, 1, 0,
                      kGlRgba, kGlUnsignedByte, white);
    }
    return true;
  }

  GlApi api_{};
  unsigned int program_ = 0;
  unsigned int buffer_ = 0;
  unsigned int vertex_array_ = 0;
  unsigned int framebuffer_ = 0;
  unsigned int color_texture_ = 0;
  unsigned int white_texture_ = 0;
  int texture_uniform_ = -1;
  int tint_uniform_ = -1;
  int shade_uniform_ = -1;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  int major_ = 0;
  int minor_ = 0;
  std::string version_;
  std::string shading_language_;
  std::unordered_map<dispatch::TextureId, std::pair<std::uint32_t, std::uint32_t>> textures_;
};

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------

class Backend final : public IRenderBackend {
 public:
  ~Backend() override { close(); }

  ProbeResult probe(const SurfaceMetrics& metrics) const override {
    const auto report = probe_report(metrics);
    ProbeResult result;
    result.capabilities = report.capabilities;
    std::string reason;
    const auto state = backend::classify_probe(report, backend::RequiredCapabilities{}, reason);
    result.reason = reason;
    switch (state) {
      case backend::BackendProbeState::Ready:
        result.status = ok();
        break;
      case backend::BackendProbeState::DeviceLost:
        result.status = status(Status::DeviceLost, "the OpenGL ES 3.1 device was lost");
        break;
      case backend::BackendProbeState::UnsupportedSurface:
        result.status = status(Status::Unsupported, "the surface cannot be driven by OpenGL ES 3.1");
        break;
      case backend::BackendProbeState::MissingCapability:
        result.status = status(Status::Unsupported, "the OpenGL ES 3.1 runtime lacks a required capability");
        break;
      case backend::BackendProbeState::CompiledOut:
        result.status = status(Status::Unsupported, "OpenGL ES 3.1 is not compiled into this build");
        break;
      case backend::BackendProbeState::Unavailable:
      default:
        result.status = status(Status::NoRenderableBackend, "no OpenGL ES 3.1 runtime is available");
        break;
    }
    return result;
  }

  Status open(ISurfacePort& surface, const SurfaceMetrics& metrics,
              Generation generation) override {
    if (open_) return status(Status::InvalidArgument, "backend is already open");
    if (metrics.width_px == 0 || metrics.height_px == 0) {
      return status(Status::InvalidArgument, "surface dimensions are zero");
    }
    if (generation == 0) {
      return status(Status::InvalidArgument, "the backend generation must be non-zero");
    }
    if (has_opened_ && generation <= last_open_generation_) {
      return status(Status::StaleGeneration, "the backend generation did not advance");
    }
    std::string error;
    auto dispatch = make_dispatch(error);
    if (!dispatch) {
      return status(Status::NoRenderableBackend, "no OpenGL ES 3.1 runtime is available");
    }
    surface_ = &surface;
    metrics_ = metrics;
    generation_ = generation;
    last_open_generation_ = generation;
    has_opened_ = true;
    open_ = true;
    next_slot_ = 1;
    next_sequence_ = 1;
    textures_.clear();
    pending_.clear();
    completed_.clear();
    dispatch_ = std::move(dispatch);
    return ok();
  }

  Result<TextureKey> upload(ImageView image) override {
    if (!open_ || !dispatch_) {
      return Result<TextureKey>{status(Status::NoSurface, "the backend is not open"), std::nullopt};
    }
    auto converted = canonical(image);
    if (!converted.status.ok()) return Result<TextureKey>{converted.status, std::nullopt};
    dispatch::TextureId id = dispatch::kInvalidTexture;
    auto created = dispatch_->create_texture(id, image.width, image.height);
    if (!created.ok()) return Result<TextureKey>{created, std::nullopt};
    auto uploaded = dispatch_->upload_texture(id, (*converted.value).data(),
                                              (*converted.value).size(),
                                              image.width * 4);
    if (!uploaded.ok()) {
      dispatch_->delete_texture(id);
      return Result<TextureKey>{uploaded, std::nullopt};
    }
    const auto slot = next_slot_++;
    textures_.emplace(slot, Texture{id, image.width, image.height});
    return Result<TextureKey>{ok(), TextureKey{slot, generation_}};
  }

  Status release_texture(TextureKey key) override {
    if (!open_ || !dispatch_) return status(Status::NoSurface, "the backend is not open");
    if (key.generation != generation_) {
      return status(Status::StaleGeneration, "the texture generation is stale");
    }
    auto found = textures_.find(key.slot);
    if (found == textures_.end()) {
      return status(Status::InvalidArgument, "unknown texture key");
    }
    dispatch_->delete_texture(found->second.id);
    textures_.erase(found);
    return ok();
  }

  Result<PresentToken> render(const FramePacket& packet) override {
    if (!open_ || surface_ == nullptr || !dispatch_) {
      return Result<PresentToken>{status(Status::NoSurface, "no surface is open"), std::nullopt};
    }
    const std::size_t pixels =
        static_cast<std::size_t>(metrics_.width_px) * metrics_.height_px;
    if (pixels > std::numeric_limits<std::size_t>::max() / 4) {
      return Result<PresentToken>{status(Status::OutOfMemory, "surface size overflow"), std::nullopt};
    }
    if (packet.metrics.width_px != metrics_.width_px ||
        packet.metrics.height_px != metrics_.height_px ||
        packet.metrics.generation != metrics_.generation) {
      return Result<PresentToken>{status(Status::StaleGeneration, "the frame metrics do not match the open surface"), std::nullopt};
    }
    auto started = dispatch_->begin_frame(metrics_.width_px, metrics_.height_px);
    if (!started.ok()) return Result<PresentToken>{started, std::nullopt};

    if (packet.vm_frame) {
      auto frame = frame_bytes(*packet.vm_frame);
      if (!frame.status.ok()) return Result<PresentToken>{frame.status, std::nullopt};
      dispatch::TextureId id = dispatch::kInvalidTexture;
      auto created = dispatch_->create_texture(id, packet.vm_frame->width,
                                               packet.vm_frame->height);
      if (!created.ok()) return Result<PresentToken>{created, std::nullopt};
      auto uploaded = dispatch_->upload_texture(id, (*frame.value).data(),
                                                (*frame.value).size(),
                                                packet.vm_frame->width * 4);
      if (!uploaded.ok()) {
        dispatch_->delete_texture(id);
        return Result<PresentToken>{uploaded, std::nullopt};
      }
      dispatch::DrawOp op;
      op.destination = dispatch::RectI{0, 0, static_cast<std::int32_t>(metrics_.width_px),
                                       static_cast<std::int32_t>(metrics_.height_px)};
      op.source = dispatch::RectI{0, 0, static_cast<std::int32_t>(packet.vm_frame->width),
                                  static_cast<std::int32_t>(packet.vm_frame->height)};
      op.texture = id;
      op.filter = dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Texel;
      auto drawn = dispatch_->draw(op);
      dispatch_->delete_texture(id);
      if (!drawn.ok()) return Result<PresentToken>{drawn, std::nullopt};
    }

    if (packet.gui) {
      if (packet.gui->layout_generation != metrics_.generation) {
        return Result<PresentToken>{status(Status::StaleGeneration, "the draw list generation is stale"), std::nullopt};
      }
      std::vector<Clip> clips;
      clips.push_back(Clip{0, 0, metrics_.width_px, metrics_.height_px});
      auto applied = dispatch_->set_clip(dispatch::RectI{
          0, 0, static_cast<std::int32_t>(metrics_.width_px),
          static_cast<std::int32_t>(metrics_.height_px)});
      if (!applied.ok()) return Result<PresentToken>{applied, std::nullopt};
      for (const auto& command : packet.gui->commands) {
        auto s = draw(command, clips);
        if (!s.ok()) return Result<PresentToken>{s, std::nullopt};
      }
      if (clips.size() != 1) {
        return Result<PresentToken>{status(Status::InvalidArgument, "the clip stack is unbalanced"), std::nullopt};
      }
    }

    std::vector<std::uint8_t> pixels_out;
    std::uint32_t read_width = 0, read_height = 0;
    auto read = dispatch_->read_frame(pixels_out, read_width, read_height);
    if (!read.ok()) return Result<PresentToken>{read, std::nullopt};
    if (read_width != metrics_.width_px || read_height != metrics_.height_px) {
      return Result<PresentToken>{status(Status::InvalidArgument, "the readback size does not match the surface"), std::nullopt};
    }
    ByteBuffer output;
    try { output.assign(pixels_out.begin(), pixels_out.end()); }
    catch (...) { return Result<PresentToken>{status(Status::OutOfMemory, "frame allocation failed"), std::nullopt}; }
    const PresentToken token{next_sequence_++, generation_};
    pending_.emplace(token.sequence, std::move(output));
    return Result<PresentToken>{ok(), token};
  }

  Status present(PresentToken token) override {
    if (!open_ || surface_ == nullptr) return status(Status::NoSurface, "no surface is open");
    if (token.backend_generation != generation_) {
      return status(Status::StaleGeneration, "the present token is stale");
    }
    auto found = pending_.find(token.sequence);
    if (found == pending_.end()) {
      return status(Status::InvalidArgument, "unknown or already presented token");
    }
    ImageView view{PixelFormat::Rgba8888, metrics_.width_px, metrics_.height_px,
                   metrics_.width_px * 4,
                   Bytes{found->second.data(), found->second.size()}};
    const auto result = surface_->present_cpu(view);
    if (!result.ok()) return result;
    pending_.erase(found);
    completed_.insert(token.sequence);
    return ok();
  }

  bool completed(PresentToken token) const override {
    return open_ && token.backend_generation == generation_ &&
           completed_.count(token.sequence) != 0;
  }

  Status close() override {
    if (!open_) return ok();
    open_ = false;
    surface_ = nullptr;
    if (dispatch_) {
      for (const auto& entry : textures_) {
        dispatch_->delete_texture(entry.second.id);
      }
    }
    textures_.clear();
    pending_.clear();
    completed_.clear();
    dispatch_.reset();
    if (generation_ != std::numeric_limits<Generation>::max()) ++generation_;
    return ok();
  }

 private:
  struct Texture {
    dispatch::TextureId id = dispatch::kInvalidTexture;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };

  static std::unique_ptr<dispatch::IGlesDispatch> make_dispatch(std::string& error) {
    auto factory = dispatch::test_factory();
    if (factory) {
      auto created = factory(error);
      if (!created) error = "the installed dispatch factory failed";
      return created;
    }
    Runtime runtime;
    if (!runtime.open(error)) return nullptr;
    auto gl = std::make_unique<GlDispatch>();
    if (!gl->initialise(runtime, error)) return nullptr;
    return gl;
  }

  Result<ByteBuffer> frame_bytes(const FrameLease& frame) const {
    if (!frame.storage) {
      return Result<ByteBuffer>{status(Status::InvalidArgument, "the frame storage is absent"), std::nullopt};
    }
    return canonical(ImageView{frame.format, frame.width, frame.height, frame.stride_bytes,
                               Bytes{frame.storage->data(), frame.storage->size()}});
  }

  Status texture(TextureKey key, const Texture** result) const {
    if (key.generation != generation_) {
      return status(Status::StaleGeneration, "the texture generation is stale");
    }
    auto it = textures_.find(key.slot);
    if (it == textures_.end()) {
      return status(Status::InvalidArgument, "unknown or released texture");
    }
    *result = &it->second;
    return ok();
  }

  Status draw(const DrawCommand& c, std::vector<Clip>& clips) {
    if (c.kind == DrawKind::PushClip) {
      if (!positive_rect(c.destination)) {
        return status(Status::InvalidArgument, "invalid clip rectangle");
      }
      clips.push_back(intersect(clips.back(), c.destination));
      return apply_clip(clips.back());
    }
    if (c.kind == DrawKind::PopClip) {
      if (clips.size() <= 1) return status(Status::InvalidArgument, "clip stack underflow");
      clips.pop_back();
      return apply_clip(clips.back());
    }
    if (clips.empty()) return status(Status::InvalidArgument, "the clip stack is empty");
    if (c.kind == DrawKind::GlyphRun) {
      for (const auto& glyph : c.glyphs) {
        if (!glyph.premultiplied_rgba.is_premultiplied() || !source_rect(glyph.source) ||
            !positive_rect(glyph.destination)) {
          return status(Status::InvalidArgument, "invalid glyph");
        }
        const Texture* t = nullptr;
        auto s = texture(glyph.atlas, &t);
        if (!s.ok()) return s;
        if (static_cast<std::int64_t>(glyph.source.x) + glyph.source.width > t->width ||
            static_cast<std::int64_t>(glyph.source.y) + glyph.source.height > t->height) {
          return status(Status::InvalidArgument, "the glyph source exceeds the atlas");
        }
        dispatch::DrawOp op;
        op.destination = to_rect(glyph.destination);
        op.source = to_rect(glyph.source);
        op.texture = t->id;
        op.filter = dispatch::FilterMode::Nearest;
        op.shade = dispatch::ShadeMode::Coverage;
        op.tint = glyph.premultiplied_rgba;
        auto drawn = dispatch_->draw(op);
        if (!drawn.ok()) return drawn;
      }
      return ok();
    }
    if (!positive_rect(c.destination)) {
      return status(Status::InvalidArgument, "invalid destination rectangle");
    }
    if (c.kind == DrawKind::FillRect) {
      if (!c.premultiplied_rgba.is_premultiplied()) {
        return status(Status::InvalidArgument, "the fill colour is not premultiplied");
      }
      dispatch::DrawOp op;
      op.destination = to_rect(c.destination);
      op.filter = dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Solid;
      op.tint = c.premultiplied_rgba;
      return dispatch_->draw(op);
    }
    if (c.kind == DrawKind::Image) {
      if (!source_rect(c.source)) {
        return status(Status::InvalidArgument, "invalid source rectangle");
      }
      const Texture* t = nullptr;
      auto s = texture(c.texture, &t);
      if (!s.ok()) return s;
      if (static_cast<std::int64_t>(c.source.x) + c.source.width > t->width ||
          static_cast<std::int64_t>(c.source.y) + c.source.height > t->height) {
        return status(Status::InvalidArgument, "the source rectangle exceeds the texture");
      }
      dispatch::DrawOp op;
      op.destination = to_rect(c.destination);
      op.source = to_rect(c.source);
      op.texture = t->id;
      op.filter = c.sampling == Sampling::Bilinear ? dispatch::FilterMode::Bilinear
                                                   : dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Texel;
      return dispatch_->draw(op);
    }
    return status(Status::Unsupported, "unknown draw kind");
  }

  Status apply_clip(const Clip& clip) {
    const auto left = std::max<std::int64_t>(clip.left, 0);
    const auto top = std::max<std::int64_t>(clip.top, 0);
    const auto right = std::min<std::int64_t>(clip.right, metrics_.width_px);
    const auto bottom = std::min<std::int64_t>(clip.bottom, metrics_.height_px);
    if (right <= left || bottom <= top) {
      return dispatch_->set_clip(dispatch::RectI{0, 0, 0, 0});
    }
    return dispatch_->set_clip(dispatch::RectI{static_cast<std::int32_t>(left),
                                               static_cast<std::int32_t>(top),
                                               static_cast<std::int32_t>(right - left),
                                               static_cast<std::int32_t>(bottom - top)});
  }

  static dispatch::RectI to_rect(const Rect& r) {
    return dispatch::RectI{r.x, r.y, r.width, r.height};
  }

  ISurfacePort* surface_ = nullptr;
  SurfaceMetrics metrics_{};
  Generation generation_ = 0;
  Generation last_open_generation_ = 0;
  bool has_opened_ = false;
  bool open_ = false;
  std::uint64_t next_slot_ = 1, next_sequence_ = 1;
  std::unique_ptr<dispatch::IGlesDispatch> dispatch_;
  std::unordered_map<std::uint64_t, Texture> textures_;
  std::unordered_map<std::uint64_t, ByteBuffer> pending_;
  std::unordered_set<std::uint64_t> completed_;
};

} // namespace

std::unique_ptr<IRenderBackend> make_backend() { return std::make_unique<Backend>(); }

backend::BackendProbeReport probe_report(const SurfaceMetrics& metrics) {
  backend::BackendProbeReport report;
  // The backend is always compiled in. There is no build option that selects
  // GLES2, GLES3 or GLES3.1.
  report.compiled_in = true;

  const bool sane = metrics.width_px != 0 && metrics.height_px != 0;
  report.surface_supported = sane;

  Runtime runtime;
  std::string error;
  if (!runtime.open(error)) {
    report.runtime_api_available = false;
    report.detail = error;
    return report;
  }
  GlApi api;
  std::vector<std::string> missing;
  if (!bind_api(runtime.handle(), api, missing)) {
    report.runtime_api_available = false;
    report.missing_capabilities = missing;
    report.detail = "the OpenGL ES 3.1 runtime does not export the required entry points";
    return report;
  }

  // The version check is the ES 3.1 level check: the runtime must really
  // report OpenGL ES 3.1 or newer. A runtime that offers only ES 3.0 or
  // ES 2.0 is a missing capability for this backend, never a substitute.
  const char* version = reinterpret_cast<const char*>(
      api.GetString != nullptr ? api.GetString(kGlVersion) : nullptr);
  const std::string version_text = version != nullptr ? version : "";
  int major = 0, minor = 0;
  if (!runtime_is_es31(version_text.c_str(), major, minor)) {
    report.runtime_api_available = false;
    report.missing_capabilities.emplace_back("OpenGL ES 3.1");
    report.detail = "the runtime does not provide OpenGL ES 3.1 (reported version: " +
                    (version_text.empty() ? std::string("none") : version_text) + ")";
    return report;
  }

  report.runtime_api_available = true;

  // The capabilities below are the guarantees of the OpenGL ES 3.1 core that
  // the loaded runtime implements. The device limits (MAX_TEXTURE_SIZE)
  // cannot be queried during a probe because that would need a current GL
  // context, so they are reported as unknown (0) instead of being guessed.
  report.capabilities.alpha = true;
  report.capabilities.per_pixel_mask = true;
  report.capabilities.bilinear = true;
  report.capabilities.shader_effects = false;
  report.capabilities.max_texture_width = 0;
  report.capabilities.max_texture_height = 0;

  if (!sane) {
    report.detail = "the surface dimensions are zero";
    return report;
  }
  report.detail = "the OpenGL ES 3.1 runtime " + runtime.library() +
                  " is present (reported version: " + version_text + ")";
  return report;
}

backend::BackendProbeReport ProbeProvider::probe(BackendId id,
                                                  const SurfaceMetrics& metrics) const {
  if (id != BackendId::GLES31) {
    backend::BackendProbeReport report;
    report.compiled_in = false;
    report.detail = "this provider only answers for BackendId::GLES31";
    return report;
  }
  return probe_report(metrics);
}

namespace dispatch {

namespace {
DispatchFactory& factory_slot() {
  static DispatchFactory factory;
  return factory;
}
} // namespace

void set_test_factory(DispatchFactory factory) { factory_slot() = std::move(factory); }

DispatchFactory test_factory() { return factory_slot(); }

} // namespace dispatch

} // namespace neo::gles31
