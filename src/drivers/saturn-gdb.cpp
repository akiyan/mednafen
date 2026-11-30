// SPDX-License-Identifier: GPL-2.0-or-later
#include "saturn-gdb.h"

#include <cerrno>

#if defined(WANT_SS_EMU) && defined(WANT_DEBUGGER) && !defined(WIN32)
#include <mednafen/ss/ss.h>

#include <cstdio>
#include <poll.h>
#include <unistd.h>

namespace
{
constexpr size_t PacketSize = 0x1000;
constexpr unsigned RegisterCount = 23;

void AppendByte(std::string& s, uint8 value)
{
 static const char hex[] = "0123456789abcdef";
 s += hex[value >> 4];
 s += hex[value & 15];
}

void AppendRegister(std::string& s, unsigned reg)
{
 const uint32 value = MDFN_IEN_SS::SS_GDBGetRegister(reg);
 for(int shift = 24; shift >= 0; shift -= 8)
  AppendByte(s, value >> shift);
}

bool ReadHex(const std::string& packet, size_t begin, size_t end, uint32& value)
{
 if(begin >= end || end - begin > 8)
  return false;

 value = 0;
 for(size_t i = begin; i < end; i++)
 {
  const unsigned c = packet[i];
  unsigned digit;
  if(c >= '0' && c <= '9')
   digit = c - '0';
  else if(c >= 'a' && c <= 'f')
   digit = c - 'a' + 10;
  else if(c >= 'A' && c <= 'F')
   digit = c - 'A' + 10;
  else
   return false;
  value = (value << 4) | digit;
 }
 return true;
}

bool ReadPair(const std::string& packet, size_t begin, uint32& address, uint32& length)
{
 const size_t comma = packet.find(',', begin);
 return comma != std::string::npos &&
        ReadHex(packet, begin, comma, address) && ReadHex(packet, comma + 1, packet.size(), length);
}
}

SaturnGDB* SaturnGDB::active = nullptr;

int SaturnGDB::ReserveStdout()
{
 const int fd = dup(STDOUT_FILENO);
 if(fd < 0)
  return -1;
 if(dup2(STDERR_FILENO, STDOUT_FILENO) < 0)
 {
  const int error = errno;
  close(fd);
  errno = error;
  return -1;
 }
 return fd;
}

SaturnGDB::SaturnGDB(int fd, bool (*stop_requested)(), bool loaded_state)
 : output(fd), interrupted(stop_requested), connected(fd >= 0), instructions_to_decode(loaded_state ? 2 : 0)
{
 if(connected)
 {
  active = this;
  MDFN_IEN_SS::SS_SetGDBHook(Hook);
 }
}

SaturnGDB::~SaturnGDB()
{
 if(active == this)
 {
  MDFN_IEN_SS::SS_SetGDBHook(nullptr);
  active = nullptr;
 }
}

void SaturnGDB::Hook(uint32 pc)
{
 active->OnInstruction(pc);
}

// -1 denotes a closed connection and -2 denotes no input available.
int SaturnGDB::ReadByte(bool wait)
{
 while(!interrupted())
 {
  pollfd pfd{STDIN_FILENO, POLLIN, 0};
  const int ready = poll(&pfd, 1, wait ? 100 : 0);
  if(ready < 0 && errno != EINTR)
   break;
  if(ready > 0)
  {
   uint8 byte;
   const auto size = read(STDIN_FILENO, &byte, 1);
   if(size == 1)
    return byte;
   if(size == 0 || errno != EINTR)
    break;
  }
  if(!wait)
   return -2;
 }
 return -1;
}

bool SaturnGDB::Write(const std::string& data)
{
 size_t sent = 0;
 while(sent < data.size())
 {
  const auto size = write(output, data.data() + sent, data.size() - sent);
  if(size > 0)
   sent += size;
  else if(size == 0 || errno != EINTR)
   return false;
 }
 return true;
}

bool SaturnGDB::ReadPacket(std::string& packet)
{
 for(int c; (c = ReadByte(true)) >= 0;)
 {
  if(c == '-')
  {
   if(!Write(last_frame))
    return false;
   continue;
  }
  if(c != '$')
   continue;

  uint8 checksum = 0;
  packet.clear();
  while((c = ReadByte(true)) >= 0 && c != '#')
  {
   checksum += c;
   // Store one excess byte so oversized packets cannot pass validation.
   if(packet.size() <= PacketSize)
    packet += static_cast<char>(c);
  }
  if(c < 0)
   return false;
  const int hi = ReadByte(true);
  const int lo = ReadByte(true);
  if(hi < 0 || lo < 0)
   return false;
  const std::string digits{static_cast<char>(hi), static_cast<char>(lo)};
  uint32 received;
  const bool valid = packet.size() <= PacketSize && ReadHex(digits, 0, 2, received) && received == checksum;
  if(!Write(valid ? "+" : "-"))
   return false;
  if(valid)
   return true;
 }
 return false;
}

bool SaturnGDB::Reply(const std::string& payload)
{
 uint8 checksum = 0;
 for(const unsigned char c : payload)
  checksum += c;
 last_frame = "$" + payload + "#";
 AppendByte(last_frame, checksum);
 return Write(last_frame);
}

std::string SaturnGDB::Dispatch(const std::string& packet)
{
 if(packet == "?")
  return stopped_by_interrupt ? "S02" : "S05";
 if(packet.compare(0, 10, "qSupported") == 0)
  return "PacketSize=1000";
 if(packet == "qAttached")
  return "1";
 if(packet == "qC")
  return "QC1";
 if(packet == "qfThreadInfo")
  return "m1";
 if(packet == "qsThreadInfo")
  return "l";
 if(packet == "Hc-1" || packet == "Hc0" || packet == "Hc1" ||
    packet == "Hg0" || packet == "Hg1" || packet == "T1" || packet == "D")
  return "OK";

 std::string answer;
 if(packet == "g")
 {
  for(unsigned reg = 0; reg < RegisterCount; reg++)
   AppendRegister(answer, reg);
 }
 else if(!packet.empty() && packet[0] == 'p')
 {
  uint32 reg;
  if(!ReadHex(packet, 1, packet.size(), reg) || reg >= RegisterCount)
   return "E01";
  AppendRegister(answer, reg);
 }
 else if(!packet.empty() && packet[0] == 'm')
 {
  uint32 address, length;
  if(!ReadPair(packet, 1, address, length) || length > PacketSize / 2 ||
     (length && length - 1 > UINT32_MAX - address))
   return "E01";
  answer.reserve(length * 2);
  for(uint32 i = 0; i < length; i++)
  {
   uint8 value;
   if(!MDFN_IEN_SS::SS_GDBPeekByte(address + i, value))
    return "E01";
   AppendByte(answer, value);
  }
 }
 else if(packet.compare(0, 3, "Z0,") == 0 || packet.compare(0, 3, "z0,") == 0 ||
         packet.compare(0, 3, "Z1,") == 0 || packet.compare(0, 3, "z1,") == 0)
 {
  uint32 address, length;
  if(!ReadPair(packet, 3, address, length) || (address & 1) || length != 2)
   return "E01";
  if(packet[0] == 'Z')
   breakpoints.insert(address);
  else
   breakpoints.erase(address);
  return "OK";
 }
 return answer;
}

void SaturnGDB::OnInstruction(uint32 pc)
{
 if(!connected)
  return;
 if(instructions_to_decode)
 {
  // A state from the non-debug interpreter can have stale PC_ID and PC_IF.
  --instructions_to_decode;
  return;
 }

 bool interrupt = false;
 if(until_poll == 0)
 {
  until_poll = 4096;
  // Keep the first packet for the stopped-command loop below.
  if(!initial_stop)
  {
   const int input = ReadByte(false);
   if(input == -1)
   {
    connected = false;
    return;
   }
   interrupt = input == 3;
  }
 }
 --until_poll;

 if(!initial_stop && !single_step && !interrupt && !breakpoints.count(pc))
  return;
 stopped_by_interrupt = interrupt;
 if(!initial_stop && !Reply(interrupt ? "S02" : "S05"))
 {
  connected = false;
  return;
 }
 initial_stop = false;
 for(std::string packet; ReadPacket(packet);)
 {
  if(packet == "c" || packet == "s")
  {
   // Returning executes the instruction at this PC before we test it again.
   single_step = packet == "s";
   return;
  }
  if(packet == "k" || !Reply(Dispatch(packet)) || packet == "D")
   break;
 }
 connected = false;
}
#else
int SaturnGDB::ReserveStdout()
{
 errno = ENOSYS;
 return -1;
}
#endif
