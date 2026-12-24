#include "script.h"

#include "link.h"
#include "video.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace pogue::script {

namespace {

std::multimap<long, std::vector<std::string>> s_commands; // by turn
bool s_active;
long s_turn;
SDL_Joystick* s_pads[4];
int s_count = 1;
bool s_alike; // all of one model

const std::map<std::string, int> BUTTONS = {
  {"cross", SDL_GAMEPAD_BUTTON_SOUTH}, {"circle", SDL_GAMEPAD_BUTTON_EAST}, {"square", SDL_GAMEPAD_BUTTON_WEST},
  {"triangle", SDL_GAMEPAD_BUTTON_NORTH}, {"select", SDL_GAMEPAD_BUTTON_BACK}, {"guide", SDL_GAMEPAD_BUTTON_GUIDE},
  {"start", SDL_GAMEPAD_BUTTON_START}, {"l3", SDL_GAMEPAD_BUTTON_LEFT_STICK}, {"r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
  {"l1", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"r1", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}, {"up", SDL_GAMEPAD_BUTTON_DPAD_UP},
  {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN}, {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}};
const std::map<std::string, int> AXES = {
  {"lx", SDL_GAMEPAD_AXIS_LEFTX}, {"ly", SDL_GAMEPAD_AXIS_LEFTY}, {"rx", SDL_GAMEPAD_AXIS_RIGHTX},
  {"ry", SDL_GAMEPAD_AXIS_RIGHTY}, {"l2", SDL_GAMEPAD_AXIS_LEFT_TRIGGER}, {"r2", SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}};

SDL_Joystick* AddPad(int number)
{
  static const std::string names[] = {"Script 1", "Script 2", "Script 3", "Script 4"};
  SDL_VirtualJoystickDesc pad;
  SDL_INIT_INTERFACE(&pad);
  pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  pad.vendor_id = 0xFFFF, pad.product_id = 0xFFFF;
  pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
  pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  pad.name = names[s_alike ? 0 : number].c_str();
  pad.userdata = reinterpret_cast<void*>(intptr_t(number + 1));
  pad.Rumble = [](void* data, Uint16 strong, Uint16 weak) {
    Log("script: rumble %u %u at turn %ld of %d", strong, weak, s_turn, int(reinterpret_cast<intptr_t>(data)));
    return true;
  };
  return SDL_OpenJoystick(SDL_AttachVirtualJoystick(&pad));
}

void Key(const std::string& name, bool down)
{
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.windowID = SDL_GetWindowID(video::Window());
  event.key.scancode = SDL_GetScancodeFromName(name.c_str());
  event.key.down = down;
  SDL_PushEvent(&event);
}

// A button as [PAD:]NAME
void Set(std::string name, float value)
{
  SDL_Joystick* pad = s_pads[0];
  if (name.size() > 2 && name[1] == ':') pad = s_pads[std::clamp(name[0] - '1', 0, 3)], name.erase(0, 2);
  if (const auto it = BUTTONS.find(name); it != BUTTONS.end()) SDL_SetJoystickVirtualButton(pad, it->second, value != 0);
  else if (const auto at = AXES.find(name); at != AXES.end())
  {
    // A trigger at rest is at the least end of its axis
    if (at->second >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER) value = value * 2 - 1;
    SDL_SetJoystickVirtualAxis(pad, at->second, Sint16(std::clamp(value, -1.0f, 1.0f) * 32767));
  }
  else Log("error script: no button %s", name.c_str());
}

} // namespace

bool Active() { return s_active; }

bool Read()
{
  const char* path = std::getenv("PSX_POGUE_SCRIPT");
  if (!path || !*path) return true;
  std::ifstream file(path);
  if (!file) return false;
  s_active = true;
  bool background = true;
  long turn = 0;
  for (std::string line; std::getline(file, line);)
  {
    std::istringstream text(line);
    std::vector<std::string> words;
    for (std::string word; text >> word;) words.push_back(word);
    if (words.empty() || words[0][0] == '#') continue;
    // A number is a turn, +NUMBER that long after the line before; without either it is at the same time
    if (words[0][0] == '+' || (words[0][0] >= '0' && words[0][0] <= '9'))
    {
      const long number = std::atol(words[0].c_str() + (words[0][0] == '+'));
      turn = words[0][0] == '+' ? turn + number : number;
      words.erase(words.begin());
    }
    if (words.empty()) continue;
    if (words[0] == "background" && words.size() > 1) background = words[1] == "on";
    else if (words[0] == "pads" && words.size() > 1) s_count = std::clamp(std::atoi(words[1].c_str()), 0, 4), s_alike = words.size() > 2;
    else if ((words[0] == "press" || words[0] == "key") && words.size() > 1)
    {
      const long time = words.size() > 2 ? std::atol(words[2].c_str()) : 6;
      const bool key = words[0] == "key";
      s_commands.emplace(turn, std::vector<std::string>{key ? "keydown" : "hold", words[1]});
      s_commands.emplace(turn + time, std::vector<std::string>{key ? "keyup" : "release", words[1]});
    }
    // repeat BUTTON EVERY TIMES
    else if (words[0] == "repeat" && words.size() > 3)
      for (int i = 0; i < std::atoi(words[3].c_str()); ++i)
      {
        s_commands.emplace(turn + i * std::atol(words[2].c_str()), std::vector<std::string>{"hold", words[1]});
        s_commands.emplace(turn + i * std::atol(words[2].c_str()) + 6, std::vector<std::string>{"release", words[1]});
      }
    else s_commands.emplace(turn, words);
  }
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, background ? "1" : "0");
  return true;
}

void Start()
{
  if (!s_active) return;
  for (int i = 0; i < s_count; ++i) s_pads[i] = AddPad(i);
  for (int i = 0; i < s_count; ++i)
    for (const char* trigger : {"l2", "r2"}) Set(std::to_string(i + 1) + ":" + trigger, 0);
  SDL_UpdateJoysticks();
}

void Run(void (*other)(const std::vector<std::string>& words))
{
  if (!s_active) return;
  for (auto it = s_commands.begin(); it != s_commands.end() && it->first <= s_turn; it = s_commands.erase(it))
  {
    const std::vector<std::string>& words = it->second;
    // The turns stop until there is another console, or none any more
    if ((words[0] == "linked" && !link::Linked()) || (words[0] == "alone" && link::Linked())) return;
    if (words[0] == "linked" || words[0] == "alone") continue;
    if (words[0] == "hold" && words.size() > 1) Set(words[1], words.size() > 2 ? std::strtof(words[2].c_str(), nullptr) : 1);
    else if (words[0] == "release" && words.size() > 1) Set(words[1], 0);
    else if (words[0] == "keydown" && words.size() > 1) Key(words[1], true);
    else if (words[0] == "keyup" && words.size() > 1) Key(words[1], false);
    else if (words[0] == "unplug" || words[0] == "plug")
    {
      const int pad = words.size() > 1 ? std::clamp(std::atoi(words[1].c_str()), 1, 4) - 1 : 0;
      if (words[0] == "unplug") SDL_DetachVirtualJoystick(SDL_GetJoystickID(s_pads[pad]));
      else
      {
        s_pads[pad] = AddPad(pad);
        for (const char* trigger : {"l2", "r2"}) Set(std::to_string(pad + 1) + ":" + trigger, 0);
      }
    }
    else other(words);
  }
  ++s_turn;
}

} // namespace pogue::script
