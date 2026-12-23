// The other player's console, which runs here too, in a program of its own that nobody sees or hears. It gets the same
// buttons in the same frames as on its own computer, so it does the same, and the cable to it is as short as a real one.
//
// It starts from what another computer sent, so before it reads any of that it gives up all it doesn't need: it can open
// no files or connections and start no programs, and only has the memory both programs share.
#pragma once

#include "cable.h"
#include "core.h"
#include "input.h"

namespace pogue::twin {

struct Sum
{
  uint32_t frame;
  uint64_t sum;
};
constexpr uint32_t SUM_EVERY = 16; // frames

// Starts it with these arguments for the settings, and one of the discs
bool Start(const std::string& game, int disc, const fs::path& folder, int players, const std::vector<std::string>& settings);
void Stop();
bool Lives();
bool Ready();

// Its console from here on. It takes a while, until Loaded says so with this number
void Load(const core::Copy& copy, uint32_t number);
bool Loaded(uint32_t number);
bool Failed();
// Both have loaded: the cable goes in, at the start of a frame
void Connect(bool (*go_on)(int waited));

// The buttons for its next frame; false if it has too many waiting
bool Give(const Pads& pads);
uint32_t Given();
// Whether it has buttons for as long as this console's next frame takes
bool FarEnough(double rate);
// What its memory came to after this frame, if it has got there and it isn't long ago
bool SumOf(uint32_t frame, uint64_t* sum);

// The program itself: psx-pogue twin ...
int Run(int argc, char** argv);

} // namespace pogue::twin
