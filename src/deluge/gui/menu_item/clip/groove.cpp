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

InstrumentClip* currentKitClip() {
	auto* clip = getCurrentInstrumentClip();
	return clip && clip->output && clip->output->type == OutputType::KIT ? clip : nullptr;
}

NoteRow* selectedRow(InstrumentClip* clip) {
	auto* kit = static_cast<Kit*>(clip->output);
	if (!kit->selectedDrum) {
		return nullptr;
	}
	int32_t index;
	return clip->getNoteRowForDrum(kit->selectedDrum, &index);
}

bool hasTarget() {
	auto* clip = currentKitClip();
	return clip && (soundEditor.editingKitAffectEntire() || selectedRow(clip));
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
	if (!soundEditor.editingKitAffectEntire()) {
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
	if (auto* clip = currentKitClip()) {
		if (soundEditor.editingKitAffectEntire()) {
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
	if (auto* clip = currentKitClip()) {
		if (soundEditor.editingKitAffectEntire()) {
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
	auto* clip = currentKitClip();
	return clip && !soundEditor.editingKitAffectEntire() && selectedRow(clip);
}

deluge::vector<std::string_view> Lane::getOptions(OptType) {
	// Order matches groove::Lane.
	return {"Auto", "Kick", "Snare", "Hat", "Ride", "Tom", "Other", "All"};
}

void Lane::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(STRING_FOR_GROOVE_LANE_SHORT));
}

void Lane::readCurrentValue() {
	auto* clip = currentKitClip();
	auto* row = clip ? selectedRow(clip) : nullptr;
	setValue(row ? static_cast<int32_t>(row->grooveLane) : 0);
}

void Lane::writeCurrentValue() {
	if (auto* clip = currentKitClip()) {
		if (auto* row = selectedRow(clip)) {
			row->grooveLane =
			    static_cast<groove::Lane>(std::clamp<int32_t>(getValue(), 0, groove::kLaneOptionCount - 1));
			clip->expectEvent();
		}
	}
}

bool Amount::isRelevant(ModControllableAudio*, int32_t) const {
	return hasTarget();
}

void Amount::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(columnLabel_));
}

int32_t Amount::getMinValue() const {
	return soundEditor.editingKitAffectEntire() ? 0 : kInherit;
}

void Amount::readCurrentValue() {
	if (auto* clip = currentKitClip()) {
		if (soundEditor.editingKitAffectEntire()) {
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
	if (auto* clip = currentKitClip()) {
		if (soundEditor.editingKitAffectEntire()) {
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
