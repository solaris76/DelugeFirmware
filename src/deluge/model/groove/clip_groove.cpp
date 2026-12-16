/*
 * Copyright (c) 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 */

#include "model/groove/clip_groove.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>

extern uint32_t jcong;

namespace {
// Same multiplicative congruential generator as getRandom255() / CONG.
inline uint8_t grooveRandom255() {
	jcong = 69069 * jcong + 1234567;
	return static_cast<uint8_t>(jcong >> 24);
}
} // namespace

namespace deluge::groove {

namespace {

// timing: 64 = on grid. velocity: 0 = no accent offset.
// clang-format off
constexpr Step kOff[kGrooveSteps] = {
    {64, 0}, {64, 0}, {64, 0}, {64, 0},
    {64, 0}, {64, 0}, {64, 0}, {64, 0},
    {64, 0}, {64, 0}, {64, 0}, {64, 0},
    {64, 0}, {64, 0}, {64, 0}, {64, 0},
};

constexpr Step kSwing8[kGrooveSteps] = {
    {64, 8},  {64, 0},  {96, -4}, {64, 0},
    {64, 10}, {64, 0},  {96, -4}, {64, 0},
    {64, 8},  {64, 0},  {96, -4}, {64, 0},
    {64, 10}, {64, 0},  {96, -4}, {64, 0},
};

constexpr Step kSwing16[kGrooveSteps] = {
    {64, 10}, {90, -6}, {64, 4},  {90, -8},
    {64, 12}, {90, -6}, {64, 4},  {90, -8},
    {64, 10}, {90, -6}, {64, 4},  {90, -8},
    {64, 12}, {90, -6}, {64, 4},  {90, -8},
};

constexpr Step kShuffle[kGrooveSteps] = {
    {64, 14}, {100, -10}, {64, 2},  {100, -12},
    {64, 16}, {100, -10}, {64, 2},  {100, -12},
    {64, 14}, {100, -10}, {64, 2},  {100, -12},
    {64, 16}, {100, -10}, {64, 2},  {100, -12},
};

constexpr Step kMpc16[kGrooveSteps] = {
    {64, 16}, {88, -8}, {64, 6},  {92, -10},
    {64, 14}, {88, -6}, {64, 4},  {94, -12},
    {64, 16}, {88, -8}, {64, 6},  {92, -10},
    {64, 18}, {90, -6}, {64, 4},  {96, -14},
};

constexpr Step kFunk[kGrooveSteps] = {
    {64, 18}, {70, -16}, {78, 4},  {86, -12},
    {64, 8},  {72, -14}, {90, 10}, {80, -10},
    {64, 16}, {70, -16}, {76, 2},  {88, -8},
    {64, 10}, {74, -12}, {94, 12}, {82, -10},
};

constexpr Step kHipHop[kGrooveSteps] = {
    {64, 14}, {94, -10}, {68, 2},  {98, -12},
    {64, 16}, {96, -8},  {70, 0},  {100, -14},
    {64, 12}, {94, -10}, {68, 4},  {98, -12},
    {64, 18}, {96, -6},  {72, -2}, {102, -16},
};

constexpr Step kDnb[kGrooveSteps] = {
    {64, 12}, {82, -8}, {64, 4},  {84, -10},
    {64, 18}, {80, -6}, {64, 2},  {86, -12},
    {64, 10}, {82, -8}, {64, 6},  {84, -10},
    {64, 20}, {80, -4}, {64, 0},  {88, -14},
};

constexpr Step kLatin[kGrooveSteps] = {
    {64, 16}, {76, -10}, {64, 8},  {80, -6},
    {70, 4},  {64, -12}, {78, 12}, {64, -8},
    {64, 14}, {76, -10}, {64, 6},  {82, -4},
    {72, 2},  {64, -14}, {80, 10}, {64, -8},
};
// clang-format on

Step const* templateSteps(Template t) {
	switch (t) {
	case Template::SWING_8:
		return kSwing8;
	case Template::SWING_16:
		return kSwing16;
	case Template::SHUFFLE:
		return kShuffle;
	case Template::MPC_16:
		return kMpc16;
	case Template::FUNK:
		return kFunk;
	case Template::HIP_HOP:
		return kHipHop;
	case Template::DNB:
		return kDnb;
	case Template::LATIN:
		return kLatin;
	case Template::OFF:
	case Template::NUM:
	default:
		return kOff;
	}
}

} // namespace

char const* templateName(Template t) {
	switch (t) {
	case Template::SWING_8:
		return "Swing 8";
	case Template::SWING_16:
		return "Swing 16";
	case Template::SHUFFLE:
		return "Shuffle";
	case Template::MPC_16:
		return "MPC 16";
	case Template::FUNK:
		return "Funk";
	case Template::HIP_HOP:
		return "Hip-Hop";
	case Template::DNB:
		return "DnB";
	case Template::LATIN:
		return "Latin";
	case Template::OFF:
	case Template::NUM:
	default:
		return "Off";
	}
}

char const* templateNameShort(Template t) {
	switch (t) {
	case Template::SWING_8:
		return "SW8";
	case Template::SWING_16:
		return "SW16";
	case Template::SHUFFLE:
		return "SHUF";
	case Template::MPC_16:
		return "MPC";
	case Template::FUNK:
		return "FUNK";
	case Template::HIP_HOP:
		return "HIP";
	case Template::DNB:
		return "DNB";
	case Template::LATIN:
		return "LATN";
	case Template::OFF:
	case Template::NUM:
	default:
		return "OFF";
	}
}

int32_t getSixteenthTicks(int32_t insideWorldTickMagnitude) {
	int32_t ticks = 3 << (SYNC_LEVEL_256TH - SYNC_LEVEL_16TH);
	if (insideWorldTickMagnitude > 0) {
		ticks <<= insideWorldTickMagnitude;
	}
	else if (insideWorldTickMagnitude < 0) {
		ticks >>= -insideWorldTickMagnitude;
		if (ticks < 1) {
			ticks = 1;
		}
	}
	return ticks;
}

Step getStep(Template t, int32_t notePos, int32_t sixteenthTicks) {
	if (sixteenthTicks < 1) {
		sixteenthTicks = 1;
	}
	int32_t stepIndex = (notePos / sixteenthTicks) % kGrooveSteps;
	if (stepIndex < 0) {
		stepIndex += kGrooveSteps;
	}
	return templateSteps(t)[stepIndex];
}

int32_t calculateDelayTicks(Settings const& settings, int32_t notePos, int32_t sixteenthTicks) {
	if (settings.template_ == Template::OFF || settings.amount == 0) {
		return 0;
	}

	Step step = getStep(settings.template_, notePos, sixteenthTicks);

	int32_t lateAmount = std::max(int32_t{0}, static_cast<int32_t>(step.timing) - 64);
	int32_t delay = (lateAmount * settings.amount * sixteenthTicks) / (64 * kGrooveAmountMax);

	if (settings.random > 0) {
		int32_t maxJitter = (settings.random * sixteenthTicks) / (kGrooveAmountMax * 4);
		if (maxJitter > 0) {
			int32_t jitter = static_cast<int32_t>(grooveRandom255() % (maxJitter * 2 + 1)) - maxJitter;
			delay += jitter;
		}
	}

	return std::max(int32_t{0}, delay);
}

uint8_t applyVelocity(Settings const& settings, int32_t notePos, int32_t sixteenthTicks, uint8_t baseVelocity) {
	if (settings.template_ == Template::OFF || settings.velVariation == 0) {
		return std::clamp(baseVelocity, uint8_t{1}, uint8_t{127});
	}

	Step step = getStep(settings.template_, notePos, sixteenthTicks);
	int32_t offset = (static_cast<int32_t>(step.velocity) * settings.velVariation) / kGrooveAmountMax;
	int32_t velocity = static_cast<int32_t>(baseVelocity) + offset;
	return static_cast<uint8_t>(std::clamp(velocity, int32_t{1}, int32_t{127}));
}

} // namespace deluge::groove
