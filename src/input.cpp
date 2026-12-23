#include "input.h"

#include <algorithm>
#include <cstdlib>
#include <map>

namespace pogue {

namespace {

constexpr int PORTS = Pads::PORTS;

struct Key
{
  SDL_Scancode code;
  int button;       // of the console, or -1
  int axis, toward; // of the sticks
};

// By a key's place, so that WASD stays together on every keyboard
const Key KEYS[] = {
  {SDL_SCANCODE_UP, RETRO_DEVICE_ID_JOYPAD_UP, 0, 0},        {SDL_SCANCODE_DOWN, RETRO_DEVICE_ID_JOYPAD_DOWN, 0, 0},
  {SDL_SCANCODE_LEFT, RETRO_DEVICE_ID_JOYPAD_LEFT, 0, 0},    {SDL_SCANCODE_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT, 0, 0},
  {SDL_SCANCODE_SPACE, RETRO_DEVICE_ID_JOYPAD_B, 0, 0},      {SDL_SCANCODE_C, RETRO_DEVICE_ID_JOYPAD_A, 0, 0},
  {SDL_SCANCODE_R, RETRO_DEVICE_ID_JOYPAD_Y, 0, 0},          {SDL_SCANCODE_F, RETRO_DEVICE_ID_JOYPAD_X, 0, 0},
  {SDL_SCANCODE_Q, RETRO_DEVICE_ID_JOYPAD_L, 0, 0},          {SDL_SCANCODE_E, RETRO_DEVICE_ID_JOYPAD_R, 0, 0},
  {SDL_SCANCODE_Z, RETRO_DEVICE_ID_JOYPAD_L2, 0, 0},         {SDL_SCANCODE_X, RETRO_DEVICE_ID_JOYPAD_R2, 0, 0},
  {SDL_SCANCODE_LSHIFT, RETRO_DEVICE_ID_JOYPAD_L3, 0, 0},    {SDL_SCANCODE_V, RETRO_DEVICE_ID_JOYPAD_R3, 0, 0},
  {SDL_SCANCODE_RETURN, RETRO_DEVICE_ID_JOYPAD_START, 0, 0}, {SDL_SCANCODE_ESCAPE, RETRO_DEVICE_ID_JOYPAD_START, 0, 0},
  {SDL_SCANCODE_TAB, RETRO_DEVICE_ID_JOYPAD_SELECT, 0, 0},
  {SDL_SCANCODE_A, -1, SDL_GAMEPAD_AXIS_LEFTX, -1},          {SDL_SCANCODE_D, -1, SDL_GAMEPAD_AXIS_LEFTX, 1},
  {SDL_SCANCODE_W, -1, SDL_GAMEPAD_AXIS_LEFTY, -1},          {SDL_SCANCODE_S, -1, SDL_GAMEPAD_AXIS_LEFTY, 1},
  {SDL_SCANCODE_J, -1, SDL_GAMEPAD_AXIS_RIGHTX, -1},         {SDL_SCANCODE_L, -1, SDL_GAMEPAD_AXIS_RIGHTX, 1},
  {SDL_SCANCODE_I, -1, SDL_GAMEPAD_AXIS_RIGHTY, -1},         {SDL_SCANCODE_K, -1, SDL_GAMEPAD_AXIS_RIGHTY, 1},
};

// By its place too: the lowest of the four is the cross, whatever it is called on this controller
int ButtonFor(int button)
{
  switch (button)
  {
    case SDL_GAMEPAD_BUTTON_SOUTH: return RETRO_DEVICE_ID_JOYPAD_B;
    case SDL_GAMEPAD_BUTTON_EAST: return RETRO_DEVICE_ID_JOYPAD_A;
    case SDL_GAMEPAD_BUTTON_WEST: return RETRO_DEVICE_ID_JOYPAD_Y;
    case SDL_GAMEPAD_BUTTON_NORTH: return RETRO_DEVICE_ID_JOYPAD_X;
    case SDL_GAMEPAD_BUTTON_BACK: return RETRO_DEVICE_ID_JOYPAD_SELECT;
    case SDL_GAMEPAD_BUTTON_START: return RETRO_DEVICE_ID_JOYPAD_START;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return RETRO_DEVICE_ID_JOYPAD_L3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return RETRO_DEVICE_ID_JOYPAD_R3;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return RETRO_DEVICE_ID_JOYPAD_L;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return RETRO_DEVICE_ID_JOYPAD_R;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return RETRO_DEVICE_ID_JOYPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return RETRO_DEVICE_ID_JOYPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return RETRO_DEVICE_ID_JOYPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return RETRO_DEVICE_ID_JOYPAD_RIGHT;
    default: return -1;
  }
}

struct Device
{
  SDL_Gamepad* gamepad = nullptr; // null: the keyboard
  std::string id;
  int port = 0;
  uint32_t buttons = 0;
  int axes[SDL_GAMEPAD_AXIS_COUNT] = {};
  uint16_t shake[2] = {};
  uint64_t shaken_at = 0;
};

std::map<std::string, int> s_players; // a device's id: its port
std::map<SDL_JoystickID, Device> s_devices; // 0: the keyboard
bool s_sticks_steer;
Pads s_fixed;
bool s_is_fixed;

int PortOf(const std::string& id)
{
  const auto it = s_players.find(id);
  return it == s_players.end() ? 0 : it->second;
}

// The controller's model, and which of several alike it is: the same next time
std::string IdOf(SDL_JoystickID joystick)
{
  char guid[33];
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(joystick), guid, sizeof guid);
  std::string id = guid;
  for (int count = 2; std::any_of(s_devices.begin(), s_devices.end(), [&](const auto& d) { return d.second.id == id; }); ++count)
    id = std::string(guid) + "#" + std::to_string(count);
  return id;
}

void Add(SDL_JoystickID joystick)
{
  if (s_devices.count(joystick)) return;
  Device device;
  device.gamepad = SDL_OpenGamepad(joystick);
  if (!device.gamepad) return;
  device.id = IdOf(joystick);
  device.port = PortOf(device.id);
  const char* name = SDL_GetGamepadName(device.gamepad);
  Log("controller: %s, %s, player %d", device.id.c_str(), name ? name : "", device.port + 1);
  s_devices[joystick] = device;
}

void Shake(Device& device, uint16_t strong, uint16_t weak)
{
  // The controller stops by itself after a while, should this program be gone
  const uint64_t now = SDL_GetTicks();
  if (strong == device.shake[0] && weak == device.shake[1] && (!(strong | weak) || now - device.shaken_at < 1000)) return;
  device.shake[0] = strong, device.shake[1] = weak;
  device.shaken_at = now;
  if (device.gamepad) SDL_RumbleGamepad(device.gamepad, strong, weak, strong | weak ? 2000 : 0);
}

} // namespace

bool AddPlayer(const std::string& value)
{
  const size_t equals = value.rfind('=');
  if (equals == value.npos || !equals || equals + 2 != value.size()) return false;
  const int player = value[equals + 1] - '0';
  if (player < 1 || player > PORTS) return false;
  s_players[value.substr(0, equals)] = player - 1;
  return true;
}

int PrintControllers()
{
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (!SDL_Init(SDL_INIT_GAMEPAD)) return Fail("controllers-failed", std::string("the controllers can't be read: ") + SDL_GetError());
  Json json;
  json.Open('[');
  int count = 0;
  SDL_JoystickID* all = SDL_GetGamepads(&count);
  for (int i = 0; i < count; ++i)
  {
    Device& device = s_devices[all[i]];
    device.id = IdOf(all[i]);
    const char* name = SDL_GetGamepadNameForID(all[i]);
    json.Open('{').Key("id").Text(device.id).Key("name").Text(name ? name : "").Close('}');
  }
  SDL_free(all);
  json.Close(']').Print();
  SDL_Quit();
  return 0;
}

namespace input {

int Players()
{
  int most = 1;
  for (const auto& [id, port] : s_players) most = std::max(most, port + 1);
  return most;
}

void Open(bool sticks_steer)
{
  s_sticks_steer = sticks_steer;
  s_devices[0].id = "keyboard";
  s_devices[0].port = PortOf("keyboard");
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) Log("warning controllers: %s", SDL_GetError());
  int count = 0;
  SDL_JoystickID* all = SDL_GetGamepads(&count);
  for (int i = 0; i < count; ++i) Add(all[i]);
  SDL_free(all);
}

void Close()
{
  LetGo();
  for (auto& [id, device] : s_devices)
    if (device.gamepad) SDL_CloseGamepad(device.gamepad);
  s_devices.clear();
}

void Event(const SDL_Event& event)
{
  switch (event.type)
  {
    case SDL_EVENT_GAMEPAD_ADDED: Add(event.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED:
      if (const auto it = s_devices.find(event.gdevice.which); it != s_devices.end())
      {
        SDL_CloseGamepad(it->second.gamepad);
        s_devices.erase(it);
      }
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      if (const auto it = s_devices.find(event.gbutton.which); it != s_devices.end())
        if (const int button = ButtonFor(event.gbutton.button); button >= 0)
        {
          if (event.gbutton.down) it->second.buttons |= 1u << button;
          else it->second.buttons &= ~(1u << button);
        }
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      if (const auto it = s_devices.find(event.gaxis.which); it != s_devices.end() && event.gaxis.axis < SDL_GAMEPAD_AXIS_COUNT)
        it->second.axes[event.gaxis.axis] = event.gaxis.value;
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    {
      if (event.key.repeat) break;
      Device& keyboard = s_devices[0];
      for (const Key& key : KEYS)
      {
        if (key.code != event.key.scancode) continue;
        if (key.button >= 0)
        {
          if (event.key.down) keyboard.buttons |= 1u << key.button;
          else keyboard.buttons &= ~(1u << key.button);
        }
        // The key pressed last counts, and letting go of the other one changes nothing
        else if (event.key.down) keyboard.axes[key.axis] = key.toward * 32767;
        else if (keyboard.axes[key.axis] == key.toward * 32767) keyboard.axes[key.axis] = 0;
      }
      break;
    }
    default: break;
  }
}

void LetGo()
{
  for (auto& [id, device] : s_devices)
  {
    device.buttons = 0;
    std::fill(std::begin(device.axes), std::end(device.axes), 0);
    Shake(device, 0, 0);
  }
}

void TakeUp()
{
  for (auto& [id, device] : s_devices)
    for (int axis = 0; device.gamepad && axis < SDL_GAMEPAD_AXIS_COUNT; ++axis)
      device.axes[axis] = SDL_GetGamepadAxis(device.gamepad, SDL_GamepadAxis(axis));
}

namespace {
int16_t Held(unsigned port, unsigned device, unsigned index, unsigned id)
{
  if (device == RETRO_DEVICE_ANALOG)
  {
    if (index > RETRO_DEVICE_INDEX_ANALOG_RIGHT || id > RETRO_DEVICE_ID_ANALOG_Y) return 0;
    const int axis = int(index * 2 + id);
    int most = 0;
    for (const auto& [joystick, each] : s_devices)
      if (each.port == int(port) && std::abs(each.axes[axis]) > std::abs(most)) most = each.axes[axis];
    return int16_t(std::clamp(most, -32767, 32767));
  }
  if (device != RETRO_DEVICE_JOYPAD) return 0;
  uint32_t buttons = 0;
  for (const auto& [joystick, each] : s_devices)
  {
    if (each.port != int(port)) continue;
    buttons |= each.buttons;
    if (each.axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] > 10000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_L2;
    if (each.axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] > 10000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_R2;
    if (!s_sticks_steer) continue;
    const int x = each.axes[SDL_GAMEPAD_AXIS_LEFTX], y = each.axes[SDL_GAMEPAD_AXIS_LEFTY];
    if (x < -16000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
    if (x > 16000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    if (y < -16000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_UP;
    if (y > 16000) buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
  }
  return id == RETRO_DEVICE_ID_JOYPAD_MASK ? int16_t(buttons) : int16_t(id < 16 && buttons >> id & 1);
}
} // namespace

Pads Now()
{
  Pads pads;
  for (unsigned port = 0; port < unsigned(PORTS); ++port)
  {
    pads.port[port].buttons = uint16_t(Held(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK));
    for (unsigned axis = 0; axis < 4; ++axis)
      pads.port[port].axes[axis] = std::max<int16_t>(Held(port, RETRO_DEVICE_ANALOG, axis / 2, axis % 2), -32767);
  }
  return pads;
}

void Fix(const Pads* pads)
{
  s_is_fixed = pads;
  if (pads) s_fixed = *pads;
}

int16_t State(unsigned port, unsigned device, unsigned index, unsigned id)
{
  if (!s_is_fixed || port >= unsigned(PORTS)) return Held(port, device, index, id);
  const auto& held = s_fixed.port[port];
  if (device == RETRO_DEVICE_ANALOG) return index < 2 && id < 2 ? held.axes[index * 2 + id] : int16_t(0);
  if (device != RETRO_DEVICE_JOYPAD) return 0;
  return id == RETRO_DEVICE_ID_JOYPAD_MASK ? int16_t(held.buttons) : int16_t(id < 16 && held.buttons >> id & 1);
}

bool Rumble(unsigned port, retro_rumble_effect effect, uint16_t strength)
{
  for (auto& [joystick, device] : s_devices)
  {
    if (!device.gamepad || device.port != int(port)) continue;
    if (effect == RETRO_RUMBLE_STRONG) Shake(device, strength, device.shake[1]);
    else Shake(device, device.shake[0], strength);
  }
  return true;
}

} // namespace input
} // namespace pogue
