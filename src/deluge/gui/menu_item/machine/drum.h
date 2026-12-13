#pragma once

#include "dsp/machine/drum_patch.h"
#include "gui/menu_item/integer.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "processing/sound/sound.h"
#include "processing/source.h"
#include <algorithm>
#include <cstdint>
#include <span>

namespace deluge::gui::menu_item::machine {

using dsp::machine::DrumPatch;

inline DrumPatch& currentDrumPatch() {
	return *soundEditor.currentSound->sources[0].ensureDrumPatch();
}

inline bool drumIsCurrent() {
	return soundEditor.currentSound && soundEditor.currentSound->sources[0].oscType == OscType::DRUM;
}

/// One of the Drum oscillator's dials.
class DrumDial final : public IntegerContinuous {
public:
	DrumDial(l10n::String name, int8_t DrumPatch::* field, int32_t min = 0, int32_t max = 100)
	    : IntegerContinuous(name), field_(field), min_(min), max_(max) {}

	void readCurrentValue() override { setValue(currentDrumPatch().*field_); }
	void writeCurrentValue() override {
		currentDrumPatch().*field_ = static_cast<int8_t>(std::clamp(getValue(), min_, max_));
	}
	[[nodiscard]] int32_t getMinValue() const override { return min_; }
	[[nodiscard]] int32_t getMaxValue() const override { return max_; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return NUMBER; }
	bool isRelevant(ModControllableAudio*, int32_t) const override { return drumIsCurrent(); }

private:
	int8_t DrumPatch::* field_;
	int32_t min_;
	int32_t max_;
};

struct DrumOption {
	char const* name;
	char const* shortName;
};

/// A dial that steps through named types.
class DrumSelection final : public Selection {
public:
	DrumSelection(l10n::String name, int8_t DrumPatch::* field, std::span<const DrumOption> options)
	    : Selection(name), field_(field), options_(options) {}

	void readCurrentValue() override { setValue(currentDrumPatch().*field_); }
	void writeCurrentValue() override { currentDrumPatch().*field_ = static_cast<int8_t>(getValue()); }
	deluge::vector<std::string_view> getOptions(OptType type) override {
		deluge::vector<std::string_view> names;
		for (DrumOption const& option : options_) {
			names.push_back(type == OptType::SHORT ? option.shortName : option.name);
		}
		return names;
	}
	bool isRelevant(ModControllableAudio*, int32_t) const override { return drumIsCurrent(); }

private:
	int8_t DrumPatch::* field_;
	std::span<const DrumOption> options_;
};

/// Sets every dial at once.
class DrumPresetMenu final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { setValue(currentDrumPatch().preset); }
	void writeCurrentValue() override { currentDrumPatch().loadPreset(getValue()); }
	deluge::vector<std::string_view> getOptions(OptType type) override {
		deluge::vector<std::string_view> names;
		for (auto const& preset : std::span(dsp::machine::kDrumPresets, dsp::machine::kNumDrumPresets)) {
			names.push_back(type == OptType::SHORT ? preset.shortName : preset.name);
		}
		return names;
	}
	bool isRelevant(ModControllableAudio*, int32_t) const override { return drumIsCurrent(); }
};

inline constexpr DrumOption kDrumModelNames[] = {
    {"Analog", "Anlg"},   {"T-Bridge", "TBrg"}, {"FM", "FM"},      {"Drumhead", "Head"}, {"Tuned Head", "Tund"},
    {"Harmonic", "Harm"}, {"Bars", "Bars"},     {"Metal", "Metl"}, {"Ring Mod", "Ring"},
};
static_assert(std::size(kDrumModelNames) == static_cast<size_t>(dsp::machine::DrumModel::COUNT));

inline constexpr DrumOption kDrumNoiseTypeNames[] = {
    {"Lowpass 12", "LP12"},  {"Lowpass 24", "LP24"},  {"Bandpass 6", "BP6"},     {"Bandpass 12", "BP12"},
    {"Highpass 12", "HP12"}, {"Highpass 24", "HP24"}, {"Highpass + cut", "HP+"},
};
static_assert(std::size(kDrumNoiseTypeNames) == dsp::machine::kNumDrumNoiseTypes);

inline constexpr DrumOption kDrumClickTypeNames[] = {
    {"Noise 1", "Nz1"}, {"Noise 2", "Nz2"}, {"Noise 3", "Nz3"}, {"Pulse 1", "Pl1"},
    {"Pulse 2", "Pl2"}, {"Pulse 3", "Pl3"}, {"Edge 1", "Ed1"},  {"Edge 2", "Ed2"},
    {"Edge 3", "Ed3"},  {"Chirp 1", "Ch1"}, {"Chirp 2", "Ch2"}, {"Chirp 3", "Ch3"},
};
static_assert(std::size(kDrumClickTypeNames) == dsp::machine::kNumDrumClickTypes);

} // namespace deluge::gui::menu_item::machine
