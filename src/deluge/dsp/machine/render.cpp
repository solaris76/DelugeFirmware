#include "dsp/machine/render.h"
#include "util/functions.h"
#include "util/waves.h"
#include <algorithm>
#include <cmath>

namespace deluge::dsp::machine {

namespace {

constexpr float kInv127 = 1.f / 127.f;

inline float u8f(uint8_t v) {
	return static_cast<float>(v) * kInv127;
}

inline uint32_t nextNoise(uint32_t& state) {
	state = state * 1664525u + 1013904223u;
	return state;
}

inline int32_t noiseSample(uint32_t& state) {
	return static_cast<int32_t>(nextNoise(state) >> 1) - 0x40000000;
}

inline int32_t triangleFromPhase(uint32_t ph) {
	uint32_t p = ph >> 1;
	return (ph < 0x80000000u) ? static_cast<int32_t>(p) - 0x40000000
	                          : 0x3FFFFFFF - static_cast<int32_t>(p - 0x40000000);
}

// Soft morph sine → tri → saw → square. Skips pow when phaseDist ≈ 50.
inline int32_t morphWaveFast(uint32_t phase, uint8_t waveIndex, uint8_t phaseDist) {
	float t = std::clamp(waveIndex / 120.f, 0.f, 1.f);
	uint32_t ph = phase;

	int pdDelta = static_cast<int>(phaseDist) - 50;
	if (pdDelta > 1 || pdDelta < -1) {
		float pd = static_cast<float>(pdDelta) * 0.02f; // -1..1
		float x = static_cast<float>(phase) * (1.f / 4294967296.f);
		if (pd > 0.f) {
			float x3 = x * x * x;
			x = x * (1.f - pd) + x3 * pd;
			ph = static_cast<uint32_t>(std::clamp(x, 0.f, 0.999999f) * 4294967296.f);
		}
		else {
			float y = 1.f - x;
			float y3 = y * y * y;
			float u = -pd;
			y = y * (1.f - u) + y3 * u;
			x = 1.f - y;
			ph = static_cast<uint32_t>(std::clamp(x, 0.f, 0.999999f) * 4294967296.f);
		}
	}

	int32_t sine = getSine(ph);
	int32_t tri = triangleFromPhase(ph);
	int32_t saw = static_cast<int32_t>(ph >> 1) - 0x40000000;
	int32_t sqr = getSquare(ph);

	if (t < 0.33f) {
		float u = t / 0.33f;
		return static_cast<int32_t>(sine * (1.f - u) + tri * u);
	}
	if (t < 0.66f) {
		float u = (t - 0.33f) / 0.33f;
		return static_cast<int32_t>(tri * (1.f - u) + saw * u);
	}
	float u = (t - 0.66f) / 0.34f;
	return static_cast<int32_t>(saw * (1.f - u) + sqr * u);
}

inline void accumulateSample(int32_t* dest, int32_t sample, int32_t& amp, int32_t amplitudeIncrement) {
	amp += amplitudeIncrement;
	*dest += multiply_32x32_rshift32(sample, amp) << 4;
}

} // namespace

void renderWaveTone(WaveTonePatch const& patch, MachineVoiceState& st, int32_t* dest, int32_t numSamples,
                    uint32_t phaseIncrement, int32_t amplitude, int32_t amplitudeIncrement) {
	float pitchMul = 0.5f + u8f(patch.pitch); // 64 ≈ unity
	float off1 = 1.f + (static_cast<int>(patch.osc1LinOffset) - 64) * 0.0015f;
	float off2 = 1.f + (static_cast<int>(patch.osc2LinOffset) - 64) * 0.0015f;
	uint32_t inc1 = static_cast<uint32_t>(phaseIncrement * off1 * pitchMul);
	uint32_t inc2 = static_cast<uint32_t>(phaseIncrement * off2 * pitchMul);
	if (patch.oscDrift) {
		inc2 += patch.oscDrift << 8;
	}

	if (st.sampleCount == 0 && patch.phaseReset == 1) {
		st.phase[0] = st.phase[1] = 0;
	}
	else if (st.sampleCount == 0 && patch.phaseReset == 2) {
		st.phase[0] = nextNoise(st.noiseState);
		st.phase[1] = nextNoise(st.noiseState);
	}

	constexpr float kNoiseDecayStretch = 1.7625f;
	float nDec = (0.002f + u8f(patch.noiseDec) * 0.1f) / kNoiseDecayStretch;
	if (st.sampleCount == 0) {
		st.noiseEnv = 1.f;
	}

	int32_t amp = amplitude;
	bool hardSync = patch.oscMod == 3;
	bool ringMod = patch.oscMod == 1 || patch.oscMod == 2;
	float noiseLevelF = patch.noiseLevel ? u8f(patch.noiseLevel) * 0.3f : 0.f;

	for (int32_t i = 0; i < numSamples; i++) {
		st.sampleCount++;
		int32_t o1 = morphWaveFast(st.phase[0], patch.osc1Wave, patch.osc1PhaseDist);
		int32_t o2 = morphWaveFast(st.phase[1], patch.osc2Wave, patch.osc2PhaseDist);
		st.phase[0] += inc1;

		if (hardSync) {
			st.phase[1] += inc2;
			if (st.phase[0] < inc1) {
				st.phase[1] = 0;
			}
		}
		else {
			st.phase[1] += inc2;
		}

		int32_t mix;
		if (ringMod) {
			mix = multiply_32x32_rshift32(o1, o2) << 1;
			if (patch.oscMod == 1) {
				mix = (mix >> 1) + (o1 >> 1);
			}
			mix = static_cast<int32_t>((static_cast<int64_t>(mix) * (patch.osc1Level + patch.osc2Level)) / 254);
		}
		else {
			mix = static_cast<int32_t>(
			    (static_cast<int64_t>(o1) * patch.osc1Level + static_cast<int64_t>(o2) * patch.osc2Level) / 254);
		}

		if (patch.noiseLevel) {
			st.noiseEnv *= (1.f - nDec * 0.15f);
			int32_t n = noiseSample(st.noiseState);
			if (patch.noiseType == 1) {
				n = getSine(st.phase[2]);
				st.phase[2] += inc1 + (patch.noiseCharacter << 12);
			}
			else if (patch.noiseType == 2) {
				if ((st.sampleCount & 0x3F) == 0) {
					st.phase[2] = static_cast<uint32_t>(n);
				}
				n = static_cast<int32_t>(st.phase[2]) - 0x40000000;
			}
			else if (patch.noiseCharacter > 20) {
				if ((nextNoise(st.noiseState) & 0xFF) < patch.noiseCharacter) {
					n = 0;
				}
			}
			n = static_cast<int32_t>(n * st.noiseEnv * noiseLevelF);
			mix += n;
		}

		accumulateSample(&dest[i], mix, amp, amplitudeIncrement);
	}
}

} // namespace deluge::dsp::machine
