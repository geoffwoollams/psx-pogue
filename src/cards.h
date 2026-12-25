// The memory cards: in the core while a game runs, and in files that are always a whole card.
#pragma once

#include "common.h"

namespace pogue::cards {

// The folder they are in, for this program alone: false if another one has it
bool Lock(const fs::path& folder);
// With the game loaded: puts the files' contents into the console
bool Open(bool second);
// Once a frame: writes a card once the game has stopped writing to it
void Update();
// Now, and waits for it. False if a card couldn't be written
bool Flush();
// A state has the cards as they were then. The cards stay as they are now: a state must not take a save away
void Restore();
// All that is safe in a signal handler
void WriteInCrash();

// What keeps the folder this program's
int LockFile();

// For tests: a byte of the first card is another, as when a game saves; and a disk that no longer answers, or not for some seconds
void Change();
void Hang(int seconds);

} // namespace pogue::cards
