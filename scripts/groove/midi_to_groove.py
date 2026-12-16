#!/usr/bin/env python3
"""Convert drum MIDI recordings into Deluge groove template XML files.

A groove template describes the feel of a drummer per 16th-note step and per drum
lane (kick, snare, hat, other): how early or late the step is played, how loud it
is compared with that drum's average, and how often it is played at all. The
Deluge reads these files from the GROOVES folder on the SD card.

A cycle is one bar of the file's time signature, counted in 16ths: 4/4 has 16 steps,
3/4 and 6/8 have 12, 5/8 has 10, 7/8 has 14. Use --bars 2 for two-bar cycles.

Usage:
    python3 scripts/groove/midi_to_groove.py "midi grooves"/*.mid -o GROOVES
    python3 scripts/groove/midi_to_groove.py Sicily.mid --bars 2 --print
    python3 scripts/groove/midi_to_groove.py "midi grooves/GGD_Anika_Nilles_MIDI_Pack" -o GROOVES/ANIKA

Folders are searched for .mid files, and their sub-folders are kept in the output.

No third-party packages are needed.
"""

from __future__ import annotations

import argparse
import statistics
import struct
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from xml.sax.saxutils import quoteattr

FORMAT_VERSION = 1

# Drum notes per lane. Anything not listed goes to "other".
PRESETS: dict[str, dict[str, list[int]]] = {
    # General MIDI (also what GetGood Drums and Addictive Drums 2 maps use).
    "gm": {
        "kick": [35, 36],
        "snare": [37, 38, 40],
        "hat": [42, 44, 46],
        "ride": [51, 53, 59],
        "tom": [41, 43, 45, 47, 48, 50],
    },
}

# A hit this far from the grid (in % of a 16th) is a 32nd, triplet or flam, not
# a pushed or dragged grid note. It counts towards the step's chance but not its timing.
OFF_GRID_PERCENT = 40


@dataclass
class NoteOn:
    tick: int
    pitch: int
    velocity: int


@dataclass
class Midi:
    ppq: int
    notes: list[NoteOn]
    time_signatures: list[tuple[int, int]] = field(default_factory=list)
    bpm: float | None = None

    @property
    def meter(self) -> tuple[int, int]:
        return self.time_signatures[0] if self.time_signatures else (4, 4)


def _read_vlq(data: bytes, i: int) -> tuple[int, int]:
    value = 0
    while True:
        byte = data[i]
        i += 1
        value = (value << 7) | (byte & 0x7F)
        if not byte & 0x80:
            return value, i


def read_midi(path: Path) -> Midi:
    data = path.read_bytes()
    if data[:4] != b"MThd":
        raise ValueError("not a standard MIDI file")
    header_len = struct.unpack(">I", data[4:8])[0]
    _fmt, track_count, division = struct.unpack(">HHH", data[8:14])
    if division & 0x8000:
        raise ValueError("SMPTE time division is not supported")
    midi = Midi(ppq=division, notes=[])
    i = 8 + header_len
    for _ in range(track_count):
        if data[i : i + 4] != b"MTrk":
            raise ValueError("corrupt track header")
        end = i + 8 + struct.unpack(">I", data[i + 4 : i + 8])[0]
        i += 8
        tick = 0
        running = 0
        while i < end:
            delta, i = _read_vlq(data, i)
            tick += delta
            status = data[i]
            if status == 0xFF:
                kind = data[i + 1]
                length, j = _read_vlq(data, i + 2)
                payload = data[j : j + length]
                i = j + length
                if kind == 0x58 and length >= 2:
                    midi.time_signatures.append((payload[0], 2 ** payload[1]))
                elif kind == 0x51 and length == 3 and midi.bpm is None:
                    midi.bpm = round(60e6 / int.from_bytes(payload, "big"), 2)
                continue
            if status in (0xF0, 0xF7):
                length, j = _read_vlq(data, i + 1)
                i = j + length
                continue
            if status & 0x80:
                running = status
                i += 1
            kind = running & 0xF0
            size = 1 if kind in (0xC0, 0xD0) else 2
            args = data[i : i + size]
            i += size
            if kind == 0x90 and args[1] > 0:
                midi.notes.append(NoteOn(tick, args[0], args[1]))
        i = end
    midi.notes.sort(key=lambda n: n.tick)
    return midi


@dataclass
class Step:
    index: int
    chance: int  # % of cycles in which the step is played
    timing: int  # mean offset, % of a 16th, positive = late
    spread: int  # standard deviation of the offset, % of a 16th
    velocity: int  # % of the lane's average velocity
    ghost: bool


@dataclass
class Lane:
    name: str
    notes: list[int]
    level: int  # the lane's average velocity
    hits: int
    steps: list[Step]


def steps_per_bar(meter: tuple[int, int]) -> int:
    numerator, denominator = meter
    steps = numerator * 16 / denominator
    if steps != int(steps):
        raise ValueError(f"{numerator}/{denominator} does not divide into 16ths")
    return int(steps)


@dataclass
class Analysis:
    lanes: list[Lane]
    cycles: int
    shift: float  # whole-file offset removed, % of a 16th
    triplet_share: float  # share of hits sitting between the 16th grid lines
    boost: tuple[float, float] = (
        1.0,
        1.0,
    )  # timing and velocity factors applied by exaggerate()


# Steps played less often than this are too unreliable to set the boost level.
BOOST_MIN_CHANCE = 25
BOOST_LIMIT = 3.0


def exaggerate(result: Analysis, timing_peak: int, velocity_peak: int) -> None:
    """Scale the groove so its strongest timing and accent moves reach the given peaks.

    One factor for all lanes keeps the relationships between drums (a snare later than the
    kick stays later). The peak is measured at the 90th percentile so one wild hit doesn't set
    it, and grooves are only ever lifted (up to BOOST_LIMIT times), never toned down: the
    Amount and Velocity controls on the Deluge scale back from there.
    """
    steady = [
        s
        for lane in result.lanes
        for s in lane.steps
        if s.chance >= BOOST_MIN_CHANCE and not s.ghost
    ]
    if not steady:
        return

    def p90(values: list[int]) -> float:
        values = sorted(values)
        return values[min(len(values) - 1, int(0.9 * len(values)))]

    def factor(peak: int, current: float) -> float:
        return max(1.0, min(peak / current, BOOST_LIMIT)) if current else 1.0

    timing_factor = factor(timing_peak, p90([abs(s.timing) for s in steady]))
    velocity_factor = factor(
        velocity_peak, p90([abs(s.velocity - 100) for s in steady])
    )
    for lane in result.lanes:
        for s in lane.steps:
            s.timing = max(-49, min(49, round(s.timing * timing_factor)))
            s.spread = round(s.spread * timing_factor)
            # Ghost steps keep their level: boosting would push them towards silence.
            if not s.ghost:
                s.velocity = max(
                    5, min(255, round(100 + (s.velocity - 100) * velocity_factor))
                )
    result.boost = (timing_factor, velocity_factor)


def build_lanes(
    midi: Midi, steps: int, lane_map: dict[str, list[int]], min_chance: int
) -> Analysis:
    sixteenth = midi.ppq / 4

    def offset(tick: float) -> float:
        position = tick / sixteenth
        return (position - round(position)) * 100

    # A recording that starts early or late moves every hit by the same amount. That is
    # latency or a misaligned start, not feel: remove it so only the differences remain.
    raw = [offset(n.tick) for n in midi.notes]
    on_grid = [o for o in raw if abs(o) < OFF_GRID_PERCENT]
    shift = statistics.median(on_grid) if on_grid else 0.0
    shift_ticks = shift * sixteenth / 100
    triplet_share = sum(25 <= abs(o) <= 42 for o in raw) / len(raw)

    # The end-of-track marker is often far past the music, so count from the last hit.
    # A last hit that is early by up to half a step still belongs to its own cycle.
    cycles = max(1, -(-round(midi.notes[-1].tick / sixteenth + 1) // steps))

    pitch_to_lane = {p: name for name, pitches in lane_map.items() for p in pitches}
    grouped: dict[str, list[NoteOn]] = defaultdict(list)
    for note in midi.notes:
        grouped[pitch_to_lane.get(note.pitch, "other")].append(note)

    lanes = []
    for name in [*lane_map, "other"]:
        notes = grouped.get(name)
        if not notes:
            continue
        level = statistics.mean(n.velocity for n in notes)
        per_step: dict[int, list[tuple[float, int, int]]] = defaultdict(list)
        for note in notes:
            position = (note.tick - shift_ticks) / sixteenth
            grid = round(position)
            per_step[grid % steps].append(
                ((position - grid) * 100, note.velocity, grid // steps)
            )

        lane_steps = []
        for index in range(steps):
            hits = per_step.get(index, [])
            chance = min(
                100, round(100 * len({cycle for _, _, cycle in hits}) / cycles)
            )
            if chance < min_chance:
                continue
            on_grid = [
                offset for offset, _, _ in hits if abs(offset) < OFF_GRID_PERCENT
            ] or [0.0]
            velocity = round(100 * statistics.mean(v for _, v, _ in hits) / level)
            lane_steps.append(
                Step(
                    index=index,
                    chance=chance,
                    timing=max(-49, min(49, round(statistics.mean(on_grid)))),
                    spread=round(statistics.pstdev(on_grid)),
                    velocity=velocity,
                    # Played sometimes, and quietly: a ghost the Deluge may add on empty steps.
                    ghost=chance < 60 and velocity <= 75,
                )
            )
        lanes.append(
            Lane(
                name,
                sorted({n.pitch for n in notes}),
                round(level),
                len(notes),
                lane_steps,
            )
        )
    return Analysis(lanes, cycles, shift, triplet_share)


def to_xml(name: str, source: str, midi: Midi, steps: int, result: Analysis) -> str:
    lanes, cycles = result.lanes, result.cycles
    numerator, denominator = midi.meter
    flags = ' feel="triplet"' if result.triplet_share > TRIPLET_SHARE else ""
    if result.boost != (1.0, 1.0):
        flags += f' boost="{result.boost[0]:.2f},{result.boost[1]:.2f}"'
    bpm = f' bpm="{midi.bpm:g}"' if midi.bpm else ""
    out = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        (
            f'<groove version="{FORMAT_VERSION}" name={quoteattr(name)} steps="{steps}" '
            f'meter="{numerator}/{denominator}"{bpm}{flags} source={quoteattr(source)} cycles="{cycles}">'
        ),
    ]
    for lane in lanes:
        out.append(
            f'\t<lane name="{lane.name}" notes="{",".join(map(str, lane.notes))}" '
            f'level="{lane.level}" hits="{lane.hits}">'
        )
        for s in lane.steps:
            ghost = ' ghost="1"' if s.ghost else ""
            out.append(
                f'\t\t<step index="{s.index}" chance="{s.chance}" timing="{s.timing}" '
                f'spread="{s.spread}" velocity="{s.velocity}"{ghost}/>'
            )
        out.append("\t</lane>")
    out.append("</groove>")
    return "\n".join(out) + "\n"


def print_table(name: str, steps: int, lanes: list[Lane]) -> None:
    print(f"\n{name}  (timing % of a 16th, + = late; vel % of lane average; g = ghost)")
    print(
        "step "
        + "".join(f"{lane.name + ' (v' + str(lane.level) + ')':>22}" for lane in lanes)
    )
    for index in range(steps):
        row = f"{index:4d} "
        for lane in lanes:
            s = next((s for s in lane.steps if s.index == index), None)
            cell = (
                "·"
                if not s
                else f"{s.chance:3d}% {s.timing:+3d}±{s.spread:<2d} v{s.velocity:3d}{'g' if s.ghost else ' '}"
            )
            row += f"{cell:>22}"
        print(row)


# Above this share of in-between hits, the groove is a shuffle or triplet feel that a
# straight 16th grid cannot carry faithfully.
TRIPLET_SHARE = 0.2

SUMMARY_FIELDS = [
    "file",
    "meter",
    "bpm",
    "cycles",
    "usable",
    "triplet",
    "shift",
    "timekeeper",
    "swing",
    "push_kick",
    "push_snare",
    "push_time",
    "accent_range",
    "snare_ghosts",
    "looseness",
    "lanes",
]


def weighted_timing(lane: Lane | None) -> float | None:
    if not lane or not lane.steps:
        return None
    weight = sum(s.chance for s in lane.steps)
    return sum(s.timing * s.chance for s in lane.steps) / weight


def summarize(relative: Path, midi: Midi, result: Analysis) -> dict[str, object]:
    """One row describing the feel, so a big library can be sorted and picked from."""
    lanes, cycles = result.lanes, result.cycles
    by_name = {lane.name: lane for lane in lanes}
    # Whichever of hat or ride plays more is what the drummer keeps time on.
    time = max(
        (by_name.get("hat"), by_name.get("ride")), key=lambda l: l.hits if l else -1
    )
    swing = accent_range = None
    if time and time.steps:
        regular = [s for s in time.steps if s.chance >= 50]
        odd = [s.timing for s in regular if s.index % 2]
        even = [s.timing for s in regular if not s.index % 2]
        if odd and even:
            swing = statistics.mean(odd) - statistics.mean(even)
        if regular:
            accent_range = max(s.velocity for s in regular) - min(
                s.velocity for s in regular
            )
    snare = by_name.get("snare")
    every = [s for lane in lanes for s in lane.steps]

    def fmt(value: float | None) -> str:
        return "" if value is None else f"{value:+.1f}"

    return {
        "file": str(relative),
        "meter": f"{midi.meter[0]}/{midi.meter[1]}",
        "bpm": f"{midi.bpm:g}" if midi.bpm else "",
        "cycles": cycles,
        # Quantized, constant-velocity MIDI carries no feel to borrow.
        "usable": "no"
        if every
        and all(s.spread == 0 and s.timing == 0 for s in every)
        and (accent_range or 0) == 0
        else "yes",
        "triplet": "yes" if result.triplet_share > TRIPLET_SHARE else "",
        "shift": f"{result.shift:+.1f}",
        "timekeeper": time.name if time else "",
        "swing": fmt(swing),
        "push_kick": fmt(weighted_timing(by_name.get("kick"))),
        "push_snare": fmt(weighted_timing(snare)),
        "push_time": fmt(weighted_timing(time)),
        "accent_range": accent_range if accent_range is not None else "",
        "snare_ghosts": sum(s.ghost for s in snare.steps) if snare else 0,
        "looseness": f"{statistics.mean(s.spread for s in every):.1f}" if every else "",
        "lanes": " ".join(lane.name for lane in lanes),
    }


def safe_name(name: str) -> str:
    """Keep the readable name; only drop characters FAT32 cards refuse."""
    cleaned = "".join("_" if c in '<>:"/\\|?*' or ord(c) < 32 else c for c in name)
    return " ".join(cleaned.split()).strip(" .") or "Groove"


def collect(inputs: list[Path]) -> list[tuple[Path, Path]]:
    """(midi file, output path relative to the output folder, without extension)."""
    found = []
    for item in inputs:
        if item.is_dir():
            for path in sorted(item.rglob("*")):
                if path.is_file() and path.suffix.lower() in (".mid", ".midi"):
                    relative = path.relative_to(item).with_suffix("")
                    found.append((path, Path(*map(safe_name, relative.parts))))
        else:
            found.append((item, Path(safe_name(item.stem))))
    return found


def parse_lane_map(preset: str, specs: list[str] | None) -> dict[str, list[int]]:
    if not specs:
        return PRESETS[preset]
    lanes = {}
    for spec in specs:
        name, _, notes = spec.partition("=")
        if not notes:
            raise argparse.ArgumentTypeError(f"--lane needs name=notes, got {spec!r}")
        lanes[name.strip().lower()] = [int(n) for n in notes.split(",")]
    return lanes


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "midi", nargs="+", type=Path, help="drum MIDI files or folders of them"
    )
    parser.add_argument(
        "-o",
        "--out",
        type=Path,
        default=Path("GROOVES"),
        help="output folder (default: GROOVES)",
    )
    parser.add_argument(
        "--bars",
        type=int,
        choices=(1, 2),
        default=1,
        help="bars per cycle (default: 1)",
    )
    parser.add_argument(
        "--preset",
        choices=sorted(PRESETS),
        default="gm",
        help="drum note mapping (default: gm)",
    )
    parser.add_argument(
        "--min-chance",
        type=int,
        default=10,
        help="leave out steps played in fewer than this %% of cycles",
    )
    parser.add_argument(
        "--lane",
        action="append",
        metavar="NAME=NOTES",
        help="custom lane, e.g. --lane hat=42,44,46 (repeatable)",
    )
    parser.add_argument(
        "--print", action="store_true", help="print a table of each groove"
    )
    parser.add_argument(
        "--summary",
        type=Path,
        metavar="CSV",
        help="also write a one-row-per-groove feel summary",
    )
    parser.add_argument(
        "--exaggerate",
        nargs="?",
        const="35,60",
        metavar="TIMING,VELOCITY",
        help="scale each groove so its strongest move reaches these peaks: timing in %% of a 16th, "
        "velocity in %% away from the average (default 35,60). Amount on the Deluge scales it back down.",
    )
    args = parser.parse_args()

    lane_map = parse_lane_map(args.preset, args.lane)
    peaks = (
        tuple(int(v) for v in args.exaggerate.split(",")) if args.exaggerate else None
    )
    jobs = collect(args.midi)
    if not jobs:
        print("error: no MIDI files found", file=sys.stderr)
        return 1
    failed = 0
    rows = []
    for path, relative in jobs:
        try:
            midi = read_midi(path)
            if not midi.notes:
                raise ValueError("no notes")
            if len(set(midi.time_signatures)) > 1:
                print(
                    f"warning: {path.name}: meter changes {midi.time_signatures}; using the first",
                    file=sys.stderr,
                )
            steps = steps_per_bar(midi.meter) * args.bars
            result = build_lanes(midi, steps, lane_map, args.min_chance)
            if peaks:
                exaggerate(result, *peaks)
            lanes, cycles = result.lanes, result.cycles
        except (ValueError, IndexError, struct.error) as error:
            print(f"error: {path}: {error}", file=sys.stderr)
            failed += 1
            continue
        target = args.out / relative.with_suffix(".XML")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(
            to_xml(path.stem, path.name, midi, steps, result), encoding="utf-8"
        )
        summary = ", ".join(f"{lane.name} {len(lane.steps)}" for lane in lanes)
        print(
            f"{relative}  {midi.meter[0]}/{midi.meter[1]} {steps} steps x {cycles}  ({summary})"
        )
        if args.print:
            print_table(path.stem, steps, lanes)
        rows.append(summarize(relative, midi, result))
    if args.summary:
        import csv

        with args.summary.open("w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fieldnames=SUMMARY_FIELDS)
            writer.writeheader()
            writer.writerows(rows)
        print(f"summary: {args.summary}")
    print(
        f"\n{len(jobs) - failed} grooves written to {args.out}"
        + (f", {failed} failed" if failed else "")
    )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
