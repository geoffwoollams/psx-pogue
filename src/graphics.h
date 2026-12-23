// Which graphics card draws, where the computer has several.
#pragma once

#include "common.h"

namespace pogue::graphics {

// Tells the graphics drivers which card to use, before the first of them is loaded; with one card it does nothing. If
// that card fails until Works(), the program starts itself again with the next one.
void Choose();
// Starts again with another card, and doesn't return if there is one left to try. Can be called in a crash.
void TryAnother(const char* why);
// There is a window and it can be drawn in; a driver that takes too long isn't waited for until then
void Opened();
// Or the program ends as it should
void Works();
// Whether this is such another try
bool AnotherTry();

} // namespace pogue::graphics
