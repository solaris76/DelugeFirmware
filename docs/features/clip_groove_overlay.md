# Groove Overlay

The groove changes playback, not the notes stored on the grid.

## Controls

In a kit clip, press **Select > Groove**. On OLED, with Horizontal Menus enabled,
the four controls appear side by side, as in Randomizer. On 7SEG, use the normal
menu list.

- **Template** selects Broken Pocket, Late Pocket or Shuffle, or a groove from the
  card's `GROOVES` folder (see below).
- **Lane** (rows only) says which drum in the groove this row follows: Kick, Snare,
  Hat, Ride, Tom, Other or All. **Auto** uses the row's MIDI note for MIDI rows
  (General MIDI: 36 kick, 38 snare, 42 hat, 51 ride...) and otherwise its name
  (KICK/BD, SNARE/SD/CLAP/RIM, HAT/HH/CH/OH, RIDE, TOM). A row it can't place, or a
  groove without that drum, follows **All**, the blend of every drum in the groove.
- **Amount** blends the timing offsets into the onsets you programmed or played.
  It adds to their original timing rather than quantizing them first.
- **Velocity** independently blends the template's accents into the actual hits.
- **Ghosts** sets the level of the extra quiet template hits. A zero value makes
  them silent. Ghosts are deterministic and won't play over a real hit or a
  held note on their row.

With **Affect Entire on**, the values are the defaults for that kit clip. With
it **off**, the same controls edit the selected drum row. On a row, **Inherit**
follows the kit value, whereas **0** overrides that specific control to off.
Try setting the kit timing first, setting your kick row's Amount to 0, and
bringing up Ghosts just on the snare. Amount, Velocity and Ghosts default to 0.
Settings are saved in the song and carried when clips are duplicated.

### Synth, MIDI and CV clips

These clips have the same **Select > Groove** menu, but it always sets the
groove for the whole clip: their rows are pitches, not drums. **Lane** picks
which drum's feel every note borrows (Auto means All, the blend). The clip
has no **Ghosts** control, because ghost notes would sound on every pitch row.

## Grooves from drum MIDI

`scripts/groove/midi_to_groove.py` turns drum MIDI (General MIDI notes, any meter that
divides into 16ths) into groove files. For each drum and each 16th it measures how early
or late the drummer plays, how loud compared with that drum's average, and which quiet
hits are ghost notes:

```sh
python3 scripts/groove/midi_to_groove.py "my grooves" -o GROOVES --summary GROOVES/summary.csv
```

A ready-made set of 50 grooves is in the repo's `sd_card/GROOVES` folder. Copy the `.XML` files to a `GROOVES` folder at the root of the SD card. The Deluge reads up
to 50 of them at startup (restart after adding files) and lists them after the built-in
templates. Sub-folders are ignored: keep your favourites in `GROOVES` itself. Songs save the groove's file name; if the file is
missing, the groove does nothing but the name is kept. The summary CSV describes every
groove's swing, push and drag, accents and ghost notes to help pick. Shuffle and triplet
grooves (`feel="triplet"`) only partly fit the 16th grid.

## Current playback scope

Groove applies to placed notes on forward-playing, non-drone rows of kit,
synth, MIDI and CV clips. Step Seq and Pulse Seq clips make their own notes,
so they don't get the groove.
Reverse/ping-pong, live note recording, and rows owned by the Kit Seq pattern
generator use their normal playback. A row must already have notes and be
unmuted to play ghosts. Tails from triggered notes are still scheduled;
catching up a grooved note that began before launch is intentionally skipped.
No grid preview, template import or bake command is included.

## Verification

Run the host scheduler tests from the repository root:

```sh
c++ -std=c++20 -Wall -Wextra -Werror -pedantic -I src/deluge \
  tests/groove/clip_groove_test.cpp -o /tmp/clip_groove_test
/tmp/clip_groove_test
```

Suggested on-device check: create a forward two-bar kit pattern and duplicate
it. Leave one clip straight. On the other, switch between the three templates,
adjust all strengths during playback, override the kick to 0 and add ghosts on
the snare. Check a dense roll and the loop seam, mute/unmute, and save/reload
the song. Confirm the stored pads are the same in both clips. On OLED test
horizontal editing; on 7SEG check that Inherit and 0 appear separately.
