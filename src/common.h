// What the parts of psx-pogue share: errors, files, and writing JSON.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pogue {

namespace fs = std::filesystem;

// Ends in English on stderr, and as {"error": {"code", "message"}} on stdout, where Pogue finds the code.
// Returns 1, the exit status.
int Fail(const char* code, const std::string& message);

// A line in log.txt
void Log(const char* format, ...) __attribute__((format(printf, 1, 2)));
// Lines go to log.txt in the data folder from now on, not to stderr; the last run's is kept as log.old.txt, or
// added to
void StartLog(bool add);
int LogFile();
// Lines go to this open file, each with this ahead of it
void LogTo(int file, const char* ahead);

// PSX_POGUE_DATA, or pogue/runnerdata/psx-pogue in the desktop's folder for data
fs::path DataFolder();

// The whole file or nothing: it is written beside the old one, and takes its place when it is on the disk
bool WriteFile(const fs::path& path, const void* data, size_t size);
std::optional<std::vector<uint8_t>> ReadFile(const fs::path& path, size_t most);

bool ValidUtf8(std::string_view text);
std::string Lower(std::string text);

class Json
{
public:
  Json& Open(char bracket);
  Json& Close(char bracket);
  Json& Key(std::string_view name);
  Json& Text(std::string_view text);
  Json& Number(long long number);
  Json& Bool(bool value);
  void Print();

private:
  void Next();
  std::string out_;
  int depth_ = 0;
  bool first_ = true, after_key_ = false;
};

} // namespace pogue
