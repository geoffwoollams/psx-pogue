#include "crash.h"

#include <dlfcn.h>
#include <execinfo.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

#include "common.h"

namespace pogue::crashed {
namespace {

thread_local bool s_walking; // in Callers

// A line built without printf
struct Line
{
  char text[256];
  size_t size = 0;

  Line& Add(const char* part, size_t most = 100)
  {
    for (; *part && most && size < sizeof text - 1; --most) text[size++] = *part++;
    return *this;
  }
  Line& Number(uint64_t value, unsigned base = 10)
  {
    char digits[24];
    char* at = digits + sizeof digits - 1;
    *at = 0;
    do *--at = "0123456789abcdef"[value % base];
    while (value /= base);
    return Add(base == 16 ? "0x" : "").Add(at);
  }
  void Write()
  {
    text[size++] = '\n';
    [[maybe_unused]] const ssize_t wrote = write(LogFile(), text, size);
  }
};

// A place in the program: its file and how far into it, which is what can be looked up afterwards, and the name if known
void Place(const char* ahead, const void* address)
{
  Dl_info where{};
  const bool known = dladdr(address, &where) && where.dli_fname;
  const char* name = known ? where.dli_fname : "?";
  for (const char* at = name; *at; ++at)
    if (*at == '/') name = at + 1;
  Line line;
  line.Add(ahead).Add(name, 60).Add("+").Number(uintptr_t(address) - (known ? uintptr_t(where.dli_fbase) : 0), 16);
  if (known && where.dli_sname) line.Add(" ").Add(where.dli_sname, 90);
  line.Write();
}

const char* Name(int number)
{
  switch (number)
  {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGILL: return "SIGILL";
    case SIGFPE: return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    default: return "?";
  }
}

} // namespace

void Ready()
{
  void* one[1];
  backtrace(one, 1);
}

void Where(int number, const siginfo_t* info, const void* context)
{
  // Reading the stack crashed: all else is done, so this is the end
  if (s_walking)
  {
    signal(number, SIG_DFL);
    raise(number);
  }
  static std::atomic_flag said = ATOMIC_FLAG_INIT;
  if (said.test_and_set()) return;
  Line line;
  line.Add("error crashed: signal ").Number(uint64_t(number)).Add(" (").Add(Name(number)).Add("), ");
  // (one a program sent itself, as abort does, has no address)
  if (info->si_code <= 0) line.Add("sent by a program");
  else line.Add("code ").Number(uint64_t(info->si_code)).Add(", for the address ").Number(uintptr_t(info->si_addr), 16);
  const mcontext_t& at = static_cast<const ucontext_t*>(context)->uc_mcontext;
#ifdef __aarch64__
  const auto counter = uintptr_t(at.pc);
#else
  const auto counter = uintptr_t(at.gregs[REG_RIP]);
#endif
  line.Add(", at ").Number(counter, 16).Write();
  Place("  in ", reinterpret_cast<const void*>(counter));
}

void Callers()
{
  static std::atomic_flag said = ATOMIC_FLAG_INIT;
  if (said.test_and_set()) return;
  s_walking = true;
  Line().Add("error crashed: called from").Write();
  void* callers[40];
  const int count = backtrace(callers, 40);
  for (int i = 0; i < count; ++i) Place("  ", callers[i]);
  s_walking = false;
}

} // namespace pogue::crashed
