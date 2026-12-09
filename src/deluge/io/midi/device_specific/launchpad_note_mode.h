/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */

#pragma once

#include "definitions_cxx.hpp"
#include "gui/colour/rgb.h"

class InstrumentClip;
class MIDICable;

namespace launchpad_note_mode {

// False for audio clips and other non-note-editable tracks.
bool canEnterNoteMode();

void syncLeds();

bool toggleExpressiveChordsSubMode(MIDICable& cable, int32_t midiChannel);

bool handlePad(MIDICable& cable, int32_t x, int32_t y, uint8_t velocity, bool on, int32_t midiChannel);

bool handlePadPressure(int32_t x, int32_t y, uint8_t pressure);

bool handleChannelPressure(uint8_t pressure);

bool handleScroll(int32_t offsetX, int32_t offsetY);

void serviceRepeats();

void resetState();

void releaseAllHeldPads(MIDICable& cable, int32_t midiChannel);

// ---- Groove Bank page (kit clips) ----

// Toggle the Groove page in a kit's Note mode. False if the current clip isn't a kit.
bool toggleKitGrooveMode(MIDICable& cable, int32_t midiChannel);

bool isKitGrooveActive();

// True while the Groove page has a switch queued (or banks waiting to load), so LEDs should refresh faster.
bool grooveWantsFastSync();

// Scene buttons on the Groove page: random kick / snare / hat / perc / all. True if handled.
bool handleGrooveSceneButton(int32_t sceneRow, bool on);

// Scene LED colour on the Groove page. False if this scene row isn't a Groove button.
bool grooveSceneColour(int32_t sceneRow, RGB& outColour);

// Capture MIDI pressed while a Groove slot is held: capture the row into the slot. True if handled.
bool handleGrooveCapture();

} // namespace launchpad_note_mode
