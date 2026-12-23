#include "twin.h"

#include "settings.h"
#include "watch.h"

#include "core/system.h"

#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>

extern char** environ;

namespace pogue::twin {

namespace {

constexpr int MEMORY = 3, LOG = 4; // the files it is given
constexpr uint32_t WAITING = 256;  // frames of buttons there is room for
constexpr uint32_t SUMS = 64;
constexpr uint32_t NO_NUMBER = ~0u;

struct Shared
{
  cable::Wire wire;
  std::atomic<uint32_t> ready;     // it can load
  std::atomic<uint32_t> wanted;    // the number of the console it should be
  std::atomic<uint32_t> loaded;    // and of the one it is
  std::atomic<uint32_t> failed;
  std::atomic<uint32_t> given;     // frames there are buttons for
  std::atomic<uint64_t> begun;     // the frame it is in, and the time on the cable when that began
  std::atomic<uint32_t> length;    // of a frame, on the cable
  std::atomic<uint32_t> summed;    // frames there are sums for
  Pads pads[WAITING];
  std::atomic<uint64_t> sums[SUMS];
  uint32_t size, tray_open;
  uint8_t data[System::MAX_SAVE_STATE_SIZE];
};

static_assert(std::atomic<uint64_t>::is_always_lock_free);

Shared* s_shared;
pid_t s_process = -1;
std::vector<std::string> s_arguments;

uint64_t Pack(uint32_t frame, uint32_t time) { return uint64_t(frame) << 32 | time; }

// ---- in its own program

uint32_t s_number;

// Only what a console that has its disc and its memory already still needs. All else fails as if it weren't allowed
bool LockIn()
{
  static const int allowed[] = {
    SYS_read, SYS_pread64, SYS_readv, SYS_lseek, SYS_write, SYS_writev, SYS_close, SYS_fstat, SYS_newfstatat, SYS_futex, SYS_mmap, SYS_munmap, SYS_mremap,
    SYS_mprotect, SYS_madvise, SYS_brk, SYS_clock_gettime, SYS_clock_nanosleep, SYS_nanosleep, SYS_gettimeofday, SYS_sched_yield,
    SYS_exit, SYS_exit_group, SYS_rt_sigreturn, SYS_rt_sigaction, SYS_rt_sigprocmask, SYS_sigaltstack, SYS_getpid, SYS_gettid,
    SYS_set_robust_list, SYS_rseq, SYS_getrandom, SYS_membarrier, SYS_restart_syscall,
#ifdef SYS_time
    SYS_time,
#endif
  };
#if defined(__x86_64__)
  constexpr uint32_t MACHINE = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
  constexpr uint32_t MACHINE = AUDIT_ARCH_AARCH64;
#endif
  constexpr uint32_t NUMBER = offsetof(seccomp_data, nr), ARCH = offsetof(seccomp_data, arch), FIRST = offsetof(seccomp_data, args);
  std::vector<sock_filter> filter = {
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, ARCH),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, MACHINE, 1, 0),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, NUMBER),
  };
  for (const int call : allowed)
  {
    filter.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(call), 0, 1));
    filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
  }
  // A new thread, not a new program; glibc asks in the old way when it is told that the new one isn't there
  filter.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(SYS_clone3), 0, 1));
  filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS));
  filter.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(SYS_clone), 0, 3));
  filter.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, FIRST));
  filter.push_back(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 0, 1));
  filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
  filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
  const sock_fprog program{static_cast<unsigned short>(filter.size()), filter.data()};
  // for all of its threads
  return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
         syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) == 0;
}

void RunConsole(const std::string& disc, int part)
{
  for (;;)
  {
    // The console it should be
    uint32_t number;
    while ((number = s_shared->wanted.load()) == s_number || number == NO_NUMBER) cable::WaitWhile(s_shared->wanted, number, 1000);
    s_number = number;
    core::Copy copy;
    copy.data.assign(s_shared->data, s_shared->data + std::min<size_t>(s_shared->size, sizeof s_shared->data));
    copy.tray_open = s_shared->tray_open;
    if (!core::Put(copy, disc, part))
    {
      Log("error the other player's console can't be taken over");
      s_shared->failed = 1;
      continue;
    }
    s_shared->begun = Pack(0, 0);
    cable::Connect(&s_shared->wire, 1, [](int) { return s_shared->wanted.load() == s_number; });
    s_shared->loaded = number;

    for (uint32_t frame = 0; cable::Connected(); ++frame)
    {
      for (uint32_t given; (given = s_shared->given.load()) == frame;)
      {
        if (s_shared->wire.cut.load() || s_shared->wanted.load() != s_number) break;
        cable::WaitWhile(s_shared->given, given, 50);
      }
      if (s_shared->given.load() == frame) break;
      const Pads pads = s_shared->pads[frame % WAITING];
      input::Fix(&pads);
      const uint32_t before = s_shared->wire.ends[1].time.load();
      s_shared->begun = Pack(frame, before);
      core::RunFrame();
      s_shared->length = s_shared->wire.ends[1].time.load() - before;
      if (frame % SUM_EVERY == 0) s_shared->sums[frame / SUM_EVERY % SUMS] = core::Sum();
      s_shared->summed = frame + 1;
    }
    cable::Disconnect();
  }
}

} // namespace

int Run(int argc, char** argv)
{
  // twin GAME DISC FOLDER PLAYERS SETTING...
  if (argc < 4 || prctl(PR_SET_PDEATHSIG, SIGKILL)) return 2;
  signal(SIGINT, SIG_IGN);
  signal(SIGHUP, SIG_IGN);
  s_shared = static_cast<Shared*>(mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, MEMORY, 0));
  if (s_shared == MAP_FAILED) return 2;
  LogTo(LOG, "other console: ");
  syscall(SYS_close_range, LOG + 1, ~0U, 0);
  for (int i = 4; i < argc; ++i)
    if (const std::string wrong = Set(argv[i]); !wrong.empty()) return Log("error %s", wrong.c_str()), 2;

  core::Start start;
  start.game = argv[0];
  start.disc = std::atoi(argv[1]);
  start.folder = argv[2];
  start.players = std::clamp(std::atoi(argv[3]), 1, int(Pads::PORTS));
  start.digital = Get("controller") == "digital";
  start.unseen = true;
  start.options = CoreOptions(240, false);
  if (start.players > 2) start.options.emplace("ControllerPorts_MultitapMode", start.players > 5 ? "BothPorts" : "Port1Only");
  const Pads none{};
  input::Fix(&none);
  if (!core::Load(start)) return 1;
  core::RunFrame(); // what is only made on the first frame is made while that is still allowed
  std::string disc;
  int part = 0;
  core::DiscFile(&disc, &part);
  const char* open = std::getenv("PSX_POGUE_TWIN_OPEN"); // for tests under an emulator, which can't do this
  if (!LockIn() && !(open && *open == '1'))
  {
    Log("error the other player's console can't be locked in: %s", std::strerror(errno));
    return 1;
  }
  s_number = NO_NUMBER;
  s_shared->ready = 1;
  RunConsole(disc, part);
  return 0;
}

// ---- in the player's program

bool Start(const std::string& game, int disc, const fs::path& folder, int players, const std::vector<std::string>& settings)
{
  Stop();
  const int memory = int(syscall(SYS_memfd_create, "psx-pogue", 1 /* closed in other programs */));
  if (memory < 0) return false;
  if (ftruncate(memory, sizeof(Shared)) == 0)
  {
    void* const place = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    if (place != MAP_FAILED) s_shared = static_cast<Shared*>(place);
  }
  if (s_shared)
  {
    s_shared->wanted = s_shared->loaded = NO_NUMBER;
    s_arguments = {"psx-pogue", "twin", game, std::to_string(disc), folder.string(), std::to_string(players)};
    s_arguments.insert(s_arguments.end(), settings.begin(), settings.end());
    std::vector<char*> arguments;
    for (std::string& each : s_arguments) arguments.push_back(each.data());
    arguments.push_back(nullptr);
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;
    posix_spawn_file_actions_init(&files);
    posix_spawnattr_init(&how);
    // By way of high numbers, so that neither is written over
    const int memory_high = fcntl(memory, F_DUPFD_CLOEXEC, 100), log_high = fcntl(LogFile(), F_DUPFD_CLOEXEC, 100);
    posix_spawn_file_actions_adddup2(&files, memory_high, MEMORY);
    posix_spawn_file_actions_adddup2(&files, log_high, LOG);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    sigset_t none, all;
    sigemptyset(&none);
    sigemptyset(&all);
    for (const int each : {SIGTERM, SIGINT, SIGHUP, SIGPIPE, SIGALRM, SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL}) sigaddset(&all, each);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &all);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    if (posix_spawn(&s_process, "/proc/self/exe", &files, &how, arguments.data(), environ)) s_process = -1;
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    close(memory_high);
    close(log_high);
  }
  close(memory);
  if (s_process < 0) Stop();
  return s_process >= 0;
}

void Stop()
{
  if (s_process >= 0)
  {
    kill(s_process, SIGKILL);
    waitpid(s_process, nullptr, 0);
  }
  s_process = -1;
  if (s_shared) munmap(s_shared, sizeof(Shared));
  s_shared = nullptr;
}

bool Lives()
{
  if (s_process < 0) return false;
  if (waitpid(s_process, nullptr, WNOHANG) == 0) return true;
  s_process = -1;
  return false;
}

bool Ready() { return s_shared && s_shared->ready.load(); }

void Load(const core::Copy& copy, uint32_t number)
{
  s_shared->size = uint32_t(std::min(copy.data.size(), sizeof s_shared->data));
  s_shared->tray_open = copy.tray_open;
  std::copy_n(copy.data.data(), s_shared->size, s_shared->data);
  cable::Clear(&s_shared->wire);
  s_shared->given = s_shared->summed = s_shared->failed = 0;
  s_shared->begun = 0;
  s_shared->length = 0;
  s_shared->wanted = number;
  cable::Wake(s_shared->wanted);
}

bool Loaded(uint32_t number) { return s_shared && s_shared->loaded.load() == number; }
bool Failed() { return s_shared && s_shared->failed.load(); }

void Connect(bool (*go_on)(int waited)) { cable::Connect(&s_shared->wire, 0, go_on); }

bool Give(const Pads& pads)
{
  const uint32_t given = s_shared->given.load();
  if (given - uint32_t(s_shared->begun.load() >> 32) >= WAITING - 1) return false;
  s_shared->pads[given % WAITING] = pads;
  s_shared->given = given + 1;
  cable::Wake(s_shared->given);
  return true;
}

uint32_t Given() { return s_shared ? s_shared->given.load() : 0; }

bool FarEnough(double rate)
{
  const uint64_t begun = s_shared->begun.load();
  const double mine = double(System::MASTER_CLOCK) / rate / cable::TIME_UNIT;
  const uint32_t length = s_shared->length.load();
  // One that isn't known yet, or can't be
  const double theirs = length > mine / 2 && length < mine * 2 ? length : mine * 0.8;
  const double until = uint32_t(begun) + int32_t(s_shared->given.load() - uint32_t(begun >> 32)) * theirs;
  return until >= s_shared->wire.ends[0].time.load() + mine * 0.94;
}

bool SumOf(uint32_t frame, uint64_t* sum)
{
  const uint32_t summed = s_shared->summed.load();
  if (frame % SUM_EVERY || int32_t(summed - frame) <= 0 || summed - frame > (SUMS - 2) * SUM_EVERY) return false;
  *sum = s_shared->sums[frame / SUM_EVERY % SUMS].load();
  return true;
}

} // namespace pogue::twin
