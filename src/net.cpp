#include "net.h"

#include "common.h"
#include "peers.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace pogue::net {

namespace {

constexpr uint16_t FIRST_PORT = 45380;
constexpr int PORTS = 8;     // so many copies on one computer

int s_socket = -1;
uint16_t s_port;

Address To(uint32_t address, uint16_t port)
{
  Address to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = htonl(address);
  return to;
}

} // namespace

bool Open(const std::string& peers)
{
  if (s_socket >= 0) return true;
  s_socket = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (s_socket < 0) return false;
  const int on = 1, fragments = IP_PMTUDISC_DONT, space = 1 << 20, quick = 0xB8, first = 6;
  setsockopt(s_socket, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
  setsockopt(s_socket, SOL_SOCKET, SO_RCVBUF, &space, sizeof space);
  // A way with smaller packets may cut it up, and Wi-Fi sends it ahead of what can wait
  setsockopt(s_socket, IPPROTO_IP, IP_MTU_DISCOVER, &fragments, sizeof fragments);
  setsockopt(s_socket, IPPROTO_IP, IP_TOS, &quick, sizeof quick);
  setsockopt(s_socket, SOL_SOCKET, SO_PRIORITY, &first, sizeof first); // after that, which sets another
  s_port = 0;
  for (int i = 0; i < PORTS && !s_port; ++i)
  {
    const Address here = To(INADDR_ANY, uint16_t(FIRST_PORT + i));
    if (!bind(s_socket, reinterpret_cast<const sockaddr*>(&here), sizeof here)) s_port = uint16_t(FIRST_PORT + i);
  }
  if (!s_port)
  {
    Log("warning link cable: no port: %s", std::strerror(errno));
    Close();
    return false;
  }
  Log("link cable: UDP port %d", int(s_port));
  const PeersSetup setup{peers.c_str(), FIRST_PORT, PORTS, [](const char* line) { Log("link cable: %s", line); }};
  peers_start(&setup);
  return true;
}

void Close()
{
  peers_stop();
  if (s_socket >= 0) close(s_socket);
  s_socket = -1;
}

bool IsOpen() { return s_socket >= 0; }

void Send(const Address& to, const std::vector<uint8_t>& message)
{
  sendto(s_socket, message.data(), message.size(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

void SendToAll(const std::vector<uint8_t>& message)
{
  const auto send_each = [](void* user, const sockaddr_in* to) {
    Address at = *to;
    for (int i = 0; i < PORTS; ++i) at.sin_port = htons(uint16_t(FIRST_PORT + i)), Send(at, *static_cast<const std::vector<uint8_t>*>(user));
  };
  void* const what = const_cast<std::vector<uint8_t>*>(&message);
  for (int i = 0; i < PORTS; ++i)
    if (FIRST_PORT + i != s_port) Send(To(INADDR_LOOPBACK, uint16_t(FIRST_PORT + i)), message);
  // Broadcasts are lost easily, so they go out every time; the rest at its own pace. In a large network without them that is
  // each computer's first port, and the others by turns, which takes a minute. The second copy on a computer, or one that is
  // left there when the first has ended, is to be found as soon as the first
  const auto greet = [](void* user, const sockaddr_in* to) {
    Address at = *to;
    const auto& what = *static_cast<const std::vector<uint8_t>*>(user);
    Send(at, what);
    if (ntohs(at.sin_port) == FIRST_PORT) at.sin_port = htons(FIRST_PORT + 1), Send(at, what);
  };
  peers_broadcast(send_each, what);
  peers_greet(false, greet, what);
}

int Nearness(const Address& at) { return peers_here(at.sin_addr.s_addr) ? 2 : peers_in_broadcast(at.sin_addr.s_addr) ? 1 : 0; }

bool Receive(std::vector<uint8_t>* message, Address* from)
{
  for (int tries = 0; tries < 256 && s_socket >= 0; ++tries)
  {
    message->resize(MOST + 1);
    socklen_t size = sizeof *from;
    const ssize_t got = recvfrom(s_socket, message->data(), message->size(), 0, reinterpret_cast<sockaddr*>(from), &size);
    if (got < 0)
    {
      if (errno == EINTR || errno == ECONNREFUSED) continue;
      return false;
    }
    if (size_t(got) > MOST || size < sizeof *from || from->sin_family != AF_INET) continue;
    message->resize(size_t(got));
    return true;
  }
  return false;
}

void Wait(int milliseconds)
{
  pollfd one{s_socket, POLLIN, 0};
  poll(&one, 1, milliseconds);
}

} // namespace pogue::net
