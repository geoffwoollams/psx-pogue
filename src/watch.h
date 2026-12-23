// Ends the program when the player wants out and the main thread doesn't get there: it is stuck in the core, in a driver
// or on a disk.
#pragma once

#include <cstdint>

namespace pogue::watch {

// The main thread calls it, before there is a window
void Start();

// The program should be gone soon: if it isn't in two seconds, it is ended with this status. For the main thread as it
// goes, and for signals
void End(int status = 0);
bool Ending();

// While one of these lives, the main thread uses neither SDL's window and events nor the overlay. When that takes longer
// than a second, they are looked at in its place
struct Away
{
  Away();
  ~Away();
  Away(const Away&) = delete;
  Away& operator=(const Away&) = delete;
};

// Whether the player wants out, by what waits to be dealt with. `stuck` is in milliseconds
void Look(bool (*wants_out)(uint64_t stuck));

} // namespace pogue::watch
