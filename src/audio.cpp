#include "audio.h"

#include "common.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <vector>

namespace pogue::audio {

namespace {

constexpr int RATE = 44100, FRAME = 4;       // bytes: two channels of 16 bits
constexpr double WAITING = 50;               // milliseconds to have ready: two frames, and what the device takes at once
constexpr double MORE = 15, MOST_WAITING = 110; // where that keeps running out, this much more each time, up to that
constexpr uint64_t AGAIN = 10'000;           // milliseconds: once is a hitch, twice in this time is a computer that needs more
constexpr double MOST = 200;                 // more than that is a delay to hear: after the computer was held up
constexpr double BEND = 0.0075;              // the most the pitch moves to keep it there; that can't be heard

SDL_AudioStream* s_stream;
double s_wanted = WAITING, s_average = WAITING;
bool s_paused, s_filled;
uint64_t s_ran_out;
Report s_report{1e9, 0, 0, 0};
long s_count;

double Waiting() { return SDL_GetAudioStreamQueued(s_stream) * 1000.0 / (RATE * FRAME); }

} // namespace

void Open()
{
  SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
  SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "game");
  const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, RATE};
  if (SDL_InitSubSystem(SDL_INIT_AUDIO)) s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
  if (!s_stream)
  {
    Log("warning no sound: %s", SDL_GetError());
    return;
  }
  SDL_ResumeAudioStreamDevice(s_stream);
}

void Close()
{
  if (s_stream) SDL_DestroyAudioStream(s_stream);
  s_stream = nullptr;
}

size_t Add(const int16_t* samples, size_t frames)
{
  if (!s_stream) return frames;
  double waiting = Waiting();
  if (waiting > MOST)
  {
    SDL_ClearAudioStream(s_stream);
    waiting = 0;
    s_filled = false;
  }
  if (waiting < 1)
  {
    // At the start, after a pause, or it ran out: silence first, so that it doesn't run out again at once
    if (s_filled)
    {
      ++s_report.ran_out;
      const uint64_t now = SDL_GetTicks();
      if (s_ran_out && now - s_ran_out < AGAIN) s_wanted = std::min(s_wanted + MORE, MOST_WAITING);
      s_ran_out = now;
    }
    const std::vector<int16_t> silence(size_t(RATE * s_wanted / 1000) * 2);
    SDL_PutAudioStreamData(s_stream, silence.data(), int(silence.size() * sizeof silence[0]));
    s_filled = true;
    s_average = waiting = s_wanted;
  }
  // The console's clock, the sound card's and the display's all differ a little. Playing a trace faster or slower makes
  // up for it
  s_average += (waiting - s_average) * 0.03;
  const double off = std::clamp((s_average - s_wanted) / s_wanted, -1.0, 1.0);
  SDL_SetAudioStreamFrequencyRatio(s_stream, float(1 + off * BEND));
  s_report.lowest = std::min(s_report.lowest, waiting);
  s_report.highest = std::max(s_report.highest, waiting);
  s_report.average += (waiting - s_report.average) / double(++s_count);
  SDL_PutAudioStreamData(s_stream, samples, int(frames * FRAME));
  return frames;
}

void SetVolume(int percent)
{
  // Ears hear in proportions: half way is a quarter of the strength
  const float part = float(percent) / 100;
  if (s_stream) SDL_SetAudioStreamGain(s_stream, part * part);
}

void SetPaused(bool paused)
{
  if (!s_stream || paused == s_paused) return;
  s_paused = paused;
  if (paused) SDL_PauseAudioStreamDevice(s_stream);
  else SDL_ResumeAudioStreamDevice(s_stream);
}

Report Measure()
{
  const Report report = s_report;
  s_report = {1e9, 0, 0, 0};
  s_count = 0;
  return report;
}

void Hang()
{
  if (!s_stream) return;
  SDL_SetAudioStreamGetCallback(s_stream, [](void*, SDL_AudioStream*, int, int) { for (;;) SDL_Delay(1000); }, nullptr);
}

} // namespace pogue::audio
