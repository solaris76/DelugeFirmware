/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */

#include "gui/menu_item/clip/kit_row_mode_selection.h"
#include "gui/l10n/l10n.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/sequencer/modes/kit_sequencer_mode.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::clip {

namespace {

using KitSequencerMode = deluge::model::clip::sequencer::modes::KitSequencerMode;

bool clipIsKit(InstrumentClip* clip) {
	return clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::KIT;
}

bool clipIsKitSeq(InstrumentClip* clip) {
	return clipIsKit(clip) && clip->hasSequencerMode() && clip->getSequencerModeName() == "kit_seq";
}

KitSequencerMode* kitSeqMode(InstrumentClip* clip) {
	if (!clipIsKitSeq(clip)) {
		return nullptr;
	}
	return static_cast<KitSequencerMode*>(clip->getSequencerMode());
}

int32_t selectedNoteRowIndex(InstrumentClip* clip) {
	if (!clipIsKit(clip)) {
		return -1;
	}
	auto* kit = static_cast<Kit*>(clip->output);
	if (kit->selectedDrum == nullptr) {
		return -1;
	}
	int32_t index = -1;
	clip->getNoteRowForDrum(kit->selectedDrum, &index);
	return index;
}

} // namespace

bool KitRowModeSelection::isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const {
	// Opt-in from a normal kit row: always offer ROW MODE on kit drums
	return clipIsKit(getCurrentInstrumentClip());
}

deluge::vector<std::string_view> KitRowModeSelection::getOptions(OptType optType) {
	using enum l10n::String;
	return {
	    l10n::getView(STRING_FOR_KIT_ROWS),
	    l10n::getView(STRING_FOR_KIT_SEQ),
	};
}

void KitRowModeSelection::readCurrentValue() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	KitSequencerMode* mode = kitSeqMode(clip);
	int32_t index = selectedNoteRowIndex(clip);
	// 0 = NOTES (KIT ROWS), 1 = KIT SEQ
	this->setValue((mode != nullptr && index >= 0 && mode->ownsNoteRow(clip, index)) ? 1 : 0);
}

void KitRowModeSelection::writeCurrentValue() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	int32_t index = selectedNoteRowIndex(clip);
	if (clip == nullptr || index < 0) {
		return;
	}

	bool wantGen = this->getValue() == 1;

	if (wantGen) {
		if (!clipIsKitSeq(clip)) {
			// Enter kit-seq from a normal kit: only this row becomes a generator
			clip->setSequencerMode("kit_seq");
			KitSequencerMode* mode = kitSeqMode(clip);
			if (mode != nullptr) {
				mode->enableOnlyRow(index);
			}
		}
		else {
			kitSeqMode(clip)->setRowGenerator(index, true);
		}
	}
	else {
		KitSequencerMode* mode = kitSeqMode(clip);
		if (mode == nullptr) {
			return; // Already a normal kit
		}
		mode->setRowGenerator(index, false);
		if (!mode->anyGeneratorRows()) {
			// Last generator cleared: leave kit-seq entirely
			clip->setSequencerMode("");
		}
	}

	instrumentClipView.recalculateColours();
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
}

} // namespace deluge::gui::menu_item::clip
