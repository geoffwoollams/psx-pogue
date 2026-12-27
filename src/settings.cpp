#include "settings.h"

#include <algorithm>
#include <cstdlib>

namespace pogue {

namespace {

struct Setting
{
  const char* name;
  const char* fallback;
  std::vector<const char*> values; // empty: a number from `least` to `most`, or any text if those are both 0
  int least, most;
  const char* about;
};

const std::vector<const char*> SWITCH = {"on", "off"};

const Setting SETTINGS[] = {
  {"resolution", "auto", {"auto", "1", "2", "3", "4", "5", "6", "7", "8"}, 0, 0,
   "Times the console's resolution 3D is drawn at; auto fits the display"},
  {"widescreen", "off", SWITCH, 0, 0, "3D scenes fill a 16:9 picture; menus and flat pictures are stretched"},
  {"texture_filter", "off", {"off", "bilinear", "jinc2", "xbr"}, 0, 0, "Smooths textures; off keeps them sharp"},
  {"steady_3d", "on", SWITCH, 0, 0, "Takes away the wobble of the console's 3D and the warping of its textures (PGXP)"},
  {"true_color", "on", SWITCH, 0, 0, "Smooth shades of colour in place of the console's dotted ones"},
  {"screen", "smooth", {"smooth", "sharp", "scanlines"}, 0, 0, "How the picture is made larger; scanlines look like an old television"},
  {"fast_loading", "off", SWITCH, 0, 0, "The disc is read four times as fast; a few games have trouble with it"},
  {"controller", "auto", {"auto", "analog", "digital"}, 0, 0,
   "auto: a DualShock, whose sticks work in games that know them and are a direction pad in others; analog: its sticks are "
   "on from the start; digital: the controller without sticks"},
  {"rumble", "on", SWITCH, 0, 0, "The controller shakes"},
  {"memory_cards", "game", {"game", "shared"}, 0, 0, "A memory card for each game, or one for all"},
  {"second_card", "off", SWITCH, 0, 0, "A memory card in the second slot too"},
  {"sixty_hz", "off", SWITCH, 0, 0, "European games run at 60 Hz: 20 % faster, as most were slowed down for Europe; a few break"},
  {"link_cable", "on", SWITCH, 0, 0, "Games for two consoles and a link cable find each other on the local network and over a VPN"},
  {"lan_peers", "", {}, 0, 0, "Other computers to look for with link_cable that aren't found by themselves: addresses or names, with commas between"},
  {"show_fps", "off", SWITCH, 0, 0, "Frames a second in a corner of the picture"},
  {"volume", "last", {}, 0, 100, "0 to 100; without it, as it was last time"},
  {"renderer", "auto", {"auto", "opengl", "software"}, 0, 0, "auto: the graphics card, or the processor where that can't be used"},
  {"graphics_card", "auto", {"auto", "fast", "saving"}, 0, 0, "With two of them: the fast one, or the one that saves power; auto: the fast one"},
};

std::map<std::string, std::string> g_set;

const Setting* Find(const std::string& name)
{
  for (const Setting& setting : SETTINGS)
    if (name == setting.name) return &setting;
  return nullptr;
}

} // namespace

std::string Set(const std::string& text)
{
  const size_t equals = text.find('=');
  if (equals == text.npos) return "--set takes NAME=VALUE, not " + text;
  const std::string name = text.substr(0, equals), value = text.substr(equals + 1);
  if (name.compare(0, 5, "core.") != 0)
  {
    const Setting* setting = Find(name);
    if (!setting) return "there is no setting " + name;
    if (!setting->values.empty())
    {
      if (std::none_of(setting->values.begin(), setting->values.end(), [&](const char* v) { return value == v; }))
        return name + " can't be " + value;
    }
    else if (!setting->most)
    {
      if (value.size() > 2000 || std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < ' ' || c > '~'; })) return name + " can't be that";
    }
    else if (value.empty() || value.size() > 3 || value.find_first_not_of("0123456789") != value.npos ||
             std::atoi(value.c_str()) < setting->least || std::atoi(value.c_str()) > setting->most)
      return name + " can't be " + value;
  }
  g_set[name] = value;
  return {};
}

const std::string& Get(const std::string& name)
{
  const auto it = g_set.find(name);
  if (it == g_set.end()) return g_set[name] = Find(name)->fallback;
  return it->second;
}

bool On(const std::string& name) { return Get(name) == "on"; }

std::vector<std::string> GivenToCore()
{
  std::vector<std::string> all;
  for (const auto& [name, value] : g_set)
    if (name.compare(0, 5, "core.") == 0) all.push_back(name + "=" + value);
  return all;
}

int PrintSettings()
{
  Json json;
  json.Open('[');
  for (const Setting& setting : SETTINGS)
  {
    json.Open('{').Key("name").Text(setting.name).Key("default").Text(setting.fallback);
    if (setting.values.empty() && !setting.most) json.Key("text").Bool(true);
    else if (setting.values.empty()) json.Key("least").Number(setting.least).Key("most").Number(setting.most);
    else
    {
      json.Key("values").Open('[');
      for (const char* value : setting.values) json.Text(value);
      json.Close(']');
    }
    json.Key("about").Text(setting.about).Close('}');
  }
  // Not for --set: a program that lists it takes this option of launch
  json.Open('{').Key("name").Text("--only-players").Key("default").Text("off").Key("option").Bool(true);
  json.Key("about").Text("Devices that --player doesn't name are ignored, the keyboard and mouse included").Close('}');
  json.Close(']').Print();
  return 0;
}

int ResolutionScale(int picture_height, bool hardware)
{
  if (!hardware) return 1;
  const std::string& chosen = Get("resolution");
  if (chosen != "auto") return std::atoi(chosen.c_str());
  // The console's picture is about 240 lines. Past six times (1440 lines) more can't be seen, only paid for
  return std::clamp((picture_height + 239) / 240, 2, 6);
}

std::map<std::string, std::string> CoreOptions(int picture_height, bool hardware)
{
  const auto yes = [](bool on) { return on ? "true" : "false"; };
  std::map<std::string, std::string> core = {
    {"GPU_Renderer", hardware ? "OpenGL" : "Software"},
    {"GPU_ResolutionScale", std::to_string(ResolutionScale(picture_height, hardware))},
    {"GPU_TrueColor", yes(On("true_color"))},
    {"GPU_PGXPEnable", yes(On("steady_3d"))},
    {"GPU_WidescreenHack", yes(On("widescreen"))},
    {"Display_AspectRatio", On("widescreen") ? "16:9" : "4:3"},
    {"GPU_ForceNTSCTimings", yes(On("sixty_hz"))},
    {"CDROM_ReadSpeedup", On("fast_loading") ? "4" : "1"},
    // Straight to the game: OpenBIOS's own start has nothing to see
    {"BIOS_PatchFastBoot", "true"},
    // Discs without the data their copy protection looks for: the player is told by info
    {"CDROM_AllowBootingWithoutSBIFile", "true"},
    // Cards are this program's to write (cards.cpp)
    {"MemoryCards_Card1Type", "Libretro"},
    {"MemoryCards_Card2Type", On("second_card") ? "Libretro" : "None"},
    {"Controller_EnableRumble", yes(On("rumble"))},
    // Two buttons a player can press by accident don't switch the sticks
    {"Controller_AnalogCombo", "0"},
    {"Logging_LogLevel", "Info"},
    // A BIOS is only used if --bios gives one, under this name in the core's folder
    {"BIOS_PathNTSCJ", "bios.bin"},
    {"BIOS_PathNTSCU", "bios.bin"},
    {"BIOS_PathPAL", "bios.bin"},
    {"CPU_FastmemRewrite", "true"}, // else a function is called for nearly every read and write of memory
    {"GPU_ShaderPrecompile", "Enabled"}, // else each is compiled when a game first draws with it, which holds it up
  };
  const std::string& filter = Get("texture_filter");
  core["GPU_TextureFilter"] = filter == "bilinear" ? "Bilinear" : filter == "jinc2" ? "JINC2" : filter == "xbr" ? "xBR" : "Nearest";
  for (int i = 1; i <= 8; ++i) core["Controller" + std::to_string(i) + "_ForceAnalog"] = yes(Get("controller") == "analog");
  for (const auto& [name, value] : g_set)
    if (name.compare(0, 5, "core.") == 0) core[name.substr(5)] = value;
  return core;
}

} // namespace pogue
