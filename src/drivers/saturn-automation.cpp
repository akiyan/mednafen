// SPDX-License-Identifier: GPL-2.0-or-later
#include "main.h"
#include <mednafen/NativeVFS.h>
#include <mednafen/video/png.h>
#ifdef WANT_SS_EMU
#include <mednafen/ss/ss.h>
#include <mednafen/ss/smpc.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <locale>
#include <sstream>

#include "saturn-automation.h"
#include "saturn-gdb.h"
#include "rmdui.h"

using namespace Mednafen;

namespace
{
struct Press
{
 uint64 first;
 uint64 end;
 uint16 mask;
};

bool ParseFrame(const std::string& field, uint64& value)
{
 if(field.empty() || field.find_first_not_of("0123456789") != std::string::npos)
  return false;

 errno = 0;
 value = std::strtoull(field.c_str(), nullptr, 10);
 return errno == 0;
}

uint16 ParseButtons(const std::string& field, const IDIISG& layout)
{
 uint16 mask = 0;
 size_t begin = 0;
 do
 {
  const size_t end = field.find('+', begin);
  auto name = field.substr(begin, end == std::string::npos ? end : end - begin);
  if(name.empty() || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos)
   return 0;
  if(name == "L" || name == "R")
   name += 'S';
  else if(name == "LS" || name == "RS")
   return 0;
  for(auto& ch : name)
   ch += 'a' - 'A';

  const auto button = std::find_if(layout.begin(), layout.end(), [&](const InputDeviceInputInfoStruct& input)
  {
   return input.Type == IDIT_BUTTON && name == input.SettingName;
  });
  if(button == layout.end() || (mask & (1U << button->BitOffset)))
   return 0;
  mask |= 1U << button->BitOffset;
  if(end == std::string::npos)
   break;
  begin = end + 1;
 } while(true);

 return mask;
}

std::vector<Press> ReadScript(const char* path, uint64 limit, const IDIISG& layout)
{
 std::vector<Press> presses;
 if(!path)
  return presses;

 std::ifstream input(path);
 if(!input)
  throw MDFN_Error(0, "Could not open Saturn input script: %s", path);

 std::string line;
 size_t line_number = 0;
 while(std::getline(input, line))
 {
  line_number++;
  const auto comment = line.find('#');
  if(comment != std::string::npos)
   line.resize(comment);
  std::istringstream fields(line);
  fields.imbue(std::locale::classic());
  std::string start, duration, buttons, extra;
  if(!(fields >> start))
   continue;
  Press press{};
  uint64 hold = 0;
  if(!(fields >> duration >> buttons) || (fields >> extra) ||
     !ParseFrame(start, press.first) || !ParseFrame(duration, hold) || !hold ||
     press.first >= limit || hold > limit - press.first ||
     (!presses.empty() && press.first < presses.back().end) ||
     !(press.mask = ParseButtons(buttons, layout)))
   throw MDFN_Error(0, "%s:%zu: expected a non-overlapping FRAME DURATION BUTTON[+BUTTON] within the run", path, line_number);

  press.end = press.first + hold;
  presses.push_back(press);
 }
 if(!input.eof())
  throw MDFN_Error(0, "Error reading Saturn input script: %s", path);
 return presses;
}

struct CloseSaturn
{
 ~CloseSaturn()
 {
  MDFNI_StopAVRecord();
  MDFNI_StopWAVRecord();
  RMDUI_Kill();
  MDFNI_CloseGame();
  CurGame = nullptr;
 }
};

struct Gamepad
{
 uint8* data = nullptr;
 const IDIISG* layout = nullptr;
};

Gamepad ConnectInputs(const MDFNGI& game)
{
 Gamepad pad;
 for(unsigned port = 0; port < game.PortInfo.size(); port++)
 {
  const auto& info = game.PortInfo[port];
  const char* wanted = port == 0 ? "gamepad" : info.DefaultDevice;
  const auto& devices = info.DeviceInfo;
  unsigned type = 0;
  while(type < devices.size() && std::strcmp(devices[type].ShortName, wanted))
   type++;
  if(type == devices.size())
   throw MDFN_Error(0, "Saturn input device is unavailable: %s", wanted);
  auto* data = MDFNI_SetInput(port, type);
  if(port == 0)
  {
   pad.data = data;
   pad.layout = &devices[type].IDII;
  }
 }
 return pad;
}
}

bool SaturnAutomation_Run(const SaturnAutomationOptions& options, const char* path,
                          const char* mov, const char* wav, int medium, int gdb_fd, bool (*interrupted)())
{
 uint64 frames = UINT64_MAX;
 if(!options.gdb && (!options.frames || !ParseFrame(options.frames, frames) || !frames))
  throw MDFN_Error(0, "-ss.batch-frames requires a positive frame count.");
 if(options.gdb && (mov || wav || options.snapshot || options.save_state))
  throw MDFN_Error(0, "Recording, screenshots and final save states require -ss.batch-frames.");

 MDFNGI* game = MDFNI_LoadGame("ss", &NVFS, path);
 if(!game)
  return false;
 const CloseSaturn close_game;
 CurGame = game;
 if(game->GameType == GMT_ARCADE)
  throw MDFN_Error(0, "Saturn automation requires a console game.");

#ifdef WANT_SS_EMU
 if(MDFN_GetSettingB("ss.smpc.autortc"))
 {
  // Initialize the BIOS clock without allowing host time to affect a replay.
  struct tm rtc{};
  rtc.tm_year = 100;
  rtc.tm_mday = 1;
  rtc.tm_wday = 6;
  MDFN_IEN_SS::SMPC_SetRTC(&rtc, MDFN_GetSettingUI("ss.smpc.autortc.lang"));
 }
#endif
 const auto pad = ConnectInputs(*game);
 const auto presses = ReadScript(options.input, frames, *pad.layout);
 RMDUI_Init(game, medium);
 if(options.load_state && !MDFNI_LoadState(options.load_state, nullptr))
  return false;

 const auto rate = (mov || wav) ? MDFN_GetSettingUI("sound.rate") : 0;
 if((mov && !MDFNI_StartAVRecord(mov, rate)) || (wav && !MDFNI_StartWAVRecord(wav, rate)))
  return false;

 const int32 samples = rate / 2; // The core expects room for at least 500 ms.
 std::vector<int16> audio(samples * game->soundchan);
 MDFN_Surface surface(nullptr, game->fb_width, game->fb_height, game->fb_width, MDFN_PixelFormat::ABGR32_8888);
 std::vector<int32> widths(game->fb_height);
 EmulateSpecStruct spec;
 auto press = presses.begin();

 SaturnGDB gdb(gdb_fd, interrupted, options.load_state != nullptr);
 uint64 frame = 0;
 for(; frame < frames && !interrupted() && (!options.gdb || gdb.Connected()); frame++)
 {
  if(press != presses.end() && press->end == frame)
   ++press;
  const uint16 mask = press != presses.end() && press->first <= frame ? press->mask : 0;
  MDFN_en16lsb(pad.data, mask);

  spec = EmulateSpecStruct();
  spec.surface = &surface;
  spec.LineWidths = widths.data();
  // Render both fields when taking the final image on interlaced displays.
  spec.skip = !mov && (!(options.snapshot || options.save_state) || frames - frame > 2);
  spec.SoundRate = rate;
  spec.SoundBuf = samples ? audio.data() : nullptr;
  spec.SoundBufMaxSize = samples;
  MDFNI_Emulate(&spec);
 }

 if(interrupted())
  return false;
 if(options.gdb)
  return true;
 if(options.snapshot)
  PNGWrite(options.snapshot, &surface, spec.DisplayRect, widths.data());
 if(options.save_state && !MDFNI_SaveState(options.save_state, nullptr, &surface, &spec.DisplayRect, widths.data()))
  return false;

 MDFN_printf("Completed %llu Saturn frames.\n", (unsigned long long)frame);
 return true;
}
