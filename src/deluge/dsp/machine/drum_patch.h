/*
 * The Drum oscillator's dials. Ported from Loama Strike (src/paramset.h): same models, same ranges, same presets.
 * The shared amp envelope, filter and FX stay on Sound - this is SYN-only.
 */
#pragma once

#include <cstdint>
#include <iterator>

namespace deluge::dsp::machine {

enum class DrumModel : int8_t {
	Analog = 0, // sine > triangle > saw > square into a lowpass that follows Dynamics
	TBridge,    // two pinged resonators, bridged-T style
	FM,         // 2-op FM with an index envelope
	Drumhead,   // circular membrane modes plus shell modes
	TunedHead,  // membrane morphing towards harmonic, tabla-like
	Harmonic,   // harmonic series with stiffness stretch
	Bars,       // marimba > xylophone > vibraphone > glockenspiel > bell
	Metal,      // 48 inharmonic modes through a fold: gong > cymbal
	RingMod,    // two ring-modulated sines
	COUNT,
};

constexpr int32_t kNumDrumNoiseTypes = 7;
constexpr int32_t kNumDrumClickTypes = 12;

/// Every field is one signed byte, as the struct is saved as hex: only ever append to it.
/// Levels run 0 to 100, bipolar dials -100 to 100.
struct DrumPatch {
	int8_t model{0};
	int8_t pitch{0}; // semitones from the played note
	int8_t decay{50};
	int8_t spectra{50};
	int8_t freq{50};
	int8_t bend{0}; // positive starts high and falls onto the pitch
	int8_t bendTime{30};
	int8_t dynamics{50}; // velocity to brightness
	int8_t drive{0};
	int8_t motion{0}; // per-hit variation plus slow drift
	int8_t toneLevel{100};
	int8_t noiseLevel{0};
	int8_t noiseFreq{60};
	int8_t noiseDecay{30};
	int8_t noiseRes{20};
	int8_t noiseType{4};
	int8_t noiseDynamics{0};
	int8_t clickLevel{0};
	int8_t clickType{0};
	int8_t preset{0}; // last preset loaded, for the menu only

	bool operator==(DrumPatch const&) const = default;

	/// Clamps every dial into range, for patches read from a file.
	void sanitize();
	void loadPreset(int32_t index);
};

struct DrumPreset {
	char const* name;
	char const* shortName;
	DrumPatch patch;
};

extern const DrumPreset kDrumPresets[];
extern const int32_t kNumDrumPresets;

/// The engines that Drum replaced. Songs saved with one store a hex patch, whose first byte is its mode.
struct RetiredDrumEngine {
	char const* oscType;  // as named in the file
	char const* patchTag; // ditto
	int8_t presets[6];    // the closest Drum preset for each mode

	[[nodiscard]] int32_t presetForMode(uint8_t mode) const { return presets[mode < 6 ? mode : 0]; }
};

/// Find one by the name of its osc type, or of its patch. Returns nullptr if there's no such engine.
RetiredDrumEngine const* findRetiredDrumEngine(char const* oscTypeOrPatchTag);

} // namespace deluge::dsp::machine
