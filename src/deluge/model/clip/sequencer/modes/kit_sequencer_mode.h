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

#pragma once

#include "model/clip/sequencer/sequencer_mode.h"
#include <array>
#include <cstdint>

class Drum;
class InstrumentClip;
class NoteRow;
class ModelStackWithTimelineCounter;

namespace deluge::model::clip::sequencer::modes {

/**
 * Kit Sequencer Mode - per-row rhythm generators mixed with normal note rows.
 *
 * Layout per generator kit row (rows scroll with the vertical encoder, as in kit view):
 * - x0-x3:   Type, direct: Euclid, Random, Pattern, Roll. Tapping the lit type re-rolls a variation.
 * - x4-x11:  Fader (8 pads). Each pad owns a pair: pad 1 = 1|2, pad 2 = 3|4, … pad 8 = 15|16.
 *            Tap toggles within that pair (density: third tap on a pair = off). Modifiers remap.
 * - x12:     Hold: fader sets Rotate.
 * - x13:     Hold: fader sets Velocity profile (accents / dynamics).
 * - x14:     Hold: fader sets Feel (timing: swing / push / lazy / humanize).
 * - x15:     Hold: Fill.
 * - Sidebar: normal kit audition and mute. Hold audition + turn <> to set the row's length (normal Deluge gesture).
 * - Learn + audition: toggle that row between generator and normal notes.
 * - Shift + pad: normal sound-editor shortcuts for the selected drum. Row automation keeps playing.
 *
 * Rows left on notes keep their grid and play through the normal clip path. Generator settings for a
 * row are kept while it is on notes, and come back when you toggle it on again.
 */
class KitSequencerMode : public SequencerMode {
public:
	KitSequencerMode() = default;
	~KitSequencerMode() override = default;

	l10n::String name() override { return l10n::String::STRING_FOR_KIT_SEQ; }

	bool supportsInstrument() override { return false; }
	bool supportsKit() override { return true; }
	bool supportsMIDI() override { return false; }
	bool supportsCV() override { return false; }
	bool supportsAudio() override { return false; }
	bool allowsNoteRowLengthEdit() override { return true; }
	bool playsRowAutomation() override { return true; }
	bool ownsNoteRow(InstrumentClip* clip, int32_t noteRowIndex) override;
	bool ownsAllNoteRows(InstrumentClip* clip) override;

	/// Arm / disarm this row as a generator. false = normal notes for that row.
	void setRowGenerator(int32_t noteRowIndex, bool generator);

	/// Opt-in path: this row alone is a generator; every other row stays on notes.
	void enableOnlyRow(int32_t noteRowIndex);

	/// True if at least one row is still a generator.
	bool anyGeneratorRows();

	bool renderPads(uint32_t whichRows, RGB* image, uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
	                int32_t xScroll, uint32_t xZoom, int32_t renderWidth, int32_t imageWidth) override;
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	bool handlePadPress(int32_t x, int32_t y, int32_t velocity) override;
	bool handleHorizontalEncoder(int32_t offset, bool encoderPressed) override { return false; }

	int32_t processPlayback(void* modelStack, int32_t absolutePlaybackPos) override;
	void stopAllNotes(void* modelStack) override;

	size_t captureScene(void* buffer, size_t maxSize) override;
	bool recallScene(const void* buffer, size_t size) override;

	void writeToFile(Serializer& writer, bool includeScenes = true) override;
	Error readFromFile(Deserializer& reader) override;
	bool copyFrom(SequencerMode* other) override;

	enum class GenType : uint8_t { EUCLID, RANDOM, PATTERN, ROLL, NUM };

	static constexpr int32_t kMaxRows = 64;
	static constexpr int32_t kNumVelProfiles = 16;
	static constexpr int32_t kNumFeels = 16;
	static constexpr uint8_t kNone = 0xFF;

	/// Saved settings for one kit row.
	struct RowSettings {
		uint8_t type = static_cast<uint8_t>(GenType::EUCLID);
		uint8_t density = 0;    // 0 = silent, 1-16
		uint8_t rotate = 0;     // 0-15
		uint8_t velProfile = 0; // Index into the velocity profile table
		uint8_t feel = 0;       // Index into the feel table, 0 = straight
		uint16_t seed = 1;
		uint8_t generator = 1; // 1 = kit-seq generator, 0 = normal notes for this row
	};

	/// One kit row: settings plus playback state. Bound to its NoteRow by Drum pointer, or by index after loading.
	struct Row {
		RowSettings settings;
		Drum* drum = nullptr;
		bool bindByIndex = false; // Loaded from a file before the kit's drums existed
		// Changes that wait for the row's next loop start
		uint8_t pendingType = kNone;
		int32_t queuedCycle = 0;
		// Playback
		bool fill = false;
		int32_t noteOffAt = -1; // Clip tick of the pending note-off, -1 if no note is sounding
		int32_t lastHitAt = -1; // Clip tick of the last hit, for the pad flash
	};

private:
	enum class FaderTarget : uint8_t { DENSITY, ROTATE, VEL, FEEL };

	struct Event {
		int32_t tick;
		int32_t gate;
		uint8_t velocity;
	};

	std::array<Row, kMaxRows> rows_{};
	int32_t lastTick_ = -1; // Clip tick processed last time, -1 = not playing
	int8_t heldModifierX_ = -1;
	int8_t heldModifierRow_ = -1; // NoteRow index the modifier is held on

	// Rows
	void syncRows(InstrumentClip* clip);
	Row* rowFor(InstrumentClip* clip, int32_t noteRowIndex);
	bool rowShowsSeqUI(InstrumentClip* clip, Row const& row) const;
	static int32_t rowLengthTicks(InstrumentClip* clip, NoteRow* noteRow);
	static int32_t stepTicks();
	static int32_t numSteps(int32_t rowLength, int32_t step);
	static uint8_t applyVelProfile(uint8_t profile, int32_t step, int32_t numSteps, uint8_t baseVelocity);

	// Generators
	int32_t hitsForStep(Row const& row, int32_t step, int32_t numSteps, uint8_t& velocity) const;
	template <typename F>
	void forEachEvent(Row const& row, int32_t rowLength, int32_t from, int32_t to, F&& callback) const;
	void patternString(Row const& row, int32_t numSteps, char* out, int32_t outSize) const;

	// Playback
	void triggerRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index, Row& row,
	                uint8_t velocity, int32_t gate, int32_t ticksLate, int32_t now);
	void releaseRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index, Row& row);
	static int32_t currentClipTick(InstrumentClip* clip);
	static bool clipIsPlaying(InstrumentClip* clip);

	// UI
	void setFaderValue(InstrumentClip* clip, int32_t index, Row& row, FaderTarget target, int32_t padIndex);
	void showRowInfo(InstrumentClip* clip, int32_t index, Row const& row, FaderTarget target);
	void showGeneratorToggle(InstrumentClip* clip, int32_t index, Row const& row);
	FaderTarget targetForRow(int32_t index) const;
	bool toggleGenerator(InstrumentClip* clip, int32_t index);
	void disarmGeneratorRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index, Row& row);
	// The row's own note playback stops when the generator takes it over, so end its held note now.
	void armGeneratorRow(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, int32_t index);
};

} // namespace deluge::model::clip::sequencer::modes
