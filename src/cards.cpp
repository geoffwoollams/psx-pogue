#include "cards.h"

#include "core/memory_card.h"
#include "core/pad.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <future>
#include <limits>

namespace pogue::cards {

namespace {

using Data = MemoryCardImage::DataArray;
constexpr int QUIET = 30; // frames without a write: the game is done, half a second after
constexpr int AGAIN = 600; // frames until a card that couldn't be written is tried again

struct Card
{
  bool used = false;
  std::string path, draft;
  Data seen, written; // as of the last look, and in the file
  int quiet = 0, wait = 0;
  bool changed = false; // since the last write began, or that one failed
  std::future<bool> writing;
  Data being_written;
};

Card s_cards[2];
fs::path s_folder;
int s_lock = -1;
bool s_flushing;
std::atomic<time_t> s_hang; // until then

MemoryCard* InConsole(int slot) { return g_pad.GetMemoryCard(uint32_t(slot)); }

bool Finish(Card& card)
{
  if (!card.writing.valid()) return true;
  if (card.writing.get())
  {
    card.written = card.being_written;
    return true;
  }
  Log("error the memory card %s can't be written", card.path.c_str());
  return false;
}

// On a thread of its own, as a disk can take longer than a frame
void Write(Card& card, const Data& data)
{
  Finish(card);
  card.being_written = data;
  card.writing = std::async(std::launch::async, [&card] {
    while (time(nullptr) < s_hang) usleep(100'000);
    return WriteFile(card.path, card.being_written.data(), card.being_written.size());
  });
}

} // namespace

bool Lock(const fs::path& folder)
{
  s_folder = folder;
  // Held until the program ends
  s_lock = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  return s_lock >= 0 && flock(s_lock, LOCK_EX | LOCK_NB) == 0;
}

int LockFile() { return s_lock; }

bool Open(bool second)
{
  for (int slot = 0; slot < 1 + second; ++slot)
  {
    Card& card = s_cards[slot];
    MemoryCard* console = InConsole(slot);
    if (!console) return false;
    card.path = (s_folder / ("card" + std::to_string(slot + 1) + ".mcd")).string();
    card.draft = card.path + ".crash";
    std::error_code error;
    if (fs::exists(card.path, error))
    {
      const auto data = ReadFile(card.path, card.seen.size());
      if (data && data->size() == card.seen.size()) std::copy(data->begin(), data->end(), console->GetData().begin());
      else
      {
        // Not a card: keep it, and start with a new one
        Log("error %s isn't a memory card", card.path.c_str());
        fs::rename(card.path, card.path + ".damaged", error);
        if (error) return false;
      }
    }
    card.seen = card.written = console->GetData();
    card.used = true;
  }
  return true;
}

void Update()
{
  for (int slot = 0; slot < 2; ++slot)
  {
    Card& card = s_cards[slot];
    if (!card.used) continue;
    if (card.writing.valid() && card.writing.wait_for(std::chrono::seconds(0)) == std::future_status::ready && !Finish(card))
      card.changed = true, card.wait = AGAIN;
    const Data& now = InConsole(slot)->GetData();
    if (now != card.seen)
    {
      card.seen = now;
      card.quiet = 0;
      card.changed = true;
      card.wait = 0;
    }
    else if (card.quiet < QUIET) ++card.quiet;
    if (card.wait > 0) --card.wait;
    // A game can save again while a slow disk still has the last one
    if (!card.changed || card.quiet < QUIET || card.wait || card.writing.valid()) continue;
    card.changed = false;
    if (card.seen != card.written) Write(card, card.seen);
  }
}

bool Flush()
{
  bool good = true;
  s_flushing = true;
  for (int slot = 0; slot < 2; ++slot)
  {
    Card& card = s_cards[slot];
    if (!card.used) continue;
    Finish(card);
    card.seen = InConsole(slot)->GetData();
    if (card.seen == card.written) continue;
    Write(card, card.seen);
    if (Finish(card)) continue;
    good = false;
    card.changed = true, card.wait = AGAIN;
  }
  s_flushing = false;
  return good;
}

void Restore()
{
  for (int slot = 0; slot < 2; ++slot)
  {
    Card& card = s_cards[slot];
    MemoryCard* console = InConsole(slot);
    if (!card.used || !console || console->GetData() == card.seen) continue;
    // To the game it is another card: it reads it anew
    console->GetData() = card.seen;
    console->Reset();
  }
}

void WriteInCrash()
{
  for (int slot = 0; slot < 2; ++slot)
  {
    Card& card = s_cards[slot];
    MemoryCard* console = card.used ? InConsole(slot) : nullptr;
    if (!console) continue;
    const Data& data = console->GetData();
    // Nothing new, or no card any more
    if (!std::memcmp(data.data(), card.written.data(), data.size()) || data[0] != 'M' || data[1] != 'C') continue;
    // In the middle of the game's saving: the file stays as it was before, which is whole
    if ((card.quiet < QUIET && !s_flushing) || std::memcmp(data.data(), card.seen.data(), data.size())) continue;
    const int file = open(card.draft.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0) continue;
    size_t at = 0;
    while (at < data.size())
    {
      const ssize_t wrote = write(file, data.data() + at, data.size() - at);
      if (wrote <= 0) break;
      at += size_t(wrote);
    }
    if (at == data.size() && fsync(file) == 0) std::rename(card.draft.c_str(), card.path.c_str());
    close(file);
  }
}

void Change()
{
  InConsole(0)->GetData()[MemoryCardImage::DATA_SIZE - 1] ^= 0xFF;
}

void Hang(int seconds) { s_hang = seconds ? time(nullptr) + seconds : std::numeric_limits<time_t>::max(); }

} // namespace pogue::cards
