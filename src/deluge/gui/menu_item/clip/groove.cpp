// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/menu_item/clip/groove.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/sound_editor.h"
#include "hid/display/oled.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/sequencer/groove/groove_library.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::clip_groove {
namespace {
using enum l10n::String;
constexpr int32_t kInherit = -1;

int32_t templateIndex(groove::TemplateId id) {
	return std::clamp<int32_t>(static_cast<int32_t>(id), 0, groove::grooveLibrary.size() - 1);
}

// Kits, synths, MIDI and CV clips can groove. Step and pulse sequencer clips make their own
// notes, so the groove doesn't reach them, but the settings stay with the clip.
InstrumentClip* currentGrooveClip() {
	auto* clip = getCurrentInstrumentClip();
	if (!clip || !clip->output) {
		return nullptr;
	}
	switch (clip->output->type) {
	case OutputType::KIT:
	case OutputType::SYNTH:
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		return clip;
	default:
		return nullptr;
	}
}

bool isKit(InstrumentClip const* clip) {
	return clip->output->type == OutputType::KIT;
}

// Melodic clips have one groove for the whole clip: their rows are pitches, not drums.
bool editingWholeClip(InstrumentClip const* clip) {
	return !isKit(clip) || soundEditor.editingKitAffectEntire();
}

NoteRow* selectedRow(InstrumentClip* clip) {
	if (!isKit(clip)) {
		return nullptr;
	}
	auto* kit = static_cast<Kit*>(clip->output);
	if (!kit->selectedDrum) {
		return nullptr;
	}
	int32_t index;
	return clip->getNoteRowForDrum(kit->selectedDrum, &index);
}

bool hasTarget() {
	auto* clip = currentGrooveClip();
	return clip && (editingWholeClip(clip) || selectedRow(clip));
}
} // namespace

bool Submenu::isRelevant(ModControllableAudio*, int32_t) const {
	return hasTarget();
}

bool Template::isRelevant(ModControllableAudio*, int32_t) const {
	return hasTarget();
}

deluge::vector<std::string_view> Template::getOptions(OptType optType) {
	bool shortened = optType == OptType::SHORT;
	deluge::vector<std::string_view> options;
	auto* clip = currentGrooveClip();
	if (clip && !editingWholeClip(clip)) {
		options.push_back(l10n::getView(shortened ? STRING_FOR_GROOVE_INHERIT_SHORT : STRING_FOR_GROOVE_INHERIT));
	}
	options.push_back(l10n::getView(shortened ? STRING_FOR_GROOVE_BROKEN_SHORT : STRING_FOR_GROOVE_BROKEN));
	options.push_back(l10n::getView(shortened ? STRING_FOR_GROOVE_LATE_SHORT : STRING_FOR_GROOVE_LATE));
	options.push_back(l10n::getView(shortened ? STRING_FOR_GROOVE_SHUFFLE_SHORT : STRING_FOR_GROOVE_SHUFFLE));
	// Then the grooves from the card's GROOVES folder, by file name.
	auto& library = groove::grooveLibrary;
	for (int32_t id = groove::kBuiltInCount; id < library.size(); ++id) {
		options.push_back(library.name(static_cast<groove::TemplateId>(id)));
	}
	return options;
}

void Template::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(STRING_FOR_GROOVE_TEMPLATE_SHORT));
}

void Template::readCurrentValue() {
	if (auto* clip = currentGrooveClip()) {
		if (editingWholeClip(clip)) {
			setValue(templateIndex(clip->grooveTemplate));
			return;
		}
		if (auto* row = selectedRow(clip); row && row->grooveTemplateOverride) {
			setValue(1 + templateIndex(*row->grooveTemplateOverride));
			return;
		}
	}
	setValue(0);
}

void Template::writeCurrentValue() {
	if (auto* clip = currentGrooveClip()) {
		if (editingWholeClip(clip)) {
			clip->grooveTemplate = static_cast<groove::TemplateId>(getValue());
		}
		else if (auto* row = selectedRow(clip)) {
			row->grooveTemplateOverride =
			    getValue() == 0 ? std::nullopt : std::optional{static_cast<groove::TemplateId>(getValue() - 1)};
		}
		else {
			return;
		}
		clip->expectEvent();
	}
}

bool Lane::isRelevant(ModControllableAudio*, int32_t) const {
	auto* clip = currentGrooveClip();
	// A kit row picks its drum; a melodic clip picks whose feel to borrow. Not for a whole kit.
	return clip && (!isKit(clip) || (!soundEditor.editingKitAffectEntire() && selectedRow(clip)));
}

deluge::vector<std::string_view> Lane::getOptions(OptType) {
	// Order matches groove::Lane.
	return {"Auto", "Kick", "Snare", "Hat", "Ride", "Tom", "Other", "All"};
}

void Lane::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(STRING_FOR_GROOVE_LANE_SHORT));
}

void Lane::readCurrentValue() {
	auto* clip = currentGrooveClip();
	if (clip && !isKit(clip)) {
		setValue(static_cast<int32_t>(clip->grooveLane));
		return;
	}
	auto* row = clip ? selectedRow(clip) : nullptr;
	setValue(row ? static_cast<int32_t>(row->grooveLane) : 0);
}

void Lane::writeCurrentValue() {
	auto* clip = currentGrooveClip();
	if (!clip) {
		return;
	}
	auto lane = static_cast<groove::Lane>(std::clamp<int32_t>(getValue(), 0, groove::kLaneOptionCount - 1));
	if (!isKit(clip)) {
		clip->grooveLane = lane;
	}
	else if (auto* row = selectedRow(clip)) {
		row->grooveLane = lane;
	}
	else {
		return;
	}
	clip->expectEvent();
}

bool Amount::isRelevant(ModControllableAudio*, int32_t) const {
	auto* clip = currentGrooveClip();
	// Ghost notes on every pitch row of a melodic clip would be stray chords: drums only.
	if (clip && !isKit(clip) && kitField_ == &groove::Amounts::ghosts) {
		return false;
	}
	return hasTarget();
}

void Amount::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(columnLabel_));
}

int32_t Amount::getMinValue() const {
	auto* clip = currentGrooveClip();
	return !clip || editingWholeClip(clip) ? 0 : kInherit;
}

void Amount::readCurrentValue() {
	if (auto* clip = currentGrooveClip()) {
		if (editingWholeClip(clip)) {
			setValue(groove::amount(clip->grooveAmounts.*kitField_));
			return;
		}
		if (auto* row = selectedRow(clip)) {
			auto control = row->grooveOverride.*rowField_;
			setValue(control ? groove::amount(*control) : kInherit);
			return;
		}
	}
	setValue(getMinValue());
}

void Amount::writeCurrentValue() {
	if (auto* clip = currentGrooveClip()) {
		if (editingWholeClip(clip)) {
			clip->grooveAmounts.*kitField_ = static_cast<uint8_t>(getValue());
		}
		else if (auto* row = selectedRow(clip)) {
			row->grooveOverride.*rowField_ =
			    getValue() == kInherit ? std::nullopt : std::optional{static_cast<uint8_t>(getValue())};
		}
		else {
			return;
		}
		clip->expectEvent();
	}
}

void Amount::drawValue() {
	if (getValue() == kInherit) {
		display->setText(l10n::get(STRING_FOR_GROOVE_INHERIT_SHORT));
	}
	else {
		Integer::drawValue();
	}
}

void Amount::drawPixelsForOled() {
	if (getValue() == kInherit) {
		hid::display::OLED::main.drawStringCentred(l10n::get(STRING_FOR_GROOVE_INHERIT), 18 + OLED_MAIN_TOPMOST_PIXEL,
		                                           kTextBigSpacingX, kTextBigSizeY);
	}
	else {
		Integer::drawPixelsForOled();
	}
}

void Amount::renderInHorizontalMenu(SlotPosition const& slot) {
	// Number::drawPercent doubles legacy 0–50 parameters; Groove is already 0–100.
	DEF_STACK_STRING_BUF(value, kShortStringBufferSize);
	if (getValue() == kInherit) {
		value.append(l10n::get(STRING_FOR_GROOVE_INHERIT_SHORT));
	}
	else {
		value.appendInt(getValue());
		value.append("%");
	}
	hid::display::OLED::main.drawStringCentered(value, slot.start_x, slot.start_y + kHorizontalMenuSlotYOffset,
	                                            kTextSpacingX, kTextSpacingY, slot.width);
}

void Amount::getNotificationValue(StringBuf& value) {
	if (getValue() == kInherit) {
		value.append(l10n::get(STRING_FOR_GROOVE_INHERIT));
	}
	else {
		value.appendInt(getValue());
		value.append("%");
	}
}

} // namespace deluge::gui::menu_item::clip_groove
