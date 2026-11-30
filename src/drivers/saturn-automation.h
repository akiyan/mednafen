// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef MDFN_DRIVERS_SATURN_AUTOMATION_H
#define MDFN_DRIVERS_SATURN_AUTOMATION_H

struct SaturnAutomationOptions
{
 char* frames = nullptr;
 char* input = nullptr;
 char* snapshot = nullptr;
 char* load_state = nullptr;
 char* save_state = nullptr;
 int gdb = 0;
};

bool SaturnAutomation_Run(const SaturnAutomationOptions& options, const char* path,
                          const char* mov, const char* wav, int medium, int gdb_fd, bool (*interrupted)());

#endif
