// The sound: what the core makes, kept a little ahead of what is played.
#pragma once

#include <cstddef>
#include <cstdint>

namespace pogue::audio {

// Without a device there is no sound, and the game runs on
void Open();
void Close();
size_t Add(const int16_t* samples, size_t frames);
void SetVolume(int percent);
void SetPaused(bool paused);

struct Report
{
  double lowest, average, highest; // milliseconds waiting to be played
  int ran_out;                     // how often there was nothing left
};
Report Measure();
// For tests: a sound driver that no longer comes back
void Hang();

} // namespace pogue::audio
