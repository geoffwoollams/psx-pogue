#include "cable.h"

#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <climits>

namespace pogue::cable {

namespace {

// Looking for the other one's slice again and again is quicker than sleeping, as long as it is really running. On a computer with
// too much to do it often isn't, and looking only takes the time it needs
constexpr int LEAST_SPINS = 100, MOST_SPINS = 4000;

Wire* s_wire;
int s_end;
bool (*s_go_on)(int waited);
uint32_t s_traffic;
int s_spins = MOST_SPINS;

static_assert(std::atomic<uint32_t>::is_always_lock_free && sizeof(std::atomic<uint32_t>) == 4);

void Pause()
{
#if defined(__x86_64__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  asm volatile("yield");
#endif
}

int Exchange(const SIOSignal* out, uint32_t count, SIOSignal* in, uint32_t ticks)
{
  End &mine = s_wire->ends[s_end], &other = s_wire->ends[1 - s_end];
  const uint32_t slice = mine.done.load(std::memory_order_relaxed);
  End::Slice& place = mine.slices[slice % End::KEPT];
  place.count = count;
  std::copy(out, out + count, place.signals);
  mine.time.store(mine.time.load(std::memory_order_relaxed) + ticks / TIME_UNIT);
  mine.done.store(slice + 1);
  if (mine.asleep.load()) Wake(mine.done);

  const auto ready = [&] { return int32_t(other.done.load() - (slice + 1)) >= 0; };
  for (int i = 0; i < s_spins && !ready(); ++i) Pause();
  s_spins = ready() ? std::min(s_spins + s_spins / 8, MOST_SPINS) : std::max(s_spins / 4, LEAST_SPINS);
  const auto start = std::chrono::steady_clock::now();
  while (!ready())
  {
    const auto waited = std::chrono::steady_clock::now() - start;
    if (s_wire->cut.load() || !s_go_on(int(std::chrono::duration_cast<std::chrono::milliseconds>(waited).count()))) return -1;
    other.asleep.store(1);
    const uint32_t seen = other.done.load();
    if (int32_t(seen - (slice + 1)) < 0) WaitWhile(other.done, seen, 2);
    other.asleep.store(0);
  }

  // The other program may be anything by now: what is in there is looked at once, and not believed
  const End::Slice& theirs = other.slices[slice % End::KEPT];
  const uint32_t got = std::min(__atomic_load_n(&theirs.count, __ATOMIC_RELAXED), uint32_t(SIO::MAX_SIGNALS));
  std::copy(theirs.signals, theirs.signals + got, in);
  for (uint32_t i = 0; i < got; ++i) in[i].at = std::min(in[i].at, 1u << 30);
  s_traffic += count + got;
  return int(got);
}

} // namespace

void WaitWhile(std::atomic<uint32_t>& word, uint32_t seen, int milliseconds)
{
  const timespec time{milliseconds / 1000, milliseconds % 1000 * 1'000'000L};
  syscall(SYS_futex, &word, FUTEX_WAIT, seen, &time, nullptr, 0);
}

void Wake(std::atomic<uint32_t>& word) { syscall(SYS_futex, &word, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0); }

void Clear(Wire* wire)
{
  for (End& end : wire->ends) end.done = 0, end.time = 0, end.asleep = 0;
  wire->cut = 0;
}

void Connect(Wire* wire, int end, bool (*go_on)(int waited))
{
  s_wire = wire;
  s_end = end;
  s_go_on = go_on;
  static_assert(QUIET_SLICE % TIME_UNIT == 0 && BUSY_SLICE % TIME_UNIT == 0);
  g_sio.Plug(Exchange, QUIET_SLICE, BUSY_SLICE);
}

void Disconnect()
{
  g_sio.Unplug();
  if (s_wire) s_wire->cut = 1, Wake(s_wire->ends[s_end].done);
  s_wire = nullptr;
}

uint32_t Traffic() { return s_traffic; }

bool Connected() { return s_wire && g_sio.IsPlugged(); }

} // namespace pogue::cable
