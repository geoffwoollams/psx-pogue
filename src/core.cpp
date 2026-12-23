#include "core.h"

#include "audio.h"
#include "input.h"
#include "video.h"

#include "common/byte_stream.h"
#include "core/bus.h"
#include "core/cdrom.h"
#include "core/cpu_core.h"
#include "core/gpu.h"
#include "core/pad.h"
#include "core/save_state_version.h"
#include "core/settings.h"
#include "core/sio.h"
#include "core/system.h"

#include <xxhash.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace pogue::core {

namespace {

std::map<std::string, std::string> s_options; // full names; the core's defaults, then ours
std::map<std::string, std::string> s_wanted;
std::string s_folder;
retro_hw_render_callback s_hw{};
retro_disk_control_ext_callback s_discs{};
bool s_can_hardware, s_hardware, s_loaded, s_unseen;
double s_rate = 60, s_aspect = 4.0 / 3;

void CoreLog(retro_log_level level, const char* format, ...)
{
  char line[1024];
  va_list args;
  va_start(args, format);
  std::vsnprintf(line, sizeof line, format, args);
  va_end(args);
  Log("%s%s", level >= RETRO_LOG_ERROR ? "error " : level == RETRO_LOG_WARN ? "warning " : "", line);
}

void TakeOptions(const retro_core_option_v2_definition* all)
{
  for (; all && all->key; ++all) s_options.emplace(all->key, all->default_value ? all->default_value : "");
  for (const auto& [name, value] : s_wanted) s_options["swanstation_" + name] = value;
}

void TakeInfo(const retro_system_av_info& info)
{
  s_rate = info.timing.fps > 1 ? info.timing.fps : 60;
  s_aspect = info.geometry.aspect_ratio > 0 ? info.geometry.aspect_ratio : 4.0 / 3;
  if (!s_unseen) video::MakeTarget(int(info.geometry.max_width), int(info.geometry.max_height));
}

bool Environment(unsigned command, void* data)
{
  switch (command)
  {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *static_cast<const char**>(data) = s_folder.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: static_cast<retro_log_callback*>(data)->log = CoreLog; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return video::SetFormat(*static_cast<const retro_pixel_format*>(data));
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *static_cast<unsigned*>(data) = 2; return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      TakeOptions(static_cast<const retro_core_options_v2*>(data)->definitions);
      return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
      TakeOptions(static_cast<const retro_core_options_v2_intl*>(data)->us->definitions);
      return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
    {
      auto* variable = static_cast<retro_variable*>(data);
      const auto it = s_options.find(variable->key);
      variable->value = it == s_options.end() ? nullptr : it->second.c_str();
      return variable->value;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *static_cast<bool*>(data) = false; return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER: *static_cast<unsigned*>(data) = RETRO_HW_CONTEXT_OPENGL_CORE; return s_can_hardware;
    case RETRO_ENVIRONMENT_SET_HW_RENDER:
    {
      auto* wanted = static_cast<retro_hw_render_callback*>(data);
      if (!s_can_hardware || !video::ContextIsEnough(*wanted)) return false;
      wanted->get_current_framebuffer = video::Target;
      wanted->get_proc_address = video::Function;
      s_hw = *wanted;
      return true;
    }
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: TakeInfo(*static_cast<const retro_system_av_info*>(data)); return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
      if (const float aspect = static_cast<const retro_game_geometry*>(data)->aspect_ratio; aspect > 0) s_aspect = aspect;
      return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    case RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE:
      if (s_unseen) return false;
      static_cast<retro_rumble_interface*>(data)->set_rumble_state = input::Rumble;
      return true;
    case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION: *static_cast<unsigned*>(data) = 1; return true;
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
      s_discs = *static_cast<const retro_disk_control_ext_callback*>(data);
      return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: Log("%s", static_cast<const retro_message*>(data)->msg); return true;
    // The rest is for front ends with more to them
    default: return false;
  }
}

} // namespace

bool Load(const Start& start)
{
  s_folder = start.folder.string();
  s_wanted = start.options;
  s_can_hardware = start.hardware;
  s_unseen = start.unseen;
  retro_set_environment(Environment);
  retro_set_video_refresh(video::Refresh);
  retro_set_audio_sample([](int16_t left, int16_t right) {
    const int16_t both[2] = {left, right};
    audio::Add(both, 1);
  });
  retro_set_audio_sample_batch(audio::Add);
  if (s_unseen)
  {
    retro_set_video_refresh([](const void*, unsigned, unsigned, size_t) {});
    retro_set_audio_sample([](int16_t, int16_t) {});
    retro_set_audio_sample_batch([](const int16_t*, size_t frames) { return frames; });
  }
  retro_set_input_poll([] {});
  retro_set_input_state(input::State);
  retro_init();
  for (unsigned port = 0; port < 8; ++port)
    retro_set_controller_port_device(port, int(port) >= start.players ? RETRO_DEVICE_NONE
                                           : start.digital            ? RETRO_DEVICE_JOYPAD
                                                                      : unsigned(RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 0)));
  if (s_discs.set_initial_image) s_discs.set_initial_image(unsigned(start.disc), "");
  const std::string path = start.game.string();
  const retro_game_info game{path.c_str(), nullptr, 0, nullptr};
  if (!retro_load_game(&game)) return false;
  s_loaded = true;
  retro_system_av_info info{};
  retro_get_system_av_info(&info);
  TakeInfo(info);
  if (s_hw.context_reset)
  {
    s_hw.context_reset();
    s_hardware = true;
    retro_get_system_av_info(&info);
    TakeInfo(info);
  }
  return true;
}

void RunFrame() { retro_run(); }

void Unload()
{
  if (!s_loaded) return;
  s_loaded = false;
  if (s_hw.context_destroy) s_hw.context_destroy();
  retro_unload_game();
  retro_deinit();
}

double Rate() { return s_rate; }
double Aspect() { return s_aspect; }
bool Hardware() { return s_hardware; }

bool SaveState(std::vector<uint8_t>* state)
{
  state->assign(retro_serialize_size(), 0);
  if (!retro_serialize(state->data(), state->size())) return false;
  // The size is the most there can be: what is left over is zeros
  size_t used = state->size();
  while (used && !(*state)[used - 1]) --used;
  state->resize(used);
  return true;
}

bool LoadState(const std::vector<uint8_t>& state)
{
  std::vector<uint8_t> whole(state);
  whole.resize(std::max(whole.size(), retro_serialize_size()));
  const bool worked = retro_unserialize(whole.data(), whole.size());
  // The console at the other end of a cable isn't in it
  g_sio.Unplug();
  return worked;
}

namespace {

// Where the BIOS is in a console's state. It isn't sent to anyone: both have the same
size_t BiosAt(const std::vector<uint8_t>& state)
{
  static size_t at;
  if (!at)
    if (const void* found = memmem(state.data(), state.size(), Bus::g_bios, Bus::BIOS_SIZE)) at = size_t(static_cast<const uint8_t*>(found) - state.data());
  return at;
}

bool TakeWhole(Copy* copy)
{
  copy->data.assign(System::MAX_SAVE_STATE_SIZE, 0);
  const auto stream = ByteStream_CreateMemoryStream(copy->data.data(), uint32_t(copy->data.size()));
  SAVE_STATE_HEADER header;
  if (!System::SaveState(stream.get())) return false;
  std::memcpy(&header, copy->data.data(), sizeof header);
  copy->tray_open = !g_cdrom.HasMedia();
  copy->data.resize(size_t(header.offset_to_data) + header.data_uncompressed_size);
  copy->data.erase(copy->data.begin(), copy->data.begin() + header.offset_to_data);
  return true;
}

} // namespace

bool Take(Copy* copy)
{
  if (!TakeWhole(copy)) return false;
  const size_t bios = BiosAt(copy->data);
  if (!bios) return false;
  std::memset(copy->data.data() + bios, 0, Bus::BIOS_SIZE);
  return true;
}

uint64_t BiosSum() { return XXH64(Bus::g_bios, Bus::BIOS_SIZE, 0); }

bool Put(const Copy& copy, const std::string& disc, int part)
{
  SAVE_STATE_HEADER header{};
  header.magic = SAVE_STATE_MAGIC;
  header.version = SAVE_STATE_VERSION;
  header.offset_to_data = sizeof header;
  header.data_uncompressed_size = uint32_t(copy.data.size());
  std::vector<uint8_t> whole(sizeof header + copy.data.size());
  std::memcpy(whole.data(), &header, sizeof header);
  std::copy(copy.data.begin(), copy.data.end(), whole.begin() + sizeof header);
  static size_t bios;
  if (Copy mine; !bios && TakeWhole(&mine)) bios = BiosAt(mine.data);
  if (!bios || bios + Bus::BIOS_SIZE > copy.data.size()) return false;
  std::memcpy(whole.data() + sizeof header + bios, Bus::g_bios, Bus::BIOS_SIZE);
  const auto stream = ByteStream_CreateReadOnlyMemoryStream(whole.data(), uint32_t(whole.size()));
  g_pad.SetTakeInput(true);
  const bool worked = System::LoadState(stream.get(), false, false, copy.tray_open ? "" : disc.c_str(), copy.tray_open ? 0 : uint32_t(part));
  g_pad.SetTakeInput(false);
  return worked;
}

void DrawAsTheOther(bool on)
{
  if (g_settings.gpu_use_software_renderer_for_readbacks == on || !g_gpu) return;
  g_settings.gpu_use_software_renderer_for_readbacks = on;
  g_gpu->UpdateSettings();
}

uint64_t Sum() { return XXH64(Bus::g_ram, Bus::RAM_2MB_SIZE, XXH64(&CPU::g_state.regs, sizeof CPU::g_state.regs, 0)); }

bool OpenTray() { return s_discs.set_eject_state && s_discs.set_eject_state(true); }

bool CloseTray(int disc)
{
  return s_discs.set_image_index && s_discs.set_image_index(unsigned(disc)) && s_discs.set_eject_state(false);
}

int CurrentDisc() { return s_discs.get_image_index ? int(s_discs.get_image_index()) : 0; }

void DiscFile(std::string* path, int* part)
{
  if (!g_cdrom.HasMedia()) return;
  *path = g_cdrom.GetMediaFileName();
  *part = g_cdrom.GetMedia()->HasSubImages() ? int(g_cdrom.GetMedia()->GetCurrentSubImage()) : 0;
}

int Discs() { return s_discs.get_num_images ? int(s_discs.get_num_images()) : 0; }

} // namespace pogue::core
