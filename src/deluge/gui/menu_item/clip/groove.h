// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/integer.h"
#include "gui/menu_item/selection.h"
#include "model/clip/sequencer/groove/clip_groove.h"

namespace deluge::gui::menu_item::clip_groove {
namespace groove = deluge::model::clip::sequencer::groove;

class Submenu final : public HorizontalMenu {
public:
	using HorizontalMenu::HorizontalMenu;
	bool isRelevant(ModControllableAudio*, int32_t) const override;
};

class Template final : public Selection {
public:
	using Selection::Selection;
	bool isRelevant(ModControllableAudio*, int32_t) const override;
	deluge::vector<std::string_view> getOptions(OptType optType) override;
	void getColumnLabel(StringBuf&) override;
	bool wrapAround() override { return false; }

protected:
	void readCurrentValue() override;
	void writeCurrentValue() override;
};

// Which part of the groove (kick, snare, hat...) the selected row follows.
class Lane final : public Selection {
public:
	using Selection::Selection;
	bool isRelevant(ModControllableAudio*, int32_t) const override;
	deluge::vector<std::string_view> getOptions(OptType optType) override;
	void getColumnLabel(StringBuf&) override;
	bool wrapAround() override { return false; }

protected:
	void readCurrentValue() override;
	void writeCurrentValue() override;
};

class Amount final : public Integer {
public:
	Amount(l10n::String name, l10n::String columnLabel, uint8_t groove::Amounts::* kitField,
	       std::optional<uint8_t> groove::RowOverride::* rowField)
	    : Integer(name), columnLabel_(columnLabel), kitField_(kitField), rowField_(rowField) {}
	bool isRelevant(ModControllableAudio*, int32_t) const override;
	void getColumnLabel(StringBuf&) override;

protected:
	void readCurrentValue() override;
	void writeCurrentValue() override;
	int32_t getMaxValue() const override { return groove::kFullAmount; }
	int32_t getMinValue() const override;
	const char* getUnit() override { return "%"; }
	void drawValue() override;
	void drawPixelsForOled() override;
	void renderInHorizontalMenu(SlotPosition const&) override;
	void getNotificationValue(StringBuf&) override;

private:
	l10n::String columnLabel_;
	uint8_t groove::Amounts::* kitField_;
	std::optional<uint8_t> groove::RowOverride::* rowField_;
};
} // namespace deluge::gui::menu_item::clip_groove
