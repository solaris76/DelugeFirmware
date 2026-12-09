/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * Groove Bank: per-row drum pattern switching.
 *
 * Banks of single-row drum patterns (ordinary Deluge pattern files) are preloaded into RAM, one bank per role
 * (kick, snare, hat, perc). A kit row can be told to switch to any pattern in its role's bank. The new notes are
 * built straight away on the main thread and swapped in by the sequencer when the row next reaches its loop start.
 */

#pragma once

#include "model/note/note_vector.h"
#include <cstdint>

class InstrumentClip;
class NoteRow;
class ModelStackWithNoteRow;

namespace groove {

enum class Role : uint8_t {
	KICK,
	SNARE,
	HAT,
	PERC,
	NUM,
};
constexpr int32_t kNumRoles = static_cast<int32_t>(Role::NUM);

constexpr int32_t kMaxPatternsPerBank = 32;
constexpr int32_t kSubStepsPerStep = 96; // Bank note positions are stored in 1/96ths of a 16th note
constexpr int32_t kDefaultPatternSteps = 16;
constexpr int32_t kMaxPatternSteps = 64;

constexpr int8_t kNoSlot = -1;   // Row is playing its own ("home") notes
constexpr int8_t kRoleAuto = -1; // NoteRow::grooveRole value meaning "guess from the drum's name"

/// Runtime state for a row that Groove has touched. Allocated lazily, owned by the NoteRow, never saved.
struct RowState {
	NoteVector pending; // Notes waiting to be swapped in at the next loop start
	NoteVector home;    // The row's own notes from before Groove first switched it
	NoteVector retired; // The notes swapped out last time, freed from the main thread later
	int32_t pendingLength = 0;
	int32_t homeLength = 0;
	int8_t activeSlot = kNoSlot;
	int8_t pendingSlot = kNoSlot;
	bool hasPending = false;
	bool hasHome = false;
};

/// Free a row's state. Called from ~NoteRow.
void destroyRowState(RowState* state);

// ---- Banks ----

enum class LoadResult : uint8_t {
	LOADED, // Banks were (re)loaded just now
	BUSY,   // The card's file reader is in use; try again later
};

/// Load (or reload) all four role banks from PATTERNS/RHYTHMIC/DRUM/GROOVE/<ROLE>. Refuses, rather than corrupting
/// another file being read, if the shared file reader is busy (this can be called from MIDI input or the UI timer,
/// which both also run in the middle of other file loads).
LoadResult loadBanks();

bool banksLoaded();
int32_t bankSize(Role role);
int32_t totalPatterns();
char const* roleName(Role role);

// ---- Rows ----

/// The role of a kit row: its saved override, or a guess from the drum's name.
Role getRole(NoteRow* noteRow);

/// Step the row's role override KICK -> SNARE -> HAT -> PERC -> KICK.
void cycleRole(NoteRow* noteRow);

/// Slot currently playing on the row (kNoSlot if it plays its own notes).
int8_t getActiveSlot(NoteRow* noteRow);

/// Slot queued for the row's next loop (kNoSlot if none, or if the row is queued to go home).
int8_t getPendingSlot(NoteRow* noteRow);
bool hasPending(NoteRow* noteRow);

/// True if any row of the clip has a switch queued.
bool anyPending(InstrumentClip* clip);

/// Queue a bank pattern on a row. Main thread only. Returns false if the slot is empty or memory ran out.
bool queueSlot(InstrumentClip* clip, NoteRow* noteRow, int32_t slot);

/// Queue the row's original notes. Main thread only.
bool queueHome(InstrumentClip* clip, NoteRow* noteRow);

/// Queue a random pattern (different from the playing one when possible).
bool queueRandom(InstrumentClip* clip, NoteRow* noteRow);

/// Copy the row's current notes into a bank slot (RAM only). Returns false if out of memory.
bool captureRowToSlot(InstrumentClip* clip, NoteRow* noteRow, int32_t slot);

/// Free memory left over from swaps. Main thread only, cheap to call often.
void collectGarbage(InstrumentClip* clip);

/// Called by NoteRow::processCurrentPos when the row is at the start of its loop (forward playback).
/// Swaps in the pending notes, if any. Never allocates or frees.
void applyPendingAtLoopStart(ModelStackWithNoteRow* modelStack, NoteRow* noteRow);

} // namespace groove
