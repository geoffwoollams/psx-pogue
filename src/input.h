// Controllers and the keyboard as the console's controllers.
#pragma once

#include "common.h"

#include <SDL3/SDL.h>
#include <libretro.h>

namespace pogue {

// --player's DEVICE=N. Returns whether it makes sense
bool AddPlayer(const std::string& value);
int PrintControllers();

namespace input {

// How many players there are controllers for: as many as --player names, and at least one
int Players();
// `sticks_steer`: the left stick is a direction pad too, for the controller without sticks
void Open(bool sticks_steer);
void Close();

void Event(const SDL_Event& event);
// The menu has the input: nothing is held, and nothing shakes
void LetGo();
// The game has it again: the sticks are where they are
void TakeUp();

// For the core
int16_t State(unsigned port, unsigned device, unsigned index, unsigned id);
bool Rumble(unsigned port, retro_rumble_effect effect, uint16_t strength);

} // namespace input
} // namespace pogue
