// psx-pogue: SwanStation's PlayStation core in a window of its own, for Pogue to run games with.
#include "common.h"
#include "discs.h"
#include "game.h"
#include "graphics.h"
#include "input.h"
#include "settings.h"
#include "twin.h"

#include "pogue_update.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pogue {

static constexpr char USAGE[] =
  "psx-pogue runs PlayStation games.\n"
  "\n"
  "  psx-pogue info PATH                the games at PATH, as JSON\n"
  "  psx-pogue settings                 what --set takes, as JSON\n"
  "  psx-pogue controllers              the controllers plugged in, as JSON\n"
  "  psx-pogue launch PATH [OPTION...]  runs a game until it is closed\n"
  "      --title NAME         the window's title\n"
  "      --disc PATH          a disc of the game's set, in order; once for each\n"
  "      --player DEVICE=N    gives a controller's id, or keyboard, to player N; the rest are player 1's\n"
  "      --only-players       the rest are nobody's: this copy ignores them, the keyboard and mouse included\n"
  "      --windowed           starts in a window rather than full screen\n"
  "      --set NAME=VALUE     a setting\n"
  "      --bios PATH          the BIOS of a console you own, in place of the free one built in\n"
  "  psx-pogue version\n"
  "  psx-pogue update                   gets the newest release and puts it in this one's place\n";

static int s_log = STDERR_FILENO;
static std::string s_ahead;

int LogFile() { return s_log; }

void Log(const char* format, ...)
{
  char line[2048];
  va_list args;
  va_start(args, format);
  const int ahead = int(s_ahead.copy(line, 64));
  int size = std::vsnprintf(line + ahead, sizeof line - 1 - size_t(ahead), format, args);
  va_end(args);
  if (size >= 0) size += ahead;
  if (size < 0) return;
  size = std::min<int>(size, sizeof line - 2);
  if (!size || line[size - 1] != '\n') line[size++] = '\n';
  [[maybe_unused]] const ssize_t wrote = write(s_log, line, size);
}

void LogTo(int file, const char* ahead)
{
  s_log = file;
  s_ahead = ahead;
}

void StartLog(bool add)
{
  std::error_code error;
  const fs::path path = DataFolder() / "log.txt";
  if (!add) fs::rename(path, DataFolder() / "log.old.txt", error);
  const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_APPEND | (add ? 0 : O_TRUNC), 0644);
  if (file >= 0) s_log = file;
}

int Fail(const char* code, const std::string& message)
{
  std::fprintf(stderr, "psx-pogue: %s\n", message.c_str());
  if (s_log != STDERR_FILENO) Log("error %s: %s", code, message.c_str());
  Json().Open('{').Key("error").Open('{').Key("code").Text(code).Key("message").Text(message).Close('}').Close('}').Print();
  return 1;
}

fs::path DataFolder()
{
  if (const char* folder = std::getenv("PSX_POGUE_DATA"); folder && *folder) return fs::absolute(folder);
  if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data == '/') return fs::path(data) / "pogue/runnerdata/psx-pogue";
  const char* home = std::getenv("HOME");
  return fs::path(home ? home : "/") / ".local/share/pogue/runnerdata/psx-pogue";
}

bool WriteFile(const fs::path& path, const void* data, size_t size)
{
  // a symbolic link stays one: what it leads to is replaced
  std::error_code error;
  const fs::path real = fs::weakly_canonical(path, error);
  const std::string target = (error ? path : real).string(), draft = target + ".new";
  const int file = open(draft.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (file < 0) return false;
  bool good = true;
  for (size_t at = 0; good && at < size;)
  {
    const ssize_t wrote = write(file, static_cast<const char*>(data) + at, size - at);
    if (wrote > 0) at += size_t(wrote);
    else if (wrote == 0 || errno != EINTR) good = false;
  }
  good = good && fsync(file) == 0;
  good = close(file) == 0 && good;
  good = good && std::rename(draft.c_str(), target.c_str()) == 0;
  if (!good)
  {
    unlink(draft.c_str());
    return false;
  }
  // the new name itself
  const int folder = open(fs::path(target).parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (folder >= 0) fsync(folder), close(folder);
  return true;
}

std::optional<std::vector<uint8_t>> ReadFile(const fs::path& path, size_t most)
{
  const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (file < 0) return {};
  std::vector<uint8_t> all;
  const off_t size = lseek(file, 0, SEEK_END);
  bool good = size >= 0 && size_t(size) <= most && lseek(file, 0, SEEK_SET) == 0;
  if (good) all.resize(size_t(size));
  for (size_t at = 0; good && at < all.size();)
  {
    const ssize_t got = read(file, all.data() + at, all.size() - at);
    if (got > 0) at += size_t(got);
    else good = got < 0 && errno == EINTR;
  }
  close(file);
  if (!good) return {};
  return all;
}

std::string Lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return text;
}

// The length of the character that starts here, or 0
static size_t Utf8Length(std::string_view s)
{
  const auto at = [&](size_t i) { return i < s.size() ? uint8_t(s[i]) : 0; };
  const auto more = [&](size_t i) { return (at(i) & 0xC0) == 0x80; };
  const uint8_t c = at(0);
  if (c < 0x80) return 1;
  if (c >= 0xC2 && c <= 0xDF) return more(1) ? 2 : 0;
  if (c >= 0xE0 && c <= 0xEF)
    return more(1) && more(2) && !(c == 0xE0 && at(1) < 0xA0) && !(c == 0xED && at(1) > 0x9F) ? 3 : 0;
  if (c >= 0xF0 && c <= 0xF4)
    return more(1) && more(2) && more(3) && !(c == 0xF0 && at(1) < 0x90) && !(c == 0xF4 && at(1) > 0x8F) ? 4 : 0;
  return 0;
}

bool ValidUtf8(std::string_view text)
{
  while (!text.empty())
  {
    const size_t size = Utf8Length(text);
    if (!size) return false;
    text.remove_prefix(size);
  }
  return true;
}

void Json::Next()
{
  if (after_key_)
  {
    after_key_ = false;
    return;
  }
  if (!first_) out_ += ',';
  if (depth_) out_ += '\n', out_.append(size_t(depth_) * 2, ' ');
  first_ = false;
}

Json& Json::Open(char bracket)
{
  Next();
  out_ += bracket;
  ++depth_;
  first_ = true;
  return *this;
}

Json& Json::Close(char bracket)
{
  --depth_;
  if (!first_) out_ += '\n', out_.append(size_t(depth_) * 2, ' ');
  out_ += bracket;
  first_ = false;
  return *this;
}

Json& Json::Key(std::string_view name)
{
  Text(name);
  out_ += ": ";
  after_key_ = true;
  return *this;
}

Json& Json::Text(std::string_view text)
{
  Next();
  out_ += '"';
  while (!text.empty())
  {
    const size_t size = Utf8Length(text);
    const uint8_t c = uint8_t(text[0]);
    if (!size) out_ += "\\ufffd";
    else if (c == '"' || c == '\\') out_ += '\\', out_ += char(c);
    else if (c < 0x20 || c == 0x7F)
    {
      char code[8];
      std::snprintf(code, sizeof code, "\\u%04x", c);
      out_ += code;
    }
    else out_ += text.substr(0, size);
    text.remove_prefix(size ? size : 1);
  }
  out_ += '"';
  return *this;
}

Json& Json::Number(long long number)
{
  Next();
  out_ += std::to_string(number);
  return *this;
}

Json& Json::Bool(bool value)
{
  Next();
  out_ += value ? "true" : "false";
  return *this;
}

void Json::Print()
{
  std::puts(out_.c_str());
  std::fflush(stdout);
}

static int Usage()
{
  std::fputs(USAGE, stderr);
  return 2;
}

static int Main(int argc, char** argv)
{
  if (argc < 2) return Usage();
  if (argc > 2 && !std::strcmp(argv[1], "twin")) return twin::Run(argc - 2, argv + 2);
  const std::string command = argv[1];
  Launch launch;
  std::vector<std::string> rest;
  std::string wrong;
  for (int i = 2; i < argc; ++i)
  {
    const std::string arg = argv[i];
    if (arg == "--windowed")
    {
      launch.windowed = true;
      continue;
    }
    if (arg == "--only-players")
    {
      OnlyPlayers();
      continue;
    }
    if (arg.compare(0, 2, "--") != 0)
    {
      rest.push_back(arg);
      continue;
    }
    if (++i == argc) return Usage();
    const std::string value = argv[i];
    if (arg == "--title") launch.title = value;
    else if (arg == "--disc") launch.discs.push_back(value);
    else if (arg == "--bios") launch.bios = value;
    else if (arg == "--player")
    {
      if (!AddPlayer(value)) return Fail("bad-player", "--player takes DEVICE=N, with N from 1 to 8, not " + value);
    }
    else if (arg == "--set")
    {
      if (wrong.empty()) wrong = Set(value);
    }
    else return Usage();
  }
  if (command == "version" && rest.empty())
  {
    std::puts(PSX_POGUE_VERSION);
    return 0;
  }
  if (command == "update" && argc == 2)
  {
    PogueUpdate update{};
    update.name = "psx-pogue";
    update.version = PSX_POGUE_VERSION;
    return pogue_update(&update);
  }
  if (command == "info" && rest.size() == 1) return PrintGames(rest[0]);
  if (command == "settings" && rest.empty()) return PrintSettings();
  if (command == "controllers" && rest.empty()) return PrintControllers();
  if (command == "launch" && rest.size() == 1)
  {
    if (!wrong.empty()) return Fail("bad-setting", wrong);
    launch.path = rest[0];
    const int status = Play(launch);
    graphics::Works();
    return status;
  }
  return Usage();
}

} // namespace pogue

int main(int argc, char** argv)
{
  std::signal(SIGPIPE, SIG_IGN);
  return pogue::Main(argc, argv);
}
