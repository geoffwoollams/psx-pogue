// What a crash was, for log.txt. Called from the signal handler: nothing here may allocate
#pragma once

#include <signal.h>

namespace pogue::crashed {

void Ready(); // before the handler is put in: what lists the callers is loaded while there is still time

// The signal, the address and where the program was: once. First in the handler, as a fault inside Callers ends here
void Where(int number, const siginfo_t* info, const void* context);

// Who called what, last in the handler: after what has to be done whatever comes of reading the stack
void Callers();

} // namespace pogue::crashed
