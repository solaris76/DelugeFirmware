// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace deluge::model::clip::sequencer::groove {

constexpr int32_t kSteps = 32; // Two bars of sixteenths.
constexpr int32_t kFullAmount = 100;

// nullopt inherits the individual kit value. An explicit zero turns it off on this row.
struct Amounts {
	uint8_t timing = 0;
	uint8_t velocity = 0;
	uint8_t ghosts = 0;
};

struct RowOverride {
	std::optional<uint8_t> timing;
	std::optional<uint8_t> velocity;
	std::optional<uint8_t> ghosts;
};

constexpr Amounts resolve(Amounts kit, RowOverride row) {
	return {row.timing.value_or(kit.timing), row.velocity.value_or(kit.velocity), row.ghosts.value_or(kit.ghosts)};
}

struct Step {
	int8_t timingPercent = 0; // Signed relative to one sixteenth, not the current zoom.
	int8_t velocityDelta = 0; // Retains the relative dynamics of recorded hits.
	uint8_t ghostVelocity = 0;
};

using Pattern = std::array<Step, kSteps>;

enum class TemplateId : uint8_t { BrokenPocket, LatePocket, Shuffle };
constexpr int32_t kTemplateCount = 3;

constexpr std::optional<TemplateId> parseTemplate(int32_t id) {
	if (id < 0 || id >= kTemplateCount) {
		return std::nullopt;
	}
	return static_cast<TemplateId>(id);
}

inline constexpr Pattern kBrokenPocket = [] {
	Pattern p{};
	p[1] = {-8, -5, 0};
	p[3] = {-12, -10, 25};
	p[4] = {8, 5, 0};
	p[7] = {10, -9, 0};
	p[9] = {-8, -5, 0};
	p[11] = {-6, -6, 0};
	p[12] = {8, 5, 0};
	p[15] = {12, -12, 0};
	p[17] = {-8, -5, 0};
	p[19] = {-12, -10, 21};
	p[20] = {8, 5, 0};
	p[23] = {10, -9, 0};
	p[25] = {-8, -5, 0};
	p[27] = {-10, -8, 28};
	p[28] = {8, 5, 0};
	p[31] = {6, -11, 0};
	return p;
}();

inline constexpr Pattern kLatePocket = [] {
	Pattern p{};
	for (int i = 0; i < kSteps; ++i) {
		if (i % 4 == 2) {
			p[i] = {8, -7, 0};
		}
		if (i % 4 == 3) {
			p[i] = {13, -11, 0};
		}
		if (i % 8 == 4) {
			p[i] = {15, 6, 0};
		}
	}
	p[3].ghostVelocity = 18;
	p[19].ghostVelocity = 22;
	p[27].ghostVelocity = 16;
	return p;
}();

inline constexpr Pattern kShuffle = [] {
	Pattern p{};
	for (int i = 1; i < kSteps; i += 2) {
		p[i] = {29, -12, 0};
	}
	p[3].ghostVelocity = 20;
	p[11].ghostVelocity = 17;
	p[19].ghostVelocity = 20;
	p[27].ghostVelocity = 24;
	return p;
}();

constexpr Pattern const& templateFor(TemplateId id) {
	switch (id) {
	case TemplateId::LatePocket:
		return kLatePocket;
	case TemplateId::Shuffle:
		return kShuffle;
	default:
		return kBrokenPocket;
	}
}

struct Hit {
	int32_t tick;
	uint8_t velocity;

	constexpr bool operator==(Hit const&) const = default;
};

constexpr int32_t amount(uint8_t value) {
	return std::min<int32_t>(value, kFullAmount);
}

constexpr int32_t roundedRatio(int64_t value, int32_t denominator) {
	return static_cast<int32_t>((value + (value < 0 ? -denominator / 2 : denominator / 2)) / denominator);
}

constexpr int32_t wrapTick(int64_t tick, int32_t loopTicks) {
	auto wrapped = static_cast<int32_t>(tick % loopTicks);
	return wrapped < 0 ? wrapped + loopTicks : wrapped;
}

constexpr int64_t nearestStep(int32_t tick, int32_t stepTicks) {
	// Exact midpoints belong to the earlier step.
	return (static_cast<int64_t>(tick) + (stepTicks - 1) / 2) / stepTicks;
}

constexpr int32_t timingOffset(Step step, uint8_t strength, int32_t stepTicks) {
	// Keep the requested percentage under half a sixteenth before tick rounding.
	auto percent = std::clamp<int32_t>(step.timingPercent, -49, 49);
	return roundedRatio(static_cast<int64_t>(percent) * amount(strength) * stepTicks, 10000);
}

// Both gaps are positive circular distances to adjacent authored hits. For a one-note
// row both are the loop length. Give neighbours disjoint ranges so neither can be
// reordered or lost, even if two hand-placed hits occupy adjacent sequencer ticks.
struct UnwrappedHit {
	int64_t tick;
	uint8_t velocity;
};

constexpr UnwrappedHit applyUnwrapped(Pattern const& pattern, Amounts settings, Hit authored, int32_t stepTicks,
                                      int32_t loopTicks, int32_t previousGap, int32_t nextGap) {
	if (stepTicks <= 0 || loopTicks <= 0 || authored.tick < 0 || authored.tick >= loopTicks) {
		return {authored.tick, authored.velocity};
	}
	auto step = pattern[nearestStep(authored.tick, stepTicks) % kSteps];
	auto move = timingOffset(step, settings.timing, stepTicks);
	auto left = std::max<int32_t>(0, previousGap) / 2;
	auto right = (std::max<int32_t>(1, nextGap) - 1) / 2;
	if (move < -left || move > right) {
		move = 0;
	}
	auto velocity = authored.velocity;
	if (settings.velocity != 0 && velocity != 0) {
		auto delta = roundedRatio(static_cast<int32_t>(step.velocityDelta) * amount(settings.velocity), 100);
		velocity = static_cast<uint8_t>(std::clamp<int32_t>(velocity + delta, 1, 127));
	}
	return {static_cast<int64_t>(authored.tick) + move, velocity};
}

constexpr Hit applyToHit(Pattern const& pattern, Amounts settings, Hit authored, int32_t stepTicks,
                         int32_t loopTicks, int32_t previousGap, int32_t nextGap) {
	if (loopTicks <= 0) {
		return authored;
	}
	auto hit = applyUnwrapped(pattern, settings, authored, stepTicks, loopTicks, previousGap, nextGap);
	return {wrapTick(hit.tick, loopTicks), hit.velocity};
}

struct IndexedHit {
	int32_t index;
	Hit hit;
};

// Lower-bound search over effective onsets without copying, allocating or sorting the note
// row. The midpoint guard assigns disjoint windows to adjacent hits. Only the first or the
// last onset can cross the loop seam, so the sorted view is at most one position rotated.
template <typename HitAt>
constexpr std::optional<IndexedHit> nextAuthored(int32_t count, int32_t loopTicks, int32_t fromTick, HitAt&& hitAt) {
	if (count <= 0 || loopTicks <= 0 || fromTick >= loopTicks) {
		return std::nullopt;
	}
	int32_t rotation = 0;
	if (hitAt(0).tick < 0) {
		rotation = 1;
	}
	else if (hitAt(count - 1).tick >= loopTicks) {
		rotation = count - 1;
	}
	int32_t low = 0;
	int32_t high = count;
	while (low < high) {
		auto mid = low + (high - low) / 2;
		auto index = (mid + rotation) % count;
		if (wrapTick(hitAt(index).tick, loopTicks) < fromTick) {
			low = mid + 1;
		}
		else {
			high = mid;
		}
	}
	if (low == count) {
		return std::nullopt;
	}
	auto index = (low + rotation) % count;
	auto hit = hitAt(index);
	return IndexedHit{index, {wrapTick(hit.tick, loopTicks), hit.velocity}};
}

// The caller supplies a pure lookup covering authored notes and effective onsets
// on the row. Earlier accepted ghosts must also win if a template slot wraps.
// absoluteStep is the sixteenth index from the row's playback origin, not the grid view.
template <typename Occupied>
constexpr std::optional<Hit> ghostAtStep(Pattern const& pattern, Amounts settings, int32_t absoluteStep,
                                        int32_t stepTicks, int32_t loopTicks, Occupied&& occupied) {
	if (settings.ghosts == 0 || absoluteStep < 0 || stepTicks <= 0 || loopTicks <= 0) {
		return std::nullopt;
	}
	auto nominal = static_cast<int64_t>(absoluteStep) * stepTicks;
	if (nominal >= loopTicks) {
		return std::nullopt;
	}
	auto step = pattern[absoluteStep % kSteps];
	if (step.ghostVelocity == 0) {
		return std::nullopt;
	}
	auto tick = wrapTick(nominal + timingOffset(step, settings.timing, stepTicks), loopTicks);
	if (occupied(static_cast<int32_t>(nominal)) || (tick != nominal && occupied(tick))) {
		return std::nullopt;
	}
	auto velocity = roundedRatio(std::min<int32_t>(step.ghostVelocity, 127) * amount(settings.ghosts), 100);
	return Hit{tick, static_cast<uint8_t>(std::clamp<int32_t>(velocity, 1, 127))};
}

struct GhostCandidate {
	Hit hit;
	int32_t nominalTick;
};

// Inspect no more than one template cycle plus the loop edges, regardless of loop length.
// Occupancy is checked at dispatch so a busy row never requires an unbounded search.
constexpr std::optional<GhostCandidate> nextGhost(Pattern const& pattern, Amounts settings, int32_t stepTicks,
                                                 int32_t loopTicks, int32_t fromTick) {
	if (settings.ghosts == 0 || stepTicks <= 0 || loopTicks <= 0 || fromTick < 0 || fromTick >= loopTicks) {
		return std::nullopt;
	}
	auto last = (loopTicks - 1) / stepTicks;
	std::optional<GhostCandidate> best;
	auto consider = [&](int32_t slot) {
		auto hit = ghostAtStep(pattern, settings, slot, stepTicks, loopTicks, [](int32_t) { return false; });
		if (hit && hit->tick >= fromTick && (!best || hit->tick < best->hit.tick)) {
			best = GhostCandidate{*hit, slot * stepTicks};
		}
	};
	consider(0);
	consider(last);
	auto first = std::max<int32_t>(0, fromTick / stepTicks - 1);
	auto count = std::min(last - first + 1, kSteps + 2);
	for (int32_t i = 0; i < count; ++i) {
		auto slot = first + i;
		consider(slot);
		// All subsequent effective onsets (except loop edges, already checked) are later.
		if (best && static_cast<int64_t>(slot) * stepTicks > static_cast<int64_t>(best->hit.tick) + stepTicks) {
			break;
		}
	}
	return best;
}

} // namespace deluge::model::clip::sequencer::groove
