// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/clip/sequencer/groove/groove_library.h"
#include "definitions.h"
#include "fatfs/fatfs.hpp"
#include "storage/storage_manager.h"
#include <algorithm>
#include <cstring>

namespace deluge::model::clip::sequencer::groove {

PLACE_SDRAM_BSS Library grooveLibrary;

namespace {

constexpr Template kNeutral = builtIn(Pattern{});

bool hasXmlExtension(std::string_view name) {
	if (name.size() < 4) {
		return false;
	}
	auto ext = name.substr(name.size() - 4);
	return ext[0] == '.' && detail::upper(ext[1]) == 'X' && detail::upper(ext[2]) == 'M'
	       && detail::upper(ext[3]) == 'L';
}

// Per lane and step, how often the drummer played it: weights the blended "All" lane.
using Chances = std::array<std::array<uint8_t, kMaxSteps>, kPatternLaneCount>;

void readStep(Deserializer& reader, Pattern& pattern, std::array<uint8_t, kMaxSteps>& chances) {
	int32_t index = -1;
	int32_t chance = 0;
	int32_t timing = 0;
	int32_t velocity = 100;
	bool ghost = false;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "index")) {
			index = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "chance")) {
			chance = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "timing")) {
			timing = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "velocity")) {
			velocity = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "ghost")) {
			ghost = reader.readTagOrAttributeValueInt() != 0;
		}
		reader.exitTag();
	}
	if (index < 0 || index >= kMaxSteps) {
		return;
	}
	auto scale = static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 255));
	pattern[index] = {static_cast<int8_t>(std::clamp<int32_t>(timing, -49, 49)), scale, ghost ? scale : uint8_t{0}};
	chances[index] = static_cast<uint8_t>(std::clamp<int32_t>(chance, 0, 100));
}

void readLane(Deserializer& reader, Template& groove, Chances& chances) {
	Pattern pattern{};
	std::array<uint8_t, kMaxSteps> laneChances{};
	std::optional<Lane> lane;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "name")) {
			lane = laneForFileName(reader.readTagOrAttributeValue());
		}
		else if (!strcmp(tagName, "step")) {
			readStep(reader, pattern, laneChances);
		}
		reader.exitTag();
	}
	// Unknown lane names (a newer converter) are skipped rather than misapplied.
	if (lane && *lane != Lane::Auto && *lane != Lane::All) {
		groove.set(*lane) = pattern;
		chances[Template::slot(*lane)] = laneChances;
	}
}

// "All" is for rows nothing could be matched to: each step's feel, weighted by how often
// each drum plays it. Ghosts come from whichever drum ghosts most on that step.
void blend(Template& groove, Chances const& chances) {
	Pattern all{};
	for (int32_t step = 0; step < kMaxSteps; ++step) {
		int32_t weight = 0;
		int32_t timing = 0;
		int32_t velocity = 0;
		uint8_t ghost = 0;
		for (int32_t lane = 0; lane < kPatternLaneCount; ++lane) {
			if (!groove.has(static_cast<Lane>(lane + 1)) || lane == Template::slot(Lane::All)) {
				continue;
			}
			auto const& s = groove.lanes[lane][step];
			auto w = chances[lane][step];
			weight += w;
			timing += s.timingPercent * w;
			velocity += s.velocityPercent * w;
			ghost = std::max(ghost, s.ghostPercent);
		}
		if (weight > 0) {
			all[step] = {static_cast<int8_t>(roundedRatio(timing, weight)),
			             static_cast<uint8_t>(std::clamp<int32_t>(roundedRatio(velocity, weight), 0, 255)), ghost};
		}
		else {
			all[step].ghostPercent = ghost;
		}
	}
	groove.set(Lane::All) = all;
}

} // namespace

Template const& Library::get(TemplateId id) const {
	if (isBuiltIn(id)) {
		return builtInTemplate(id);
	}
	auto index = static_cast<int32_t>(id) - kBuiltInCount;
	if (index < count_ && entries_[index].loaded) {
		return entries_[index].data;
	}
	return kNeutral;
}

std::string_view Library::name(TemplateId id) const {
	auto index = static_cast<int32_t>(id) - kBuiltInCount;
	if (index < 0 || index >= count_) {
		return {};
	}
	return entries_[index].name.data();
}

bool Library::isMissing(TemplateId id) const {
	auto index = static_cast<int32_t>(id) - kBuiltInCount;
	return index >= 0 && (index >= count_ || !entries_[index].loaded);
}

Library::Entry* Library::find(std::string_view name) {
	for (int32_t i = 0; i < count_; ++i) {
		if (name == entries_[i].name.data()) {
			return &entries_[i];
		}
	}
	return nullptr;
}

std::optional<TemplateId> Library::findOrAdd(std::string_view name) {
	name = name.substr(0, kMaxNameLength);
	if (name.empty()) {
		return std::nullopt;
	}
	Entry* entry = find(name);
	if (!entry) {
		if (count_ >= kMaxFiles) {
			return std::nullopt;
		}
		entry = &entries_[count_++];
		*entry = Entry{};
		std::copy(name.begin(), name.end(), entry->name.begin());
	}
	return static_cast<TemplateId>(kBuiltInCount + (entry - entries_.data()));
}

bool Library::load(Entry& entry, char const* path) {
	FilePointer fp;
	if (!StorageManager::fileExists(path, &fp)) {
		return false;
	}
	if (StorageManager::openXMLFile(&fp, smDeserializer, "groove") != Error::NONE) {
		return false;
	}
	Deserializer& reader = *activeDeserializer;
	Template groove{};
	Chances chances{};
	int32_t length = 16;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "steps")) {
			length = std::clamp<int32_t>(reader.readTagOrAttributeValueInt(), 1, kMaxSteps);
		}
		else if (!strcmp(tagName, "lane")) {
			readLane(reader, groove, chances);
		}
		reader.exitTag();
	}
	activeDeserializer->closeWriter();
	if (groove.present == 0) {
		return false;
	}
	blend(groove, chances);
	for (auto& pattern : groove.lanes) {
		pattern.length = static_cast<uint8_t>(length);
	}
	entry.data = groove;
	entry.loaded = true;
	return true;
}

void Library::scanCard() {
	auto directory = FatFS::Directory::open(kFolder);
	if (!directory) {
		return; // No GROOVES folder: only the built-ins.
	}
	// Collect names first, then load in name order so the menu is alphabetical.
	int32_t firstNew = count_;
	while (count_ < kMaxFiles) {
		auto info = directory->read();
		if (!info || info->fname[0] == 0) {
			break;
		}
		std::string_view fileName = info->fname;
		// Skip folders, hidden files and the "._" files macOS leaves on FAT cards.
		if ((info->fattrib & (AM_DIR | AM_HID | AM_SYS)) || fileName[0] == '.' || !hasXmlExtension(fileName)) {
			continue;
		}
		auto stem = fileName.substr(0, fileName.size() - 4);
		// A shortened name couldn't be opened again or found by a song, so leave it out.
		if (stem.size() > kMaxNameLength || find(stem)) {
			continue;
		}
		Entry& entry = entries_[count_++];
		entry = Entry{};
		std::copy(stem.begin(), stem.end(), entry.name.begin());
	}
	directory->close();
	std::sort(entries_.begin() + firstNew, entries_.begin() + count_,
	          [](Entry const& a, Entry const& b) { return strcasecmp(a.name.data(), b.name.data()) < 0; });

	// Folder, slash, name, extension and terminator.
	std::array<char, sizeof("GROOVES/") + kMaxNameLength + sizeof(".XML")> path{};
	std::string_view folder = kFolder;
	for (int32_t i = firstNew; i < count_; ++i) {
		std::string_view name = entries_[i].name.data();
		auto* end = std::copy(folder.begin(), folder.end(), path.begin());
		*end++ = '/';
		end = std::copy(name.begin(), name.end(), end);
		end = std::copy_n(".XML", 4, end);
		*end = '\0';
		load(entries_[i], path.data());
	}
}

} // namespace deluge::model::clip::sequencer::groove
