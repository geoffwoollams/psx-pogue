// Controllers and the keyboard as the console's controllers.
#pragma once

#include "common.h"

#include <pogue_overlay_sdl3.h>

#include <SDL3/SDL.h>
#include <libretro.h>

namespace pogue {

// --player's DEVICE=N. Returns whether it makes sense
bool AddPlayer(const std::string& value);
// --only-players: devices that --player doesn't name aren't player 1's, but nobody's
void OnlyPlayers();
int PrintControllers();

// What is held on all of the console's controllers in one frame
struct Pads
{
  static constexpr int PORTS = 8;
  struct
  {
    uint16_t buttons;
    int16_t axes[4];
  } port[PORTS];
};

namespace input {

// How many players there are controllers for: as many as --player names, and at least one
int Players();
// Before SDL starts
void Prepare();
// After that, and before SDL looks for controllers. The helper has SDL keep to those that are this copy's now
void Share(PogueOverlaySDL3* helper);
// `sticks_steer`: the left stick is a direction pad too, for the controller without sticks
void Open(bool sticks_steer);
void Close();

void Event(const SDL_Event& event);
// Whether an event is this copy's: with --only-players those of other devices aren't, for the game or the menu.
// The mouse and a touch screen belong to the keyboard
bool Ours(const SDL_Event& event);
bool HasKeyboard();
// The menu has the input: nothing is held, and nothing shakes
void LetGo();
// The game has it again: the sticks are where they are
void TakeUp();

Pads Now();
// The core gets these from now on, not what is held; with null, what is held again
void Fix(const Pads* pads);

// For the core
int16_t State(unsigned port, unsigned device, unsigned index, unsigned id);
bool Rumble(unsigned port, retro_rumble_effect effect, uint16_t strength);

} // namespace input
} // namespace pogue
