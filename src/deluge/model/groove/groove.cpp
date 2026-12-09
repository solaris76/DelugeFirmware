/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */

#include "model/groove/groove.h"

#include "definitions_cxx.hpp"
#include "fatfs.hpp"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "util/functions.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <strings.h>

namespace groove {

namespace {

constexpr char const* kBankRoot = "PATTERNS/RHYTHMIC/DRUM/GROOVE";
constexpr char const* kRoleNames[kNumRoles] = {"KICK", "SNARE", "HAT", "PERC"};
constexpr int32_t kNoteHexLength = 28; // noteDataWithSplitProb: pos(8) length(8) vel(2) lift(2) prob(2) iter(4) fill(2)
constexpr int32_t kMaxNotesPerPattern = 1024;

/// A note in a bank pattern, positioned in sub-steps (kSubStepsPerStep per 16th) so it fits any song.
struct BankNote {
	int32_t pos;
	int32_t length;
	uint16_t iterance;
	uint8_t velocity;
	uint8_t probability;
	uint8_t lift;
	uint8_t fill;
};

struct Pattern {
	BankNote* notes = nullptr;
	int32_t numNotes = 0;
	int32_t steps = 0; // 0 = empty slot
};

struct Bank {
	Pattern patterns[kMaxPatternsPerBank];
	int32_t count = 0;
};

Bank banks[kNumRoles];
bool loadedOnce = false;

void freePattern(Pattern& p) {
	if (p.notes != nullptr) {
		delugeDealloc(p.notes);
	}
	p.notes = nullptr;
	p.numNotes = 0;
	p.steps = 0;
}

void freeBank(Bank& bank) {
	for (Pattern& p : bank.patterns) {
		freePattern(p);
	}
	bank.count = 0;
}

/// "SHAKER_7ST.XML" -> 7. Returns 0 if the name carries no step count.
int32_t stepsFromFileName(char const* name) {
	char const* dot = strrchr(name, '.');
	int32_t end = dot ? (int32_t)(dot - name) : (int32_t)strlen(name);
	if (end < 4 || toupper(name[end - 1]) != 'T' || toupper(name[end - 2]) != 'S') {
		return 0;
	}
	int32_t i = end - 3;
	int32_t value = 0;
	int32_t multiplier = 1;
	while (i >= 0 && isdigit((unsigned char)name[i]) && multiplier <= 100) {
		value += (name[i] - '0') * multiplier;
		multiplier *= 10;
		i--;
	}
	if (multiplier == 1 || i < 0 || name[i] != '_') {
		return 0;
	}
	return value;
}

bool hasXmlExtension(char const* name) {
	char const* dot = strrchr(name, '.');
	return dot != nullptr && strcasecmp(dot, ".XML") == 0;
}

/// Read the first <noteRow> of a <noteRows> list into rawNotes. Every tag and attribute is read or exited: the XML
/// reader freezes (E365, alpha/beta builds) if an attribute's value is left unread.
Error readFirstNoteRow(Deserializer& reader, Note*& rawNotes, int32_t& rawCount) {
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (strcmp(tagName, "noteRow") != 0 || rawNotes != nullptr) {
			reader.exitTag(tagName); // Only the first row is used
			continue;
		}

		int32_t capacity = 0;
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "numNotes")) {
				int32_t numNotes = reader.readTagOrAttributeValueInt();
				if (rawNotes == nullptr && numNotes > 0 && numNotes <= kMaxNotesPerPattern) {
					rawNotes = (Note*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Note) * numNotes);
					if (rawNotes == nullptr) {
						return Error::INSUFFICIENT_RAM;
					}
					capacity = numNotes;
				}
			}
			else if (!strcmp(tagName, "noteDataWithSplitProb") && rawNotes != nullptr
			         && reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
				char const* firstChars = reader.readNextCharsOfTagOrAttributeValue(2);
				if (firstChars && *(uint16_t*)firstChars == charsToIntegerConstant('0', 'x')) {
					while (rawCount < capacity) {
						char const* hex = reader.readNextCharsOfTagOrAttributeValue(kNoteHexLength);
						if (!hex) {
							break;
						}
						Note& n = rawNotes[rawCount++];
						n.pos = hexToIntFixedLength(hex, 8);
						n.length = hexToIntFixedLength(&hex[8], 8);
						n.velocity = hexToIntFixedLength(&hex[16], 2);
						n.lift = hexToIntFixedLength(&hex[18], 2);
						n.probability = hexToIntFixedLength(&hex[20], 2);
						n.iterance = Iterance::fromInt(hexToIntFixedLength(&hex[22], 4));
						n.fill = hexToIntFixedLength(&hex[26], 2);
						if (n.lift == 0 || n.lift > 127) {
							n.lift = kDefaultLiftValue;
						}
					}
				}
			}
			reader.exitTag(tagName);
		}
		reader.exitTag("noteRow");
	}
	return Error::NONE;
}

/// Parse one pattern file (already opened). Takes the first note row in the file.
Error parsePattern(Deserializer& reader, Pattern& out, int32_t stepsOverride) {
	int32_t screenWidth = 0;
	int32_t grooveSteps = 0;
	Note* rawNotes = nullptr;
	int32_t rawCount = 0;
	Error result = Error::NONE;

	char const* tagName;
	while (result == Error::NONE && *(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "attributes")) {
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "screenWidth")) {
					screenWidth = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "grooveSteps")) {
					grooveSteps = reader.readTagOrAttributeValueInt();
				}
				reader.exitTag(tagName);
			}
			reader.exitTag("attributes");
		}
		else if (!strcmp(tagName, "noteRows")) {
			result = readFirstNoteRow(reader, rawNotes, rawCount);
			reader.exitTag("noteRows");
		}
		else {
			reader.exitTag(tagName);
		}
	}

	if (result == Error::NONE && (screenWidth <= 0 || rawCount == 0)) {
		result = Error::FILE_CORRUPTED;
	}

	if (result == Error::NONE) {
		int32_t steps = stepsOverride ? stepsOverride : (grooveSteps ? grooveSteps : kDefaultPatternSteps);
		steps = std::clamp<int32_t>(steps, 1, kMaxPatternSteps);
		int32_t maxSub = steps * kSubStepsPerStep;

		out.notes = (BankNote*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(BankNote) * rawCount);
		if (out.notes == nullptr) {
			result = Error::INSUFFICIENT_RAM;
		}
		else {
			// A saved screen is 16 columns: read each column as one step (one bar of 16ths at the default zoom).
			int64_t subPerScreen = (int64_t)kDefaultPatternSteps * kSubStepsPerStep;
			int32_t count = 0;
			int32_t lastPos = -1;
			for (int32_t i = 0; i < rawCount; i++) {
				Note& n = rawNotes[i];
				int32_t pos = (int32_t)(((int64_t)n.pos * subPerScreen) / screenWidth);
				int32_t length = (int32_t)(((int64_t)n.length * subPerScreen) / screenWidth);
				if (pos < 0 || pos >= maxSub || pos <= lastPos) {
					continue; // Out of range, or not in order: the file is untrusted
				}
				BankNote& b = out.notes[count++];
				b.pos = pos;
				b.length = std::clamp<int32_t>(length, 1, maxSub - pos);
				b.velocity = n.velocity;
				b.probability = n.probability;
				b.lift = n.lift;
				b.fill = n.fill;
				b.iterance = n.iterance.toInt();
				lastPos = pos;
			}
			out.numNotes = count;
			out.steps = steps;
		}
	}

	if (rawNotes != nullptr) {
		delugeDealloc(rawNotes);
	}
	return result;
}

struct FileEntry {
	char name[256];
	FilePointer fp;
};

void loadBank(Role role) {
	Bank& bank = banks[static_cast<int32_t>(role)];
	freeBank(bank);

	char path[64];
	snprintf(path, sizeof(path), "%s/%s", kBankRoot, kRoleNames[static_cast<int32_t>(role)]);

	// Gather file names first, so no other file is opened while the directory is being read.
	auto* entries = (FileEntry*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(FileEntry) * kMaxPatternsPerBank);
	if (entries == nullptr) {
		return;
	}
	int32_t numEntries = 0;
	{
		auto dirResult = FatFS::Directory::open(path);
		if (!dirResult) {
			delugeDealloc(entries);
			return;
		}
		FatFS::Directory& dir = dirResult.value();
		while (numEntries < kMaxPatternsPerBank) {
			auto item = dir.read_and_get_filepointer();
			if (!item) {
				break;
			}
			FILINFO& info = item.value().first;
			if (info.fname[0] == 0) {
				break;
			}
			if (info.fname[0] == '.' || (info.fattrib & (AM_DIR | AM_HID)) || !hasXmlExtension(info.fname)) {
				continue;
			}
			strncpy(entries[numEntries].name, info.fname, sizeof(entries[numEntries].name) - 1);
			entries[numEntries].name[sizeof(entries[numEntries].name) - 1] = 0;
			entries[numEntries].fp = item.value().second;
			numEntries++;
		}
	}

	// Alphabetical order, so slot positions are predictable
	std::sort(entries, entries + numEntries,
	          [](FileEntry const& a, FileEntry const& b) { return strcasecmp(a.name, b.name) < 0; });

	for (int32_t i = 0; i < numEntries; i++) {
		Pattern& p = bank.patterns[bank.count];
		if (StorageManager::openPatternFile(&entries[i].fp) != Error::NONE) {
			continue;
		}
		Error error = parsePattern(smDeserializer, p, stepsFromFileName(entries[i].name));
		activeDeserializer->closeWriter();
		if (error != Error::NONE) {
			freePattern(p);
			continue;
		}
		bank.count++;
	}

	delugeDealloc(entries);
}

/// True while another file is open in the shared XML reader (a song, preset or pattern part-way through loading).
bool fileReaderBusy() {
	return smDeserializer.readFIL.obj.fs != nullptr;
}

int32_t ticksPerStep() {
	int32_t barLength = (int32_t)currentSong->getBarLength();
	return std::max<int32_t>(1, barLength / kDefaultPatternSteps);
}

RowState* getOrCreateState(NoteRow* noteRow) {
	if (noteRow->grooveState == nullptr) {
		void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(RowState));
		if (memory == nullptr) {
			return nullptr;
		}
		noteRow->grooveState = new (memory) RowState();
	}
	return noteRow->grooveState;
}

/// Cancel what's queued. If it was the row's home notes, put them back where they belong.
void cancelPending(RowState* s) {
	if (s->hasPending && s->pendingSlot == kNoSlot) {
		s->home.swapStateWith(&s->pending);
		s->homeLength = s->pendingLength;
		s->hasHome = true;
	}
	s->hasPending = false;
	s->pending.empty();
}

bool containsCaseless(char const* haystack, char const* needle) {
	size_t needleLength = strlen(needle);
	for (char const* h = haystack; *h; h++) {
		if (strncasecmp(h, needle, needleLength) == 0) {
			return true;
		}
	}
	return false;
}

bool startsWithCaseless(char const* s, char const* prefix) {
	return strncasecmp(s, prefix, strlen(prefix)) == 0;
}

Role guessRoleFromName(char const* name) {
	if (containsCaseless(name, "KICK") || containsCaseless(name, "KIK") || startsWithCaseless(name, "BD")) {
		return Role::KICK;
	}
	if (containsCaseless(name, "SNARE") || containsCaseless(name, "SNR") || containsCaseless(name, "CLAP")
	    || containsCaseless(name, "RIM") || startsWithCaseless(name, "SD") || startsWithCaseless(name, "CP")) {
		return Role::SNARE;
	}
	if (containsCaseless(name, "HAT") || startsWithCaseless(name, "HH") || startsWithCaseless(name, "CH")
	    || startsWithCaseless(name, "OH")) {
		return Role::HAT;
	}
	return Role::PERC;
}

} // namespace

void destroyRowState(RowState* state) {
	if (state != nullptr) {
		state->~RowState();
		delugeDealloc(state);
	}
}

// ---- Banks ----

LoadResult loadBanks() {
	if (fileReaderBusy()) {
		return LoadResult::BUSY;
	}
	for (int32_t r = 0; r < kNumRoles; r++) {
		loadBank(static_cast<Role>(r));
	}
	loadedOnce = true;
	return LoadResult::LOADED;
}

bool banksLoaded() {
	return loadedOnce;
}

int32_t bankSize(Role role) {
	return banks[static_cast<int32_t>(role)].count;
}

int32_t totalPatterns() {
	int32_t total = 0;
	for (Bank const& bank : banks) {
		total += bank.count;
	}
	return total;
}

char const* roleName(Role role) {
	return kRoleNames[static_cast<int32_t>(role) % kNumRoles];
}

// ---- Rows ----

Role getRole(NoteRow* noteRow) {
	if (noteRow->grooveRole >= 0 && noteRow->grooveRole < kNumRoles) {
		return static_cast<Role>(noteRow->grooveRole);
	}
	if (noteRow->drum == nullptr) {
		return Role::PERC;
	}
	return guessRoleFromName(noteRow->drum->getDrumName().c_str());
}

void cycleRole(NoteRow* noteRow) {
	int32_t next = (static_cast<int32_t>(getRole(noteRow)) + 1) % kNumRoles;
	noteRow->grooveRole = static_cast<int8_t>(next);
}

int8_t getActiveSlot(NoteRow* noteRow) {
	return noteRow->grooveState ? noteRow->grooveState->activeSlot : kNoSlot;
}

int8_t getPendingSlot(NoteRow* noteRow) {
	RowState* s = noteRow->grooveState;
	return (s && s->hasPending) ? s->pendingSlot : kNoSlot;
}

bool hasPending(NoteRow* noteRow) {
	return noteRow->grooveState && noteRow->grooveState->hasPending;
}

bool anyPending(InstrumentClip* clip) {
	for (int32_t i = 0; i < clip->noteRows.getNumElements(); i++) {
		if (hasPending(clip->noteRows.getElement(i))) {
			return true;
		}
	}
	return false;
}

bool queueSlot(InstrumentClip* clip, NoteRow* noteRow, int32_t slot) {
	Bank& bank = banks[static_cast<int32_t>(getRole(noteRow))];
	if (slot < 0 || slot >= bank.count || bank.patterns[slot].steps == 0) {
		return false;
	}
	Pattern& p = bank.patterns[slot];

	RowState* s = getOrCreateState(noteRow);
	if (s == nullptr) {
		return false;
	}

	int32_t tps = ticksPerStep();
	int32_t length = p.steps * tps;

	// Build into a local vector first, so a failed allocation leaves whatever was queued alone.
	NoteVector built;
	if (p.numNotes > 0 && built.insertAtIndex(0, p.numNotes) != Error::NONE) {
		return false;
	}
	int32_t count = 0;
	int32_t lastPos = -1;
	for (int32_t i = 0; i < p.numNotes; i++) {
		BankNote& b = p.notes[i];
		int32_t pos = (int32_t)(((int64_t)b.pos * tps) / kSubStepsPerStep);
		if (pos <= lastPos || pos >= length) {
			continue; // Two notes landed on one tick at a coarse song resolution
		}
		int32_t noteLength = (int32_t)(((int64_t)b.length * tps) / kSubStepsPerStep);
		Note* n = built.getElement(count++);
		n->pos = pos;
		n->length = std::clamp<int32_t>(noteLength, 1, length - pos);
		n->velocity = b.velocity;
		n->probability = b.probability;
		n->lift = b.lift;
		n->fill = b.fill;
		n->iterance = Iterance::fromInt(b.iterance);
		lastPos = pos;
	}
	if (count < p.numNotes) {
		built.deleteAtIndex(count, p.numNotes - count);
	}

	cancelPending(s);
	s->pending.swapStateWith(&built);
	s->pendingLength = (length == clip->loopLength) ? 0 : length;
	s->pendingSlot = static_cast<int8_t>(slot);
	s->hasPending = true;
	clip->expectEvent();
	return true;
}

bool queueHome(InstrumentClip* clip, NoteRow* noteRow) {
	RowState* s = noteRow->grooveState;
	if (s == nullptr) {
		return false;
	}
	if (s->hasPending && s->pendingSlot == kNoSlot) {
		return true; // Already going home
	}
	cancelPending(s);
	if (!s->hasHome) {
		return false; // Already playing its own notes
	}
	s->pending.swapStateWith(&s->home);
	s->pendingLength = s->homeLength;
	s->hasHome = false;
	s->pendingSlot = kNoSlot;
	s->hasPending = true;
	clip->expectEvent();
	return true;
}

bool queueRandom(InstrumentClip* clip, NoteRow* noteRow) {
	int32_t count = bankSize(getRole(noteRow));
	if (count == 0) {
		return false;
	}
	int32_t slot = random(count - 1);
	int32_t avoid = getActiveSlot(noteRow);
	if (count > 1 && slot == avoid) {
		slot = (slot + 1 + random(count - 2)) % count;
	}
	return queueSlot(clip, noteRow, slot);
}

bool captureRowToSlot(InstrumentClip* clip, NoteRow* noteRow, int32_t slot) {
	Bank& bank = banks[static_cast<int32_t>(getRole(noteRow))];
	if (slot < 0 || slot >= kMaxPatternsPerBank) {
		return false;
	}

	int32_t tps = ticksPerStep();
	int32_t rowLength = noteRow->loopLengthIfIndependent ? noteRow->loopLengthIfIndependent : clip->loopLength;
	int32_t steps = std::clamp<int32_t>((rowLength + tps - 1) / tps, 1, kMaxPatternSteps);
	int32_t maxSub = steps * kSubStepsPerStep;
	int32_t numNotes = noteRow->notes.getNumElements();

	BankNote* notes = nullptr;
	if (numNotes > 0) {
		notes = (BankNote*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(BankNote) * numNotes);
		if (notes == nullptr) {
			return false;
		}
	}
	int32_t count = 0;
	int32_t lastPos = -1;
	for (int32_t i = 0; i < numNotes; i++) {
		Note* n = noteRow->notes.getElement(i);
		int32_t pos = (int32_t)(((int64_t)n->pos * kSubStepsPerStep) / tps);
		if (pos <= lastPos || pos >= maxSub) {
			continue;
		}
		int32_t length = (int32_t)(((int64_t)n->length * kSubStepsPerStep) / tps);
		BankNote& b = notes[count++];
		b.pos = pos;
		b.length = std::clamp<int32_t>(length, 1, maxSub - pos);
		b.velocity = n->velocity;
		b.probability = n->probability;
		b.lift = n->lift;
		b.fill = n->fill;
		b.iterance = n->iterance.toInt();
		lastPos = pos;
	}

	// Write into the slot. A slot past the end of the bank goes in the next free one, so the bank has no gaps.
	if (slot >= bank.count) {
		slot = bank.count++;
	}
	Pattern& p = bank.patterns[slot];
	freePattern(p);
	p.notes = notes;
	p.numNotes = count;
	p.steps = steps;

	// The row is now, by definition, playing this slot
	RowState* s = getOrCreateState(noteRow);
	if (s != nullptr && !s->hasPending) {
		if (!s->hasHome && s->activeSlot == kNoSlot) {
			// Keep a copy of the row's own notes so "home" still works
			if (s->home.cloneFrom(&noteRow->notes)) {
				s->homeLength = noteRow->loopLengthIfIndependent;
				s->hasHome = true;
			}
		}
		s->activeSlot = static_cast<int8_t>(slot);
	}
	return true;
}

void collectGarbage(InstrumentClip* clip) {
	if (clip == nullptr) {
		return;
	}
	for (int32_t i = 0; i < clip->noteRows.getNumElements(); i++) {
		RowState* s = clip->noteRows.getElement(i)->grooveState;
		if (s == nullptr) {
			continue;
		}
		if (s->retired.getNumElements()) {
			s->retired.empty();
		}
		if (!s->hasPending && s->pending.getNumElements()) {
			s->pending.empty();
		}
	}
}

void applyPendingAtLoopStart(ModelStackWithNoteRow* modelStack, NoteRow* noteRow) {
	RowState* s = noteRow->grooveState;
	if (s == nullptr || !s->hasPending) {
		return;
	}
	auto* clip = static_cast<InstrumentClip*>(modelStack->getTimelineCounter());

	if (noteRow->sequenced) {
		noteRow->stopCurrentlyPlayingNote(modelStack, true, nullptr);
	}

	int32_t oldEffectiveLength = modelStack->getLoopLength();
	bool wasIndependent = noteRow->hasIndependentPlayPos();
	int32_t overshoot =
	    wasIndependent ? std::max<int32_t>(0, noteRow->lastProcessedPosIfIndependent - oldEffectiveLength) : 0;

	// Swap the notes in. Nothing here allocates or frees.
	noteRow->notes.swapStateWith(&s->pending); // pending now holds the outgoing notes
	if (!s->hasHome && s->activeSlot == kNoSlot) {
		// First switch away from the row's own notes: keep them as "home"
		s->home.swapStateWith(&s->pending);
		s->homeLength = noteRow->loopLengthIfIndependent;
		s->hasHome = true;
	}
	else {
		s->retired.swapStateWith(&s->pending); // Freed later by collectGarbage()
	}

	// Length. A pattern as long as the clip follows the clip again, which also pulls a polymetric row back onto
	// the clip's grid.
	int32_t newLength = (s->pendingLength == clip->loopLength) ? 0 : s->pendingLength;
	noteRow->loopLengthIfIndependent = newLength;
	int32_t newEffectiveLength = newLength ? newLength : clip->loopLength;

	if (noteRow->hasIndependentPlayPos()) {
		if (wasIndependent) {
			// Leave it at the end, so the wrap code in processCurrentPos takes it back to the start
			noteRow->lastProcessedPosIfIndependent = newEffectiveLength + overshoot;
		}
		else {
			// The clip is at its start, so the row starts here too
			noteRow->lastProcessedPosIfIndependent = 0;
			noteRow->repeatCountIfIndependent = clip->repeatCount;
			noteRow->currentlyPlayingReversedIfIndependent = false;
		}
	}

	s->activeSlot = s->pendingSlot;
	s->hasPending = false;
}

} // namespace groove
