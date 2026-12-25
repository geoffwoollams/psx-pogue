#include "link.h"

#include "cable.h"
#include "core.h"
#include "discs.h"
#include "input.h"
#include "net.h"
#include "settings.h"
#include "twin.h"
#include "video.h"
#include "watch.h"

#include "core/cpu_code_cache.h"
#include "core/system.h"

#include <arpa/inet.h>
#include <miniz.h>
#include <sys/random.h>
#include <unistd.h>
#include <xxhash.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <map>

namespace pogue::link {

namespace {

// Two that don't have the same number here don't see each other. It goes up with every change to the messages, and with
// every change to how the console is emulated, as both computers have to do exactly the same
constexpr uint16_t VERSION = 2;
constexpr uint64_t MARK = 0x4B4E494C58535021; // "!PSXLINK"

constexpr uint64_t CALL_EVERY = 250, TELL_EVERY = 40; // milliseconds: to everyone, and to the other one
constexpr uint64_t NEARER_WAY = 400; // for one to be heard of
constexpr uint64_t LOOK_FOR = 400, LOOK_ON = 1200; // when the game first looks who is there; when another does so too
// Tests under an emulator need more time
const uint64_t SLOWER = [] {
  const char* const text = std::getenv("PSX_POGUE_SLOWER");
  return uint64_t(std::clamp(text ? std::atoi(text) : 1, 1, 100));
}();
const uint64_t GONE = 10'000 * SLOWER; // without a word from the other for so long
const uint64_t STARTING = 20'000 * SLOWER; // without getting any further
const uint64_t PORT_OFF = 5000 * SLOWER; // the game has switched the port off for so long; with a cable in, some do while they load
const uint64_t QUIET = 60'000 * SLOWER;  // nothing has gone through the cable for so long
constexpr size_t CHUNK = 1200, WINDOW = 512;
constexpr size_t MOST_PACKED = 12u << 20;
constexpr uint32_t PADS = 512;      // frames of this player's buttons that are kept
constexpr uint32_t UNHEARD = 200;   // frames ahead of what the other has said it has
constexpr int LEAST_DELAY = 1, MOST_DELAY = 10;
constexpr int MOST_TRIES = 5;       // to bring consoles together again that went apart

enum class Stage : uint8_t
{
  Off,
  Searching,
  Starting, // the twin
  Ready,
  Moving,   // the consoles as they are go to the other computer
  Loaded,
  Running
};
enum class Kind : uint8_t
{
  State = 1, // what one is and wants, from finding each other until the consoles run
  Data,      // a part of a console
  Got,       // the parts that came
  Pads,
  Bye
};

struct Settings
{
  uint8_t flags = 0;
  uint8_t players = 1;
  uint64_t others = 0; // a sum of those that are only given by hand
  bool operator==(const Settings& o) const { return flags == o.flags && players == o.players && others == o.others; }
};
constexpr const char* FLAGS[] = {"widescreen", "sixty_hz", "fast_loading", "second_card"};
constexpr uint8_t DIGITAL = 1 << 4, ANALOG = 1 << 5;

struct Packed // a console on its way
{
  uint32_t size = 0, whole = 0;
  uint64_t sum = 0;
  bool tray_open = false;
};

struct Other
{
  uint64_t id = 0, partner = 0, disc = 0, since = 0, heard = 0, way_heard = 0; // the last by the way `at`
  net::Address at{};
  Settings settings;
  Stage stage = Stage::Off;
  uint8_t lines = 0; // of its port
  bool proven = false; // it has answered
  uint32_t number = 0;
  Packed packed;
};

bool s_on;
Game s_game;
Stage s_stage;
std::future<std::vector<uint64_t>> s_summing;
std::vector<uint64_t> s_discs; // their fingerprints
uint64_t s_id;
std::map<uint64_t, Other> s_others; // that call
std::map<uint64_t, bool> s_unfit;   // of which that was written down
Other s_other;
uint64_t s_since, s_told, s_port_off, s_not_before, s_traffic_at;
uint32_t s_traffic, s_quiet_at;
bool s_was_quiet, s_may_call = true, s_expecting;
uint8_t s_told_lines;
uint64_t s_looked_at, s_moving_since;

// The time messages take
uint32_t s_their_stamp;
uint64_t s_their_stamp_at;
double s_trip = 0; // there and back, in milliseconds; 0: not known yet

// The consoles on their way
uint32_t s_number;
core::Copy s_mine;
Packed s_mine_packed, s_in_packed; // the second as it was looked at, whatever the other one says later
std::vector<uint8_t> s_out, s_in;
std::vector<bool> s_out_there, s_in_here;
std::vector<uint64_t> s_out_sent;
size_t s_out_next, s_in_next;
double s_most_under_way; // parts at a time, as many as the network takes
uint64_t s_fewer_at;
bool s_in_begun, s_in_whole, s_owe_got;

// Running
uint32_t s_frame, s_made, s_heard, s_tries;
Pads s_pads[PADS];
int s_delay = LEAST_DELAY;
uint64_t s_pads_sent, s_frame_at, s_delay_changed, s_running_since;
double s_ahead, s_their_ahead;
bool s_waited, s_counted_wait, s_move, s_bye;
uint32_t s_waits, s_their_waits, s_their_waits_seen;
int s_least_spare = 99, s_spare = 0, s_their_spare = 0;
uint64_t s_waits_total, s_checked;
uint32_t s_last_sum;
twin::Sum s_my_sum{};
std::vector<twin::Sum> s_their_sums;

uint64_t Micro()
{
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
uint64_t Milli() { return Micro() / 1000; }

const char* AddressText(const net::Address& at)
{
  static char text[INET_ADDRSTRLEN];
  return inet_ntop(AF_INET, &at.sin_addr, text, sizeof text);
}

Settings MySettings()
{
  Settings mine;
  for (int i = 0; i < 4; ++i)
    if (On(FLAGS[i])) mine.flags |= uint8_t(1 << i);
  if (Get("controller") == "digital") mine.flags |= DIGITAL;
  if (Get("controller") == "analog") mine.flags |= ANALOG;
  mine.players = uint8_t(s_game.players);
  static const uint64_t bios = core::BiosSum();
  mine.others = bios;
  for (const std::string& each : GivenToCore()) mine.others = XXH64(each.data(), each.size(), mine.others + 1);
  return mine;
}

// Copies started together, for the parts of one screen, are for each other alone: nobody else on the network comes between
// them. They are in one group of processes. 0: a copy by itself
uint64_t Together()
{
  static const uint64_t together = [] {
    if (!video::Inside()) return uint64_t(0);
    std::string computer;
    std::getline(std::ifstream("/proc/sys/kernel/random/boot_id"), computer);
    return std::max<uint64_t>(XXH64(computer.data(), computer.size(), uint64_t(getpgrp())), 1);
  }();
  return together;
}

uint64_t MyDisc()
{
  const int disc = core::CurrentDisc();
  return disc >= 0 && size_t(disc) < s_discs.size() ? s_discs[size_t(disc)] : 0;
}

int DiscWith(uint64_t fingerprint)
{
  for (size_t i = 0; i < s_discs.size(); ++i)
    if (fingerprint && s_discs[i] == fingerprint) return int(i);
  return -1;
}

void NewId()
{
  s_id = 0;
  while (!s_id)
    if (getrandom(&s_id, sizeof s_id, 0) != sizeof s_id) s_id = Micro();
}

net::Writer Message(Kind kind, uint64_t to)
{
  net::Writer message;
  message.Put(MARK).Put(VERSION).Put(kind).Put(s_id).Put(to);
  // When it was sent, and the other's last: how old that is by now
  message.Put(uint32_t(Micro())).Put(s_their_stamp_at ? uint32_t(s_their_stamp + uint32_t(Micro() - s_their_stamp_at)) : 0u);
  return message;
}

net::Writer StateMessage(uint64_t to)
{
  const Settings mine = MySettings();
  net::Writer message = Message(Kind::State, to);
  message.Put(MyDisc()).Put(mine.flags).Put(mine.players).Put(mine.others).Put(s_other.id).Put(s_stage).Put(s_may_call ? g_sio.GetLines() : uint8_t(0)).Put(s_number);
  message.Put(s_mine_packed.size).Put(s_mine_packed.whole).Put(s_mine_packed.sum).Put(uint8_t(s_mine_packed.tray_open));
  message.Put(Together());
  return message;
}

void Tell(uint64_t now)
{
  s_told = now;
  s_told_lines = g_sio.GetLines();
  if (s_stage != Stage::Searching) return net::Send(s_other.at, StateMessage(s_other.id).data);
  net::SendToAll(StateMessage(0).data);
  // Greetings can be seldom where nothing can be broadcast. One that hasn't shown that it hears this one gets no more than
  // an answer, as its address may be made up
  for (const auto& [id, other] : s_others)
    if (other.proven) net::Send(other.at, StateMessage(id).data);
}

void Forget()
{
  s_other = {};
  s_others.clear();
  s_their_stamp_at = 0;
  s_trip = 0;
  s_mine = {};
  s_mine_packed = {};
  s_out.clear();
  s_in.clear();
  s_out_there.clear();
  s_out_sent.clear();
  s_in_here.clear();
  s_in_packed = {};
  s_out_next = s_in_next = 0;
  s_in_begun = s_in_whole = s_owe_got = false;
  s_number = 0;
  s_move = s_bye = false;
}

// The cable is out; the console goes on alone, and looks for another
void Part(const char* why, uint64_t pause)
{
  Log("link cable: out: %s", why);
  if (s_other.id && net::IsOpen())
    for (int i = 0; i < 3; ++i) net::Send(s_other.at, Message(Kind::Bye, s_other.id).data);
  const bool ran = s_stage >= Stage::Loaded;
  if (ran) Report();
  cable::Disconnect();
  s_expecting = false;
  core::DrawAsTheOther(false);
  if (ran) CPU::CodeCache::Flush(); // what was compiled for a console with a cable
  twin::Stop();
  input::Fix(nullptr);
  Forget();
  NewId();
  s_stage = Stage::Searching;
  s_since = Milli();
  s_not_before = s_since + pause;
}

void SwitchOff()
{
  net::Close();
  s_stage = Stage::Off;
}

// ---- messages

// There can be several ways to the same one, as by Wi-Fi and by a VPN. The nearest is taken, and another once that is silent
bool BetterWay(const Other& other, const net::Address& at, uint64_t now)
{
  return net::Same(at, other.at) || net::Nearness(at) > net::Nearness(other.at) || now - other.way_heard > 1500;
}

void TakeState(net::Reader& message, uint64_t from, bool proven, const net::Address& at, uint64_t now)
{
  Other other;
  other.id = from;
  other.at = at;
  other.since = other.heard = other.way_heard = now;
  other.disc = message.Get<uint64_t>();
  other.settings.flags = message.Get<uint8_t>();
  other.settings.players = message.Get<uint8_t>();
  other.settings.others = message.Get<uint64_t>();
  other.partner = message.Get<uint64_t>();
  other.stage = Stage(message.Get<uint8_t>());
  other.lines = message.Get<uint8_t>();
  other.number = message.Get<uint32_t>();
  other.packed.size = message.Get<uint32_t>();
  other.packed.whole = message.Get<uint32_t>();
  other.packed.sum = message.Get<uint64_t>();
  other.packed.tray_open = message.Get<uint8_t>() != 0;
  const uint64_t together = message.Get<uint64_t>();
  if (!message.Good() || other.stage > Stage::Running || !other.settings.players || other.settings.players > Pads::PORTS) return;

  if (s_stage == Stage::Searching)
  {
    const bool same = DiscWith(other.disc) >= 0 && other.settings.others == MySettings().others;
    if (!same || together != Together())
    {
      if (s_unfit.size() < 64 && s_unfit.emplace(from, true).second)
        Log("link cable: %s %s", AddressText(at),
            !same ? "plays another game, or with other settings" : together ? "was started together with another copy" : "isn't the one started together with this copy");
      return;
    }
    if (s_others.size() < 64 || s_others.count(from))
    {
      // Its game may have asked just now, and waits for the answer
      const bool is_new = !s_others.count(from);
      other.proven = proven;
      if (!is_new)
      {
        const Other& known = s_others[from];
        other.proven |= known.proven;
        other.since = known.since;
        if (!BetterWay(known, at, now)) other.at = known.at, other.way_heard = known.way_heard;
      }
      s_others[from] = other;
      if (is_new && s_may_call) net::Send(at, StateMessage(from).data);
    }
    return;
  }
  if (from != s_other.id) return;
  if (s_stage >= Stage::Moving)
  {
    // What a console was made with doesn't change under way
    other.disc = s_other.disc;
    other.settings = s_other.settings;
    if (other.number == s_number + 1 && other.stage == Stage::Moving && s_stage >= Stage::Loaded) s_move = true;
  }
  if (other.stage < Stage::Running && s_stage >= Stage::Moving && other.partner != s_id) s_bye = true;
  other.at = s_other.at;
  other.way_heard = s_other.way_heard;
  s_other = other;
}

void TakeData(net::Reader& message)
{
  const uint32_t number = message.Get<uint32_t>(), index = message.Get<uint32_t>();
  if (!message.Good() || s_stage < Stage::Moving || number != s_number) return;
  s_owe_got = true;
  if (!s_in_begun || index >= s_in_here.size() || s_in_here[index]) return;
  const size_t at = size_t(index) * CHUNK;
  if (at >= s_in.size() || message.Left() != std::min(CHUNK, s_in.size() - at)) return;
  const size_t size = message.Left();
  std::memcpy(s_in.data() + at, message.Rest(), size);
  s_in_here[index] = true;
  s_since = Milli();
  while (s_in_next < s_in_here.size() && s_in_here[s_in_next]) ++s_in_next;
}

void SendGot()
{
  s_owe_got = false;
  net::Writer message = Message(Kind::Got, s_other.id);
  message.Put(s_number).Put(uint32_t(s_in_next));
  for (size_t word = 0; word < WINDOW / 64; ++word)
  {
    uint64_t bits = 0;
    for (size_t bit = 0; bit < 64; ++bit)
      if (const size_t i = s_in_next + word * 64 + bit; i < s_in_here.size() && s_in_here[i]) bits |= uint64_t(1) << bit;
    message.Put(bits);
  }
  net::Send(s_other.at, message.data);
}

void TakeGot(net::Reader& message)
{
  const uint32_t number = message.Get<uint32_t>(), next = message.Get<uint32_t>();
  uint64_t bits[WINDOW / 64];
  for (uint64_t& each : bits) each = message.Get<uint64_t>();
  if (!message.Good() || s_stage < Stage::Moving || number != s_number || next > s_out_there.size()) return;
  const auto there = [](size_t i) {
    if (!s_out_there[i]) s_out_there[i] = true, s_most_under_way = std::min(s_most_under_way + 1, double(WINDOW));
  };
  for (size_t i = s_out_next; i < next; ++i) there(i);
  for (size_t i = 0; i < WINDOW; ++i)
    if (bits[i / 64] >> (i % 64) & 1 && next + i < s_out_there.size()) there(next + i);
  while (s_out_next < s_out_there.size() && s_out_there[s_out_next]) ++s_out_next, s_since = Milli();
}

void SendData(uint64_t now)
{
  const uint64_t again = uint64_t(std::max(s_trip, 5.0) * 1.3 + 25);
  const size_t end = std::min(s_out_next + WINDOW, s_out_there.size());
  int most = int(s_most_under_way);
  bool lost = false;
  for (size_t i = s_out_next; i < end; ++i)
    if (!s_out_there[i] && s_out_sent[i]) now - s_out_sent[i] < again ? void(--most) : void(lost = true);
  if (lost && now - s_fewer_at > again) s_fewer_at = now, s_most_under_way = std::max(s_most_under_way * 0.7, 16.0);
  most = std::min(most, 64); // more in one go are dropped on the way
  for (size_t i = s_out_next; i < end && most > 0; ++i)
  {
    if (s_out_there[i] || (s_out_sent[i] && now - s_out_sent[i] < again)) continue;
    s_out_sent[i] = now;
    --most;
    net::Writer message = Message(Kind::Data, s_other.id);
    message.Put(s_number).Put(uint32_t(i));
    const size_t at = i * CHUNK;
    message.data.insert(message.data.end(), s_out.begin() + long(at), s_out.begin() + long(std::min(at + CHUNK, s_out.size())));
    net::Send(s_other.at, message.data);
  }
}

void SendPads(uint64_t now)
{
  s_pads_sent = now;
  const uint32_t each = uint32_t(s_game.players) * 10;
  const uint32_t count = std::min({s_made - s_heard, uint32_t(64), uint32_t(1150 / each)});
  net::Writer message = Message(Kind::Pads, s_other.id);
  message.Put(s_number).Put(s_frame).Put(twin::Given()).Put(s_waits).Put(int8_t(std::clamp(s_spare, -100, 100))).Put(int16_t(s_ahead * 256));
  message.Put(s_my_sum.frame).Put(s_my_sum.sum).Put(s_heard).Put(uint8_t(count));
  for (uint32_t i = 0; i < count; ++i)
  {
    const Pads& pads = s_pads[(s_heard + i) % PADS];
    for (int port = 0; port < s_game.players; ++port)
    {
      message.Put(pads.port[port].buttons);
      for (const int16_t axis : pads.port[port].axes) message.Put(uint16_t(axis));
    }
  }
  net::Send(s_other.at, message.data);
}

void TakePads(net::Reader& message, uint64_t now)
{
  const uint32_t number = message.Get<uint32_t>(), frame = message.Get<uint32_t>(), heard = message.Get<uint32_t>(),
                 waits = message.Get<uint32_t>();
  const int spare = message.Get<int8_t>();
  const double ahead = message.Get<int16_t>() / 256.0;
  twin::Sum sum;
  sum.frame = message.Get<uint32_t>();
  sum.sum = message.Get<uint64_t>();
  const uint32_t first = message.Get<uint32_t>(), count = message.Get<uint8_t>();
  if (!message.Good() || number != s_number || s_stage < Stage::Loaded || message.Left() != size_t(count) * s_other.settings.players * 10) return;
  if (s_stage == Stage::Loaded) s_other.stage = Stage::Running;
  if (heard > s_heard && heard <= s_made) s_heard = heard;
  s_their_waits = waits;
  s_their_spare = spare;
  s_their_ahead = std::clamp(ahead, -20.0, 20.0);
  for (uint32_t i = 0; i < count; ++i)
  {
    Pads pads{};
    for (int port = 0; port < s_other.settings.players; ++port)
    {
      pads.port[port].buttons = message.Get<uint16_t>();
      for (int16_t& axis : pads.port[port].axes) axis = std::max<int16_t>(int16_t(message.Get<uint16_t>()), -32767);
    }
    if (first + i == twin::Given() && !twin::Give(pads)) break;
  }
  if (sum.frame && sum.frame > s_last_sum && s_their_sums.size() < 64) s_their_sums.push_back(sum), s_last_sum = sum.frame;
  if (s_stage != Stage::Running || !s_frame_at) return;
  // Where both are by now
  const double period = 1000 / core::Rate();
  const double mine = s_frame + std::min(double(now - s_frame_at) / period, 1.0), theirs = frame + s_trip / 2 / period;
  s_ahead += (std::clamp(mine - theirs, -20.0, 20.0) - s_ahead) * 0.1;
}

void Pump()
{
  if (!net::IsOpen()) return;
  static std::vector<uint8_t> data;
  net::Address at;
  const uint64_t now = Milli();
  // The rest waits for the next time: what comes faster than it is read must not hold the game up
  for (int count = 0; count < 2048 && net::Receive(&data, &at); ++count)
  {
    net::Reader message(data);
    if (message.Get<uint64_t>() != MARK || message.Get<uint16_t>() != VERSION) continue;
    const Kind kind = Kind(message.Get<uint8_t>());
    const uint64_t from = message.Get<uint64_t>(), to = message.Get<uint64_t>();
    const uint32_t stamp = message.Get<uint32_t>(), back = message.Get<uint32_t>();
    if (!message.Good() || !from || from == s_id || (to && to != s_id)) continue;
    if (kind == Kind::State && s_stage == Stage::Searching)
    {
      TakeState(message, from, to == s_id, at, now);
      continue;
    }
    // From here on only the other one, which knows this one's number
    if (!s_other.id || from != s_other.id || to != s_id || s_stage < Stage::Starting) continue;
    s_other.heard = now;
    if (BetterWay(s_other, at, now))
    {
      if (!net::Same(at, s_other.at)) Log("link cable: now by %s", AddressText(at));
      s_other.at = at;
      s_other.way_heard = now;
    }
    s_their_stamp = stamp;
    s_their_stamp_at = Micro();
    if (back)
      if (const uint32_t took = uint32_t(Micro()) - back; took < 2'000'000) s_trip = s_trip ? s_trip + (took / 1000.0 - s_trip) * 0.1 : std::max(took / 1000.0, 0.1);
    switch (kind)
    {
      case Kind::State: TakeState(message, from, true, at, now); break;
      case Kind::Data: TakeData(message); break;
      case Kind::Got: TakeGot(message); break;
      case Kind::Pads: TakePads(message, now); break;
      case Kind::Bye: s_bye = true; break;
      default: break;
    }
  }
}

// ---- finding each other

std::vector<std::string> TwinSettings()
{
  std::vector<std::string> all = GivenToCore();
  for (int i = 0; i < 4; ++i) all.push_back(std::string(FLAGS[i]) + (s_other.settings.flags >> i & 1 ? "=on" : "=off"));
  all.push_back(std::string("controller=") + (s_other.settings.flags & DIGITAL ? "digital" : s_other.settings.flags & ANALOG ? "analog" : "auto"));
  // What only changes the picture
  for (const char* each : {"resolution=1", "steady_3d=off", "true_color=off", "texture_filter=off", "rumble=off", "renderer=software"})
    all.push_back(each);
  return all;
}

void Choose(uint64_t now)
{
  for (auto it = s_others.begin(); it != s_others.end();)
    it = now - it->second.heard > 3000 * SLOWER ? s_others.erase(it) : std::next(it);
  const Other* best = nullptr;
  if (now >= s_not_before)
    for (const auto& [id, other] : s_others)
    {
      if (other.partner && other.partner != s_id) continue;
      // One that waits, or has found this one waiting
      if (!(other.lines & 3) && other.partner != s_id) continue;
      if (!best || (other.partner == s_id && best->partner != s_id)) best = &other;
    }
  const uint64_t before = s_other.id;
  s_other = best ? *best : Other{};
  if (!best) return;
  if (s_other.id != before) Tell(now);
  if (best->partner != s_id) return;
  // The first way to answer needn't be the nearest: a VPN is quicker than a broadcast by Wi-Fi, which waits for those that sleep
  if (!net::Nearness(s_other.at) && now - s_other.since < NEARER_WAY) return;
  Log("link cable: to %s, port %d", AddressText(s_other.at), int(ntohs(s_other.at.sin_port)));
  s_stage = Stage::Starting;
  s_since = now;
  Tell(now);
  if (!twin::Start(s_game.image.string(), DiscWith(s_other.disc), s_game.folder, s_other.settings.players, TwinSettings()))
    Part("the other player's console can't be started", 10'000);
}

// ---- the consoles change places

void StartMoving(uint32_t number)
{
  // Its game goes on seeing the other one meanwhile
  const uint8_t lines = number > 1 ? g_sio.GetRemoteLines() : s_other.lines;
  cable::Disconnect();
  g_sio.Expect(lines);
  input::Fix(nullptr);
  s_stage = Stage::Moving;
  s_number = number;
  s_since = s_moving_since = Milli();
  s_move = false;
  core::DrawAsTheOther(true);
  if (!core::Take(&s_mine)) return Part("the console can't be copied", 10'000);
  mz_ulong size = mz_compressBound(mz_ulong(s_mine.data.size()));
  s_out.resize(size);
  if (mz_compress2(s_out.data(), &size, s_mine.data.data(), mz_ulong(s_mine.data.size()), MZ_BEST_SPEED) != MZ_OK) return Part("the console can't be packed", 10'000);
  s_out.resize(size);
  s_mine_packed = {uint32_t(size), uint32_t(s_mine.data.size()), XXH64(s_mine.data.data(), s_mine.data.size(), 0), s_mine.tray_open};
  s_out_there.assign((size + CHUNK - 1) / CHUNK, false);
  s_out_sent.assign(s_out_there.size(), 0);
  s_out_next = s_in_next = 0;
  s_most_under_way = 64;
  s_fewer_at = 0;
  s_in.clear();
  s_in_here.clear();
  s_in_begun = s_in_whole = false;
  Tell(s_since);
}

void Move()
{
  if (!s_in_begun)
  {
    const Packed& theirs = s_other.packed;
    if (s_other.number != s_number || s_other.stage < Stage::Moving || !theirs.size) return;
    if (theirs.size > MOST_PACKED || theirs.whole > System::MAX_SAVE_STATE_SIZE || !theirs.whole) return Part("its console is too large", 60'000);
    s_in_packed = theirs;
    s_in.assign(theirs.size, 0);
    s_in_here.assign((theirs.size + CHUNK - 1) / CHUNK, false);
    s_in_begun = true;
  }
  if (!s_in_whole)
  {
    if (s_in_next < s_in_here.size()) return;
    core::Copy copy;
    mz_ulong size = s_in_packed.whole;
    copy.data.resize(size);
    copy.tray_open = s_in_packed.tray_open;
    if (mz_uncompress(copy.data.data(), &size, s_in.data(), mz_ulong(s_in.size())) != MZ_OK || size != copy.data.size() ||
        XXH64(copy.data.data(), copy.data.size(), 0) != s_in_packed.sum)
      return Part("its console came broken", 10'000);
    s_in_whole = true;
    twin::Load(copy, s_number);
  }
  if (twin::Failed()) return Part("its console can't be taken over", 60'000);
  if (!twin::Loaded(s_number)) return;

  // This one starts from what the other computer has of it, to the bit
  std::string disc;
  int part = 0;
  core::DiscFile(&disc, &part);
  if (!core::Put(s_mine, disc, part)) return Part("the console can't be started again", 60'000);
  s_frame = s_made = s_heard = 0;
  s_counted_wait = false;
  s_their_sums.clear();
  s_last_sum = 0;
  s_my_sum = {};
  s_ahead = s_their_ahead = 0;
  s_frame_at = 0;
  s_waits = s_their_waits = s_their_waits_seen = 0;
  s_least_spare = 99;
  s_spare = s_their_spare = 0;
  s_traffic_at = 0;
  if (s_number == 1) s_delay = std::clamp(LEAST_DELAY + int(s_trip / 2 / (1000 / core::Rate()) + 0.3), LEAST_DELAY, MOST_DELAY), s_checked = s_waits_total = s_tries = 0;
  twin::Connect([](int waited) {
    Pump();
    const uint64_t now = Milli();
    if (now - s_pads_sent >= 8) SendPads(now);
    return !watch::Ending() && !s_bye && !s_move && waited < int(GONE) && now - s_other.heard < GONE && twin::Lives();
  });
  s_stage = Stage::Loaded;
  Tell(Milli());
}

// ---- running

void CheckSums()
{
  while (!s_their_sums.empty())
  {
    uint64_t sum;
    if (!twin::SumOf(s_their_sums.front().frame, &sum)) return;
    const twin::Sum theirs = s_their_sums.front();
    s_their_sums.erase(s_their_sums.begin());
    ++s_checked;
    if (sum == theirs.sum) continue;
    Log("warning link cable: the consoles went apart at frame %u", theirs.frame);
    if (++s_tries > MOST_TRIES) s_bye = true;
    else s_move = true;
    s_their_sums.clear();
    return;
  }
}

// More frames of delay while the other one has to wait for buttons, and fewer when they come early
void AdjustDelay(uint64_t now)
{
  if (now - s_running_since < 1000) s_their_waits_seen = s_their_waits;
  const uint32_t waits = s_their_waits - s_their_waits_seen;
  // A computer that is too slow, or a hitch, isn't helped by it
  const int most = std::min(MOST_DELAY, 3 + int(s_trip / (1000 / core::Rate())));
  if (waits >= 2 && now - s_delay_changed > 400 && s_delay < most)
  {
    ++s_delay;
    Log("link cable: %d frames of delay, a message takes %.1f ms there and back", s_delay, s_trip);
  }
  else if (now - s_delay_changed > (s_their_spare >= 4 ? 1500 : 8000) && !waits && s_their_spare >= 2 && s_delay > LEAST_DELAY)
  {
    --s_delay;
    Log("link cable: %d frames of delay", s_delay);
  }
  else
  {
    if (now - s_delay_changed > 3000 && waits) s_their_waits_seen = s_their_waits, s_delay_changed = now;
    return;
  }
  s_their_waits_seen = s_their_waits;
  s_delay_changed = now;
}

} // namespace

namespace {

bool SwitchOn(uint64_t now)
{
  if (now < s_not_before) return false;
  s_was_quiet = false;
  Log("link cable: the game uses it");
  if (!net::Open(Get("lan_peers")))
  {
    s_not_before = now + 30'000;
    return false;
  }
  if (s_discs.empty()) s_discs = s_summing.get();
  NewId();
  Forget();
  s_stage = Stage::Searching;
  s_since = s_port_off = now;
  return true;
}

// The game looks who is there, in the middle of a frame. Many do it once, before they show themselves, and the second to
// look has to see the first
void Look()
{
  const uint64_t start = Milli();
  s_looked_at = start;
  if (s_stage != Stage::Off || (s_was_quiet && g_sio.GetActivity() == s_quiet_at) || !SwitchOn(start)) return;
  uint64_t look_for = LOOK_FOR;
  for (uint64_t now = start; now - start < look_for && !watch::Ending(); now = Milli())
  {
    if (now - s_told >= 25) Tell(now);
    net::Wait(5);
    Pump();
    for (const auto& [id, other] : s_others)
      if (!other.partner && other.lines & 3)
      {
        Log("link cable: %s waits", AddressText(other.at));
        g_sio.Expect(other.lines);
        s_expecting = true;
        return;
      }
      // Both look at once: one goes first, and the other sees it
      else if (!other.partner && s_id < id) return Tell(now);
      else if (!other.partner) look_for = LOOK_ON;
  }
}

} // namespace

void Open(const Game& game)
{
  s_game = game;
  s_on = On("link_cable");
  if (!s_on) return;
  s_summing = std::async(std::launch::async, [discs = s_game.discs] {
    std::vector<uint64_t> all;
    for (const auto& [path, part] : discs) all.push_back(Fingerprint(path, part));
    return all;
  });
  g_sio.SetLook(Look);
}

void Close()
{
  if (s_stage > Stage::Searching) Part("this one ends", 0);
  if (s_stage != Stage::Off) SwitchOff();
}

void Update(bool runs)
{
  if (!s_on) return;
  if (s_stage == Stage::Off)
  {
    if (!g_sio.InUse() || (s_was_quiet && g_sio.GetActivity() == s_quiet_at) || !SwitchOn(Milli())) return;
  }
  // With the menu open the other one would have to wait
  s_may_call = runs || s_stage > Stage::Searching;
  Pump();
  const uint64_t now = Milli(); // not before what was just heard

  if (g_sio.InUse() || now - s_looked_at < 1000 || s_stage == Stage::Moving) s_port_off = now;
  else if (s_stage == Stage::Searching && now - s_port_off > PORT_OFF)
  {
    Log("link cable: the game no longer uses it");
    return SwitchOff();
  }

  if (s_stage > Stage::Searching)
  {
    if (s_bye) return Part("the other one has left", 0);
    if (now - s_other.heard > GONE) return Part("the other one doesn't answer", 0);
    if (!twin::Lives()) return Part("the other player's console stopped", 10'000);
    if (s_stage < Stage::Running && now - s_since > STARTING) return Part("it took too long", 5000);
  }
  switch (s_stage)
  {
    case Stage::Searching:
      if (s_may_call) Choose(now);
      // The one that was there has gone again
      if (s_expecting && s_stage == Stage::Searching && now - s_looked_at > 2000 * SLOWER) s_expecting = false, g_sio.Unplug();
      if (s_stage == Stage::Searching && (now - s_told >= CALL_EVERY || g_sio.GetLines() != s_told_lines)) Tell(now);
      break;
    case Stage::Starting:
    case Stage::Ready:
      if (s_other.partner != s_id && now - s_since > 2000 * SLOWER) return Part("the other one found someone else", 0);
      if (twin::Ready()) s_stage = Stage::Ready;
      if (s_stage == Stage::Ready && s_other.stage >= Stage::Ready) StartMoving(1);
      break;
    case Stage::Moving: Move(); break;
    case Stage::Loaded:
      if (s_other.stage >= Stage::Loaded && s_other.number == s_number)
      {
        s_stage = Stage::Running;
        s_running_since = s_delay_changed = now;
        Log("link cable: in, %d frames of delay, %u KB in %d ms and %.1f ms there and back", s_delay, s_mine_packed.size / 1024, int(now - s_moving_since), s_trip);
      }
      break;
    case Stage::Running:
      if (!cable::Connected() && !s_move) return Part("it was pulled out", 0);
      CheckSums();
      if (s_bye) return Part("the consoles don't stay together", 60'000);
      if (s_move) return StartMoving(s_number + 1);
      AdjustDelay(now);
      if (const uint32_t traffic = cable::Traffic(); traffic != s_traffic || !s_traffic_at) s_traffic = traffic, s_traffic_at = now;
      else if (now - s_traffic_at > QUIET)
      {
        s_was_quiet = true;
        s_quiet_at = g_sio.GetActivity();
        Part("nothing goes through it any more", 0);
        return SwitchOff();
      }
      break;
    default: break;
  }
  if (s_stage >= Stage::Moving)
  {
    if (s_out_next < s_out_there.size()) SendData(now);
    if (s_owe_got) SendGot();
  }
  if (s_stage > Stage::Searching && s_stage < Stage::Running && now - s_told >= TELL_EVERY) Tell(now);
}

// What is held now counts some frames later, here as there
void TakeHeld()
{
  if (s_made > s_frame + uint32_t(s_delay)) return;
  const Pads held = input::Now();
  while (s_made <= s_frame + uint32_t(s_delay)) s_pads[s_made++ % PADS] = held;
}

bool CanRun()
{
  if (s_stage == Stage::Searching && s_expecting)
  {
    net::Wait(5);
    return false;
  }
  if (s_stage < Stage::Starting) return true;
  const uint64_t start = Milli();
  for (;;)
  {
    // It may be running only since the last time round
    if (s_stage == Stage::Running && s_made <= s_frame + uint32_t(s_delay)) TakeHeld(), SendPads(Milli());
    if (s_stage == Stage::Running && s_made - s_heard < UNHEARD && twin::FarEnough(core::Rate())) return true;
    const uint64_t now = Milli();
    if (s_stage == Stage::Running)
    {
      if (!s_counted_wait) s_counted_wait = true, ++s_waits, ++s_waits_total;
      if (now - s_pads_sent >= 8) SendPads(now);
    }
    s_waited = true;
    if (now - start >= 10) return false;
    net::Wait(2);
    Update(true);
    if (s_stage < Stage::Starting) return true;
  }
}

void Begin()
{
  if (s_stage != Stage::Running) return;
  const uint64_t now = Milli();
  s_counted_wait = false;
  s_frame_at = now;
  s_least_spare = std::min(s_least_spare, int(twin::Given()) - int(s_frame) - 1);
  if (s_frame % 128 == 127) s_spare = s_least_spare, s_least_spare = 99;
  input::Fix(&s_pads[s_frame % PADS]);
}

void Done()
{
  if (s_stage != Stage::Running) return;
  if (s_frame % twin::SUM_EVERY == 0) s_my_sum = {s_frame, core::Sum()};
  ++s_frame;
}

bool Linked() { return s_stage >= Stage::Starting; }

// Both measure it, and what both find too much is only the way of the messages
double Ahead() { return (s_ahead - s_their_ahead) / 2; }
double Stretch() { return s_stage == Stage::Running ? std::clamp(Ahead() - 0.1, 0.0, 2.0) * 0.03 : 0; }

bool Waited()
{
  const bool waited = s_waited;
  s_waited = false;
  return waited;
}

void Report()
{
  Log("link cable: frame %u, %d frames of delay, waited %llu times, the other %u, %.1f ms there and back, %.1f frames ahead, %llu checks, %u times apart",
      s_frame, s_delay, static_cast<unsigned long long>(s_waits_total), s_their_waits, s_trip, (s_ahead - s_their_ahead) / 2, static_cast<unsigned long long>(s_checked), s_tries);
}

} // namespace pogue::link
