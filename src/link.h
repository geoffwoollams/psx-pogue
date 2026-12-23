// The console's link cable, to another computer that plays the same game.
//
// Both computers run both consoles (twin.h), and send each other what is held on the controllers, some frames ahead of
// when it counts. So the cable has no delay at all, as games expect, and that of the network is one of the buttons.
#pragma once

#include "common.h"

#include <functional>

namespace pogue::link {

struct Game
{
  // All the discs there are of it: a file and which of its discs
  std::vector<std::pair<fs::path, int>> discs;
  fs::path image;    // what the core was given
  fs::path folder;   // and its folder
  int players = 1;
};

void Open(const Game& game);
void Close();

// Once for each turn of the main loop, outside of a frame
void Update(bool runs);
// Whether the next frame can be run now. If not, it waited for a moment, and the window wants looking after
bool CanRun();
// Before and after each frame
void Begin();
void Done();

// The cable is in: the game doesn't stop for one player alone, and only goes on
bool Linked();
// How much longer than usual a frame should take, so that neither computer runs ahead
double Stretch();
// The last frame waited for the other computer: hurrying after the lost time would only make it wait again
bool Waited();

void Report();

} // namespace pogue::link
