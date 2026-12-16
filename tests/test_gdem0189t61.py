#!/usr/bin/env python3
"""The GDEM0189T61 commands and calibration, and an unchanged SPI trace for the 1.54-inch panel."""
import hashlib
from pathlib import Path
import os
import subprocess
import tempfile

from host_build import FAKES, INCLUDES, LIBRARY_FAKES, ROOT, run

# The driver before it knew a second panel. Update only for an intended 1.54-inch change.
WS154_TRACE_SHA256 = "64e777537208b4f229a69134a40547598974270c3e2d5abe528ae6255af9b275"
# OTP programming, gate and source voltages, and the 1.54-inch partial options.
PROHIBITED = {0x03, 0x04, 0x08, 0x0C, 0x2A, 0x30, 0x36, 0x37, 0x39}


def trace(binary, *arguments):
    return subprocess.check_output([binary, *arguments], text=True,
                                   env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})


def parse_trace(trace):
    sections = {}
    for line in trace.splitlines():
        kind, value, *payload = line.split()
        if kind == "S":
            section = value
            sections[section] = []
        else:
            sections[section].append((kind, int(value, 16), payload))
    return sections


def commands(rows):
    return [command for kind, command, _ in rows if kind == "C"]


def data(rows, register):
    return [packet for kind, command, packet in rows if kind == "D" and command == register]


def values(rows, register):
    return [[int(value, 16) for value in packet[1:]] for packet in data(rows, register)]


def activations(rows):
    pending = None
    sequence = []
    for kind, command, packet in rows:
        if kind == "D" and command == 0x22:
            assert pending is None
            pending = int(packet[1], 16)
        elif kind == "C" and command == 0x20:
            assert pending is not None
            sequence.append(pending)
            pending = None
    assert pending is None
    return sequence


def verify_gdem(trace):
    sections = parse_trace(trace)
    for name, rows in sections.items():
        forbidden = set(commands(rows)) & PROHIBITED
        assert not forbidden, (name, "forbidden commands", forbidden)

    for mode, rate, black_scans in (("dither", 0x22, 3), ("gray", 0x27, 8)):
        opened = sections[f"gdem-{mode}-open"]
        assert activations(opened) == [0xF7] and 0x32 not in commands(opened)
        assert {tuple(v) for v in values(opened, 0x01)} == {(151, 0, 0)}
        assert {tuple(v) for v in values(opened, 0x45)} == {(0, 0, 151, 0)}
        burst = sections[f"gdem-{mode}"]
        # The full-refresh set loads before the LUT: the partial set (0xB9) has no VCOM.
        assert activations(burst) == [0xB1, 0xC0] + [0x0C] * black_scans + [0x0C, 0x0C, 0x03, 0xC0, 0x0C, 0x0C, 0x0C]
        assert values(burst, 0x2C) == [[0x36]]
        # Blacks are driven again from the full refresh's own RAM image, before any new mask.
        assert values(burst, 0x21) == [[0x84], [0x00]]
        order = commands(burst)
        assert order.index(0x21) < order.index(0x24) and order.count(0x21) == 2
        assert 0x21 not in order[order.index(0x24):]
        lut, = values(burst, 0x32)
        assert len(lut) == 153 and lut[144] == rate
        assert [lut[i] for i in (1, 12, 24, 37, 60, 67, 68)] == [0, 0x80, 0x40, 0, 0, 1, 0]
        assert values(burst, 0x3F) == [[0x02]]
        recovery = sections[f"gdem-{mode}-recovery"]
        assert activations(recovery) == [0x03, 0xF7] and 0x12 in commands(recovery)
        assert 0x32 not in commands(recovery) and 0x3F not in commands(recovery)
        assert values(recovery, 0x10) == [[1]] and 0x2C not in commands(recovery)
    assert values(sections["gdem-vcom"], 0x2C) == [[0x44], [0x18]]
    assert activations(sections["gdem-standard"]) == [0xF7, 0xFF]
    assert activations(sections["gdem-fault"]) == [0xF7, 0xB1]


CALIBRATION = r'''
#include "ssd1681_fast.c"
#include "gray_default_profile.h"
#include "gray_recovery.h"
#include <assert.h>
int main(void) {
    const gray_profile_t *g = gray_default_profile();
    static const uint8_t doses[4][4] = {{0,3,4,10},{5,0,3,6},{6,3,0,5},{9,4,2,0}};
    static const gray_adaptive_t returns = {3,0,{[GRAY_ROUTE_LKL]=-2,[GRAY_ROUTE_DKD]=-1,[GRAY_ROUTE_LDL]=-1},
        {[GRAY_ROUTE_LKL]=150,[GRAY_ROUTE_DWD]=150,[GRAY_ROUTE_LWL]=200}};
    assert(BOARD_DEFAULT.panel == SSD1681_PANEL_GDEM0189T61 && gray_profile_valid(g));
    assert(!memcmp(g->tuning.dose, doses, sizeof doses) && gray_profile_holds(g) == 0x8463);
    assert(!memcmp(&g->adaptive, &returns, sizeof returns));
    const gray_recovery_tuning_t *q = gray_recovery_quality(), *b = gray_recovery_balanced();
    assert(gray_recovery_tuning_valid(q) && q->black_pulses == 6 && q->light_halves == 6 && q->dark_halves == 4);
    assert(b->black_pulses == 2 && b->light_halves == 5 && b->dark_halves == 2);
    return 0;
}
'''


def main():
    with tempfile.TemporaryDirectory(prefix="gdem-ssd1681-") as directory:
        binary = Path(directory) / "trace"
        subprocess.run(["cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        *(f"-I{path}" for path in INCLUDES), ROOT / "tests/fixtures/ssd1681_trace.c",
                        *(FAKES / name for name in LIBRARY_FAKES), "-o", binary, "-lm"], check=True)
        ws154 = hashlib.sha256(trace(binary).encode()).hexdigest()
        assert ws154 == WS154_TRACE_SHA256, "The default 1.54-inch SPI trace changed"
        verify_gdem(trace(binary, "gdem"))
    run(CALIBRATION, defines=["WS154_PANEL_GDEM0189T61=1"])
    print("PASS: 1.54-inch SPI trace unchanged; GDEM row mapping, gate and source voltages, VCOM limits, "
          "black pass, dither and grayscale bursts, fault cutoff, factory recovery and calibration")


if __name__ == "__main__":
    main()
