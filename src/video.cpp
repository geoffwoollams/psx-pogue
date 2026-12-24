#include "video.h"

#include "settings.h"
#include "watch.h"

#include <glad.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

// SDL's own pointer into libdecor, which draws the window's frame on desktops that don't. Null where it isn't used
extern "C" int (*WAYLAND_libdecor_dispatch)(struct libdecor*, int milliseconds);

namespace pogue::video {

namespace {

int (*s_dispatch)(struct libdecor*, int);

// SDL waits without a limit for the window's first event, and asks again as long as it hasn't come. If SDL's thread for the pointer
// has read it already, libdecor passes it on but then waits for one more, which never comes
int Dispatch(struct libdecor* frames, int milliseconds) { return s_dispatch(frames, milliseconds < 0 ? 50 : milliseconds); }

void LimitWait()
{
  if (!WAYLAND_libdecor_dispatch || WAYLAND_libdecor_dispatch == Dispatch) return;
  s_dispatch = WAYLAND_libdecor_dispatch;
  WAYLAND_libdecor_dispatch = Dispatch;
}

SDL_Window* s_window;
SDL_GLContext s_context;
std::string s_card;
bool s_accelerated;
int s_major, s_minor;

GLuint s_target, s_target_texture, s_picture_texture, s_program, s_vertex_array;
int s_target_width, s_target_height;
retro_pixel_format s_format = RETRO_PIXEL_FORMAT_0RGB1555;

// The last picture: in the target, bottom row first, or in a texture of its own, top row first
struct Picture
{
  bool any, in_target;
  int width, height;
} s_picture;

GLint s_u_area, s_u_size, s_u_output, s_u_mode, s_u_lines;

const char VERTEX[] = R"(#version 330 core
out vec2 at;
void main() {
  at = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
})";

// `area` is where the picture is in its texture, `size` its size in texels, `shown` its size in the window
const char FRAGMENT[] = R"(#version 330 core
in vec2 at;
out vec4 colour;
uniform sampler2D picture;
uniform vec4 area;
uniform vec2 size;
uniform vec2 shown;
uniform int mode;
uniform float lines;

vec3 pick(vec2 texel) {
  texel = clamp(texel, vec2(0.5), size - 0.5) / size;
  return texture(picture, area.xy + texel * area.zw).rgb;
}
// Sharp texels with edges one pixel of the window wide
vec3 sharp(vec2 texel) {
  vec2 scale = max(shown / size, 1.0);
  vec2 whole = floor(texel), part = fract(texel) - 0.5;
  vec2 edge = 0.5 - 0.5 / scale;
  return pick(whole + 0.5 + clamp((part - clamp(part, -edge, edge)) * scale, -0.5, 0.5));
}
// Where the window has fewer pixels than the picture, each covers several texels
vec3 smooth_(vec2 texel) {
  vec2 step = size / shown;
  if (max(step.x, step.y) <= 1.0) return pick(texel);
  vec2 q = step * 0.25;
  return 0.25 * (pick(texel - q) + pick(texel + q) + pick(texel + vec2(q.x, -q.y)) + pick(texel + vec2(-q.x, q.y)));
}
void main() {
  vec2 texel = at * size;
  if (mode == 1) { colour = vec4(sharp(texel), 1.0); return; }
  vec3 c = smooth_(texel);
  if (mode == 2) {
    // A bright line of a television is wider than a dark one. Too small to show, lines would only be a pattern
    float each = shown.y / lines;
    float strength = clamp((each - 2.0) / 1.0, 0.0, 1.0);
    float off = abs(fract(at.y * lines) - 0.5) * 2.0;
    vec3 lit = c * c;
    vec3 width = mix(vec3(0.45), vec3(0.85), lit);
    vec3 beam = exp(-pow(vec3(off) / width, vec3(2.0))) * 1.35;
    int column = int(gl_FragCoord.x) % 3;
    vec3 mask = vec3(0.9) + 0.2 * vec3(column == 0, column == 1, column == 2);
    lit *= mix(vec3(1.0), beam * mask, strength);
    c = sqrt(lit);
  }
  colour = vec4(c, 1.0);
})";

GLuint Compile(GLenum type, const char* source)
{
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint good = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
  if (!good)
  {
    char text[1024];
    glGetShaderInfoLog(shader, sizeof text, nullptr, text);
    Log("error shader: %s", text);
  }
  return shader;
}

bool MakeProgram()
{
  const GLuint vertex = Compile(GL_VERTEX_SHADER, VERTEX), fragment = Compile(GL_FRAGMENT_SHADER, FRAGMENT);
  s_program = glCreateProgram();
  glAttachShader(s_program, vertex);
  glAttachShader(s_program, fragment);
  glLinkProgram(s_program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  GLint good = 0;
  glGetProgramiv(s_program, GL_LINK_STATUS, &good);
  s_u_area = glGetUniformLocation(s_program, "area");
  s_u_size = glGetUniformLocation(s_program, "size");
  s_u_output = glGetUniformLocation(s_program, "shown");
  s_u_mode = glGetUniformLocation(s_program, "mode");
  s_u_lines = glGetUniformLocation(s_program, "lines");
  glGenVertexArrays(1, &s_vertex_array);
  return good;
}

// The largest rectangle of that shape inside another
Rect Fit(const Rect& where, double aspect)
{
  int width = where.width, height = int(std::lround(where.width / aspect));
  if (height > where.height) height = where.height, width = int(std::lround(where.height * aspect));
  return {where.x + (where.width - width) / 2, where.y + (where.height - height) / 2, width, height};
}

// The state the core or the overlay may have left behind
void PlainState()
{
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
}

// `y` counts from the bottom here, as OpenGL does
void DrawPicture(int x, int y, int width, int height, int native_scale)
{
  if (!s_picture.any || width <= 0 || height <= 0) return;
  // SwanStation remembers which program it used last, and doesn't use it again: without this some of a game's pictures are
  // missing or wrong
  GLint program;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glViewport(x, y, width, height);
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindTexture(GL_TEXTURE_2D, s_picture.in_target ? s_target_texture : s_picture_texture);
  glUseProgram(s_program);
  if (s_picture.in_target)
    glUniform4f(s_u_area, 0, 0, float(s_picture.width) / s_target_width, float(s_picture.height) / s_target_height);
  else glUniform4f(s_u_area, 0, 1, 1, -1);
  glUniform2f(s_u_size, float(s_picture.width), float(s_picture.height));
  glUniform2f(s_u_output, float(width), float(height));
  const std::string& screen = Get("screen");
  glUniform1i(s_u_mode, screen == "sharp" ? 1 : screen == "scanlines" ? 2 : 0);
  // An interlaced picture has twice the lines of a television's field
  float lines = float(s_picture.height) / native_scale;
  if (lines > 300) lines /= 2;
  glUniform1f(s_u_lines, lines);
  glBindVertexArray(s_vertex_array);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  glUseProgram(GLuint(program));
  glBindTexture(GL_TEXTURE_2D, 0);
}

const char* Parent()
{
  const char* parent = std::getenv("POGUE_WINDOW_PARENT");
  return parent && *parent ? parent : nullptr;
}

struct WindowError // Xlib's XErrorEvent
{
  int type;
  void* display;
  unsigned long id, serial;
  unsigned char code, request, minor;
};
std::atomic<unsigned long> s_inside_as;
std::atomic<bool> s_not_put_in, s_gone;

// The other program is gone, and this window with it: the game ends as if it was told to
void WindowIsGone()
{
  s_gone = true;
  watch::End();
}

int WindowFailed(void*, WindowError* error)
{
  constexpr int BAD_WINDOW = 3, BAD_DRAWABLE = 9;
  const unsigned long ours = s_inside_as;
  if (!ours) s_not_put_in = true;
  else if (error->id == ours && (error->code == BAD_WINDOW || error->code == BAD_DRAWABLE)) WindowIsGone();
  return 0;
}

struct WindowGone // Xlib's XDestroyWindowEvent
{
  int type;
  unsigned long serial;
  int sent;
  void* display;
  unsigned long told, window;
};

// Drawing into a window that is gone needn't fail
bool WindowEvent(void*, XEvent* event)
{
  constexpr int DESTROY_NOTIFY = 17;
  const auto* gone = reinterpret_cast<const WindowGone*>(event);
  if (gone->type == DESTROY_NOTIFY && gone->window == s_inside_as) WindowIsGone();
  return true;
}

// Puts the window into the other program's before it is ever seen
bool EnterParent()
{
  using Id = unsigned long;
  char* end = nullptr;
  const Id parent = std::strtoul(Parent(), &end, 10);
  if (!parent || *end) return SDL_SetError("POGUE_WINDOW_PARENT isn't a window's number: %s", Parent());
  const SDL_PropertiesID all = SDL_GetWindowProperties(s_window);
  void* display = SDL_GetPointerProperty(all, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
  const Id window = Id(SDL_GetNumberProperty(all, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  if (!display) return SDL_SetError("POGUE_WINDOW_PARENT is for X11 only");
  SDL_SharedObject* library = SDL_LoadObject("libX11.so.6"); // SDL has it open too
  const auto find = [&](const char* name) { return library ? SDL_LoadFunction(library, name) : nullptr; };
  using Handler = int (*)(void*, WindowError*);
  const auto handle = reinterpret_cast<Handler (*)(Handler)>(find("XSetErrorHandler"));
  const auto measure = reinterpret_cast<int (*)(void*, Id, Id*, int*, int*, unsigned*, unsigned*, unsigned*, unsigned*)>(find("XGetGeometry"));
  const auto move = reinterpret_cast<int (*)(void*, Id, Id, int, int)>(find("XReparentWindow"));
  const auto sync = reinterpret_cast<int (*)(void*, int)>(find("XSync"));
  if (!handle || !measure || !move || !sync) return SDL_SetError("libX11.so.6 can't be used");
  sync(display, 0);
  handle(WindowFailed);
  Id root;
  int x, y;
  unsigned width, height, border, depth;
  if (!measure(display, parent, &root, &x, &y, &width, &height, &border, &depth)) s_not_put_in = true;
  else move(display, window, parent, 0, 0);
  sync(display, 0);
  if (s_not_put_in) return SDL_SetError("there is no window %lu to be in", parent);
  s_inside_as = window;
  SDL_SetX11EventHook(WindowEvent, nullptr);
  // Its size is only known once it is there
  SDL_ShowWindow(s_window);
  SDL_SyncWindow(s_window);
  SDL_GetWindowSizeInPixels(s_window, &x, &y);
  Log("window: in %lu, %dx%d", parent, x, y);
  return true;
}

bool SavePixels(int x, int y, int width, int height, const fs::path& path)
{
  if (width <= 0 || height <= 0) return false;
  std::vector<uint8_t> pixels(size_t(width) * height * 3), turned(pixels.size());
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  glReadPixels(x, y, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
  const size_t row = size_t(width) * 3;
  for (int i = 0; i < height; ++i) std::memcpy(&turned[i * row], &pixels[(height - 1 - i) * row], row);
  SDL_Surface* surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGB24, turned.data(), int(row));
  const bool saved = surface && SDL_SavePNG(surface, path.c_str());
  SDL_DestroySurface(surface);
  return saved;
}

} // namespace

bool Open(const std::string& title, bool windowed, bool widescreen, SDL_WindowFlags flags)
{
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  // Two thirds of the display, where 720 lines are too few or too many
  int height = 720;
  SDL_Rect display;
  if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &display)) height = std::clamp(display.h * 2 / 3, 240, 1440);
  const int width = widescreen ? height * 16 / 9 : height * 4 / 3;
  LimitWait();
  s_window = SDL_CreateWindow(title.c_str(), width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                              (Inside() ? SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS : windowed ? 0 : SDL_WINDOW_FULLSCREEN) | flags);
  if (!s_window) return false;
  if (Inside() && !EnterParent())
  {
    Close();
    return false;
  }
  s_context = SDL_GL_CreateContext(s_window);
  if (!s_context || !gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress)))
  {
    Close();
    return false;
  }
  glGetIntegerv(GL_MAJOR_VERSION, &s_major);
  glGetIntegerv(GL_MINOR_VERSION, &s_minor);
  s_card = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  s_accelerated = s_card.find("llvmpipe") == s_card.npos && s_card.find("softpipe") == s_card.npos && s_card.find("SWR") == s_card.npos;
  Log("graphics: %s, OpenGL %s, %s", s_card.c_str(), glGetString(GL_VERSION), SDL_GetCurrentVideoDriver());
  SDL_GL_SetSwapInterval(0);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  return MakeProgram();
}

void Close()
{
  if (s_context) SDL_GL_DestroyContext(s_context);
  // (SDL would wait for ever for word that it is hidden)
  if (s_window && !s_gone) SDL_DestroyWindow(s_window);
  s_context = nullptr, s_window = nullptr;
}

SDL_Window* Window() { return s_window; }
bool Inside() { return Parent(); }
bool Gone() { return s_gone; }
bool Accelerated() { return s_accelerated; }
const std::string& Card() { return s_card; }

bool SetFormat(retro_pixel_format format)
{
  s_format = format;
  return format != RETRO_PIXEL_FORMAT_UNKNOWN;
}

bool ContextIsEnough(const retro_hw_render_callback& wanted)
{
  if (wanted.context_type != RETRO_HW_CONTEXT_OPENGL_CORE) return false;
  return int(wanted.version_major * 10 + wanted.version_minor) <= s_major * 10 + s_minor;
}

void MakeTarget(int width, int height)
{
  if (!s_context || width <= 0 || height <= 0 || (width <= s_target_width && height <= s_target_height)) return;
  s_target_width = std::max(width, s_target_width), s_target_height = std::max(height, s_target_height);
  if (!s_target)
  {
    glGenFramebuffers(1, &s_target);
    glGenTextures(1, &s_target_texture);
  }
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s_target_texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_target_width, s_target_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  for (const auto& [name, value] : {std::pair(GL_TEXTURE_MIN_FILTER, GL_LINEAR), std::pair(GL_TEXTURE_MAG_FILTER, GL_LINEAR),
                                    std::pair(GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE), std::pair(GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)})
    glTexParameteri(GL_TEXTURE_2D, name, value);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, s_target);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_target_texture, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

uintptr_t Target() { return s_target; }

retro_proc_address_t Function(const char* name) { return reinterpret_cast<retro_proc_address_t>(SDL_GL_GetProcAddress(name)); }

void Refresh(const void* data, unsigned width, unsigned height, size_t pitch)
{
  // Nothing new: the last one stays
  if (!data || !width || !height) return;
  s_picture = {true, data == RETRO_HW_FRAME_BUFFER_VALID, int(width), int(height)};
  if (s_picture.in_target) return;
  if (!s_picture_texture) glGenTextures(1, &s_picture_texture);
  const bool deep = s_format == RETRO_PIXEL_FORMAT_XRGB8888;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s_picture_texture);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, deep ? 4 : 2);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, GLint(pitch / (deep ? 4 : 2)));
  const GLenum order = s_format == RETRO_PIXEL_FORMAT_RGB565 ? GL_RGB : GL_BGRA;
  const GLenum type = deep ? GL_UNSIGNED_INT_8_8_8_8_REV
                      : s_format == RETRO_PIXEL_FORMAT_RGB565 ? GL_UNSIGNED_SHORT_5_6_5 : GL_UNSIGNED_SHORT_1_5_5_5_REV;
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, GLsizei(width), GLsizei(height), 0, order, type, data);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  for (const auto& [name, value] : {std::pair(GL_TEXTURE_MIN_FILTER, GL_LINEAR), std::pair(GL_TEXTURE_MAG_FILTER, GL_LINEAR),
                                    std::pair(GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE), std::pair(GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)})
    glTexParameteri(GL_TEXTURE_2D, name, value);
  glBindTexture(GL_TEXTURE_2D, 0);
}

void Draw(const Rect& where, double aspect, int native_scale)
{
  int width, height;
  SDL_GetWindowSizeInPixels(s_window, &width, &height);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  PlainState();
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  const Rect at = Fit(where, aspect);
  DrawPicture(at.x, height - at.y - at.height, at.width, at.height, native_scale);
}

void DrawNumber(const Rect& where, int number)
{
  // Three by five dots each, a bit for each dot from the top left
  static const uint16_t digits[] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF};
  int window_height;
  SDL_GetWindowSizeInPixels(s_window, nullptr, &window_height);
  const std::string text = std::to_string(std::clamp(number, 0, 999));
  const int dot = std::max(where.height / 180, 2);
  const auto box = [&](int x, int y, int width, int height, float light) {
    glScissor(where.x + x, window_height - where.y - y - height, width, height);
    glClearColor(light, light, light, 1);
    glClear(GL_COLOR_BUFFER_BIT);
  };
  glEnable(GL_SCISSOR_TEST);
  box(dot, dot, dot * (int(text.size()) * 4 + 1), dot * 7, 0);
  for (size_t i = 0; i < text.size(); ++i)
    for (int bit = 0; bit < 15; ++bit)
      if (digits[text[i] - '0'] >> (14 - bit) & 1) box(dot * (2 + int(i) * 4 + bit % 3), dot * (2 + bit / 3), dot, dot, 1);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(0, 0, 0, 1);
}

bool SaveScreenshot(const Rect& where, double aspect, int native_scale, const fs::path& path)
{
  if (!s_picture.any) return false;
  const Rect at = Fit(where, aspect);
  GLuint frame, texture;
  glGenFramebuffers(1, &frame);
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, at.width, at.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, frame);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  PlainState();
  DrawPicture(0, 0, at.width, at.height, native_scale);
  const bool saved = SavePixels(0, 0, at.width, at.height, path);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &frame);
  glDeleteTextures(1, &texture);
  return saved;
}

bool SaveWindow(const fs::path& path)
{
  int width, height;
  SDL_GetWindowSizeInPixels(s_window, &width, &height);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return SavePixels(0, 0, width, height, path);
}

void Show() { SDL_GL_SwapWindow(s_window); }

void SetVsync(int frames)
{
  if (!SDL_GL_SetSwapInterval(frames)) Log("warning vsync: %s", SDL_GetError());
}

double DisplayRate()
{
  const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(s_window));
  return mode ? mode->refresh_rate : 0;
}

} // namespace pogue::video
