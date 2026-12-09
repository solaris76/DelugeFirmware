/*
 * Copyright (c) 2026 Chris Griggs
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */

#pragma once

#include "gui/l10n/l10n.h"
#include "gui/menu_item/selection.h"
#include "util/containers.h"

namespace deluge::gui::menu_item::clip {

/// Per-kit-row Notes vs Kit Seq, shown in that drum's sound menu when the clip is in KIT SEQ.
class KitRowModeSelection final : public Selection {
public:
	using Selection::Selection;

	void readCurrentValue() override;
	void writeCurrentValue() override;
	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override;
	bool shouldEnterSubmenu() override { return true; }
	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;
};

} // namespace deluge::gui::menu_item::clip
