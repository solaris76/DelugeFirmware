# Groove Bank (v1)

Per-row drum pattern switching from the Launchpad X. Banks of single-row drum patterns are preloaded into RAM,
one bank per role (kick, snare, hat, perc). On the Launchpad you pick a pattern for each kit row, and the change
lands when that row next loops.

## Making banks

Banks are ordinary single-row drum pattern files (Save Pattern with Affect Entire off and a row selected), moved into:

```
PATTERNS/RHYTHMIC/DRUM/GROOVE/KICK
PATTERNS/RHYTHMIC/DRUM/GROOVE/SNARE
PATTERNS/RHYTHMIC/DRUM/GROOVE/HAT
PATTERNS/RHYTHMIC/DRUM/GROOVE/PERC
```

- Up to 32 patterns per role, loaded in alphabetical order (slot 1 = first file).
- Save patterns at the default zoom, so the screen is 16 steps (one bar). Each of the screen's 16 columns is read
  as one step.
- For other row lengths, end the file name in `_<steps>ST`, for example `SHAKER_7ST.XML`, or add a
  `grooveSteps="7"` attribute to the file's `<attributes>`. The pattern then sets the row's own length, so odd
  lengths make polymeters. A pattern as long as the clip makes the row follow the clip again.
- Probability, iterance, fill and velocity are kept. Perc patterns with probability and odd lengths give
  loose, changing perc without any extra engine.

Banks load the first time the Groove page opens. If the Deluge is reading another file at that moment, they load
as soon as it has finished. Hold Session, hold any slot and press Capture MIDI to reload them from the card.

## Launchpad X Groove page

In a kit clip's Note mode, press **Note** again to toggle the Groove page.

| Control | Action |
| --- | --- |
| Column (8) | One kit row each. Left / Right scroll through rows |
| Pads up a column | Slots 1 to 8 of that row's role bank (bottom = 1). Up / Down page through slots 9 to 32 |
| Tap a slot (on release) | Queue that pattern. It pulses until the row loops, then lights fully |
| Tap the playing slot | Queue the row's original notes ("home") |
| Session + slot | Queue home |
| Session + top pad of a column | Change the row's role: Kick, Snare, Hat, Perc. Saved with the song |
| Hold slot + Capture MIDI | Copy the row as it is now into that slot (RAM only, lost at power off) |
| Scene buttons 2 to 5 (from top) | Random kick, snare, hat or perc pattern for every row with that role |
| Scene button 6 | Random pattern for every row |
| Top scene, bottom two scenes | Metronome, redo, undo as before |

Colours: kick red, snare amber, hat blue, perc purple. Dim = available, bright = playing, pulsing = queued.

Roles are guessed from the drum name (KICK/BD/KIK, SNARE/SD/CLAP/RIM, HAT/HH/CH/OH, everything else perc) until
you set one.

## How it works

- `model/groove/groove.{h,cpp}`: the role banks (patterns stored in 1/96ths of a 16th, so they fit any song's
  tick resolution) and per-row state.
- Picking a slot builds the row's new notes straight away on the main thread. `NoteRow::processCurrentPos` swaps
  them in with `NoteVector::swapStateWith` when the row is at the start of its loop: nothing is allocated, freed
  or read from the card on that path. Old notes are freed later from the Launchpad LED refresh.
- Bank loading shares the card's XML reader with song, preset and pattern loading. Launchpad input and the LED
  refresh can both run in the middle of another file load, so the banks are only read when that reader is free.
- A landed pattern is an ordinary row: edit it, add probability, Euclidean, record over it. Edits are lost when you
  switch the row to another slot or back home.
- Live switches are not undo steps. The song file saves the notes that are playing and each row's role; the
  stashed "home" notes are not saved.

## Known limits (v1)

- Rows playing reversed or ping-pong only switch on forward passes.
- Switches wait while the clip is being recorded into.
- Patterns saved zoomed in or out are squeezed into 16 steps.
- Capture is RAM only; use Save Pattern to keep a variation.
