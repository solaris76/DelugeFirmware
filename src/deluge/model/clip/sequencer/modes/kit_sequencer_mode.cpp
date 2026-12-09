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
#include "processing/engines/audio_engine.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace deluge::model::clip::sequencer::modes {

namespace {

constexpr int32_t kNever = std::numeric_limits<int32_t>::max();
constexpr int32_t kTypePadEnd = 4;    // x0-x3
constexpr int32_t kFaderPadStart = 4; // x4-x11
constexpr int32_t kFaderPads = 8;
constexpr int32_t kRotatePad = 12;
constexpr int32_t kRatePad = 13;
constexpr int32_t kFeelPad = 14;
constexpr int32_t kFillPad = 15;
constexpr int32_t kMaxStepsPerRow = 256;
constexpr uint32_t kDoubleTapSamples = kSampleRate * 3 / 10; // 300 ms

// ---- Tables ----

struct Rate {
	int32_t numerator; // Step length = a 16th * numerator / denominator
	int32_t denominator;
	char const* name;
	char const* shortName;
};
constexpr Rate kRates[KitSequencerMode::kNumRates] = {
    {4, 1, "1/4x", "R.25"}, {2, 1, "1/2x", "R.5"},     {1, 1, "1x", "R1"},      {1, 2, "2x", "R2"},
    {1, 4, "4x", "R4"},     {2, 3, "TRIPLET", "TRIP"}, {3, 2, "DOTTED", "DOT"}, {1, 3, "3x", "R3"},
};

enum class Accent : uint8_t { NONE, DOWNBEATS, OFFBEATS, GHOST };

struct Feel {
	char const* name;
	char const* shortName;
	int8_t swing;     // Percent, 50 = straight (MPC-style: the second 16th of each pair lands at swing% of the pair)
	int8_t shift;     // Percent of a step, negative = early (push), positive = late (lazy)
	int8_t humanTime; // Random timing, +/- percent of a step, fresh every hit
	int8_t humanVelocity; // Random velocity, +/- this much
	Accent accent;
	bool shuffleAccent; // Accent the downbeats too
};
constexpr Feel kFeels[KitSequencerMode::kNumFeels] = {
    {"STRAIGHT", "STR", 50, 0, 0, 0, Accent::NONE, false},
    {"SWING 54", "S54", 54, 0, 0, 0, Accent::NONE, false},
    {"SWING 58", "S58", 58, 0, 0, 0, Accent::NONE, false},
    {"SWING 62", "S62", 62, 0, 0, 0, Accent::NONE, false},
    {"SWING 66", "S66", 66, 0, 0, 0, Accent::NONE, false},
    {"PUSH", "PUSH", 50, -8, 0, 0, Accent::NONE, false},
    {"LAZY", "LAZY", 50, 8, 0, 0, Accent::NONE, false},
    {"HUMAN", "HUM", 50, 0, 6, 16, Accent::NONE, false},
    {"SWING 71", "S71", 71, 0, 0, 0, Accent::NONE, false},
    {"SHUFFLE", "SHUF", 62, 0, 0, 0, Accent::DOWNBEATS, true},
    {"HUMAN+", "HUM+", 50, 0, 12, 30, Accent::NONE, false},
    {"PUSH+HUMAN", "PU-H", 50, -8, 6, 16, Accent::NONE, false},
    {"LAZY+HUMAN", "LA-H", 50, 8, 6, 16, Accent::NONE, false},
    {"ACCENT DOWN", "ACCD", 50, 0, 0, 0, Accent::DOWNBEATS, false},
    {"ACCENT OFF", "ACCO", 50, 0, 0, 0, Accent::OFFBEATS, false},
    {"GHOST", "GHST", 50, 0, 0, 0, Accent::GHOST, false},
};

constexpr uint16_t steps(std::initializer_list<int> list) {
	uint16_t mask = 0;
	for (int s : list) {
		mask |= static_cast<uint16_t>(1u << s);
	}
	return mask;
}

/// Classic one-bar rows (16 steps), picked by the fader in Pattern mode.
constexpr uint16_t kPatterns[16] = {
    steps({0, 4, 8, 12}),                             // 1 four on the floor
    steps({4, 12}),                                   // 2 backbeat
    steps({2, 6, 10, 14}),                            // 3 offbeat 8ths
    steps({0, 2, 4, 6, 8, 10, 12, 14}),               // 4 8ths
    0xFFFF,                                           // 5 16ths
    steps({0, 6, 12}),                                // 6 tresillo
    steps({0, 3, 6, 10, 12}),                         // 7 son clave 3-2
    steps({0, 3, 7, 10, 12}),                         // 8 rumba clave
    steps({0, 3, 6, 10, 13}),                         // 9 bossa
    steps({0, 2, 10}),                                // 10 break kick
    steps({4, 7, 9, 12, 15}),                         // 11 break snare
    steps({0, 2, 3, 4, 6, 7, 8, 10, 11, 12, 14, 15}), // 12 gallop
    steps({0, 3, 4, 7, 8, 11, 12, 15}),               // 13 shuffle hat
    steps({0, 3, 8, 11}),                             // 14 syncopated
    steps({8}),                                       // 15 half-time
    steps({1, 2, 3, 5, 6, 7, 9, 10, 11, 13, 14, 15}), // 16 all but the beats
};

constexpr RGB kTypeColours[4] = {
    RGB{255, 90, 0},  // Euclid: orange
    RGB{0, 190, 255}, // Random: cyan
    RGB{255, 20, 50}, // Pattern: red
    RGB{150, 255, 0}, // Roll: lime
};
constexpr char const* kTypeNames[4] = {"EUCLID", "RANDOM", "PATTERN", "ROLL"};
constexpr char const* kTypeShortNames[4] = {"EUCL", "RAND", "PATT", "ROLL"};
constexpr char const* kTypeTinyNames[4] = {"EU", "RA", "PA", "RO"};
constexpr RGB kRotateColour{0, 70, 255};
constexpr RGB kRateColour{0, 255, 70};
constexpr RGB kFeelColour{190, 0, 255};
constexpr RGB kFillColour{255, 255, 255};

// OLED popup lines are ~19 chars; keep names short and consistent with "..."
constexpr size_t kOledNameChars = 8;

void copyTruncated(char* dest, size_t destSize, char const* src, size_t maxChars) {
	if (destSize == 0) {
		return;
	}
	if (src == nullptr) {
		dest[0] = 0;
		return;
	}
	size_t len = strlen(src);
	if (len <= maxChars) {
		snprintf(dest, destSize, "%s", src);
		return;
	}
	if (maxChars <= 3) {
		snprintf(dest, destSize, "%.*s", (int)std::min(maxChars, destSize - 1), src);
		return;
	}
	snprintf(dest, destSize, "%.*s...", (int)(maxChars - 3), src);
}

void fillRowName(char* dest, size_t destSize, NoteRow* noteRow, size_t maxChars = kOledNameChars) {
	if (noteRow != nullptr && noteRow->drum != nullptr) {
		copyTruncated(dest, destSize, noteRow->drum->getDrumName().c_str(), maxChars);
	}
	else {
		snprintf(dest, destSize, "ROW");
	}
}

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
			next[i].drum = drum; // A new row starts silent (may be overwritten below on full kit change)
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
			next[i].pendingRate = kNone;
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

bool KitSequencerMode::ownsNoteRow(int32_t noteRowIndex) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip) || noteRowIndex < 0 || noteRowIndex >= kMaxRows) {
		return false;
	}
	syncRows(clip);
	Row* row = rowFor(clip, noteRowIndex);
	return row != nullptr && row->settings.generator != 0;
}

bool KitSequencerMode::ownsAllNoteRows() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!isKitClip(clip)) {
		return true;
	}
	syncRows(clip);
	int32_t numRows = std::min<int32_t>(clip->noteRows.getNumElements(), kMaxRows);
	for (int32_t i = 0; i < numRows; i++) {
		if (rows_[i].settings.generator == 0) {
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
	if (row.settings.generator == 0) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
		if (row.noteOffAt >= 0) {
			releaseRow(modelStack, clip, noteRowIndex, row);
		}
		row.fill = false;
		row.pendingType = kNone;
		row.pendingRate = kNone;
		row.lastHitAt = -1;
		if (heldModifierRow_ == noteRowIndex) {
			heldModifierX_ = -1;
			heldModifierRow_ = -1;
		}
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
			if (row.noteOffAt >= 0) {
				releaseRow(modelStack, clip, i, row);
			}
			row.fill = false;
			row.pendingType = kNone;
			row.pendingRate = kNone;
			row.lastHitAt = -1;
			if (heldModifierRow_ == i) {
				heldModifierX_ = -1;
				heldModifierRow_ = -1;
			}
		}
	}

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

void KitSequencerMode::showGeneratorToggle(InstrumentClip* clip, int32_t index, Row const& row) {
	if (display == nullptr) {
		return;
	}
	if (!display->haveOLED()) {
		display->displayPopup(row.settings.generator ? "KSEQ" : "NOTE");
		return;
	}
	char name[16];
	fillRowName(name, sizeof(name), clip->noteRows.getElement(index));
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%s\n%s", name, row.settings.generator ? "SEQ" : "NOTES");
	display->popupTextTemporary(buffer);
}

int32_t KitSequencerMode::rowLengthTicks(InstrumentClip* clip, NoteRow* noteRow) {
	return noteRow->loopLengthIfIndependent ? noteRow->loopLengthIfIndependent : clip->loopLength;
}

int32_t KitSequencerMode::stepTicks(uint8_t rate) {
	Rate const& r = kRates[std::min<int32_t>(rate, kNumRates - 1)];
	int32_t sixteenth = static_cast<int32_t>(currentSong->getSixteenthNoteLength());
	return std::max<int32_t>(1, sixteenth * r.numerator / r.denominator);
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
			mask |= kPatterns[3]; // Add 8ths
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
	int32_t step = stepTicks(s.rate);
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

			// Feel: swing, push/lazy and fresh-per-hit humanize
			uint32_t hash = mix(s.seed, cycle, i);
			int32_t offset = shift + ((i & 1) ? swingDelay : 0) + jitter(hash, humanTime);

			int32_t v = velocity;
			bool beat = (i % 4) == 0;
			bool offbeat = (i % 4) == 2;
			switch (feel.accent) {
			case Accent::DOWNBEATS:
				v = beat ? v * 120 / 100 : v * 85 / 100;
				break;
			case Accent::OFFBEATS:
				v = offbeat ? v * 120 / 100 : v * 85 / 100;
				break;
			case Accent::GHOST:
				v = (i & 1) ? v * 45 / 100 : v;
				break;
			default:
				break;
			}
			v += jitter(hash >> 8, feel.humanVelocity);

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

		// Type and rate changes wait for the row's loop start
		bool hasPendingChange = row.pendingType != kNone || row.pendingRate != kNone;
		if (hasPendingChange && now / rowLength != row.queuedCycle) {
			if (row.pendingType != kNone) {
				row.settings.type = row.pendingType;
			}
			if (row.pendingRate != kNone) {
				row.settings.rate = row.pendingRate;
			}
			row.pendingType = kNone;
			row.pendingRate = kNone;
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
			int32_t step = stepTicks(row.settings.rate);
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
		int32_t flashEnd = row.lastHitAt + stepTicks(row.settings.rate) / 2;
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
	bool handledAll = ownsAllNoteRows();
	int32_t now = clipIsPlaying(clip) ? currentClipTick(clip) : -1;

	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		int32_t index = y + clip->yScroll;
		Row* rowPointer = rowFor(clip, index);
		if (rowPointer == nullptr || rowPointer->settings.generator == 0) {
			continue; // Notes rows are drawn by the normal clip view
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
		bool flashing = now >= 0 && row.lastHitAt >= 0 && now - row.lastHitAt < stepTicks(s.rate) / 2;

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

		// Fader
		FaderTarget target = targetForRow(index);
		if (target == FaderTarget::DENSITY) {
			RGB colour = flashing ? tint(typeColour) : typeColour;
			int32_t value = s.density;
			for (int32_t i = 0; i < kFaderPads; i++) {
				if (value > kFaderPads && i < value - kFaderPads) {
					set(kFaderPadStart + i, tint(colour), true); // Upper half (Shift values)
				}
				else if (i < value) {
					set(kFaderPadStart + i, colour, true);
				}
				else {
					set(kFaderPadStart + i, dim(typeColour), false);
				}
			}
		}
		else {
			RGB colour = target == FaderTarget::ROTATE ? kRotateColour
			             : target == FaderTarget::RATE ? kRateColour
			                                           : kFeelColour;
			int32_t value = target == FaderTarget::ROTATE ? s.rotate
			                : target == FaderTarget::RATE ? (row.pendingRate != kNone ? row.pendingRate : s.rate)
			                                              : s.feel;
			for (int32_t i = 0; i < kFaderPads; i++) {
				bool selected = (value % kFaderPads) == i;
				set(kFaderPadStart + i, selected ? (value >= kFaderPads ? tint(colour) : colour) : dim(colour),
				    selected);
			}
		}

		// Modifiers and fill
		bool modifierHeldHere = heldModifierRow_ == index;
		set(kRotatePad, modifierHeldHere && heldModifierX_ == kRotatePad ? kRotateColour : dim(kRotateColour),
		    modifierHeldHere && heldModifierX_ == kRotatePad);
		set(kRatePad, modifierHeldHere && heldModifierX_ == kRatePad ? kRateColour : dim(kRateColour),
		    modifierHeldHere && heldModifierX_ == kRatePad);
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
	case kRatePad:
		return FaderTarget::RATE;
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
	if (rowPointer->settings.generator == 0) {
		return false; // Notes row: normal grid editing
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
				int32_t n = numSteps(rowLengthTicks(clip, noteRow), stepTicks(row.settings.rate));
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
			// Double-tap the same pad quickly: the upper half (value + 8)
			uint32_t now = AudioEngine::audioSampleTimer;
			bool doubleTap =
			    lastFaderTapPad_ == x && lastFaderTapRow_ == index && (now - lastFaderTapTime_) < kDoubleTapSamples;
			if (doubleTap) {
				lastFaderTapPad_ = -1;
			}
			else {
				lastFaderTapPad_ = static_cast<int8_t>(x);
				lastFaderTapRow_ = static_cast<int8_t>(index);
				lastFaderTapTime_ = now;
			}
			setFaderValue(clip, index, row, targetForRow(index), x - kFaderPadStart, doubleTap);
		}
		return true;
	}

	if (x == kRotatePad || x == kRatePad || x == kFeelPad) {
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
                                     int32_t padIndex, bool upperHalf) {
	int32_t value = padIndex + (upperHalf ? kFaderPads : 0); // 0-15
	RowSettings& s = row.settings;
	switch (target) {
	case FaderTarget::DENSITY:
		// Tapping the current value clears the row (a double-tap always sets the upper value)
		s.density = (!upperHalf && s.density == value + 1) ? 0 : static_cast<uint8_t>(value + 1);
		break;
	case FaderTarget::ROTATE:
		s.rotate = static_cast<uint8_t>(value);
		break;
	case FaderTarget::RATE: {
		uint8_t rate = static_cast<uint8_t>(std::min<int32_t>(value, kNumRates - 1));
		if (clipIsPlaying(clip)) {
			NoteRow* noteRow = clip->noteRows.getElement(index);
			row.pendingRate = rate;
			row.queuedCycle = currentClipTick(clip) / std::max<int32_t>(1, rowLengthTicks(clip, noteRow));
		}
		else {
			s.rate = rate;
			row.pendingRate = kNone;
		}
		break;
	}
	case FaderTarget::FEEL:
		s.feel = static_cast<uint8_t>(std::min<int32_t>(value, kNumFeels - 1));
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
	uint8_t rate = row.pendingRate != kNone ? row.pendingRate : s.rate;
	NoteRow* noteRow = clip->noteRows.getElement(index);
	int32_t n = numSteps(rowLengthTicks(clip, noteRow), stepTicks(rate));

	if (!display->haveOLED()) {
		char buffer[8];
		switch (target) {
		case FaderTarget::ROTATE:
			snprintf(buffer, sizeof(buffer), "ROT%d", s.rotate);
			break;
		case FaderTarget::RATE:
			snprintf(buffer, sizeof(buffer), "%s", kRates[rate].shortName);
			break;
		case FaderTarget::FEEL:
			snprintf(buffer, sizeof(buffer), "%s", kFeels[s.feel].shortName);
			break;
		default:
			if (s.density == 0) {
				snprintf(buffer, sizeof(buffer), "OFF");
			}
			else {
				snprintf(buffer, sizeof(buffer), "%c%d", kTypeShortNames[type % 4][0], s.density);
			}
			break;
		}
		display->displayPopup(buffer);
		return;
	}

	char name[16];
	fillRowName(name, sizeof(name), noteRow);

	char value[20];
	switch (target) {
	case FaderTarget::ROTATE:
		snprintf(value, sizeof(value), "ROT %d/%d", s.rotate, (int)n);
		break;
	case FaderTarget::RATE:
		snprintf(value, sizeof(value), "%s", kRates[rate].name);
		break;
	case FaderTarget::FEEL:
		snprintf(value, sizeof(value), "%s", kFeels[s.feel].shortName);
		break;
	default:
		if (s.density == 0) {
			snprintf(value, sizeof(value), "OFF");
		}
		else {
			switch (static_cast<GenType>(type)) {
			case GenType::EUCLID:
				snprintf(value, sizeof(value), "%d/%d", (int)std::min<int32_t>(s.density, n), (int)n);
				break;
			case GenType::RANDOM:
				snprintf(value, sizeof(value), "%d%%", s.density * 100 / 16);
				break;
			case GenType::PATTERN:
				snprintf(value, sizeof(value), "P%d", s.density);
				break;
			default:
				snprintf(value, sizeof(value), "x%d", (int)std::min<int32_t>(s.density, 8));
				break;
			}
		}
		break;
	}

	Row preview = row;
	preview.settings.type = type;
	preview.settings.rate = rate;
	char pattern[17];
	patternString(preview, n, pattern, sizeof(pattern));

	// Two tidy lines (+ pattern): "KickB... EU>" / "8/16" / "x.x.x...."
	char buffer[48];
	snprintf(buffer, sizeof(buffer), "%s %s%s\n%s\n%s", name, kTypeTinyNames[type % 4],
	         (row.pendingType != kNone || row.pendingRate != kNone) ? ">" : "", value, pattern);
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
		rows_[i].pendingRate = kNone;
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
		d[3] = rows_[i].pendingRate != kNone ? rows_[i].pendingRate : s.rate;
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
		row.settings.rate = d[3] < kNumRates ? d[3] : 2;
		row.settings.feel = d[4] < kNumFeels ? d[4] : 0;
		row.settings.seed = static_cast<uint16_t>(d[5] | (d[6] << 8));
		row.settings.generator = (d[7] & 1) ? 0 : 1;
		row.bindByIndex = true;
	}
	numRowsLoaded_ = numRows;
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
	numRowsLoaded_ = source->numRowsLoaded_;
	lastTick_ = -1;
	return true;
}

} // namespace deluge::model::clip::sequencer::modes
