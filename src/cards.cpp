#include "cards.h"

#include "core/memory_card.h"
#include "core/pad.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <future>

namespace pogue::cards {

namespace {

using Data = MemoryCardImage::DataArray;
constexpr int QUIET = 30; // frames without a write: the game is done, half a second after

struct Card
{
  bool used = false;
  std::string path, draft;
  Data seen, written; // as of the last look, and in the file
  int quiet = 0;
  std::future<bool> writing;
  Data being_written;
};

Card s_cards[2];
fs::path s_folder;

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
  card.writing = std::async(std::launch::async, [&card] { return WriteFile(card.path, card.being_written.data(), card.being_written.size()); });
}

} // namespace

bool Lock(const fs::path& folder)
{
  s_folder = folder;
  // Held until the program ends
  const int file = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  return file >= 0 && flock(file, LOCK_EX | LOCK_NB) == 0;
}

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
    if (card.writing.valid() && card.writing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) Finish(card);
    const Data& now = InConsole(slot)->GetData();
    if (now != card.seen)
    {
      card.seen = now;
      card.quiet = 0;
    }
    else if (card.quiet <= QUIET && ++card.quiet == QUIET && !card.writing.valid() && card.seen != card.written)
      Write(card, card.seen);
  }
}

bool Flush()
{
  bool good = true;
  for (int slot = 0; slot < 2; ++slot)
  {
    Card& card = s_cards[slot];
    if (!card.used) continue;
    Finish(card);
    card.seen = InConsole(slot)->GetData();
    if (card.seen == card.written) continue;
    Write(card, card.seen);
    good = Finish(card) && good;
  }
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

} // namespace pogue::cards
