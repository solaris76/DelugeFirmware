/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/clip/sequencer/modes/kit_sequencer_mode.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/iterance/iterance.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace deluge::model::clip::sequencer::modes {

namespace {

constexpr int32_t kNever = std::numeric_limits<int32_t>::max();
constexpr int32_t kTypePadEnd = 4;    // x0-x3
constexpr int32_t kFaderPadStart = 4; // x4-x11
constexpr int32_t kFaderPads = 8;
constexpr int32_t kRotatePad = 12;
constexpr int32_t kVelPad = 13;
constexpr int32_t kFeelPad = 14;
constexpr int32_t kFillPad = 15;
constexpr int32_t kMaxStepsPerRow = 256;

/// Pad 0↔values 1|2, pad 1↔3|4, … pad 7↔15|16 (density). No +8 bank jump.
constexpr uint8_t faderPairLo1Based(int32_t pad) {
	return static_cast<uint8_t>(pad * 2 + 1);
}
constexpr uint8_t faderPairHi1Based(int32_t pad) {
	return static_cast<uint8_t>(pad * 2 + 2);
}
/// Same pairing for 0-15 params: pad 0↔0|1, pad 1↔2|3, …
constexpr uint8_t faderPairLo0Based(int32_t pad) {
	return static_cast<uint8_t>(pad * 2);
}
constexpr uint8_t faderPairHi0Based(int32_t pad) {
	return static_cast<uint8_t>(pad * 2 + 1);
}

/// Density: lo → hi → off → lo. Other params: lo ↔ hi (entering from elsewhere starts at lo).
uint8_t cycleFaderPair(uint8_t current, uint8_t lo, uint8_t hi, bool allowOff) {
	if (current == lo) {
		return hi;
	}
	if (allowOff && current == hi) {
		return 0;
	}
	return lo;
}

int32_t faderPadFor1Based(uint8_t value) {
	return value == 0 ? -1 : (value - 1) / 2;
}
int32_t faderPadFor0Based(uint8_t value) {
	return value / 2;
}
bool faderValueIsHi1Based(uint8_t value) {
	return value != 0 && (value % 2) == 0;
}
bool faderValueIsHi0Based(uint8_t value) {
	return (value % 2) == 1;
}

// ---- Tables ----

constexpr char const* kVelProfileNames[KitSequencerMode::kNumVelProfiles] = {
    "EVEN",   "SOFT",      "HARD", "DOWNBEAT", "BACKBEAT", "CRESC", "DIM",     "PULSE",
    "GHOSTS", "SIDECHAIN", "CLUB", "BREAK",    "DYNAMIC",  "WAVE",  "SPLOTCH", "MAX",
};

/// Timing only — accents / dynamics live in velocity profiles.
struct Feel {
	char const* name;
	int8_t swing;         // Percent, 50 = straight (MPC-style)
	int8_t shift;         // Percent of a step; negative = early, positive = late
	int8_t humanTime;     // Random timing, +/- percent of a step
	int8_t humanVelocity; // Random velocity, +/- this much
};
constexpr Feel kFeels[KitSequencerMode::kNumFeels] = {
    {"STR", 50, 0, 0, 0},   {"S54", 54, 0, 0, 0},    {"S58", 58, 0, 0, 0},    {"S62", 62, 0, 0, 0},
    {"S66", 66, 0, 0, 0},   {"S71", 71, 0, 0, 0},    {"PUSH", 50, -8, 0, 0},  {"LAZY", 50, 8, 0, 0},
    {"HUM", 50, 0, 6, 16},  {"HUM+", 50, 0, 12, 30}, {"PU-H", 50, -8, 6, 16}, {"LA-H", 50, 8, 6, 16},
    {"SHUF", 62, 0, 4, 10}, {"RUSH", 50, -14, 0, 0}, {"DRAG", 50, 14, 0, 0},  {"LOOSE", 50, 0, 16, 40},
};

constexpr uint16_t steps(std::initializer_list<int> list) {
	uint16_t mask = 0;
	for (int s : list) {
		mask |= static_cast<uint16_t>(1u << s);
	}
	return mask;
}

/// Classic one-bar rows (16 steps), sparse -> dense on the fader.
constexpr uint16_t kPatterns[16] = {
    steps({8}),                                       // 1  half-time (1)
    steps({4, 12}),                                   // 2  backbeat (2)
    steps({0, 6, 12}),                                // 3  tresillo (3)
    steps({0, 2, 10}),                                // 4  break kick (3)
    steps({0, 4, 8, 12}),                             // 5  four on the floor (4)
    steps({2, 6, 10, 14}),                            // 6  offbeat 8ths (4)
    steps({0, 3, 8, 11}),                             // 7  syncopated (4)
    steps({0, 3, 6, 10, 12}),                         // 8  son clave (5)
    steps({0, 3, 7, 10, 12}),                         // 9  rumba clave (5)
    steps({0, 3, 6, 10, 13}),                         // 10 bossa (5)
    steps({4, 7, 9, 12, 15}),                         // 11 break snare (5)
    steps({0, 2, 4, 6, 8, 10, 12, 14}),               // 12 8ths (8)
    steps({0, 3, 4, 7, 8, 11, 12, 15}),               // 13 shuffle hat (8)
    steps({0, 2, 3, 4, 6, 7, 8, 10, 11, 12, 14, 15}), // 14 gallop (12)
    steps({1, 2, 3, 5, 6, 7, 9, 10, 11, 13, 14, 15}), // 15 all but the beats (12)
    0xFFFF,                                           // 16 16ths (16)
};

constexpr RGB kTypeColours[4] = {
    RGB{255, 90, 0},  // Euclid: orange
    RGB{0, 190, 255}, // Random: cyan
    RGB{255, 20, 50}, // Pattern: red
    RGB{150, 255, 0}, // Roll: lime
};
constexpr char const* kTypeNames[4] = {"EUCLID", "RANDOM", "PATTERN", "ROLL"};
constexpr RGB kRotateColour{0, 70, 255};
constexpr RGB kVelColour{0, 255, 70};
constexpr RGB kFeelColour{190, 0, 255};
constexpr RGB kFillColour{255, 255, 255};

RGB scaled(RGB c, int32_t numerator, int32_t denominator) {
	return RGB{static_cast<uint8_t>(c.r * numerator / denominator), static_cast<uint8_t>(c.g * numerator / denominator),
	           static_cast<uint8_t>(c.b * numerator / denominator)};
}

RGB dim(RGB c) {
	RGB d = scaled(c, 1, 10);
	// Keep a trace of colour so the zone stays visible
	d.r = c.r ? std::max<uint8_t>(d.r, 2) : 0;
	d.g = c.g ? std::max<uint8_t>(d.g, 2) : 0;
	d.b = c.b ? std::max<uint8_t>(d.b, 2) : 0;
	return d;
}

RGB tint(RGB c) {
	return RGB{static_cast<uint8_t>((c.r + 255) / 2), static_cast<uint8_t>((c.g + 255) / 2),
	           static_cast<uint8_t>((c.b + 255) / 2)};
}

uint32_t mix(uint32_t a, uint32_t b, uint32_t c) {
	uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	h ^= h >> 15;
	return h;
}

int32_t floorDiv(int32_t a, int32_t b) {
	int32_t q = a / b;
	return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

int32_t jitter(uint32_t hash, int32_t range) {
	return range > 0 ? static_cast<int32_t>(hash % static_cast<uint32_t>(2 * range + 1)) - range : 0;
}

bool isKitClip(InstrumentClip* clip) {
	return clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::KIT;
}

/// Honour the row's normal Deluge probability / iterance / fill (same rules as note playback).
bool rowAllowsHit(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, NoteRow* noteRow, int32_t index,
                  bool ending) {
	int32_t probability = noteRow->getDefaultProbability() & 127;
	if (probability != kNumProbabilityValues) {
		int32_t roll = ((uint32_t)getRandom255() * kNumProbabilityValues) >> 8;
		if (roll >= probability) {
			return false;
		}
	}

	Iterance iterance = noteRow->getDefaultIterance();
	if (iterance != kDefaultIteranceValue) {
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    modelStack->addNoteRow(clip->getNoteRowId(noteRow, index), noteRow);
		if (!iterance.passesCheck(modelStackWithNoteRow->getRepeatCount(), ending)) {
			return false;
		}
	}

	int32_t fill = noteRow->fillValue;
	if (fill == FillMode::FILL && !currentSong->isFillModeActive()) {
		return false;
	}
	if (fill == FillMode::NOT_FILL && currentSong->isFillModeActive()) {
		return false;
	}

	return true;
}

} // namespace

// ---- Rows ----

void KitSequencerMode::syncRows(InstrumentClip* clip) {
	if (!isKitClip(clip)) {
		return;
	}

	// Never rebind this mode against another kit clip's drums (e.g. ownsNoteRow while a
	// different clip is current). That used to wipe every generator setting on the first kit.
	Kit* boundKit = nullptr;
	for (int32_t i = 0; i < kMaxRows; i++) {
		if (rows_[i].drum != nullptr) {
			boundKit = rows_[i].drum->kit;
			break;
		}
	}
	if (boundKit != nullptr && boundKit != clip->output) {
		return;
	}

	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);

	bool allMatch = true;
	for (int32_t i = 0; i < numRows && allMatch; i++) {
		Drum* drum = clip->noteRows.getElement(i)->drum;
		allMatch = drum == nullptr || rows_[i].drum == drum;
	}
	if (allMatch) {
		return;
	}

	// Rows were added, deleted, moved or just loaded: rebuild so each settings entry follows its drum.
	std::array<Row, kMaxRows> next{};
	bool used[kMaxRows] = {};
	int32_t matchedByDrum = 0;
	for (int32_t i = 0; i < numRows; i++) {
		Drum* drum = clip->noteRows.getElement(i)->drum;
		if (drum == nullptr) {
			next[i] = rows_[i];
			used[i] = true;
			continue;
		}
		int32_t found = -1;
		for (int32_t j = 0; j < kMaxRows; j++) {
			if (!used[j] && rows_[j].drum == drum) {
				found = j;
				break;
			}
		}
		if (found >= 0) {
			next[i] = rows_[found];
			used[found] = true;
			matchedByDrum++;
		}
		else if (!used[i] && rows_[i].bindByIndex) {
			next[i] = rows_[i];
			next[i].drum = drum;
			next[i].bindByIndex = false;
			used[i] = true;
		}
		else {
			// New drum in an already-bound kit: notes until opted in (full-kit replace path below
			// still restores generator=1 defaults when every Drum* is new).
			next[i].drum = drum;
			next[i].settings.generator = 0;
		}
	}

	// Whole kit replaced (every Drum* is new): keep generator settings by row index.
	if (matchedByDrum == 0 && numRows > 0) {
		for (int32_t i = 0; i < numRows; i++) {
			Drum* drum = clip->noteRows.getElement(i)->drum;
			if (drum == nullptr) {
				continue;
			}
			next[i] = rows_[i];
			next[i].drum = drum;
			next[i].bindByIndex = false;
			next[i].noteOffAt = -1;
			next[i].lastHitAt = -1;
			next[i].pendingType = kNone;
			next[i].fill = false;
		}
	}

	rows_ = next;
}

KitSequencerMode::Row* KitSequencerMode::rowFor(InstrumentClip* clip, int32_t noteRowIndex) {
	if (noteRowIndex < 0 || noteRowIndex >= clip->noteRows.getNumElements() || noteRowIndex >= kMaxRows) {
		return nullptr;
	}
	return &rows_[noteRowIndex];
}

bool KitSequencerMode::rowShowsSeqUI(InstrumentClip* clip, Row const& row) const {
	if (row.settings.generator == 0) {
		return false;
	}
	// Affect Entire (CLIP TYPE → kit seq) arms every row as a generator. Only draw / own the
	// ones that already have density (or fill) so silent rows keep a normal notes grid.
	if (clip->affectEntire && row.settings.density == 0 && !row.fill) {
		return false;
	}
	return true;
}

bool KitSequencerMode::ownsNoteRow(InstrumentClip* clip, int32_t noteRowIndex) {
	if (!isKitClip(clip) || noteRowIndex < 0 || noteRowIndex >= kMaxRows) {
		return false;
	}
	syncRows(clip);
	Row* row = rowFor(clip, noteRowIndex);
	return row != nullptr && rowShowsSeqUI(clip, *row);
}

bool KitSequencerMode::ownsAllNoteRows(InstrumentClip* clip) {
	if (!isKitClip(clip)) {
		return true;
	}
	syncRows(clip);
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);
	for (int32_t i = 0; i < numRows; i++) {
		if (!rowShowsSeqUI(clip, rows_[i])) {
			return false;
		}
	}
	return true;
}

void KitSequencerMode::setRowGenerator(int32_t noteRowIndex, bool generator) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return;
	}
	syncRows(clip);
	Row* rowPointer = rowFor(clip, noteRowIndex);
	if (rowPointer == nullptr) {
		return;
	}
	Row& row = *rowPointer;
	uint8_t next = generator ? 1 : 0;
	if (row.settings.generator == next) {
		return;
	}
	row.settings.generator = next;
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
	if (row.settings.generator == 0) {
		disarmGeneratorRow(modelStack, clip, noteRowIndex, row);
	}
	else {
		armGeneratorRow(modelStack, clip, noteRowIndex);
	}
	showGeneratorToggle(clip, noteRowIndex, row);
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	clip->expectEvent();
}

bool KitSequencerMode::toggleGenerator(InstrumentClip* clip, int32_t index) {
	if (!isKitClip(clip)) {
		return false;
	}
	syncRows(clip);
	Row* rowPointer = rowFor(clip, index);
	if (rowPointer == nullptr) {
		return false;
	}
	setRowGenerator(index, rowPointer->settings.generator == 0);
	return true;
}

void KitSequencerMode::enableOnlyRow(int32_t noteRowIndex) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return;
	}
	syncRows(clip);
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	for (int32_t i = 0; i < numRows; i++) {
		uint8_t next = (i == noteRowIndex) ? 1 : 0;
		Row& row = rows_[i];
		if (row.settings.generator == next) {
			continue;
		}
		row.settings.generator = next;
		if (next == 0) {
			disarmGeneratorRow(modelStack, clip, i, row);
		}
		else {
			armGeneratorRow(modelStack, clip, i);
		}
	}

	// The chosen row may already have been a generator in a fresh mode, so the loop skipped it.
	armGeneratorRow(modelStack, clip, noteRowIndex);
	if (Row* armed = rowFor(clip, noteRowIndex)) {
		showGeneratorToggle(clip, noteRowIndex, *armed);
	}
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	clip->expectEvent();
}

bool KitSequencerMode::anyGeneratorRows() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return false;
	}
	syncRows(clip);
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);
	for (int32_t i = 0; i < numRows; i++) {
		if (rows_[i].settings.generator != 0) {
			return true;
		}
	}
	return false;
}

void KitSequencerMode::disarmGeneratorRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip,
                                          int32_t index, Row& row) {
	if (row.noteOffAt >= 0) {
		releaseRow(modelStack, clip, index, row);
	}
	row.fill = false;
	row.pendingType = kNone;
	row.lastHitAt = -1;
	if (heldModifierRow_ == index) {
		heldModifierX_ = -1;
		heldModifierRow_ = -1;
	}
}

void KitSequencerMode::armGeneratorRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index) {
	if (index < 0 || index >= clip->noteRows.getNumElements()) {
		return;
	}
	NoteRow* noteRow = clip->noteRows.getElement(index);
	if (noteRow == nullptr || !noteRow->sequenced) {
		return;
	}
	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(clip->getNoteRowId(noteRow, index), noteRow);
	noteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow);
}

void KitSequencerMode::showGeneratorToggle(InstrumentClip* clip, int32_t index, Row const& row) {
	(void)clip;
	(void)index;
	if (display == nullptr) {
		return;
	}
	display->displayPopup(row.settings.generator ? "SEQ" : "NOTES");
}

int32_t KitSequencerMode::rowLengthTicks(InstrumentClip* clip, NoteRow* noteRow) {
	return noteRow->loopLengthIfIndependent ? noteRow->loopLengthIfIndependent : clip->loopLength;
}
int32_t KitSequencerMode::stepTicks() {
	return std::max<int32_t>(1, static_cast<int32_t>(currentSong->getSixteenthNoteLength()));
}

uint8_t KitSequencerMode::applyVelProfile(uint8_t profile, int32_t step, int32_t numSteps, uint8_t baseVelocity) {
	int32_t i = ((step % 16) + 16) % 16;
	int32_t phase = numSteps > 1 ? (step * 100) / (numSteps - 1) : 0;
	int32_t v = baseVelocity;
	switch (std::min<int32_t>(profile, kNumVelProfiles - 1)) {
	case 0:
		break;
	case 1:
		v = v * 70 / 100;
		break;
	case 2:
		v = v * 120 / 100;
		break;
	case 3:
		v = (i % 4 == 0) ? v * 125 / 100 : v * 75 / 100;
		break;
	case 4:
		v = (i == 4 || i == 12) ? v * 130 / 100 : v * 80 / 100;
		break;
	case 5:
		v = 50 + (v * phase) / 100;
		break;
	case 6:
		v = v - (v * phase) / 150;
		break;
	case 7:
		v = (i % 2 == 0) ? v * 120 / 100 : v * 70 / 100;
		break;
	case 8:
		v = (i % 4 == 0) ? v : v * 40 / 100;
		break;
	case 9:
		v = (i % 4 == 0) ? v * 125 / 100 : (i % 4 == 1) ? v * 55 / 100 : v * 90 / 100;
		break;
	case 10:
		v = (i % 4 == 0) ? 120 : (i % 2 == 0) ? 95 : 70;
		break;
	case 11:
		v = (i == 4 || i == 12) ? 127 : (i == 7 || i == 15) ? 90 : 65;
		break;
	case 12:
		v = (i % 4 == 0) ? 127 : v * 45 / 100;
		break;
	case 13:
		v = 60 + (40 * (8 - std::abs(8 - i))) / 8;
		break;
	case 14:
		v = 50 + static_cast<int32_t>((mix(0xA5, step, profile) % 78));
		break;
	case 15:
		v = 127;
		break;
	default:
		break;
	}
	return static_cast<uint8_t>(std::clamp<int32_t>(v, 1, 127));
}

int32_t KitSequencerMode::numSteps(int32_t rowLength, int32_t step) {
	return std::clamp<int32_t>((rowLength + step - 1) / step, 1, kMaxStepsPerRow);
}

// ---- Generators ----

int32_t KitSequencerMode::hitsForStep(Row const& row, int32_t step, int32_t numSteps, uint8_t& velocity) const {
	RowSettings const& s = row.settings;
	velocity = 100;
	if (s.density == 0) {
		return 0;
	}
	int32_t density = s.density;
	int32_t index = ((step - s.rotate) % numSteps + numSteps) % numSteps;

	switch (static_cast<GenType>(s.type)) {
	case GenType::EUCLID: {
		int32_t hits = std::min<int32_t>(row.fill ? density * 2 : density, numSteps);
		return ((index * hits) % numSteps) < hits ? 1 : 0;
	}
	case GenType::RANDOM: {
		int32_t chance = std::min<int32_t>(row.fill ? density + 8 : density, 16); // In 16ths
		return static_cast<int32_t>(mix(s.seed, index, 0x51) % 16) < chance ? 1 : 0;
	}
	case GenType::PATTERN: {
		uint16_t mask = kPatterns[std::min<int32_t>(density, 16) - 1];
		if (row.fill) {
			mask |= kPatterns[11]; // Add 8ths
		}
		return (mask >> (index % 16)) & 1;
	}
	case GenType::ROLL: {
		// Every step, split into ratchets, rising in velocity across the row
		velocity = static_cast<uint8_t>(40 + (80 * index) / std::max<int32_t>(1, numSteps - 1));
		int32_t ratchets = std::clamp<int32_t>(row.fill ? density * 2 : density, 1, 8);
		return ratchets;
	}
	default:
		return 0;
	}
}

template <typename F>
void KitSequencerMode::forEachEvent(Row const& row, int32_t rowLength, int32_t from, int32_t to, F&& callback) const {
	RowSettings const& s = row.settings;
	int32_t step = stepTicks();
	int32_t numberOfSteps = numSteps(rowLength, step);
	Feel const& feel = kFeels[std::min<int32_t>(s.feel, kNumFeels - 1)];

	int32_t swingDelay = (feel.swing - 50) * 2 * step / 100;
	int32_t shift = feel.shift * step / 100;
	int32_t humanTime = feel.humanTime * step / 100;
	int32_t margin = std::abs(shift) + swingDelay + humanTime + step;

	int32_t firstCycle = std::max<int32_t>(0, floorDiv(from - margin, rowLength));
	int32_t lastCycle = floorDiv(to + margin, rowLength);

	for (int32_t cycle = firstCycle; cycle <= lastCycle; cycle++) {
		int32_t cycleStart = cycle * rowLength;
		for (int32_t i = 0; i < numberOfSteps; i++) {
			int32_t base = cycleStart + i * step;
			if (base + margin <= from || base - margin > to) {
				continue;
			}
			uint8_t velocity = 100;
			int32_t ratchets = hitsForStep(row, i, numberOfSteps, velocity);
			if (ratchets <= 0) {
				continue;
			}
			velocity = applyVelProfile(s.velProfile, i, numberOfSteps, velocity);

			// Feel: swing, push/lazy, humanize
			uint32_t hash = mix(s.seed, cycle, i);
			int32_t offset = shift + ((i & 1) ? swingDelay : 0) + jitter(hash, humanTime);
			int32_t v = velocity + jitter(hash >> 8, feel.humanVelocity);

			int32_t spacing = std::max<int32_t>(1, step / ratchets);
			int32_t gate = std::max<int32_t>(1, std::min(step / 2, spacing / 2));
			for (int32_t r = 0; r < ratchets; r++) {
				int32_t tick = std::max<int32_t>(0, base + offset + r * spacing);
				if (tick > from && tick <= to) {
					callback(Event{tick, gate, static_cast<uint8_t>(std::clamp<int32_t>(v, 1, 127))});
				}
			}
		}
	}
}

void KitSequencerMode::patternString(Row const& row, int32_t numberOfSteps, char* out, int32_t outSize) const {
	int32_t shown = std::min<int32_t>(numberOfSteps, outSize - 1);
	bool truncated = numberOfSteps > outSize - 1;
	for (int32_t i = 0; i < shown; i++) {
		uint8_t velocity;
		out[i] = hitsForStep(row, i, numberOfSteps, velocity) ? 'x' : '.';
	}
	if (truncated && shown > 0) {
		out[shown - 1] = '>';
	}
	out[shown] = 0;
}

// ---- Playback ----

int32_t KitSequencerMode::currentClipTick(InstrumentClip* clip) {
	return clip->repeatCount * clip->loopLength + clip->lastProcessedPos;
}

bool KitSequencerMode::clipIsPlaying(InstrumentClip* clip) {
	return playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip);
}

void KitSequencerMode::triggerRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index,
                                  Row& row, uint8_t velocity, int32_t gate, int32_t ticksLate, int32_t now) {
	NoteRow* noteRow = clip->noteRows.getElement(index);
	Drum* drum = noteRow->drum;
	if (drum == nullptr || drum->kit == nullptr || noteRow->muted) {
		return;
	}
	if (row.noteOffAt >= 0) {
		releaseRow(modelStack, clip, index, row);
	}

	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(clip->getNoteRowId(noteRow, index), noteRow);
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStackWithNoteRow->addOtherTwoThings(drum->toModControllable(), &noteRow->paramManager);
	int16_t mpeValues[kNumExpressionDimensions] = {};
	drum->kit->noteOnPreKitArp(modelStackWithThreeMainThings, drum, velocity, mpeValues, MIDI_CHANNEL_NONE, 0,
	                           ticksLate, 0);

	row.noteOffAt = std::max<int32_t>(now + 1, now - ticksLate + gate);
	row.lastHitAt = now;
}

void KitSequencerMode::releaseRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index,
                                  Row& row) {
	row.noteOffAt = -1;
	NoteRow* noteRow = clip->noteRows.getElement(index);
	Drum* drum = noteRow->drum;
	if (drum == nullptr || drum->kit == nullptr) {
		return;
	}
	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(clip->getNoteRowId(noteRow, index), noteRow);
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStackWithNoteRow->addOtherTwoThings(drum->toModControllable(), &noteRow->paramManager);
	drum->kit->noteOffPreKitArp(modelStackWithThreeMainThings, drum, kDefaultLiftValue);
}

int32_t KitSequencerMode::processPlayback(void* modelStackPtr, int32_t absolutePlaybackPos) {
	auto* modelStack = static_cast<ModelStackWithTimelineCounter*>(modelStackPtr);
	auto* clip = static_cast<InstrumentClip*>(modelStack->getTimelineCounter());
	if (!isKitClip(clip) || clip->loopLength <= 0) {
		return kNever;
	}
	syncRows(clip);

	int32_t now = currentClipTick(clip);
	if (lastTick_ < 0 || now < lastTick_ || now - lastTick_ > clip->loopLength) {
		// Started, relaunched or jumped: start clean from here
		stopAllNotes(modelStackPtr);
		lastTick_ = now - 1;
	}

	int32_t next = kNever;
	bool needsRender = false;
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);

	for (int32_t i = 0; i < numRows; i++) {
		NoteRow* noteRow = clip->noteRows.getElement(i);
		Row& row = rows_[i];
		if (noteRow->drum == nullptr || row.drum != noteRow->drum || row.settings.generator == 0) {
			continue;
		}
		int32_t rowLength = rowLengthTicks(clip, noteRow);
		if (rowLength <= 0) {
			continue;
		}

		// Type changes wait for the row's loop start
		bool hasPendingChange = row.pendingType != kNone;
		if (hasPendingChange && now / rowLength != row.queuedCycle) {
			row.settings.type = row.pendingType;
			row.pendingType = kNone;
			hasPendingChange = false;
			needsRender = true;
		}

		if (row.noteOffAt >= 0 && row.noteOffAt <= now) {
			releaseRow(modelStack, clip, i, row);
		}

		if (row.settings.density) {
			bool ending =
			    currentPlaybackMode != nullptr && !currentPlaybackMode->willClipContinuePlayingAtEnd(modelStack);
			forEachEvent(row, rowLength, lastTick_, now, [&](Event const& event) {
				if (!rowAllowsHit(modelStack, clip, noteRow, i, ending)) {
					return;
				}
				triggerRow(modelStack, clip, i, row, event.velocity, event.gate, now - event.tick, now);
				needsRender = true;
			});

			// Next hit: look one step or so ahead first, then a couple of row cycles
			int32_t step = stepTicks();
			int32_t nextHit = kNever;
			auto keepEarliest = [&](Event const& event) { nextHit = std::min(nextHit, event.tick); };
			forEachEvent(row, rowLength, now, now + 2 * step, keepEarliest);
			if (nextHit == kNever) {
				forEachEvent(row, rowLength, now, now + 2 * rowLength, keepEarliest);
			}
			next = std::min(next, nextHit);
		}

		if (row.noteOffAt >= 0) {
			next = std::min(next, row.noteOffAt);
		}
		if (hasPendingChange) {
			next = std::min(next, (now / rowLength + 1) * rowLength);
		}
		int32_t flashEnd = row.lastHitAt + stepTicks() / 2;
		if (row.lastHitAt >= 0 && flashEnd > now) {
			next = std::min(next, flashEnd);
		}
		else if (row.lastHitAt >= 0 && flashEnd <= now && flashEnd > lastTick_) {
			needsRender = true; // The flash just ended
		}
	}

	lastTick_ = now;
	if (needsRender) {
		uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	}
	return next == kNever ? kNever : std::max<int32_t>(1, next - now);
}

void KitSequencerMode::stopAllNotes(void* modelStackPtr) {
	auto* modelStack = static_cast<ModelStackWithTimelineCounter*>(modelStackPtr);
	auto* clip = static_cast<InstrumentClip*>(modelStack->getTimelineCounter());
	lastTick_ = -1;
	if (!isKitClip(clip)) {
		return;
	}
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);
	for (int32_t i = 0; i < numRows; i++) {
		Row& row = rows_[i];
		if (row.noteOffAt >= 0 && row.drum == clip->noteRows.getElement(i)->drum) {
			releaseRow(modelStack, clip, i, row);
		}
		row.noteOffAt = -1;
		row.lastHitAt = -1;
	}
}

// ---- Rendering ----

bool KitSequencerMode::renderPads(uint32_t whichRows, RGB* image,
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xScroll,
                                  uint32_t xZoom, int32_t renderWidth, int32_t imageWidth) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return false;
	}
	syncRows(clip);
	// Mixed notes/gen: clip view composites row-by-row. Still paint any requested gen rows.
	bool handledAll = ownsAllNoteRows(clip);
	int32_t now = clipIsPlaying(clip) ? currentClipTick(clip) : -1;

	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		int32_t index = y + clip->yScroll;
		Row* rowPointer = rowFor(clip, index);
		if (rowPointer == nullptr || !rowShowsSeqUI(clip, *rowPointer)) {
			continue; // Notes / silent Affect Entire rows: normal clip view
		}
		RGB* line = &image[y * imageWidth];
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			line[x] = RGB{0, 0, 0};
			if (occupancyMask) {
				occupancyMask[y][x] = 0;
			}
		}
		Row& row = *rowPointer;
		RowSettings const& s = row.settings;
		uint8_t shownType = row.pendingType != kNone ? row.pendingType : s.type;
		RGB typeColour = kTypeColours[shownType % 4];
		bool flashing = now >= 0 && row.lastHitAt >= 0 && now - row.lastHitAt < stepTicks() / 2;

		auto set = [&](int32_t x, RGB colour, bool lit) {
			line[x] = colour;
			if (occupancyMask && lit) {
				occupancyMask[y][x] = 64;
			}
		};

		// Type pads
		for (int32_t x = 0; x < kTypePadEnd; x++) {
			RGB colour = kTypeColours[x];
			if (x == s.type && row.pendingType == kNone) {
				set(x, flashing ? tint(colour) : colour, true);
			}
			else if (x == row.pendingType) {
				set(x, kFillColour, true); // Queued for the next loop
			}
			else {
				set(x, dim(colour), false);
			}
		}

		// Fader — pad i owns consecutive pair; lit = lo, tinted = hi
		FaderTarget target = targetForRow(index);
		RGB colour;
		int32_t selectedPad;
		bool secondOfPair;
		bool hasValue;
		if (target == FaderTarget::DENSITY) {
			colour = flashing ? tint(typeColour) : typeColour;
			selectedPad = faderPadFor1Based(s.density);
			secondOfPair = faderValueIsHi1Based(s.density);
			hasValue = s.density > 0;
		}
		else {
			colour = target == FaderTarget::ROTATE ? kRotateColour
			         : target == FaderTarget::VEL  ? kVelColour
			                                       : kFeelColour;
			uint8_t value = target == FaderTarget::ROTATE ? s.rotate
			                : target == FaderTarget::VEL  ? s.velProfile
			                                              : s.feel;
			selectedPad = faderPadFor0Based(value);
			secondOfPair = faderValueIsHi0Based(value);
			hasValue = true;
		}
		for (int32_t i = 0; i < kFaderPads; i++) {
			bool selected = hasValue && i == selectedPad;
			set(kFaderPadStart + i, selected ? (secondOfPair ? tint(colour) : colour) : dim(colour), selected);
		}

		// Modifiers and fill
		bool modifierHeldHere = heldModifierRow_ == index;
		set(kRotatePad, modifierHeldHere && heldModifierX_ == kRotatePad ? kRotateColour : dim(kRotateColour),
		    modifierHeldHere && heldModifierX_ == kRotatePad);
		set(kVelPad, modifierHeldHere && heldModifierX_ == kVelPad ? kVelColour : dim(kVelColour),
		    modifierHeldHere && heldModifierX_ == kVelPad);
		set(kFeelPad, modifierHeldHere && heldModifierX_ == kFeelPad ? kFeelColour : dim(kFeelColour),
		    modifierHeldHere && heldModifierX_ == kFeelPad);
		set(kFillPad, row.fill ? kFillColour : dim(kFillColour), row.fill);
	}
	return handledAll;
}

bool KitSequencerMode::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                     uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	return false; // Normal kit mute and audition pads
}

// ---- Input ----

KitSequencerMode::FaderTarget KitSequencerMode::targetForRow(int32_t index) const {
	if (heldModifierRow_ != index) {
		return FaderTarget::DENSITY;
	}
	switch (heldModifierX_) {
	case kRotatePad:
		return FaderTarget::ROTATE;
	case kVelPad:
		return FaderTarget::VEL;
	case kFeelPad:
		return FaderTarget::FEEL;
	default:
		return FaderTarget::DENSITY;
	}
}

bool KitSequencerMode::handlePadPress(int32_t x, int32_t y, int32_t velocity) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return false;
	}
	syncRows(clip);
	int32_t index = y + clip->yScroll;

	// Learn + audition toggles generator vs notes for that row (works in both modes)
	if (x == kDisplayWidth + 1 && velocity > 0 && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		return toggleGenerator(clip, index);
	}

	if (x < 0 || x >= kDisplayWidth || y < 0 || y >= kDisplayHeight) {
		return false; // Sidebar: normal audition and mute
	}
	if (velocity > 0 && Buttons::isShiftButtonPressed()) {
		return false; // Shift + pad: normal sound-editor shortcut for the selected drum (releases still land here,
		              // so a held Fill or modifier can't get stuck)
	}
	Row* rowPointer = rowFor(clip, index);
	if (rowPointer == nullptr) {
		return true;
	}
	if (!rowShowsSeqUI(clip, *rowPointer)) {
		return false; // Notes / silent Affect Entire row: normal grid editing
	}
	Row& row = *rowPointer;
	bool on = velocity > 0;

	if (x < kTypePadEnd) {
		if (!on) {
			return true;
		}
		uint8_t current = row.pendingType != kNone ? row.pendingType : row.settings.type;
		if (x == current) {
			// Re-roll: a new variation of the same type
			row.settings.seed = static_cast<uint16_t>(random(65534) + 1);
			if (static_cast<GenType>(current) == GenType::EUCLID) {
				NoteRow* noteRow = clip->noteRows.getElement(index);
				int32_t n = numSteps(rowLengthTicks(clip, noteRow), stepTicks());
				row.settings.rotate = static_cast<uint8_t>(random(std::min<int32_t>(n, 16) - 1));
			}
		}
		else if (clipIsPlaying(clip)) {
			NoteRow* noteRow = clip->noteRows.getElement(index);
			row.pendingType = static_cast<uint8_t>(x);
			row.queuedCycle = currentClipTick(clip) / std::max<int32_t>(1, rowLengthTicks(clip, noteRow));
			clip->expectEvent();
		}
		else {
			row.settings.type = static_cast<uint8_t>(x);
			row.pendingType = kNone;
		}
		showRowInfo(clip, index, row, FaderTarget::DENSITY);
		return true;
	}

	if (x < kFaderPadStart + kFaderPads) {
		if (on) {
			setFaderValue(clip, index, row, targetForRow(index), x - kFaderPadStart);
		}
		return true;
	}

	if (x == kRotatePad || x == kVelPad || x == kFeelPad) {
		if (on) {
			heldModifierX_ = static_cast<int8_t>(x);
			heldModifierRow_ = static_cast<int8_t>(index);
			showRowInfo(clip, index, row, targetForRow(index));
		}
		else if (heldModifierX_ == x && heldModifierRow_ == index) {
			heldModifierX_ = -1;
			heldModifierRow_ = -1;
		}
		return true;
	}

	if (x == kFillPad) {
		row.fill = on;
		clip->expectEvent();
		return true;
	}
	return true;
}

void KitSequencerMode::setFaderValue(InstrumentClip* clip, int32_t index, Row& row, FaderTarget target,
                                     int32_t padIndex) {
	RowSettings& s = row.settings;
	padIndex = std::clamp<int32_t>(padIndex, 0, kFaderPads - 1);

	switch (target) {
	case FaderTarget::DENSITY:
		// Pad 0: 1 → 2 → off. Pad 1: 3 → 4 → off. …
		s.density = cycleFaderPair(s.density, faderPairLo1Based(padIndex), faderPairHi1Based(padIndex), true);
		break;
	case FaderTarget::ROTATE:
		s.rotate = cycleFaderPair(s.rotate, faderPairLo0Based(padIndex), faderPairHi0Based(padIndex), false);
		break;
	case FaderTarget::VEL:
		s.velProfile = std::min<uint8_t>(
		    cycleFaderPair(s.velProfile, faderPairLo0Based(padIndex), faderPairHi0Based(padIndex), false),
		    static_cast<uint8_t>(kNumVelProfiles - 1));
		break;
	case FaderTarget::FEEL:
		s.feel =
		    std::min<uint8_t>(cycleFaderPair(s.feel, faderPairLo0Based(padIndex), faderPairHi0Based(padIndex), false),
		                      static_cast<uint8_t>(kNumFeels - 1));
		break;
	}
	clip->expectEvent();
	showRowInfo(clip, index, row, target);
}
void KitSequencerMode::showRowInfo(InstrumentClip* clip, int32_t index, Row const& row, FaderTarget target) {
	if (display == nullptr) {
		return;
	}
	RowSettings const& s = row.settings;
	uint8_t type = row.pendingType != kNone ? row.pendingType : s.type;
	NoteRow* noteRow = clip->noteRows.getElement(index);
	int32_t n = numSteps(rowLengthTicks(clip, noteRow), stepTicks());

	char label[20];
	switch (target) {
	case FaderTarget::ROTATE:
		snprintf(label, sizeof(label), "ROTATE %d", s.rotate);
		break;
	case FaderTarget::VEL:
		snprintf(label, sizeof(label), "VEL %s",
		         kVelProfileNames[std::min<int32_t>(s.velProfile, kNumVelProfiles - 1)]);
		break;
	case FaderTarget::FEEL:
		snprintf(label, sizeof(label), "FEEL %s", kFeels[std::min<int32_t>(s.feel, kNumFeels - 1)].name);
		break;
	default:
		if (s.density == 0) {
			snprintf(label, sizeof(label), "%s OFF", kTypeNames[type % 4]);
		}
		else {
			switch (static_cast<GenType>(type)) {
			case GenType::EUCLID:
				snprintf(label, sizeof(label), "EUCLID %d/%d", (int)std::min<int32_t>(s.density, n), (int)n);
				break;
			case GenType::RANDOM:
				snprintf(label, sizeof(label), "RANDOM %d%%", s.density * 100 / 16);
				break;
			case GenType::PATTERN:
				snprintf(label, sizeof(label), "PATTERN %d", s.density);
				break;
			default:
				snprintf(label, sizeof(label), "ROLL x%d", (int)std::min<int32_t>(s.density, 8));
				break;
			}
		}
		break;
	}

	if (!display->haveOLED()) {
		display->displayPopup(label);
		return;
	}

	Row preview = row;
	preview.settings.type = type;
	char pattern[17];
	patternString(preview, n, pattern, sizeof(pattern));

	char buffer[40];
	snprintf(buffer, sizeof(buffer), "%s%s\n%s", label, row.pendingType != kNone ? ">" : "", pattern);
	display->popupTextTemporary(buffer);
}

// ---- Scenes ----

size_t KitSequencerMode::captureScene(void* buffer, size_t maxSize) {
	size_t size = sizeof(RowSettings) * kMaxRows;
	if (maxSize < size) {
		return 0;
	}
	auto* out = static_cast<RowSettings*>(buffer);
	for (int32_t i = 0; i < kMaxRows; i++) {
		out[i] = rows_[i].settings;
	}
	return size;
}

bool KitSequencerMode::recallScene(const void* buffer, size_t size) {
	if (size != sizeof(RowSettings) * kMaxRows) {
		return false;
	}
	auto const* in = static_cast<RowSettings const*>(buffer);
	for (int32_t i = 0; i < kMaxRows; i++) {
		rows_[i].settings = in[i];
		rows_[i].pendingType = kNone;
	}
	return true;
}

// ---- Files ----

void KitSequencerMode::writeToFile(Serializer& writer, bool includeScenes) {
	int32_t numRows = 0;
	for (int32_t i = 0; i < kMaxRows; i++) {
		if (rows_[i].drum != nullptr || rows_[i].bindByIndex) {
			numRows = i + 1;
		}
	}

	constexpr int32_t kBytesPerRow = 8;
	uint8_t data[kMaxRows * kBytesPerRow] = {};
	for (int32_t i = 0; i < numRows; i++) {
		RowSettings const& s = rows_[i].settings;
		uint8_t* d = &data[i * kBytesPerRow];
		d[0] = rows_[i].pendingType != kNone ? rows_[i].pendingType : s.type;
		d[1] = s.density;
		d[2] = s.rotate;
		d[3] = s.velProfile;
		d[4] = s.feel;
		d[5] = static_cast<uint8_t>(s.seed & 0xFF);
		d[6] = static_cast<uint8_t>(s.seed >> 8);
		// Bit 0: 0 = generator (default / older songs), 1 = notes row
		d[7] = s.generator ? 0 : 1;
	}

	writer.writeOpeningTagBeginning("kitSequencer");
	writer.writeAttribute("numRows", numRows);
	if (numRows > 0) {
		writer.writeAttributeHexBytes("rowData", data, numRows * kBytesPerRow);
	}
	writer.closeTag();
}

Error KitSequencerMode::readFromFile(Deserializer& reader) {
	constexpr int32_t kBytesPerRow = 8;
	uint8_t data[kMaxRows * kBytesPerRow] = {};
	int32_t numRows = 0;
	int32_t bytesRead = 0;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "numRows")) {
			numRows = std::clamp<int32_t>(reader.readTagOrAttributeValueInt(), 0, kMaxRows);
		}
		else if (!strcmp(tagName, "rowData")) {
			bytesRead = reader.readTagOrAttributeValueHexBytes(data, sizeof(data));
		}
		reader.exitTag(tagName);
	}

	numRows = std::min<int32_t>(numRows, std::max<int32_t>(0, bytesRead) / kBytesPerRow);
	rows_ = {};
	for (int32_t i = 0; i < numRows; i++) {
		uint8_t const* d = &data[i * kBytesPerRow];
		Row& row = rows_[i];
		row.settings.type = d[0] < static_cast<uint8_t>(GenType::NUM) ? d[0] : 0;
		row.settings.density = std::min<uint8_t>(d[1], 16);
		row.settings.rotate = std::min<uint8_t>(d[2], 15);
		row.settings.velProfile = d[3] < kNumVelProfiles ? d[3] : 0;
		row.settings.feel = d[4] < kNumFeels ? d[4] : 0;
		row.settings.seed = static_cast<uint16_t>(d[5] | (d[6] << 8));
		row.settings.generator = (d[7] & 1) ? 0 : 1;
		row.bindByIndex = true;
	}
	lastTick_ = -1;
	return Error::NONE;
}

bool KitSequencerMode::copyFrom(SequencerMode* other) {
	if (other == nullptr || other->name() != l10n::String::STRING_FOR_KIT_SEQ) {
		return false;
	}
	auto* source = static_cast<KitSequencerMode*>(other);
	for (int32_t i = 0; i < kMaxRows; i++) {
		rows_[i] = Row{};
		rows_[i].settings = source->rows_[i].settings;
		rows_[i].drum = source->rows_[i].drum;
		rows_[i].bindByIndex = source->rows_[i].bindByIndex;
	}
	lastTick_ = -1;
	return true;
}

} // namespace deluge::model::clip::sequencer::modes
