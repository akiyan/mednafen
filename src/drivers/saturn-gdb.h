// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef MDFN_DRIVERS_SATURN_GDB_H
#define MDFN_DRIVERS_SATURN_GDB_H

#include <mednafen/types.h>

#if defined(WANT_SS_EMU) && defined(WANT_DEBUGGER) && !defined(WIN32)
#include <set>
#include <string>

class SaturnGDB
{
 public:
 static int ReserveStdout();
 SaturnGDB(int output, bool (*interrupted)(), bool loaded_state);
 ~SaturnGDB();
 bool Connected() const { return connected; }

 private:
 int output;
 bool (*interrupted)();
 bool connected;
 bool initial_stop = true;
 bool single_step = false;
 bool stopped_by_interrupt = false;
 unsigned until_poll = 0;
 unsigned instructions_to_decode;
 std::set<uint32> breakpoints;
 std::string last_frame;

 static SaturnGDB* active;
 static void Hook(uint32 pc);
 void OnInstruction(uint32 pc);
 int ReadByte(bool wait);
 bool Write(const std::string& data);
 bool ReadPacket(std::string& packet);
 bool Reply(const std::string& payload);
 std::string Dispatch(const std::string& packet);
};
#else
class SaturnGDB
{
 public:
 static int ReserveStdout();
 SaturnGDB(int, bool (*)(), bool) {}
 bool Connected() const { return false; }
};
#endif

#endif
