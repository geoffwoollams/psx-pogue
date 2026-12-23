#include "core.h"

#include "audio.h"
#include "input.h"
#include "video.h"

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
bool s_can_hardware, s_hardware, s_loaded;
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
  video::MakeTarget(int(info.geometry.max_width), int(info.geometry.max_height));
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
  retro_set_environment(Environment);
  retro_set_video_refresh(video::Refresh);
  retro_set_audio_sample([](int16_t left, int16_t right) {
    const int16_t both[2] = {left, right};
    audio::Add(both, 1);
  });
  retro_set_audio_sample_batch(audio::Add);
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
  return retro_unserialize(whole.data(), whole.size());
}

bool OpenTray() { return s_discs.set_eject_state && s_discs.set_eject_state(true); }

bool CloseTray(int disc)
{
  return s_discs.set_image_index && s_discs.set_image_index(unsigned(disc)) && s_discs.set_eject_state(false);
}

int CurrentDisc() { return s_discs.get_image_index ? int(s_discs.get_image_index()) : 0; }

int Discs() { return s_discs.get_num_images ? int(s_discs.get_num_images()) : 0; }

} // namespace pogue::core
