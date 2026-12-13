#include "dsp/machine/drum_voice.h"
#include "util/functions.h"
#include "util/waves.h"
#include <algorithm>
#include <cmath>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define DRUM_VOICE_NEON 1
#endif

namespace deluge::dsp::machine {

namespace drum {

constexpr float kSampleRateF = 44100.f;
constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 2.f * kPi;
constexpr float kPhaseToUnit = 1.f / 4294967296.f;
constexpr float kAnalogLevel = 0.9f;
constexpr float kFullScale = 2147483000.f; // a little under 2^31, as softClip can round to just over 1
constexpr int32_t kMotionInterval = 384;   // ~9ms: steps this small can't be heard, and each one costs a retune
constexpr float kGlide = 0.01f;            // per sample, so ~2ms
constexpr float kSilence = 6e-5f;          // -84dB
constexpr int32_t kSilentFor = 4096;       // longer than a cycle of the lowest note

constexpr float lerp(float a, float b, float t) {
	return a + (b - a) * t;
}

/// The coefficient that, multiplied in every sample, takes t60 seconds to fall by 60dB.
inline float t60Coef(float t60) {
	return std::exp(-6.9077553f / (t60 * kSampleRateF));
}

inline float octaves(float x) {
	return std::exp(x * 0.69314718f);
}

inline float softClip(float x) {
	if (x > 3.f) {
		return 1.f;
	}
	if (x < -3.f) {
		return -1.f;
	}
	float x2 = x * x;
	return x * (27.f + x2) / (27.f + 9.f * x2);
}

inline float sineOfPhase(uint32_t phase) {
	return static_cast<float>(getSine(phase)) * (1.f / 2147483648.f);
}

/// Sine of an angle given in turns, of any size that fits an int32.
inline float sineOfTurns(float turns) {
	float fraction = turns - static_cast<float>(static_cast<int32_t>(turns)); // -1 to 1, exclusive
	return sineOfPhase(static_cast<uint32_t>(static_cast<int32_t>(fraction * 2147483648.f)) << 1);
}

inline float polyBlep(float t, float dt) {
	if (t < dt) {
		t /= dt;
		return t + t - t * t - 1.f;
	}
	if (t > 1.f - dt) {
		t = (t - 1.f) / dt;
		return t * t + t + t + 1.f;
	}
	return 0.f;
}

constexpr float kMembraneRatio[16] = {1.000f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f,
                                      3.600f, 3.652f, 4.060f, 4.154f, 4.227f, 4.601f, 4.832f, 4.903f};
constexpr float kMembraneGain[16] = {1.0f, 0.85f, 0.7f,  0.55f, 0.6f, 0.45f, 0.4f,  0.35f,
                                     0.3f, 0.3f,  0.25f, 0.22f, 0.2f, 0.18f, 0.15f, 0.13f};
// A loaded head, as on a tabla, pulls the overtones towards harmonics.
constexpr float kTunedHeadTarget[16] = {1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9};

constexpr float kBarRatio[5][6] = {
    {1.f, 3.99f, 10.65f, 20.2f, 31.f, 44.f},       // marimba
    {1.f, 3.0f, 6.0f, 9.9f, 14.5f, 20.f},          // xylophone
    {1.f, 4.0f, 10.0f, 17.5f, 27.f, 38.f},         // vibraphone
    {1.f, 2.756f, 5.404f, 8.933f, 13.34f, 18.64f}, // glockenspiel
    {0.5f, 1.0f, 1.19f, 1.5f, 2.0f, 2.5f},         // bell: hum, prime, tierce...
};
constexpr float kBarGain[5][6] = {
    {1.f, 0.45f, 0.2f, 0.08f, 0.03f, 0.02f}, {1.f, 0.6f, 0.35f, 0.15f, 0.08f, 0.04f},
    {1.f, 0.5f, 0.3f, 0.12f, 0.06f, 0.03f},  {1.f, 0.5f, 0.4f, 0.25f, 0.15f, 0.1f},
    {0.6f, 1.f, 0.7f, 0.5f, 0.6f, 0.35f},
};
constexpr float kBarDamp[5] = {1.4f, 1.2f, 0.6f, 0.5f, 0.25f};

constexpr uint32_t nextRandom(uint32_t state) {
	return state * 1664525u + 1013904223u;
}
constexpr float toBipolar(uint32_t random) {
	return static_cast<float>(static_cast<int32_t>(random)) * (1.f / 2147483648.f);
}

/// Metal's modes: log-spread and jittered, the same every time.
struct MetalModes {
	float spread[48]{};
	float gain[48]{};
	constexpr MetalModes() {
		uint32_t state = 0xC0FFEE11u;
		for (int32_t i = 0; i < 48; i++) {
			state = nextRandom(state);
			spread[i] = std::clamp((static_cast<float>(i) + 0.5f + 0.4f * toBipolar(state)) / 48.f, 0.f, 1.f);
			state = nextRandom(state);
			gain[i] = 0.5f + 0.35f * toBipolar(state);
		}
		spread[0] = 0.f;
	}
};
constexpr MetalModes kMetalModes;

/// So that no two voices, or hits, get the same noise.
uint32_t noiseSeed = 0x12345678u;

} // namespace drum

using namespace drum;

void DrumVoice::Svf::set(float hz, float resonance) {
	hz = std::clamp(hz, 20.f, kSampleRateF * 0.45f);
	float g = std::tan(kPi * hz / kSampleRateF);
	k = 2.f - 1.95f * std::clamp(resonance, 0.f, 1.f);
	a1 = 1.f / (1.f + g * (g + k));
	a2 = g * a1;
	a3 = g * a2;
}

DrumVoice::DrumVoice() {
	noiseSeed = nextRandom(noiseSeed);
	noiseState_ = noiseSeed;
	noiseHiCut_ = 1.f - std::exp(-kTwoPi * 9000.f / kSampleRateF);
}

float DrumVoice::noise() {
	noiseState_ = nextRandom(noiseState_);
	return toBipolar(noiseState_);
}

void DrumVoice::noteOn(uint8_t velocity) {
	velocity_ = static_cast<float>(std::min<uint8_t>(velocity, 127)) * (1.f / 127.f);
	strikePending_ = true;
	quietSamples_ = 0;
}

void DrumVoice::strike() {
	bendEnv_ = toneEnv_ = modEnv_ = noiseEnv_ = 1.f;
	exciterPos_ = 0;
	clickPos_ = 0;
	clickPhase_ = 0;
	clickLast_ = 0.f;
	phase1_ = phase2_ = 0;

	// Bring soft hits back up to the level of hard ones, leaving Velocity > Volume to set that. Metal's fold and Drive
	// have already evened some of it out, so need less.
	float compensation = (model() == DrumModel::Metal ? 0.5f : 1.f) * (1.f - 0.007f * static_cast<float>(patch_.drive));
	levelTarget_ = std::pow(std::max(velocity_, 0.15f), -compensation);

	float dynamics = static_cast<float>(patch_.dynamics) * 0.01f;
	bright_ = std::clamp(freq_ + dynamics * (velocity_ - 0.6f), 0.f, 1.f);
	// The mallet is a half-sine pulse: shorter is harder, and so brighter. 60Hz to ~22kHz.
	exciterLength_ = static_cast<int32_t>(std::clamp(kSampleRateF / (60.f * octaves(bright_ * 8.5f)), 1.f, 2000.f));
	float fold = 1.f + bright_ * 5.f;
	foldTurnsTarget_ = 0.25f * fold / kTwoPi;
	foldLevelTarget_ = 0.5f / std::sqrt(fold);

	// What's still sounding from the last hit mustn't jump in level. The modes can be rescaled to make up for it,
	// except in Metal, where the fold isn't linear and so has to glide.
	bool glide = struck_ && model() == DrumModel::Metal;
	if (!glide) {
		float rescale = levelCompensation_ / levelTarget_;
		for (int32_t i = 0; i < kMaxModes; i++) {
			re_[i] *= rescale;
			im_[i] *= rescale;
		}
		levelCompensation_ = levelTarget_;
		foldTurns_ = foldTurnsTarget_;
		foldLevel_ = foldLevelTarget_;
	}
	struck_ = true;
}

/// Everything that only changes when a dial (or Motion) moves.
void DrumVoice::updateDials() {
	float motion = static_cast<float>(patch_.motion) * 0.01f;
	auto [varySpectra, varyFreq, varyDecay, varyPitch] = hitVariation_;
	decay_ = std::clamp(patch_.decay * 0.01f + motion * 0.08f * varyDecay, 0.f, 1.f);
	spectra_ = std::clamp(patch_.spectra * 0.01f + motion * 0.12f * (varySpectra + driftA_), 0.f, 1.f);
	freq_ = std::clamp(patch_.freq * 0.01f + motion * (0.15f * varyFreq + 0.10f * driftB_), 0.f, 1.f);
	motionPitch_ = motion * 0.3f * varyPitch;

	constexpr float kLog2Of250 = 7.9657843f;
	constexpr float kLog2Of400 = 8.6438562f;
	t60_ = 0.02f * octaves(decay_ * kLog2Of250); // 20ms to 5s
	toneCoef_ = t60Coef(t60_);
	modCoef_ = t60Coef(t60_ * 0.35f);
	bendCoef_ = t60Coef(0.004f * octaves(patch_.bendTime * 0.01f * kLog2Of250));    // 4ms to 1s
	noiseCoef_ = t60Coef(0.005f * octaves(patch_.noiseDecay * 0.01f * kLog2Of400)); // 5ms to 2s
	fmRatio_ = 0.5f * octaves(spectra_ * 4.f);

	updateModeShape();
	tunedF0_ = 0.f;      // force a retune
	noiseCutoff_ = -1.f; // and the noise filters
}

void DrumVoice::updateMotion(int32_t numSamples) {
	driftPhase_ += 0.16f * static_cast<float>(numSamples) / kSampleRateF;
	if (driftPhase_ >= 1.f) {
		driftPhase_ -= 1.f;
	}
	driftWait_ -= numSamples;
	if (driftWait_ <= 0) {
		driftWait_ += kMotionInterval;
		driftA_ = sineOfTurns(driftPhase_);
		driftB_ = sineOfTurns(driftPhase_ + 0.25f);
		updateDials();
	}
}

void DrumVoice::setMode(int32_t i, float ratio, float t60, float gain) {
	ratio_[i] = ratio;
	radius_[i] = t60Coef(t60);
	strikeGain_[i] = gain;
}

void DrumVoice::updateModeShape() {
	const float sp = spectra_;
	int32_t n = 0;
	switch (model()) {
	case DrumModel::TBridge:
		setMode(0, 1.f, t60_, 1.f);
		setMode(1, 1.f + sp * 2.f, t60_ * 0.7f, 0.6f);
		n = 2;
		break;

	case DrumModel::Drumhead: {
		for (n = 0; n < 16; n++) {
			setMode(n, kMembraneRatio[n], t60_ / kMembraneRatio[n], kMembraneGain[n]);
		}
		// The shell, which Spectra tunes by 2 octaves each way.
		float shell = octaves((sp - 0.5f) * 4.f);
		setMode(16, shell, t60_ * 0.6f, 0.45f);
		setMode(17, shell * 1.47f, t60_ * 0.45f, 0.3f);
		setMode(18, shell * 2.09f, t60_ * 0.35f, 0.2f);
		n = 19;
		break;
	}

	case DrumModel::TunedHead:
		for (n = 0; n < 16; n++) {
			float ratio = lerp(kMembraneRatio[n], kTunedHeadTarget[n], sp);
			setMode(n, ratio, t60_ / std::pow(ratio, 1.f - 0.5f * sp), kMembraneGain[n]);
		}
		break;

	case DrumModel::Harmonic: {
		float stiffness = (sp - 0.5f) * 2.f * (sp > 0.5f ? 0.01f : 0.0035f);
		float normalise = 1.f / std::sqrt(1.f + stiffness);
		for (n = 0; n < 16; n++) {
			float k = static_cast<float>(n + 1);
			float ratio = k * std::sqrt(std::max(1.f + stiffness * k * k, 0.05f)) * normalise;
			setMode(n, ratio, t60_ / std::pow(ratio, 0.7f), 1.f / std::pow(k, 0.7f));
		}
		break;
	}

	case DrumModel::Bars: {
		float x = sp * 3.999f;
		int32_t a = static_cast<int32_t>(x);
		float t = x - static_cast<float>(a);
		float damp = lerp(kBarDamp[a], kBarDamp[a + 1], t);
		for (n = 0; n < 6; n++) {
			float ratio = lerp(kBarRatio[a][n], kBarRatio[a + 1][n], t);
			setMode(n, ratio, t60_ / std::pow(std::max(ratio, 0.5f), damp),
			        lerp(kBarGain[a][n], kBarGain[a + 1][n], t));
		}
		break;
	}

	case DrumModel::Metal: {
		float spread = std::log(lerp(4.f, 20.f, sp)); // gong to cymbal
		for (n = 0; n < kMaxModes; n++) {
			float octave = kMetalModes.spread[n] * spread;
			setMode(n, std::exp(octave), t60_ * std::exp(octave * -0.3f), kMetalModes.gain[n]);
		}
		break;
	}

	default: // the oscillator models don't use the bank
		break;
	}

	int32_t padded = (n + 7) & ~7;
	for (; n < padded; n++) {
		ratio_[n] = radius_[n] = strikeGain_[n] = 0.f;
	}
	numModes_ = padded;
}

void DrumVoice::updatePitch() {
	float bend = static_cast<float>(patch_.bend) * 0.01f * 24.f * (0.3f + 0.7f * velocity_) * bendEnv_;
	float semitones = static_cast<float>(patch_.pitch) + motionPitch_ + bend;
	f0_ = std::clamp(noteHz_ * octaves(semitones * (1.f / 12.f)), 8.18f, 19912.f);
}

void DrumVoice::updateModeTuning() {
	if (std::abs(f0_ - tunedF0_) <= tunedF0_ * 2e-5f) {
		return;
	}
	tunedF0_ = f0_;

	const float halfAngle = kPi * f0_ / kSampleRateF;
	constexpr float kMaxHalfAngle = kPi * 0.46f; // silence anything near Nyquist
	for (int32_t i = 0; i < numModes_; i++) {
		// sin and cos from the half angle (0 to 1.45), by series: accurate enough near 0 to hold a low note in tune.
		float h = ratio_[i] * halfAngle;
		bool audible = h < kMaxHalfAngle;
		h = audible ? h : 0.f;
		float h2 = h * h;
		float s = h * (1.f - h2 * (1.f / 6.f - h2 * (1.f / 120.f - h2 * (1.f / 5040.f - h2 * (1.f / 362880.f)))));
		float c =
		    1.f
		    - h2 * (1.f / 2.f - h2 * (1.f / 24.f - h2 * (1.f / 720.f - h2 * (1.f / 40320.f - h2 * (1.f / 3628800.f)))));
		float radius = audible ? radius_[i] : 0.f;
		cosCoef_[i] = radius * (1.f - 2.f * s * s);
		sinCoef_[i] = radius * (2.f * s * c);
		gain_[i] = audible ? strikeGain_[i] : 0.f;
	}

	if (model() == DrumModel::Metal) {
		metalHighpass_.set(f0_ * 0.8f, 0.f);
	}
}

void DrumVoice::updateNoiseFilter() {
	float cutoff = patch_.noiseFreq * 0.01f + patch_.noiseDynamics * 0.01f * velocity_ * noiseEnv_ * 0.5f;
	cutoff = std::clamp(cutoff, 0.f, 1.f);
	if (std::abs(cutoff - noiseCutoff_) < 1e-4f) {
		return;
	}
	noiseCutoff_ = cutoff;
	float hz = 60.f * octaves(cutoff * 8.f); // 60Hz to 15kHz
	float resonance = static_cast<float>(patch_.noiseRes) * 0.01f;
	if (patch_.noiseType == 2) {
		resonance *= 0.5f; // the one-filter bandpass is gentler
	}
	noiseFilter1_.set(hz, resonance);
	noiseFilter2_.set(hz, patch_.noiseType == 3 ? resonance : 0.1f);
}

float DrumVoice::exciter() {
	constexpr int32_t kNoiseLength = static_cast<int32_t>(0.004f * kSampleRateF);
	float e = 0.f;
	if (exciterPos_ < exciterLength_) {
		float length = static_cast<float>(exciterLength_);
		e = (kPi / 2.f) / length * sineOfTurns((static_cast<float>(exciterPos_) + 0.5f) / (2.f * length));
	}
	if (exciterPos_ < kNoiseLength && model() == DrumModel::Metal) {
		float env = 1.f - static_cast<float>(exciterPos_) / kNoiseLength;
		e += noise() * env * env * 0.25f;
	}
	exciterPos_++;
	return e * velocity_;
}

void DrumVoice::renderBank(Chunk& out, int32_t numSamples) {
	Chunk excite;
	for (int32_t i = 0; i < numSamples; i++) {
		excite[i] = exciter();
		out[i] = 0.f;
	}

	for (int32_t m = 0; m < numModes_; m += 8) {
#if DRUM_VOICE_NEON
		float32x4_t reA = vld1q_f32(&re_[m]), reB = vld1q_f32(&re_[m + 4]);
		float32x4_t imA = vld1q_f32(&im_[m]), imB = vld1q_f32(&im_[m + 4]);
		const float32x4_t cosA = vld1q_f32(&cosCoef_[m]), cosB = vld1q_f32(&cosCoef_[m + 4]);
		const float32x4_t sinA = vld1q_f32(&sinCoef_[m]), sinB = vld1q_f32(&sinCoef_[m + 4]);
		const float32x4_t gainA = vld1q_f32(&gain_[m]), gainB = vld1q_f32(&gain_[m + 4]);
		for (int32_t i = 0; i < numSamples; i++) {
			float32x4_t newReA = vmlsq_f32(vmulq_f32(cosA, reA), sinA, imA);
			float32x4_t newReB = vmlsq_f32(vmulq_f32(cosB, reB), sinB, imB);
			imA = vmlaq_f32(vmulq_f32(cosA, imA), sinA, reA);
			imB = vmlaq_f32(vmulq_f32(cosB, imB), sinB, reB);
			reA = vmlaq_n_f32(newReA, gainA, excite[i]);
			reB = vmlaq_n_f32(newReB, gainB, excite[i]);
			float32x4_t sum = vaddq_f32(imA, imB);
			float32x2_t half = vadd_f32(vget_low_f32(sum), vget_high_f32(sum));
			out[i] += vget_lane_f32(vpadd_f32(half, half), 0);
		}
		vst1q_f32(&re_[m], reA);
		vst1q_f32(&re_[m + 4], reB);
		vst1q_f32(&im_[m], imA);
		vst1q_f32(&im_[m + 4], imB);
#else
		for (int32_t j = m; j < m + 8; j++) {
			for (int32_t i = 0; i < numSamples; i++) {
				float newRe = cosCoef_[j] * re_[j] - sinCoef_[j] * im_[j] + gain_[j] * excite[i];
				im_[j] = sinCoef_[j] * re_[j] + cosCoef_[j] * im_[j];
				re_[j] = newRe;
				out[i] += im_[j];
			}
		}
#endif
	}

	switch (model()) {
	case DrumModel::Metal: {
		// The fold couples the modes into a dense shimmer. Freq sets how much, and velocity adds to it.
		for (int32_t i = 0; i < numSamples; i++) {
			foldTurns_ += kGlide * (foldTurnsTarget_ - foldTurns_);
			foldLevel_ += kGlide * (foldLevelTarget_ - foldLevel_);
			metalHighpass_.process(sineOfTurns(out[i] * foldTurns_) * foldLevel_ + out[i] * 0.04f);
			out[i] = metalHighpass_.hp * 1.2f;
		}
		return;
	}
	default: {
		float level = 0.7f; // T-Bridge
		if (model() == DrumModel::Drumhead || model() == DrumModel::TunedHead) {
			level = 0.24f;
		}
		else if (model() == DrumModel::Harmonic) {
			level = 0.4f;
		}
		else if (model() == DrumModel::Bars) {
			level = 0.6f;
		}
		for (int32_t i = 0; i < numSamples; i++) {
			out[i] *= level;
		}
		return;
	}
	}
}

void DrumVoice::renderTone(Chunk& out, int32_t numSamples) {
	const float dynamics = static_cast<float>(patch_.dynamics) * 0.01f;
	const uint32_t increment1 = static_cast<uint32_t>(f0_ * (4294967296.f / kSampleRateF));

	switch (model()) {
	case DrumModel::Analog: {
		float cutoff = std::clamp(freq_ + dynamics * velocity_ * modEnv_ * 0.6f, 0.f, 1.f);
		toneLowpass_.set(40.f * octaves(cutoff * 9.f), 0.15f);
		const float dt = f0_ / kSampleRateF;
		const float shape = spectra_ * 3.f;
		for (int32_t i = 0; i < numSamples; i++) {
			phase1_ += increment1;
			toneEnv_ *= toneCoef_;
			modEnv_ *= modCoef_;
			float t = static_cast<float>(phase1_) * kPhaseToUnit;
			float wave;
			if (shape < 2.f) {
				float triangle = 1.f - 4.f * std::abs(t - 0.5f);
				wave = (shape < 1.f) ? lerp(sineOfPhase(phase1_), triangle, shape)
				                     : lerp(triangle, 2.f * t - 1.f - polyBlep(t, dt), shape - 1.f);
			}
			else {
				float blep = polyBlep(t, dt);
				float halfway = static_cast<float>(phase1_ + 0x80000000u) * kPhaseToUnit;
				float square = (t < 0.5f ? 1.f : -1.f) + blep - polyBlep(halfway, dt);
				wave = lerp(2.f * t - 1.f - blep, square, shape - 2.f);
			}
			toneLowpass_.process(wave);
			out[i] = toneLowpass_.lp * toneEnv_ * velocity_ * kAnalogLevel;
		}
		return;
	}

	case DrumModel::FM: {
		const uint32_t increment2 =
		    static_cast<uint32_t>(std::min(f0_ * fmRatio_, kSampleRateF * 0.499f) * (4294967296.f / kSampleRateF));
		const float index = freq_ * 6.f * (1.f + dynamics * (velocity_ - 0.5f)) / kTwoPi; // in turns: 1.2 at most
		for (int32_t i = 0; i < numSamples; i++) {
			phase1_ += increment1;
			phase2_ += increment2;
			toneEnv_ *= toneCoef_;
			modEnv_ *= modCoef_;
			float modulation = index * modEnv_ * sineOfPhase(phase2_);
			uint32_t offset = static_cast<uint32_t>(static_cast<int32_t>(modulation * 1073741824.f)) << 2;
			out[i] = sineOfPhase(phase1_ + offset) * toneEnv_ * velocity_ * 0.8f;
		}
		return;
	}

	case DrumModel::RingMod: {
		const uint32_t increment2 =
		    static_cast<uint32_t>(std::min(f0_ * fmRatio_, kSampleRateF * 0.499f) * (4294967296.f / kSampleRateF));
		for (int32_t i = 0; i < numSamples; i++) {
			phase1_ += increment1;
			phase2_ += increment2;
			toneEnv_ *= toneCoef_;
			modEnv_ *= modCoef_;
			float carrier = sineOfPhase(phase1_);
			float mix = std::clamp(freq_ + dynamics * (velocity_ - 0.5f) * modEnv_, 0.f, 1.f);
			out[i] = lerp(carrier, carrier * sineOfPhase(phase2_), mix) * toneEnv_ * velocity_ * 0.8f;
		}
		return;
	}

	default:
		updateModeTuning();
		renderBank(out, numSamples);
		return;
	}
}

void DrumVoice::addNoise(Chunk& out, int32_t numSamples) {
	if (patch_.noiseLevel == 0) {
		return;
	}
	updateNoiseFilter();
	float amount = static_cast<float>(patch_.noiseLevel) * 0.01f;
	const float level = amount * amount * 1.4f * velocity_;

	for (int32_t i = 0; i < numSamples; i++) {
		noiseEnv_ *= noiseCoef_;
		noiseFilter1_.process(noise());
		float y;
		switch (patch_.noiseType) {
		case 0:
			y = noiseFilter1_.lp;
			break;
		case 1:
			noiseFilter2_.process(noiseFilter1_.lp);
			y = noiseFilter2_.lp;
			break;
		case 2:
			y = noiseFilter1_.bp;
			break;
		case 3:
			noiseFilter2_.process(noiseFilter1_.bp);
			y = noiseFilter2_.bp * 1.5f;
			break;
		case 4:
			y = noiseFilter1_.hp;
			break;
		case 5:
			noiseFilter2_.process(noiseFilter1_.hp);
			y = noiseFilter2_.hp;
			break;
		default:
			noiseFilter2_.process(noiseFilter1_.hp);
			noiseHiCutState_ += noiseHiCut_ * (noiseFilter2_.hp - noiseHiCutState_);
			y = noiseHiCutState_ * 1.3f;
			break;
		}
		out[i] += y * noiseEnv_ * level;
	}
}

void DrumVoice::addClick(Chunk& out, int32_t numSamples) {
	constexpr int32_t kLongestClick = static_cast<int32_t>(0.012f * kSampleRateF) + 1;
	if (patch_.clickLevel == 0 || clickPos_ > kLongestClick) {
		return;
	}
	const int32_t family = patch_.clickType / 3;
	const int32_t variant = patch_.clickType % 3;
	float amount = static_cast<float>(patch_.clickLevel) * 0.01f;
	const float level = amount * amount * velocity_;

	for (int32_t i = 0; i < numSamples; i++) {
		const int32_t n = clickPos_++;
		float y = 0.f;
		switch (family) {
		case 0: { // noise bursts
			constexpr int32_t kLength[3] = {30, 88, 220};
			if (n < kLength[variant]) {
				float env = 1.f - static_cast<float>(n) / static_cast<float>(kLength[variant]);
				y = noise() * env * env;
			}
			break;
		}
		case 1:   // pulses
		case 2: { // and their edges only
			constexpr int32_t kLength[3] = {1, 4, 12};
			float pulse = (n < kLength[variant]) ? 1.f : 0.f;
			y = (family == 1) ? pulse * 0.8f : pulse - clickLast_;
			clickLast_ = pulse;
			break;
		}
		default: { // chirps, 6kHz down to 300Hz
			constexpr float kLength[3] = {0.002f * kSampleRateF, 0.005f * kSampleRateF, 0.012f * kSampleRateF};
			float t = static_cast<float>(n) / kLength[variant];
			if (t < 1.f) {
				constexpr float kLog2Of20 = 4.3219281f;
				clickPhase_ += static_cast<uint32_t>(6000.f * octaves(-kLog2Of20 * t) * (4294967296.f / kSampleRateF));
				y = sineOfPhase(clickPhase_) * (1.f - t);
			}
			break;
		}
		}
		out[i] += y * level;
	}
}

bool DrumVoice::render(DrumPatch const& patch, int32_t* dest, int32_t numSamples, uint32_t phaseIncrement,
                       int32_t amplitude, int32_t amplitudeIncrement) {
	bool dialsMoved = !havePatch_ || !(patch == patch_);
	if (!havePatch_ || patch.model != patch_.model) {
		re_.fill(0.f);
		im_.fill(0.f);
	}
	patch_ = patch;
	havePatch_ = true;

	if (strikePending_ && patch_.motion != 0) {
		for (float& v : hitVariation_) {
			v = noise();
		}
		driftPhase_ = 0.5f + 0.5f * noise();
		driftWait_ = 0; // recalculates the dials, below
	}
	if (dialsMoved) {
		updateDials();
	}
	if (phaseIncrement != phaseIncrement_) {
		phaseIncrement_ = phaseIncrement;
		noteHz_ = static_cast<float>(phaseIncrement) * (kSampleRateF * kPhaseToUnit);
	}

	const float toneLevel = static_cast<float>(patch_.toneLevel) * 0.01f;
	const float drive = 1.f + static_cast<float>(patch_.drive) * 0.1f;
	const float driveLevel = 1.f / (0.6f + 0.4f * std::sqrt(drive));

	while (numSamples > 0) {
		const int32_t n = std::min(numSamples, kChunk);
		if (patch_.motion != 0) {
			updateMotion(n);
		}
		if (strikePending_) {
			strikePending_ = false;
			strike();
		}
		updatePitch();

		Chunk tone;
		renderTone(tone, n);
		for (int32_t i = 0; i < n; i++) {
			tone[i] *= toneLevel;
			bendEnv_ *= bendCoef_;
		}
		addNoise(tone, n);
		addClick(tone, n);

		float peak = 0.f;
		for (int32_t i = 0; i < n; i++) {
			float mix = tone[i];
			if (patch_.drive != 0) {
				mix = softClip(mix * drive) * driveLevel;
			}
			levelCompensation_ += kGlide * (levelTarget_ - levelCompensation_);
			mix = softClip(mix * levelCompensation_);
			peak = std::max(peak, std::abs(mix));
			amplitude += amplitudeIncrement;
			dest[i] += multiply_32x32_rshift32(static_cast<int32_t>(mix * kFullScale), amplitude) << 4;
		}
		quietSamples_ = (peak < kSilence) ? quietSamples_ + n : 0;

		dest += n;
		numSamples -= n;
	}
	return quietSamples_ < kSilentFor;
}

} // namespace deluge::dsp::machine
