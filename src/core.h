// The host side of SwanStation's libretro interface. The core is linked in: there is one, and it runs on the main thread.
#pragma once

#include "common.h"

#include <libretro.h>

#include <map>

namespace pogue::core {

struct Start
{
  fs::path game;                  // an image, or a playlist of the set
  int disc = 0;                   // of the playlist
  fs::path folder;                // for its shader cache, and the BIOS
  std::map<std::string, std::string> options;
  int players = 1;                // ports with a controller
  bool digital = false;
  bool hardware = false;          // there is an OpenGL context
};

// Whether the game is running. Without a graphics context the core draws by itself.
bool Load(const Start& start);
void RunFrame();
void Unload();

double Rate();                    // frames a second
double Aspect();                  // width to height
bool Hardware();                  // the graphics card draws

bool SaveState(std::vector<uint8_t>* state);
bool LoadState(const std::vector<uint8_t>& state);

// The tray: open it, change what is in it, and close it a moment later, as games look for that
bool OpenTray();
bool CloseTray(int disc);
int CurrentDisc();
int Discs();                      // that it knows of: a .pbp can have several

} // namespace pogue::core
