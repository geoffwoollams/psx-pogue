// What a disc image is: read from its contents, never from its name.
#pragma once

#include "common.h"

namespace pogue {

struct Disc
{
  fs::path path;
  std::string serial; // SLES-00530; empty for the few discs without one
  std::string id;     // the serial, or made from the disc
  std::string region; // America, Europe or Japan
  std::string name;
  int number = 0;        // in its set; 0 if it isn't known
  int count = 1;         // of the set
  std::string set;       // the id of the set's first disc
  bool protection_missing = false; // the image lacks what the game's copy protection looks for
};

struct Problem
{
  std::string code;
  std::string message;
};

struct Game
{
  std::vector<Disc> discs; // in order
};

// The games at a path: an image, a playlist, or a folder with any of them somewhere inside
std::vector<Game> FindGames(const fs::path& path, Problem* problem);
// The same for two images of the same disc, and for no others
uint64_t Fingerprint(const fs::path& path, int part);
int PrintGames(const std::string& path);

} // namespace pogue
