/*
 * Wavetone: a Digitone-style dual morph / phase-distortion oscillator.
 * Shared amp/filter/FX stay on Sound - this struct is SYN-only.
 *
 * velDest / randDest:
 *   0 Off, 1 Pitch, 2 Wave1, 3 PD1, 4 Lev1, 5 Wave2, 6 PD2, 7 Lev2, 8 Mod, 9 Drift, 10 Noise, 11 NType, 12 NChar
 */
#pragma once

#include "definitions_cxx.hpp"
#include <cstdint>

namespace deluge::dsp::machine {

inline constexpr bool isMachineOscType(OscType t) {
	return t == OscType::WAVETONE || t == OscType::DRUM;
}

struct WaveTonePatch {
	uint8_t pitch{64}; // note transpose (64 = unity)
	uint8_t osc1Wave{0};
	uint8_t osc1PhaseDist{50};
	uint8_t osc1Level{110};
	uint8_t osc2Wave{20};
	uint8_t osc2PhaseDist{50};
	uint8_t osc2Level{70};

	uint8_t osc1LinOffset{64};
	uint8_t osc1WaveTable{0};
	uint8_t oscMod{0};
	uint8_t phaseReset{1};
	uint8_t osc2LinOffset{68};
	uint8_t osc2WaveTable{0};
	uint8_t oscDrift{12};

	uint8_t noiseAtk{0};
	uint8_t noiseHold{0};
	uint8_t noiseDec{40};
	uint8_t noiseLevel{0};
	uint8_t noiseFiltBase{40};
	uint8_t noiseFiltWidth{80};
	uint8_t noiseType{0};
	uint8_t noiseCharacter{0};
	uint8_t velDest{0};
	uint8_t randDest{0};
	uint8_t randAmt{40};

	void initDefaults();
};

struct MachineVoiceState {
	uint32_t phase[3]{};
	uint32_t noiseState{1};
	uint32_t sampleCount{0};
	float noiseEnv{0.f};

	void reset();
};

} // namespace deluge::dsp::machine
