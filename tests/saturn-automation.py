#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Smoke-test the Saturn SDL driver with generated firmware and a data track."""

import argparse
import os
from pathlib import Path
import shlex
import struct
import subprocess
from tempfile import TemporaryDirectory


def run(command, profile, expected_exit=0):
    env = dict(os.environ, MEDNAFEN_HOME=str(profile), SDL_VIDEODRIVER="unavailable")
    env.pop("MEDNAFEN_ALLOWMULTI", None)
    result = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, timeout=30, check=False)
    if result.returncode != expected_exit:
        raise RuntimeError(f"Expected exit {expected_exit}, got {result.returncode}\n{result.stdout}")
    return result.stdout


def check(mednafen, gdb, work):
    bios = work / "firmware.bin"
    rom = bytearray(512 * 1024)
    struct.pack_into(">II", rom, 0, 0x100, 0x06001000)  # Reset PC and stack pointer.
    # mov #0x12,r0; add #1,r0; bra 0x102; nop
    struct.pack_into(">HHHH", rom, 0x100, 0xE012, 0x7001, 0xAFFD, 0x0009)
    bios.write_bytes(rom)
    (work / "fixture.bin").write_bytes(bytes(32 * 2048))
    disc = work / "fixture.cue"
    disc.write_text('FILE "fixture.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n', encoding="ascii")
    media = ["-ss.bios_jp", str(bios), "-ss.bios_sanity", "0", str(disc)]

    script = work / "input.txt"
    script.write_text("# FRAME DURATION BUTTON\n0 2 A+DOWN\n3 1 START\n", encoding="ascii")
    snapshot = work / "final.png"
    state = work / "final.mc"
    log = run([mednafen, "-ss.batch-frames", "4", "-ss.input-script", str(script),
               "-ss.snapshot", str(snapshot), "-ss.save-state", str(state), *media], work / "replay")
    assert "Completed 4 Saturn frames." in log, log
    assert snapshot.read_bytes().startswith(b"\x89PNG\r\n\x1a\n")
    run([mednafen, "-ss.batch-frames", "2", "-ss.load-state", str(state), *media], work / "resume")

    script.write_text("0 2 A\n1 1 B\n", encoding="ascii")
    log = run([mednafen, "-ss.batch-frames", "4", "-ss.input-script", str(script), *media],
              work / "bad-input", expected_exit=1)
    assert f"{script}:2:" in log, log

    if gdb:
        target = shlex.join([mednafen, "-ss.gdb-stdio", *media])
        log = run([gdb, "-nx", "-batch", "-ex", "set architecture sh2", "-ex", "set endian big",
                   "-ex", f"target remote | exec {target}",
                   "-ex", 'printf "initial=0x%x opcode=0x%x\\n", $pc, *(unsigned short *)$pc',
                   "-ex", "stepi",
                   "-ex", 'printf "step=0x%x r0=0x%x\\n", $pc, $r0',
                   "-ex", "tbreak *0x104", "-ex", "continue",
                   "-ex", 'printf "break=0x%x r0=0x%x\\n", $pc, $r0',
                   "-ex", "detach"], work / "gdb")
        for expected in ("initial=0x100 opcode=0xe012", "step=0x102 r0=0x12", "break=0x104 r0=0x13"):
            assert expected in log, log


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mednafen", type=Path)
    parser.add_argument("--gdb", help="path or name of a GDB with SH-2 support")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="mednafen-saturn-") as directory:
        check(str(args.mednafen.resolve(strict=True)), args.gdb, Path(directory))
    print("Saturn automation smoke test passed.")
