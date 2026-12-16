// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/clip/sequencer/groove/clip_groove.h"
#include <array>
#include <optional>
#include <string_view>

namespace deluge::model::clip::sequencer::groove {

// Groove templates from the GROOVES folder on the SD card (made from drum MIDI by
// scripts/groove/midi_to_groove.py), alongside the built-in ones. The card is read once at
// boot so playback never waits for it. Ids stay valid for the whole session: a song naming a
// groove that isn't on the card gets a silent placeholder, so saving keeps the name.
class Library {
public:
	static constexpr int32_t kMaxFiles = 50;
	static constexpr int32_t kMaxNameLength = 63;
	static constexpr char const* kFolder = "GROOVES";

	void scanCard();

	// Built-ins first, then the card's grooves in name order, then any placeholders.
	int32_t size() const { return kBuiltInCount + count_; }
	Template const& get(TemplateId id) const;
	// File name without extension. Empty for built-ins: the menu names those itself.
	std::string_view name(TemplateId id) const;
	bool isMissing(TemplateId id) const;
	// For song loading: the groove with this file name, adding a placeholder if it isn't loaded.
	std::optional<TemplateId> findOrAdd(std::string_view name);

private:
	struct Entry {
		std::array<char, kMaxNameLength + 1> name{};
		bool loaded = false;
		Template data{};
	};

	Entry* find(std::string_view name);
	bool load(Entry& entry, char const* path);

	std::array<Entry, kMaxFiles> entries_{};
	int32_t count_ = 0;
};

extern Library grooveLibrary;

} // namespace deluge::model::clip::sequencer::groove
