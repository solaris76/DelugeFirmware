/*
 * Copyright (c) 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */
#pragma once
#include "definitions_cxx.hpp"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "model/clip/instrument_clip.h"
#include "model/groove/clip_groove.h"
#include "util/misc.h"

namespace deluge::gui::menu_item::groove {
class GrooveTemplate final : public Selection {
public:
	using Selection::Selection;

	void readCurrentValue() override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip == nullptr) {
			this->setValue(0);
			return;
		}
		this->setValue(util::to_underlying(clip->groove.template_));
	}

	void writeCurrentValue() override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip == nullptr) {
			return;
		}
		clip->groove.template_ = this->getValue<deluge::groove::Template>();
	}

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		deluge::vector<std::string_view> options;
		constexpr auto num = util::to_underlying(deluge::groove::Template::NUM);
		options.reserve(num);
		for (uint8_t i = 0; i < num; i++) {
			auto t = static_cast<deluge::groove::Template>(i);
			options.push_back(optType == OptType::SHORT ? deluge::groove::templateNameShort(t)
			                                            : deluge::groove::templateName(t));
		}
		return options;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) override {
		return getCurrentClip() != nullptr && getCurrentClip()->type == ClipType::INSTRUMENT;
	}

	void getColumnLabel(StringBuf& label) override {
		label.append(deluge::l10n::get(deluge::l10n::built_in::seven_segment, this->name));
	}
};
} // namespace deluge::gui::menu_item::groove
