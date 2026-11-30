# Saturn batch replay and SH-2 debugging

Automate the Saturn console module with a local firmware image and disc. Use a separate
`MEDNAFEN_HOME` for each run to isolate settings, RTC data and backup RAM.

## Batch replay

```sh
MEDNAFEN_HOME="$PWD/run/profile" mednafen -ss.batch-frames 600 \
  -ss.bios_jp /path/to/firmware.bin -ss.input-script input.txt \
  -ss.snapshot "$PWD/run/final.png" -ss.save-state "$PWD/run/final.mc" \
  /path/to/disc.cue
```

Put `-ss.batch-frames COUNT` first and the media path last. Mednafen runs the specified
number of frames without a window or a real-time clock throttle. `-qtrecord FILE`
records video and audio at emulated speed. `-soundrecord FILE` writes WAV audio.
`-ss.load-state FILE` starts from an existing state with the same media, firmware and
input devices. By default the Saturn RTC starts at 2000-01-01 00:00:00. The
`ss.smpc.autortc` setting controls clock initialization. Loading a state restores its RTC.

An input script holds buttons on the first digital gamepad. Each line gives the frame,
hold duration in frames and buttons. Frame 0 is the first frame after loading the game or
state. Put the holds in order with no overlap. The pad is released in gaps.
Use `+` to hold multiple buttons together and `#` to start a comment.

```text
# FRAME DURATION BUTTON[+BUTTON]
120 12 START
240 6 DOWN+A
```

Button names are `UP DOWN LEFT RIGHT START A B C X Y Z L R`.

## GDB over a local pipe

Build with Saturn and the debugger enabled. On POSIX hosts, use a GDB with SH-2 support.
Put `-ss.gdb-stdio` first in the Mednafen command.

```sh
export MEDNAFEN_HOME="$PWD/debug/profile"
gdb-multiarch -nx -ex 'set architecture sh2' -ex 'set endian big' \
  -ex 'target remote | exec mednafen -ss.gdb-stdio -ss.bios_jp /path/to/firmware.bin /path/to/disc.cue'
```

The target exposes the master SH-2. Use `info registers`, `x`, `break`, `continue` and
`stepi`. Memory reads cover the BIOS and both work RAM ranges, including their
cache-through aliases. Registers and memory are read-only. Control-C pauses execution
and `detach` ends the session. Mednafen writes its diagnostics to stderr.
Use `-ss.input-script FILE` or `-ss.load-state FILE` to debug a replay or checkpoint.
A loaded checkpoint advances the master SH-2 twice before the first stop to refresh the decoded PC.

Run `python3 tests/saturn-automation.py /path/to/mednafen --gdb gdb-multiarch`
from this checkout to smoke-test batch replay and GDB with generated test firmware.
