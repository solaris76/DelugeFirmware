/*
 * One voice of the Drum oscillator: Tone + Noise + Click, with pitch bend and drive.
 *
 * A port of Loama Strike's voice (src/voice.h in that repo), which is the reference for how this should sound. What
 * differs is only for the Deluge's sake:
 *  - It renders in short chunks, with the modal bank in NEON and table sines, rather than a sample at a time.
 *  - Velocity still shapes the timbre, but is divided back out of the level, which Velocity > Volume controls here.
 *  - It reports when it has fallen silent, so that the Sound can free the voice.
 */
#pragma once

#include "dsp/machine/drum_patch.h"
#include <array>
#include <cstdint>

namespace deluge::dsp::machine {

class DrumVoice {
public:
	DrumVoice();

	/// Strikes the drum on the next render. A voice that is still ringing is struck again, not cut off.
	void noteOn(uint8_t velocity);

	/// Adds to dest. phaseIncrement is that of the note being played, which Pitch is relative to.
	/// Returns false once the sound has died away.
	bool render(DrumPatch const& patch, int32_t* dest, int32_t numSamples, uint32_t phaseIncrement, int32_t amplitude,
	            int32_t amplitudeIncrement);

private:
	static constexpr int32_t kMaxModes = 48;
	static constexpr int32_t kChunk = 16; // samples per control update

	using Chunk = std::array<float, kChunk>;

	/// Two-pole zero-delay-feedback state variable filter.
	struct Svf {
		float ic1{0.f}, ic2{0.f}, k{1.4f}, a1{0.f}, a2{0.f}, a3{0.f};
		float lp{0.f}, bp{0.f}, hp{0.f};
		void set(float hz, float resonance);
		void process(float in) {
			float v3 = in - ic2;
			float v1 = a1 * ic1 + a2 * v3;
			float v2 = ic2 + a2 * ic1 + a3 * v3;
			ic1 = 2.f * v1 - ic1;
			ic2 = 2.f * v2 - ic2;
			lp = v2;
			bp = v1;
			hp = in - k * v1 - v2;
		}
	};

	void strike();
	void updateDials();
	void updateMotion(int32_t numSamples);
	void updateModeShape();
	void updatePitch();
	void updateModeTuning();
	void updateNoiseFilter();
	void renderTone(Chunk& out, int32_t numSamples);
	void renderBank(Chunk& out, int32_t numSamples);
	void addNoise(Chunk& out, int32_t numSamples);
	void addClick(Chunk& out, int32_t numSamples);
	float exciter();
	float noise();
	void setMode(int32_t i, float ratio, float t60, float gain);
	[[nodiscard]] DrumModel model() const { return static_cast<DrumModel>(patch_.model); }

	// Modal bank: each mode is a complex rotation with a magnitude a little under 1.
	std::array<float, kMaxModes> re_{};
	std::array<float, kMaxModes> im_{};
	std::array<float, kMaxModes> cosCoef_{};
	std::array<float, kMaxModes> sinCoef_{};
	std::array<float, kMaxModes> gain_{};
	// Per-mode values that don't depend on pitch, so that a bend needn't recalculate them.
	std::array<float, kMaxModes> ratio_{};
	std::array<float, kMaxModes> radius_{};
	std::array<float, kMaxModes> strikeGain_{};
	int32_t numModes_{0}; // always a multiple of 8, padded with silent modes

	DrumPatch patch_{};
	bool havePatch_{false};
	bool strikePending_{false};
	bool struck_{false};

	float velocity_{0.f};
	float levelCompensation_{1.f}, levelTarget_{1.f};
	float foldTurns_{0.f}, foldTurnsTarget_{0.f};
	float foldLevel_{0.f}, foldLevelTarget_{0.f};
	float bright_{0.5f};

	// Dials after Motion
	float decay_{0.5f}, spectra_{0.5f}, freq_{0.5f}, motionPitch_{0.f};
	std::array<float, 4> hitVariation_{}; // spectra, freq, decay, pitch
	float driftPhase_{0.f}, driftA_{0.f}, driftB_{1.f};
	int32_t driftWait_{0};

	uint32_t phaseIncrement_{0};
	float noteHz_{261.63f};
	float f0_{110.f};
	float tunedF0_{0.f}; // the f0 the bank's coefficients were last calculated for
	float t60_{0.5f};

	float bendEnv_{0.f}, toneEnv_{0.f}, modEnv_{0.f}, noiseEnv_{0.f};
	float bendCoef_{0.f}, toneCoef_{0.f}, modCoef_{0.f}, noiseCoef_{0.f};

	uint32_t phase1_{0}, phase2_{0};
	float fmRatio_{1.f};
	Svf toneLowpass_, metalHighpass_, noiseFilter1_, noiseFilter2_;
	float noiseHiCut_{0.f}, noiseHiCutState_{0.f};
	float noiseCutoff_{-1.f}; // what the noise filters were last set for

	int32_t exciterPos_{0}, exciterLength_{0};
	int32_t clickPos_{0};
	uint32_t clickPhase_{0};
	float clickLast_{0.f};
	uint32_t noiseState_;
	int32_t quietSamples_{0};
};

} // namespace deluge::dsp::machine
