/*
 * Copyright (c) 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */
#pragma once
#include "gui/menu_item/integer.h"
#include "gui/ui/sound_editor.h"
#include "model/clip/instrument_clip.h"
#include "model/groove/clip_groove.h"

namespace deluge::gui::menu_item::groove {
class VelVariation final : public Integer {
public:
	using Integer::Integer;

	void readCurrentValue() override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		this->setValue(clip != nullptr ? clip->groove.velVariation : 0);
	}

	void writeCurrentValue() override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip != nullptr) {
			clip->groove.velVariation = static_cast<uint8_t>(this->getValue());
		}
	}

	[[nodiscard]] int32_t getMaxValue() const override { return deluge::groove::kGrooveAmountMax; }
	[[nodiscard]] NumberStyle getNumberStyle() const override { return PERCENT; }

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) override {
		return getCurrentClip() != nullptr && getCurrentClip()->type == ClipType::INSTRUMENT;
	}

	void getColumnLabel(StringBuf& label) override {
		label.append(deluge::l10n::get(deluge::l10n::built_in::seven_segment, this->name));
	}
};
} // namespace deluge::gui::menu_item::groove
