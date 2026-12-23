// Short messages between copies of this program: on this computer, its networks, and wherever else it can reach.
#pragma once

#include <netinet/in.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pogue::net {

constexpr size_t MOST = 1400; // bytes in one; up to 1252 fit in one packet of a VPN

using Address = sockaddr_in;

inline bool Same(const Address& a, const Address& b) { return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port; }

// Nothing is open until this; each copy on a computer has a port of its own
// `peers`: addresses or names that can't be found, with commas between
bool Open(const std::string& peers);
void Close();
bool IsOpen();

void Send(const Address& to, const std::vector<uint8_t>& message);
// To every copy that may be there
void SendToAll(const std::vector<uint8_t>& message);
// 2: on this computer, 1: in one of its networks, 0: further away, or in a VPN
int Nearness(const Address& at);
// The next that is there, false: none
bool Receive(std::vector<uint8_t>* message, Address* from);
// Until there is one, or that long
void Wait(int milliseconds);

// Numbers in messages, the same on every computer
class Writer
{
public:
  template <typename T> Writer& Put(T value)
  {
    for (size_t i = 0; i < sizeof(T); ++i) data.push_back(uint8_t(uint64_t(value) >> (8 * i)));
    return *this;
  }
  std::vector<uint8_t> data;
};
class Reader
{
public:
  Reader(const std::vector<uint8_t>& data) : data_(data) {}
  // Past the end there are zeros, and Good says so
  template <typename T> T Get()
  {
    uint64_t value = 0;
    if (data_.size() - at_ < sizeof(T)) at_ = data_.size(), good_ = false;
    else
      for (size_t i = 0; i < sizeof(T); ++i) value |= uint64_t(data_[at_++]) << (8 * i);
    return T(value);
  }
  bool Good() const { return good_; }
  size_t Left() const { return data_.size() - at_; }
  const uint8_t* Rest() const { return data_.data() + at_; }

private:
  const std::vector<uint8_t>& data_;
  size_t at_ = 0;
  bool good_ = true;
};

} // namespace pogue::net
