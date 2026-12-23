#include "graphics.h"

#include "settings.h"

#include <drm/amdgpu_drm.h>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace pogue::graphics {

namespace {

constexpr unsigned PATIENCE = 10; // seconds
const char FAILED[] = "PSX_POGUE_CARDS_FAILED"; // from one try to the next

// What NVIDIA's driver, Mesa's, and the library that decides between them read when they are loaded
const char* const VARIABLES[] = {"__NV_PRIME_RENDER_OFFLOAD", "__GLX_VENDOR_LIBRARY_NAME", "__EGL_VENDOR_LIBRARY_FILENAMES", "DRI_PRIME"};

struct Card
{
  std::string address, driver; // 0000:01:00.0, nvidia
  bool separate = false; // a card of its own, not part of the processor
  bool first = false;    // the computer starts with it
};

// Made before anything can fail, as nothing can be made in a crash
struct Next
{
  bool ready = false;
  std::string program;
  std::vector<std::string> arguments, variables;
  std::vector<char*> argument_list, variable_list;
} s_next;

// The kernel's files don't say how long they are
std::string Read(const fs::path& path)
{
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

uint32_t Number(const fs::path& path) { return uint32_t(std::strtoul(Read(path).c_str(), nullptr, 0)); }

// The file that programs draw with, such as renderD128
std::string DrawingNode(const fs::path& device)
{
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(device / "drm", error))
    if (const std::string name = entry.path().filename(); name.compare(0, 7, "renderD") == 0) return name;
  return {};
}

bool Separate(uint32_t vendor, const Card& card, const std::string& node)
{
  if (vendor == 0x10DE) return true;
  if (card.driver == "amdgpu")
  {
    // AMD's in processors can be anywhere, but their driver knows
    const int file = open(("/dev/dri/" + node).c_str(), O_RDWR | O_CLOEXEC);
    drm_amdgpu_info_device about{};
    drm_amdgpu_info ask{};
    ask.return_pointer = uintptr_t(&about);
    ask.return_size = sizeof about;
    ask.query = AMDGPU_INFO_DEV_INFO;
    const bool answered = file >= 0 && ioctl(file, DRM_IOCTL_AMDGPU_INFO, &ask) == 0;
    if (file >= 0) close(file);
    if (answered) return !(about.ids_flags & AMDGPU_IDS_FLAGS_FUSION);
  }
  // Intel's in processors are on the first bus, and cards never are
  return card.address.compare(5, 2, "00") != 0;
}

std::vector<Card> Cards()
{
  struct Device
  {
    Card card;
    uint32_t vendor;
    std::string node;
  };
  std::vector<Device> devices;
  std::error_code error;
  const char* other = std::getenv("PSX_POGUE_PCI"); // for tests
  for (const auto& entry : fs::directory_iterator(other ? other : "/sys/bus/pci/devices", error))
  {
    const fs::path& device = entry.path();
    if (Number(device / "class") >> 16 != 3) continue;
    Device found;
    found.card.address = device.filename();
    found.card.driver = fs::read_symlink(device / "driver", error).filename();
    found.card.first = Number(device / "boot_vga") == 1;
    found.vendor = Number(device / "vendor");
    found.node = DrawingNode(device);
    // One without its driver, or given to a virtual machine, can't draw
    if (found.card.address.size() != 12 || (found.node.empty() && found.card.driver != "nvidia")) continue;
    devices.push_back(found);
  }
  std::vector<Card> cards;
  for (Device& device : devices)
  {
    // Asking wakes it, which one alone needn't be
    if (devices.size() > 1) device.card.separate = Separate(device.vendor, device.card, device.node);
    cards.push_back(device.card);
  }
  std::sort(cards.begin(), cards.end(), [](const Card& a, const Card& b) {
    return a.first != b.first ? a.first : a.address < b.address;
  });
  return cards;
}

std::string MesaForEgl()
{
  std::error_code error;
  for (const char* folder : {"/etc/glvnd/egl_vendor.d", "/usr/share/glvnd/egl_vendor.d", "/run/opengl-driver/share/glvnd/egl_vendor.d",
                             "/usr/local/share/glvnd/egl_vendor.d"})
    for (const auto& entry : fs::directory_iterator(folder, error))
      if (entry.path().filename().string().find("mesa") != std::string::npos) return entry.path();
  return {};
}

void Use(const Card& card)
{
  for (const char* name : VARIABLES) unsetenv(name);
  if (card.driver == "nvidia")
  {
    setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 1);
    setenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia", 1);
    return;
  }
  std::string address = "pci-" + card.address;
  std::replace_if(address.begin(), address.end(), [](char c) { return c == ':' || c == '.'; }, '_');
  setenv("DRI_PRIME", address.c_str(), 1);
  setenv("__GLX_VENDOR_LIBRARY_NAME", "mesa", 1);
  if (const std::string file = MesaForEgl(); !file.empty()) setenv("__EGL_VENDOR_LIBRARY_FILENAMES", file.c_str(), 1);
}

void PrepareNext(const std::string& failed)
{
  std::error_code error;
  s_next.program = fs::read_symlink("/proc/self/exe", error);
  if (error || access(s_next.program.c_str(), X_OK)) s_next.program = "/proc/self/exe";
  std::istringstream line(Read("/proc/self/cmdline"));
  for (std::string argument; std::getline(line, argument, '\0');) s_next.arguments.push_back(argument);
  if (s_next.arguments.empty()) return;
  for (char** each = environ; *each; ++each)
  {
    const std::string name(*each, std::strcspn(*each, "="));
    if (std::none_of(std::begin(VARIABLES), std::end(VARIABLES), [&](const char* v) { return name == v; })) s_next.variables.push_back(*each);
  }
  s_next.variables.push_back(std::string(FAILED) + "=" + failed);
  for (std::string& text : s_next.arguments) s_next.argument_list.push_back(text.data());
  for (std::string& text : s_next.variables) s_next.variable_list.push_back(text.data());
  s_next.argument_list.push_back(nullptr), s_next.variable_list.push_back(nullptr);
  s_next.ready = true;
}

} // namespace

bool AnotherTry() { return std::getenv(FAILED); }

void Choose()
{
  const char* before = std::getenv(FAILED);
  const std::string failed = before ? before : "", &wanted = Get("graphics_card");
  unsetenv(FAILED);
  // The processor draws, and any card can show that
  if (Get("renderer") == "software") return;
  std::vector<Card> cards = Cards();
  for (const Card& card : cards)
    Log("graphics card: %s, %s%s%s", card.address.c_str(), card.driver.c_str(), card.separate ? ", a card of its own" : "",
        failed.find(card.address) != failed.npos ? ", failed" : "");
  if (cards.size() < 2) return;
  if (wanted == "auto" && !before)
    for (const char* name : VARIABLES)
      if (const char* value = std::getenv(name); value && *value)
      {
        Log("graphics card: left to %s=%s", name, value);
        return;
      }
  const bool saving = wanted == "saving";
  std::stable_sort(cards.begin(), cards.end(), [&](const Card& a, const Card& b) { return a.separate != b.separate && a.separate != saving; });
  const auto card = std::find_if(cards.begin(), cards.end(), [&](const Card& c) { return failed.find(c.address) == failed.npos; });
  if (card == cards.end())
  {
    Log("graphics card: left to the desktop");
    return;
  }
  Log("graphics card: %s chosen (%s)", card->address.c_str(), wanted.c_str());
  PrepareNext(failed + card->address + " ");
  Use(*card);
  if (!s_next.ready) return;
  // X11's library ends the program when a driver asks for something wrong
  std::atexit([] { TryAnother("the program was ended"); });
  alarm(PATIENCE);
}

void TryAnother(const char* why)
{
  if (!s_next.ready) return;
  s_next.ready = false;
  alarm(0);
  const char* const parts[] = {"graphics card: ", why, ", so another is tried\n"};
  for (const char* part : parts) [[maybe_unused]] const ssize_t wrote = write(LogFile(), part, std::strlen(part));
  // In a crash its signal is held back, and would stay so
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, nullptr);
  execve(s_next.program.c_str(), s_next.argument_list.data(), s_next.variable_list.data());
}

void Opened()
{
  if (s_next.ready) alarm(0);
}

void Works() { s_next.ready = false; }

} // namespace pogue::graphics
