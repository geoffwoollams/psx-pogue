// Running a game: from launch's arguments until it is closed.
#pragma once

#include "common.h"

namespace pogue {

struct Launch
{
  std::string path, title, bios;
  std::vector<std::string> discs;
  bool windowed = false;
};

// Returns the exit status
int Play(const Launch& launch);

} // namespace pogue
