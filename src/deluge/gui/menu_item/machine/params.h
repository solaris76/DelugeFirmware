#pragma once

#include "dsp/machine/patches.h"
#include "gui/menu_item/integer.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "processing/sound/sound.h"
#include "processing/source.h"
#include <cstdint>

namespace deluge::gui::menu_item::machine {

using FieldGetter = uint8_t* (*)(Source&);

class U8Param : public IntegerContinuous {
public:
	U8Param(l10n::String name, FieldGetter getter, OscType requiredType, int32_t maxValue = 127)
	    : IntegerContinuous(name), getter_(getter), requiredType_(requiredType), maxValue_(maxValue) {}

	void readCurrentValue() override {
		Source& src = soundEditor.currentSound->sources[0];
		ensurePatch(src);
		uint8_t* f = getter_(src);
		setValue(f ? *f : 0);
	}

	void writeCurrentValue() override {
		Source& src = soundEditor.currentSound->sources[0];
		ensurePatch(src);
		uint8_t* f = getter_(src);
		if (f) {
			*f = static_cast<uint8_t>(std::clamp(getValue(), int32_t{0}, maxValue_));
		}
	}

	[[nodiscard]] int32_t getMaxValue() const override { return maxValue_; }
	[[nodiscard]] int32_t getMinValue() const override { return 0; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return NUMBER; }

	bool isRelevant(ModControllableAudio*, int32_t) const override {
		return soundEditor.currentSound && soundEditor.currentSound->sources[0].oscType == requiredType_;
	}

private:
	FieldGetter getter_;
	OscType requiredType_;
	int32_t maxValue_;

	static void ensurePatch(Source& src) {
		switch (src.oscType) {
		case OscType::WAVETONE:
			src.ensureWaveTonePatch();
			break;
		default:
			break;
		}
	}
};

// Velocity → chosen dial (0 = Off). Soft lowers / hard raises around mid-vel.
class WaveToneVelDest final : public Selection {
public:
	WaveToneVelDest(l10n::String name) : Selection(name) {}
	void readCurrentValue() override { setValue(soundEditor.currentSound->sources[0].ensureWaveTonePatch()->velDest); }
	void writeCurrentValue() override {
		soundEditor.currentSound->sources[0].ensureWaveTonePatch()->velDest = static_cast<uint8_t>(getValue());
	}
	deluge::vector<std::string_view> getOptions(OptType) override {
		return {"Off",  "Pitch", "Wave1", "PD1",   "Lev1",  "Wave2", "PD2",
		        "Lev2", "Mod",   "Drift", "Noise", "NType", "NChar"};
	}
	bool isRelevant(ModControllableAudio*, int32_t) const override {
		return soundEditor.currentSound && soundEditor.currentSound->sources[0].oscType == OscType::WAVETONE;
	}
};

// Random → chosen dial (0 = Off). Per-hit bipolar jitter (~±36).
class WaveToneRandDest final : public Selection {
public:
	WaveToneRandDest(l10n::String name) : Selection(name) {}
	void readCurrentValue() override { setValue(soundEditor.currentSound->sources[0].ensureWaveTonePatch()->randDest); }
	void writeCurrentValue() override {
		soundEditor.currentSound->sources[0].ensureWaveTonePatch()->randDest = static_cast<uint8_t>(getValue());
	}
	deluge::vector<std::string_view> getOptions(OptType) override {
		return {"Off",  "Pitch", "Wave1", "PD1",   "Lev1",  "Wave2", "PD2",
		        "Lev2", "Mod",   "Drift", "Noise", "NType", "NChar"};
	}
	bool isRelevant(ModControllableAudio*, int32_t) const override {
		return soundEditor.currentSound && soundEditor.currentSound->sources[0].oscType == OscType::WAVETONE;
	}
};

// --- Wavetone (unchanged full palette) ---
inline uint8_t* wtPitch(Source& s) {
	return &s.ensureWaveTonePatch()->pitch;
}
inline uint8_t* wtOsc1Wave(Source& s) {
	return &s.ensureWaveTonePatch()->osc1Wave;
}
inline uint8_t* wtOsc1Pd(Source& s) {
	return &s.ensureWaveTonePatch()->osc1PhaseDist;
}
inline uint8_t* wtOsc1Lev(Source& s) {
	return &s.ensureWaveTonePatch()->osc1Level;
}
inline uint8_t* wtOsc2Wave(Source& s) {
	return &s.ensureWaveTonePatch()->osc2Wave;
}
inline uint8_t* wtOsc2Pd(Source& s) {
	return &s.ensureWaveTonePatch()->osc2PhaseDist;
}
inline uint8_t* wtOsc2Lev(Source& s) {
	return &s.ensureWaveTonePatch()->osc2Level;
}
inline uint8_t* wtOscMod(Source& s) {
	return &s.ensureWaveTonePatch()->oscMod;
}
inline uint8_t* wtDrift(Source& s) {
	return &s.ensureWaveTonePatch()->oscDrift;
}
inline uint8_t* wtNoiseLev(Source& s) {
	return &s.ensureWaveTonePatch()->noiseLevel;
}
inline uint8_t* wtNoiseType(Source& s) {
	return &s.ensureWaveTonePatch()->noiseType;
}
inline uint8_t* wtNoiseChar(Source& s) {
	return &s.ensureWaveTonePatch()->noiseCharacter;
}
inline uint8_t* wtRandAmt(Source& s) {
	return &s.ensureWaveTonePatch()->randAmt;
}

} // namespace deluge::gui::menu_item::machine
