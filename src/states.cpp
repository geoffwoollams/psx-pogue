#include "states.h"

#include "cards.h"
#include "core.h"

#include <miniz.h>
#include <sys/stat.h>

#include <cstring>

namespace pogue::states {

namespace {

// Ahead of the core's own state, compressed
struct Header
{
  char mark[8] = {'P', 'S', 'X', 'P', 'O', 'G', 'U', 'E'};
  uint32_t version = 1;
  uint32_t size = 0;
};
constexpr size_t MOST = 256u << 20;

fs::path s_folder;
fs::path File(int slot) { return s_folder / ("slot" + std::to_string(slot + 1) + ".state"); }

} // namespace

void Open(const fs::path& folder) { s_folder = folder; }

bool Save(int slot)
{
  std::vector<uint8_t> state;
  if (!core::SaveState(&state)) return false;
  Header header;
  header.size = uint32_t(state.size());
  mz_ulong size = mz_compressBound(mz_ulong(state.size()));
  std::vector<uint8_t> file(sizeof header + size);
  if (mz_compress2(file.data() + sizeof header, &size, state.data(), mz_ulong(state.size()), MZ_BEST_SPEED) != MZ_OK) return false;
  std::memcpy(file.data(), &header, sizeof header);
  return WriteFile(File(slot), file.data(), sizeof header + size);
}

bool Load(int slot)
{
  const auto file = ReadFile(File(slot), MOST);
  Header header;
  const Header right;
  if (!file || file->size() < sizeof header) return false;
  std::memcpy(&header, file->data(), sizeof header);
  if (std::memcmp(header.mark, right.mark, sizeof header.mark) || header.version != right.version || header.size > MOST) return false;
  std::vector<uint8_t> state(header.size);
  mz_ulong size = header.size;
  if (mz_uncompress(state.data(), &size, file->data() + sizeof header, mz_ulong(file->size() - sizeof header)) != MZ_OK ||
      size != header.size)
    return false;
  // Should the core stop half way, the game goes on from where it was
  std::vector<uint8_t> now;
  if (!cards::Flush() || !core::SaveState(&now)) return false;
  const bool worked = core::LoadState(state);
  if (!worked) core::LoadState(now);
  cards::Restore();
  return worked;
}

int64_t Time(int slot)
{
  struct stat info;
  return stat(File(slot).c_str(), &info) == 0 ? int64_t(info.st_mtime) : 0;
}

} // namespace pogue::states
