// The link cable between two consoles that run in two programs on this computer: what each does to the other's serial
// port, handed over in memory both have. They stay in step to a slice of the consoles' time.
#pragma once

#include "common.h"

#include "core/sio.h"

#include <atomic>

namespace pogue::cable {

// Ticks of the console's clock of 33.8688 MHz: how late a signal is at the most, and how often the two wait for each other;
// with nothing on the cable, and with something
constexpr int QUIET_SLICE = 16384, BUSY_SLICE = 2048;
constexpr uint32_t TIME_UNIT = 512; // of a time that is told

struct End
{
  struct Slice
  {
    uint32_t count;
    SIOSignal signals[SIO::MAX_SIGNALS];
  };
  static constexpr uint32_t KEPT = 4;

  alignas(64) std::atomic<uint32_t> done; // slices that are over
  std::atomic<uint32_t> time;             // how long all of them were, in units
  std::atomic<uint32_t> asleep;           // the other one waits for `done` to change
  alignas(64) Slice slices[KEPT];
};

struct Wire
{
  End ends[2];
  std::atomic<uint32_t> cut; // no more is said
};

// Sleeps until the word isn't `seen` any more, for some milliseconds at the most; wakes who does. Across programs
void WaitWhile(std::atomic<uint32_t>& word, uint32_t seen, int milliseconds);
void Wake(std::atomic<uint32_t>& word);

// Puts this console on one end. `go_on` is asked now and then while the other is behind,
// with how long that has been in milliseconds: false cuts the cable
void Connect(Wire* wire, int end, bool (*go_on)(int waited));
void Disconnect();
bool Connected();
// Counts what has gone through in both directions
uint32_t Traffic();
void Clear(Wire* wire);

} // namespace pogue::cable
