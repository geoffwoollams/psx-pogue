#include "discs.h"

#include "common/cd_image.h"
#include "common/iso_reader.h"
#include "common/log.h"
#include "core/libcrypt_game_codes.h"
#include "libchdr/chd.h"

#include <xxhash.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <vector>

extern "C" const char psx_pogue_names[], psx_pogue_names_end[];

namespace pogue {

namespace {

constexpr int MOST_SECONDS = 20;  // for one image
constexpr size_t MOST_FILES = 20000;
constexpr size_t MOST_DISCS = 32; // in a playlist

const Problem NOT_PLAYSTATION{"not-playstation", "it is not a PlayStation disc"};
const Problem PS2{"ps2-disc", "it is a PlayStation 2 disc"};
const Problem DAMAGED{"damaged", "the disc image is damaged or incomplete"};
const Problem SHORT_SECTORS{"unsupported-image", "the disc image has no complete sectors, which PlayStation games need: "
                                                 "make it again as .cue and .bin, or .chd"};

// ---- what is on a disc

// SYSTEM.CNF's lines: NAME = VALUE
std::string Line(const std::vector<uint8_t>& text, std::string_view name)
{
  std::string line;
  const auto value = [&]() -> std::string {
    const size_t equals = line.find('=');
    if (equals == line.npos) return {};
    std::string key = Lower(line.substr(0, equals)), rest = line.substr(equals + 1);
    const auto trim = [](std::string& s) {
      s.erase(0, s.find_first_not_of(" \t"));
      s.erase(s.find_last_not_of(" \t") + 1);
    };
    trim(key), trim(rest);
    return key == name ? rest : std::string();
  };
  for (const uint8_t c : text)
  {
    if (c == '\r' || c == '\n' || c == 0)
    {
      if (std::string found = value(); !found.empty()) return found;
      line.clear();
    }
    else line += char(c);
  }
  return value();
}

// cdrom:\DIR\SLES_005.30;1 -> SLES-00530, or nothing
std::string SerialOf(const std::string& boot)
{
  std::string file = boot.substr(0, boot.find(';'));
  file = file.substr(file.find_last_of("\\/:") + 1);
  std::string letters, digits;
  for (const char c : file)
  {
    if (std::isalpha(uint8_t(c)) && digits.empty()) letters += char(std::toupper(uint8_t(c)));
    else if (std::isdigit(uint8_t(c)) && letters.size() == 4) digits += c;
    else if (c != '_' && c != '-' && c != '.') return {};
  }
  return letters.size() == 4 && digits.size() == 5 ? letters + "-" + digits : std::string();
}

using ReadSector = std::function<bool(uint32_t sector, uint8_t* data)>;

// A DVD, or a disc copied without its sectors' headers: enough of ISO 9660 to tell a PlayStation 2 game from others.
// Nothing if it isn't one, else what is wrong with it
const Problem* PlainProblem(const ReadSector& read)
{
  uint8_t sector[2048];
  const auto number = [](const uint8_t* at) { return uint32_t(at[0]) | at[1] << 8 | at[2] << 16 | uint32_t(at[3]) << 24; };
  if (!read(16, sector) || std::memcmp(sector + 1, "CD001", 5)) return nullptr;
  std::vector<uint8_t> system;
  const uint32_t start = number(sector + 156 + 2), count = std::min<uint32_t>(number(sector + 156 + 10) / 2048 + 1, 64);
  for (uint32_t part = 0; part < count && system.empty(); ++part)
  {
    if (!read(start + part, sector)) break;
    for (uint32_t at = 0; at + 34 < 2048 && sector[at];)
    {
      const uint32_t length = sector[at], name = sector[at + 32];
      if (length < 34 || at + length > 2048 || 33 + name > length) break;
      if (name >= 10 && !std::memcmp(sector + at + 33, "SYSTEM.CNF", 10))
      {
        const uint32_t size = std::min<uint32_t>(number(sector + at + 10), 2048);
        if (read(number(sector + at + 2), sector)) system.assign(sector, sector + size);
        break;
      }
      at += length;
    }
  }
  return !Line(system, "boot2").empty() ? &PS2 : !Line(system, "boot").empty() ? &SHORT_SECTORS : &NOT_PLAYSTATION;
}

const Problem* PlainFileProblem(const fs::path& path)
{
  const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (file < 0) return nullptr;
  const Problem* problem = PlainProblem([&](uint32_t sector, uint8_t* data) { return pread(file, data, 2048, off_t(sector) * 2048) == 2048; });
  close(file);
  return problem;
}

// A .chd made from a DVD has no tracks, so it can't be opened as a CD
const Problem* DvdChdProblem(const fs::path& path)
{
  chd_file* chd = nullptr;
  if (chd_open(path.c_str(), CHD_OPEN_READ, nullptr, &chd) != CHDERR_NONE) return nullptr;
  const chd_header* header = chd_get_header(chd);
  const uint32_t each = header->hunkbytes / 2048;
  const Problem* problem = nullptr;
  if (header->unitbytes == 2048 && each && header->hunkbytes % 2048 == 0 && header->hunkbytes <= 1u << 24)
  {
    std::vector<uint8_t> hunk(header->hunkbytes);
    problem = PlainProblem([&](uint32_t sector, uint8_t* data) {
      if (sector / each >= header->totalhunks || chd_read(chd, sector / each, hunk.data()) != CHDERR_NONE) return false;
      std::memcpy(data, &hunk[sector % each * 2048], 2048);
      return true;
    });
  }
  chd_close(chd);
  return problem;
}

struct Contents
{
  std::string boot, id, region, problem;
  bool protection_missing = false;
};

Contents ReadContents(const fs::path& path)
{
  Contents contents;
  const auto bad = [&](const Problem& problem) {
    contents.problem = problem.code;
    return contents;
  };
  const std::string extension = Lower(path.extension().string());
  if (extension == ".iso" || extension == ".bin" || extension == ".img")
  {
    if (const Problem* problem = PlainFileProblem(path)) return bad(*problem);
  }
  std::unique_ptr<CDImage> image = CDImage::Open(path.c_str(), CDImage::OpenFlags::None, nullptr);
  if (!image || !image->GetTrackCount())
  {
    const Problem* problem = extension == ".chd" ? DvdChdProblem(path) : nullptr;
    return bad(problem ? *problem : DAMAGED);
  }
  if (image->GetTrackMode(1) == CDImage::TrackMode::Audio) return bad(NOT_PLAYSTATION);
  // A .cue or .chd can hold sectors without their headers too
  const Problem* plain = PlainProblem([&](uint32_t sector, uint8_t* data) {
    uint8_t whole[CDImage::RAW_SECTOR_SIZE];
    if (sector >= image->GetTrackLength(1) || !image->Seek(1, sector) || image->Read(CDImage::ReadMode::RawSector, 1, whole) != 1) return false;
    std::memcpy(data, whole, 2048);
    return true;
  });
  if (plain) return bad(*plain);
  ISOReader iso;
  if (!iso.Open(image.get(), 1)) return bad(NOT_PLAYSTATION);

  std::vector<uint8_t> system, program;
  if (iso.ReadFile("SYSTEM.CNF", &system))
  {
    if (!Line(system, "boot2").empty()) return bad(PS2);
    contents.boot = Line(system, "boot");
  }
  if (contents.boot.empty())
  {
    // Without a BOOT line the console starts PSX.EXE
    // This name is on every one of its discs, and on the second console's: then the files should have been there
    if (!iso.ReadFile("PSX.EXE", &program))
      return bad(!std::memcmp(iso.GetPVD().system_identifier, "PLAYSTATION ", 12) ? DAMAGED : NOT_PLAYSTATION);
    if (program.size() < 8 || std::memcmp(program.data(), "PS-X EXE", 8)) return bad(NOT_PLAYSTATION);
    contents.boot = "PSX.EXE";
  }
  const std::string serial = SerialOf(contents.boot);
  if (serial.empty())
  {
    XXH64_state_t* state = XXH64_createState();
    XXH64_reset(state, 0);
    XXH64_update(state, contents.boot.data(), contents.boot.size());
    XXH64_update(state, &iso.GetPVD(), sizeof iso.GetPVD());
    char id[24];
    std::snprintf(id, sizeof id, "DISC-%016llX", static_cast<unsigned long long>(XXH64_digest(state)));
    XXH64_freeState(state);
    contents.id = id;
  }

  // The licence text on every disc says whose console it is for; the core goes by it too
  uint8_t sector[CDImage::DATA_SECTOR_SIZE + 1] = {};
  if (image->Seek(1, 4) && image->Read(CDImage::ReadMode::DataOnly, 1, sector) == 1)
  {
    std::string licence;
    for (const uint8_t c : std::string_view(reinterpret_cast<char*>(sector), 128))
      if (std::isalpha(c)) licence += char(c);
    if (licence.find("EntertainmentAmerica") != licence.npos) contents.region = "America";
    else if (licence.find("EntertainmentEurope") != licence.npos) contents.region = "Europe";
    else if (licence.find("EntertainmentInc") != licence.npos) contents.region = "Japan";
  }
  if (contents.region.empty() && !serial.empty())
    contents.region = serial[2] == 'U' ? "America" : serial[2] == 'E' ? "Europe" : "Japan";
  contents.protection_missing =
    !serial.empty() && LibcryptGameList::IsLibcryptGameCode(serial) && !image->HasNonStandardSubchannel();
  return contents;
}

// In a process of its own, as these files can be anything: one that breaks the reading takes only that down
Contents ReadSafely(const fs::path& path)
{
  Contents contents;
  contents.problem = DAMAGED.code;
  int ends[2];
  if (pipe2(ends, O_CLOEXEC)) return contents;
  std::fflush(nullptr);
  const pid_t child = fork();
  if (!child)
  {
    close(ends[0]);
    const rlimit memory{rlim_t(4) << 30, rlim_t(4) << 30}, none{0, 0};
    setrlimit(RLIMIT_AS, &memory);
    setrlimit(RLIMIT_CORE, &none);
    const int nowhere = open("/dev/null", O_WRONLY);
    dup2(nowhere, STDERR_FILENO), dup2(nowhere, STDOUT_FILENO);
    alarm(MOST_SECONDS);
    try
    {
      const Contents read = ReadContents(path);
      std::string all;
      for (const std::string& part : {read.problem, read.boot, read.id, read.region})
      {
        all += part.substr(0, 1000);
        all += '\0';
      }
      all += read.protection_missing ? '1' : '0';
      [[maybe_unused]] const ssize_t wrote = write(ends[1], all.data(), all.size());
    }
    catch (...)
    {
    }
    _exit(0);
  }
  close(ends[1]);
  std::string all;
  if (child > 0)
  {
    // The child's own alarm ends it; this is for one stuck in the kernel, on a share that is gone
    char part[4096];
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(MOST_SECONDS + 2);
    while (true)
    {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
      pollfd ready{ends[0], POLLIN, 0};
      const int any = left > 0 ? poll(&ready, 1, int(left)) : 0;
      if (any < 0 && errno == EINTR) continue;
      if (any <= 0)
      {
        kill(child, SIGKILL);
        break;
      }
      const ssize_t got = read(ends[0], part, sizeof part);
      if (got <= 0) break;
      all.append(part, size_t(got));
      if (all.size() <= 1 << 16) continue;
      // It isn't what is written above
      all.clear();
      kill(child, SIGKILL);
      break;
    }
    if (all.empty() && waitpid(child, nullptr, WNOHANG) == 0) kill(child, SIGKILL);
    while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
  }
  close(ends[0]);
  std::vector<std::string> parts(1);
  for (const char c : all)
  {
    if (c) parts.back() += c;
    else parts.emplace_back();
  }
  if (parts.size() == 5 && parts[4].size() == 1)
  {
    contents = {parts[1], parts[2], parts[3], parts[0]};
    contents.protection_missing = parts[4] == "1";
  }
  else Log("error the look at %s came to nothing", path.c_str());
  return contents;
}

// ---- names

struct Known
{
  int number = 0, count = 1;
  std::string first, name;
};

std::optional<Known> LookUp(const std::string& serial)
{
  const std::string_view all(psx_pogue_names, size_t(psx_pogue_names_end - psx_pogue_names));
  const std::string start = serial + "\t";
  size_t at = all.compare(0, start.size(), start) == 0 ? 0 : all.find("\n" + start);
  if (serial.empty() || at == all.npos) return {};
  if (at) ++at;
  const std::string line(all.substr(at, all.find('\n', at) - at));
  std::vector<std::string> parts(1);
  for (const char c : line)
  {
    if (c == '\t') parts.emplace_back();
    else parts.back() += c;
  }
  if (parts.size() != 5) return {};
  return Known{std::atoi(parts[1].c_str()), std::atoi(parts[2].c_str()), parts[3], parts[4]};
}

// "Name (Europe) (Disc 2) (NOD)" -> "Name (Europe)" and 2
std::pair<std::string, int> SplitName(const std::string& file)
{
  const std::string lower = Lower(file);
  for (const char* word : {"disc", "disk", "cd"})
  {
    const size_t size = std::strlen(word);
    for (size_t at = lower.find(word); at != lower.npos; at = lower.find(word, at + 1))
    {
      size_t digit = at + size;
      while (digit < lower.size() && (lower[digit] == ' ' || lower[digit] == '_' || lower[digit] == '-')) ++digit;
      const size_t after = digit + 1;
      if (at == 0 || std::isalnum(uint8_t(lower[at - 1])) || digit >= lower.size() || lower[digit] < '1' || lower[digit] > '9' ||
          (after < lower.size() && std::isalnum(uint8_t(lower[after]))))
        continue;
      std::string base = file.substr(0, at);
      base.erase(base.find_last_not_of(" -_([,") + 1);
      return {base, lower[digit] - '0'};
    }
  }
  return {file, 0};
}

// A file's name without what Redump and others add to it
std::string Tidy(const std::string& file)
{
  std::string name;
  int depth = 0;
  for (const char c : SplitName(file).first)
  {
    if (c == '(' || c == '[') ++depth;
    if (!depth) name += c == '_' ? ' ' : c;
    if ((c == ')' || c == ']') && depth) --depth;
  }
  while (name.find("  ") != name.npos) name.erase(name.find("  "), 1);
  name.erase(0, name.find_first_not_of(' '));
  name.erase(name.find_last_not_of(' ') + 1);
  return name.empty() ? file : name;
}

Disc Describe(const fs::path& path, const Contents& contents)
{
  Disc disc;
  disc.path = path;
  disc.serial = SerialOf(contents.boot);
  disc.id = disc.serial.empty() ? contents.id : disc.serial;
  disc.region = contents.region;
  disc.protection_missing = contents.protection_missing;
  const std::string file = path.stem().string();
  const int number = SplitName(file).second;
  if (const std::optional<Known> known = LookUp(disc.serial))
  {
    disc.name = known->name;
    disc.count = known->count;
    disc.set = known->first;
    disc.number = known->number ? known->number : known->count > 1 ? number : 0;
  }
  else
  {
    disc.name = Tidy(file);
    disc.set = disc.id;
    disc.number = number;
    disc.count = std::max(number, 1);
  }
  return disc;
}

// ---- finding the images

bool IsFile(const fs::path& path)
{
  std::error_code error;
  return fs::is_regular_file(path, error);
}

// The files a cue sheet names: they are its tracks, not games of their own
std::set<fs::path> TracksOf(const fs::path& cue)
{
  std::set<fs::path> tracks;
  const auto text = ReadFile(cue, 1 << 20);
  if (!text) return tracks;
  const std::string all(text->begin(), text->end());
  for (size_t at = 0; at < all.size();)
  {
    const size_t end = std::min(all.find_first_of("\r\n", at), all.size());
    std::string line = all.substr(at, end - at);
    at = end + 1;
    line.erase(0, line.find_first_not_of(" \t"));
    if (Lower(line.substr(0, 4)) != "file") continue;
    const size_t open = line.find('"'), close = line.rfind('"');
    if (open == line.npos || close <= open) continue;
    tracks.insert(Lower(fs::path(line.substr(open + 1, close - open - 1)).filename().string()));
  }
  return tracks;
}

std::vector<fs::path> ReadPlaylist(const fs::path& path)
{
  std::vector<fs::path> discs;
  const auto text = ReadFile(path, 1 << 16);
  if (!text) return discs;
  std::string all(text->begin(), text->end());
  if (all.compare(0, 3, "\xEF\xBB\xBF") == 0) all.erase(0, 3);
  for (size_t at = 0; at < all.size();)
  {
    const size_t end = std::min(all.find_first_of("\r\n", at), all.size());
    std::string line = all.substr(at, end - at);
    at = end + 1;
    line.erase(0, line.find_first_not_of(" \t"));
    line.erase(line.find_last_not_of(" \t") + 1);
    if (line.empty() || line[0] == '#') continue;
    if (discs.size() < MOST_DISCS) discs.push_back((path.parent_path() / line).lexically_normal());
  }
  return discs;
}

struct Search
{
  std::vector<Disc> discs;
  std::vector<std::vector<Disc>> playlists;
  std::set<fs::path> seen;
  Problem problem;
  size_t files = 0;

  // The most telling problem is the one to report: a disc that is something else before a damaged file
  void Report(const std::string& code)
  {
    const Problem* all[] = {&PS2, &SHORT_SECTORS, &DAMAGED, &NOT_PLAYSTATION};
    for (const Problem* p : all)
    {
      if (problem.code == p->code) return;
      if (code == p->code)
      {
        problem = *p;
        return;
      }
    }
  }

  std::optional<Disc> Read(const fs::path& path)
  {
    if (!IsFile(path))
    {
      Report(DAMAGED.code);
      return {};
    }
    const Contents contents = ReadSafely(path);
    if (!contents.problem.empty())
    {
      Report(contents.problem);
      return {};
    }
    return Describe(path, contents);
  }

  void Add(const fs::path& path)
  {
    const std::string extension = Lower(path.extension().string());
    std::error_code error;
    if (!seen.insert(fs::weakly_canonical(path, error)).second) return;
    if (extension == ".m3u")
    {
      std::vector<Disc> set;
      for (const fs::path& entry : ReadPlaylist(path))
      {
        if (Lower(entry.extension().string()) == ".m3u") continue;
        seen.insert(fs::weakly_canonical(entry, error));
        if (auto disc = Read(entry)) set.push_back(std::move(*disc));
      }
      if (!set.empty()) playlists.push_back(std::move(set));
      else Report(DAMAGED.code);
    }
    else if (auto disc = Read(path)) discs.push_back(std::move(*disc));
  }

  // `like` is for finding the rest of a set: only files whose name starts like that
  void Folder(const fs::path& folder, int depth, const std::string& like = {})
  {
    std::vector<fs::path> files_here, folders;
    std::error_code error;
    fs::directory_iterator entries(folder, fs::directory_options::skip_permission_denied, error);
    for (; !error && entries != fs::directory_iterator(); entries.increment(error))
    {
      std::error_code no;
      if (++files > MOST_FILES) break;
      // A path that isn't UTF-8 couldn't be given as JSON
      if (!ValidUtf8(entries->path().string())) continue;
      if (entries->is_directory(no))
      {
        // A link can lead anywhere, such as a Wine prefix's z: to the whole disk
        if (!entries->is_symlink(no)) folders.push_back(entries->path());
      }
      else if (entries->is_regular_file(no)) files_here.push_back(entries->path());
    }
    std::sort(files_here.begin(), files_here.end());
    std::sort(folders.begin(), folders.end());
    std::set<fs::path> tracks;
    const auto starts_alike = [&](const fs::path& path) {
      return like.empty() || SplitName(path.stem().string()).first == like;
    };
    // Playlists first, then what describes a whole disc, then plain images nothing else names
    for (const std::vector<std::string>& kinds : {std::vector<std::string>{".m3u"}, {".cue", ".chd", ".pbp", ".mds", ".ecm"}, {".bin", ".img", ".iso"}})
    {
      for (const fs::path& file : files_here)
      {
        const std::string extension = Lower(file.extension().string());
        if (std::find(kinds.begin(), kinds.end(), extension) == kinds.end()) continue;
        if (extension == ".cue") tracks.merge(TracksOf(file));
        if (extension == ".m3u" && !like.empty()) continue;
        if (tracks.count(Lower(file.filename().string())) || !starts_alike(file)) continue;
        // Under a megabyte there is no disc
        if (kinds[0] == ".bin" && fs::file_size(file, error) < (1 << 20)) continue;
        Add(file);
      }
    }
    if (depth > 0)
      for (const fs::path& next : folders)
        if (like.empty() || SplitName(next.filename().string()).first == like) Folder(next, depth - 1, like);
  }
};

// The discs of a set are one game, wherever they are
std::vector<Game> Group(std::vector<Disc>& discs)
{
  std::vector<Game> games;
  for (Disc& disc : discs)
  {
    const auto base = [](const Disc& d) { return SplitName(d.path.stem().string()).first; };
    auto same = std::find_if(games.begin(), games.end(), [&](const Game& game) {
      const Disc& first = game.discs[0];
      const bool set = disc.number && first.number &&
                       (disc.set == first.set || (disc.region == first.region && base(disc) == base(first)));
      return set && std::none_of(game.discs.begin(), game.discs.end(), [&](const Disc& d) { return d.number == disc.number; });
    });
    if (same == games.end()) games.push_back({{std::move(disc)}});
    else same->discs.push_back(std::move(disc));
  }
  for (Game& game : games)
  {
    std::stable_sort(game.discs.begin(), game.discs.end(), [](const Disc& a, const Disc& b) { return a.number < b.number; });
    int count = int(game.discs.size());
    for (const Disc& disc : game.discs) count = std::max(count, disc.count);
    for (Disc& disc : game.discs) disc.count = count;
  }
  return games;
}

} // namespace

std::vector<Game> FindGames(const fs::path& given, Problem* problem)
{
  std::error_code error;
  const fs::path path = fs::absolute(given, error).lexically_normal();
  if (!fs::exists(path, error))
  {
    *problem = {"missing", "there is nothing at " + path.string()};
    return {};
  }
  Search search;
  if (fs::is_directory(path, error)) search.Folder(path, 12);
  else if (!IsFile(path) || !ValidUtf8(path.string()))
  {
    *problem = NOT_PLAYSTATION;
    return {};
  }
  else
  {
    static const char* const kinds[] = {".cue", ".bin", ".img", ".iso", ".chd", ".pbp", ".mds", ".ecm", ".m3u"};
    const std::string extension = Lower(path.extension().string());
    if (std::none_of(std::begin(kinds), std::end(kinds), [&](const char* kind) { return extension == kind; }))
    {
      *problem = {"unsupported-image", "it is not a disc image: .cue, .bin, .chd, .pbp, .m3u, .img, .iso, .mds or .ecm"};
      return {};
    }
    search.Add(path);
  }

  // A disc on its own can have the others beside it, or in folders beside its own
  if (search.discs.size() == 1 && search.playlists.empty() && search.discs[0].number)
  {
    const Disc disc = search.discs[0];
    const std::string like = SplitName(disc.path.stem().string()).first;
    const fs::path folder = disc.path.parent_path();
    if (SplitName(disc.path.stem().string()).second)
    {
      Search others;
      others.seen = search.seen;
      others.Folder(folder, 0, like);
      if (SplitName(folder.filename().string()).second) others.Folder(folder.parent_path(), 1, like);
      for (Disc& other : others.discs)
        if (other.number && other.number != disc.number) search.discs.push_back(std::move(other));
    }
  }
  std::vector<Game> games = Group(search.discs);
  for (std::vector<Disc>& set : search.playlists)
  {
    int number = 0;
    for (Disc& disc : set) disc.number = ++number, disc.count = std::max(disc.count, int(set.size()));
    games.push_back({std::move(set)});
  }
  if (games.empty()) *problem = search.problem.code.empty() ? NOT_PLAYSTATION : search.problem;
  return games;
}

uint64_t Fingerprint(const fs::path& path, int part)
{
  std::unique_ptr<CDImage> image = CDImage::Open(path.c_str(), CDImage::OpenFlags::None, nullptr);
  if (!image || !image->GetTrackCount() || (part && !image->SwitchSubImage(uint32_t(part), nullptr))) return 0;
  std::vector<uint32_t> places;
  for (uint32_t track = 1; track <= image->GetTrackCount(); ++track)
    places.push_back(uint32_t(image->GetTrackStartMSFPosition(uint8_t(track)).ToLBA())), places.push_back(uint32_t(image->GetTrackLength(uint8_t(track))));
  uint64_t sum = XXH64(places.data(), places.size() * sizeof places[0], 0);
  // The licence, the list of files and what follows it, and a few from all over
  std::vector<uint32_t> sectors;
  const uint32_t length = image->GetTrackLength(1);
  for (uint32_t i = 4; i < 48; ++i) sectors.push_back(i);
  for (uint32_t i = 1; i < 12; ++i) sectors.push_back(uint32_t(uint64_t(length) * i / 12));
  for (const uint32_t sector : sectors)
  {
    uint8_t data[CDImage::DATA_SECTOR_SIZE] = {};
    if (sector < length && image->Seek(1, sector) && image->Read(CDImage::ReadMode::DataOnly, 1, data) == 1) sum = XXH64(data, sizeof data, sum);
  }
  return sum ? sum : 1;
}

int PrintGames(const std::string& path)
{
  Problem problem;
  const std::vector<Game> games = FindGames(path, &problem);
  if (games.empty()) return Fail(problem.code.c_str(), problem.message);
  Json json;
  json.Open('[');
  for (const Game& game : games)
  {
    const Disc& first = game.discs[0];
    json.Open('{');
    json.Key("path").Text(first.path.string());
    json.Key("name").Text(first.name);
    json.Key("id").Text(first.set);
    json.Key("serial").Text(first.serial);
    json.Key("region").Text(first.region);
    json.Key("discs").Open('[');
    for (const Disc& disc : game.discs) json.Text(disc.path.string());
    json.Close(']');
    json.Key("disc_count").Number(first.count);
    bool missing = false;
    for (const Disc& disc : game.discs) missing |= disc.protection_missing;
    json.Key("needs_sbi").Bool(missing);
    json.Close('}');
  }
  json.Close(']').Print();
  return 0;
}

} // namespace pogue
