/*
 * Copyright (c) 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * Clip Groove: per-clip groove templates that shape sequenced note timing and velocity.
 */

#pragma once

#include "model/sync.h"
#include <cstdint>

namespace deluge::groove {

constexpr int32_t kGrooveSteps = 16;
constexpr int32_t kGrooveAmountMax = 50;

/// Built-in groove templates. Timing values are 0..127 (64 = on grid, higher = later).
/// Velocity values are signed offsets -64..+63 applied relative to the note's written velocity.
enum class Template : uint8_t {
	OFF = 0,
	SWING_8,
	SWING_16,
	SHUFFLE,
	MPC_16,
	FUNK,
	HIP_HOP,
	DNB,
	LATIN,
	NUM,
};

struct Step {
	uint8_t timing;  // 0..127, 64 = on grid
	int8_t velocity; // -64..+63
};

struct Settings {
	Template template_ = Template::OFF;
	uint8_t amount = 0;       // 0..50 — how much of the template timing to apply
	uint8_t velVariation = 0; // 0..50 — how much of the template velocity accents to apply
	uint8_t random = 0;       // 0..50 — extra random timing jitter
};

char const* templateName(Template t);
char const* templateNameShort(Template t);

/// Look up the template step for a note position within the clip.
Step getStep(Template t, int32_t notePos, int32_t sixteenthTicks);

/// Ticks in one 16th note at the given song resolution magnitude.
int32_t getSixteenthTicks(int32_t insideWorldTickMagnitude = 0);

/// Delay in ticks to apply for a note at notePos. 0 means play on the grid.
int32_t calculateDelayTicks(Settings const& settings, int32_t notePos, int32_t sixteenthTicks);

/// Apply template velocity accent. Returns velocity clamped to 1..127.
uint8_t applyVelocity(Settings const& settings, int32_t notePos, int32_t sixteenthTicks, uint8_t baseVelocity);

} // namespace deluge::groove
