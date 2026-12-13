#pragma once

#include "dsp/machine/patches.h"
#include <cstdint>

namespace deluge::dsp::machine {

void renderWaveTone(WaveTonePatch const& patch, MachineVoiceState& st, int32_t* dest, int32_t numSamples,
                    uint32_t phaseIncrement, int32_t amplitude, int32_t amplitudeIncrement);

inline void applySrcToU8(uint8_t& field, int32_t sourceValue, int32_t depth) {
	int32_t delta = static_cast<int32_t>((static_cast<int64_t>(sourceValue) * depth) / 2147483647);
	int32_t v = static_cast<int32_t>(field) + delta;
	if (v < 0) {
		v = 0;
	}
	else if (v > 127) {
		v = 127;
	}
	field = static_cast<uint8_t>(v);
}

inline constexpr int32_t kMachineVelDepth = 48;
inline constexpr int32_t kMachineRandMaxDepth = 56;

inline int32_t randomDepthFromAmt(uint8_t randAmt) {
	return (static_cast<int32_t>(randAmt) * kMachineRandMaxDepth) / 127;
}

// Amount = chance (0–127) to pick a new Algo/Role/Mode this hit.
inline void applyRandomDiscrete(uint8_t& field, uint8_t count, int32_t randSrc, uint8_t amt) {
	if (amt == 0 || count < 2) {
		return;
	}
	uint32_t u = static_cast<uint32_t>(randSrc);
	if (static_cast<uint8_t>((u >> 24) & 0x7F) >= amt) {
		return;
	}
	field = static_cast<uint8_t>((u >> 1) % count);
}

inline void applyVelocityDiscrete(uint8_t& field, uint8_t count, int32_t velSrc) {
	if (count < 2) {
		return;
	}
	int32_t span = count - 1;
	int32_t delta = static_cast<int32_t>((static_cast<int64_t>(velSrc) * span) / 2147483647);
	int32_t v = static_cast<int32_t>(field) + delta;
	if (v < 0) {
		v = 0;
	}
	else if (v >= static_cast<int32_t>(count)) {
		v = count - 1;
	}
	field = static_cast<uint8_t>(v);
}

// --- continuous dial field lookup (dest 0 = Off handled by callers) ---

inline uint8_t* waveToneDestField(WaveTonePatch& p, uint8_t dest) {
	switch (dest) {
	case 1:
		return &p.pitch;
	case 2:
		return &p.osc1Wave;
	case 3:
		return &p.osc1PhaseDist;
	case 4:
		return &p.osc1Level;
	case 5:
		return &p.osc2Wave;
	case 6:
		return &p.osc2PhaseDist;
	case 7:
		return &p.osc2Level;
	case 9:
		return &p.oscDrift;
	case 10:
		return &p.noiseLevel;
	case 12:
		return &p.noiseCharacter;
	default:
		return nullptr;
	}
}

inline void applyVelocityToWaveTone(WaveTonePatch& p, int32_t velSrc) {
	if (p.velDest == 8) {
		applyVelocityDiscrete(p.oscMod, 4, velSrc);
		return;
	}
	if (p.velDest == 11) {
		applyVelocityDiscrete(p.noiseType, 3, velSrc);
		return;
	}
	if (uint8_t* f = waveToneDestField(p, p.velDest)) {
		applySrcToU8(*f, velSrc, kMachineVelDepth);
	}
}
inline void applyRandomToWaveTone(WaveTonePatch& p, int32_t randSrc) {
	if (p.randDest == 8) {
		applyRandomDiscrete(p.oscMod, 4, randSrc, p.randAmt);
		return;
	}
	if (p.randDest == 11) {
		applyRandomDiscrete(p.noiseType, 3, randSrc, p.randAmt);
		return;
	}
	if (uint8_t* f = waveToneDestField(p, p.randDest)) {
		applySrcToU8(*f, randSrc, randomDepthFromAmt(p.randAmt));
	}
}

} // namespace deluge::dsp::machine
