# Kit Groove Overlay

The groove changes playback, not the notes stored on the grid.

## Controls

In a kit clip, press **Select > Groove**. On OLED, with Horizontal Menus enabled,
the four controls appear side by side, as in Randomizer. On 7SEG, use the normal
menu list.

- **Template** selects Broken Pocket, Late Pocket or Shuffle.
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

## Current playback scope

Groove applies to placed notes on forward-playing, non-drone kit rows.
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
