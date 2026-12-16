// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace deluge::model::clip::sequencer::groove {

constexpr int32_t kMaxSteps = 32; // Two bars of 4/4 sixteenths; odd meters use fewer.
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
	int8_t timingPercent = 0;      // Signed relative to one sixteenth, not the current zoom.
	uint8_t velocityPercent = 100; // Scales the played velocity; 100 leaves it as written.
	uint8_t ghostPercent = 0;      // Ghost level as % of the row's average velocity; 0 = no ghost.
};

// One drum's feel over a cycle of `length` sixteenths, repeating from the row's start.
struct Pattern {
	std::array<Step, kMaxSteps> steps{};
	uint8_t length = kMaxSteps;

	constexpr Step& operator[](int32_t index) { return steps[index]; }
	constexpr Step const& operator[](int32_t index) const { return steps[index]; }
	constexpr int32_t cycle() const { return std::clamp<int32_t>(length, 1, kMaxSteps); }
	constexpr Step const& at(int64_t absoluteStep) const { return steps[absoluteStep % cycle()]; }
	constexpr void fill(Step step) { steps.fill(step); }
};

// Which part of a groove a kit row follows. Auto picks from the row's MIDI note or name.
enum class Lane : uint8_t { Auto, Kick, Snare, Hat, Ride, Tom, Other, All };
constexpr int32_t kLaneOptionCount = 8;
constexpr int32_t kPatternLaneCount = kLaneOptionCount - 1; // Every lane but Auto.

// A whole groove: one pattern per lane. All is always present and is the blend of the others.
struct Template {
	std::array<Pattern, kPatternLaneCount> lanes{};
	uint8_t present = 0; // Bit per lane, 1 << (lane - 1).

	static constexpr int32_t slot(Lane lane) { return static_cast<int32_t>(lane) - 1; }
	constexpr bool has(Lane lane) const { return lane != Lane::Auto && ((present >> slot(lane)) & 1); }
	constexpr Pattern& set(Lane lane) {
		present |= 1 << slot(lane);
		return lanes[slot(lane)];
	}

	// A groove without the row's lane falls back to the nearest match, then to the blend.
	constexpr Pattern const& lane(Lane wanted) const {
		if (has(wanted)) {
			return lanes[slot(wanted)];
		}
		if (wanted == Lane::Ride && has(Lane::Hat)) {
			return lanes[slot(Lane::Hat)];
		}
		if (wanted == Lane::Hat && has(Lane::Ride)) {
			return lanes[slot(Lane::Ride)];
		}
		return lanes[slot(Lane::All)];
	}
};

constexpr Template builtIn(Pattern const& pattern) {
	Template result{};
	result.set(Lane::All) = pattern;
	return result;
}

enum class TemplateId : uint16_t { BrokenPocket, LatePocket, Shuffle };
constexpr int32_t kBuiltInCount = 3;

// Built-in ids in song files; grooves from the card are saved by file name instead.
constexpr std::optional<TemplateId> parseTemplate(int32_t id) {
	if (id < 0 || id >= kBuiltInCount) {
		return std::nullopt;
	}
	return static_cast<TemplateId>(id);
}

constexpr bool isBuiltIn(TemplateId id) {
	return static_cast<int32_t>(id) < kBuiltInCount;
}

inline constexpr Pattern kBrokenPocket = [] {
	Pattern p{};
	p[1] = {-8, 90, 0};
	p[3] = {-12, 80, 40};
	p[4] = {8, 110, 0};
	p[7] = {10, 82, 0};
	p[9] = {-8, 90, 0};
	p[11] = {-6, 88, 0};
	p[12] = {8, 110, 0};
	p[15] = {12, 76, 0};
	p[17] = {-8, 90, 0};
	p[19] = {-12, 80, 34};
	p[20] = {8, 110, 0};
	p[23] = {10, 82, 0};
	p[25] = {-8, 90, 0};
	p[27] = {-10, 84, 45};
	p[28] = {8, 110, 0};
	p[31] = {6, 78, 0};
	return p;
}();

inline constexpr Pattern kLatePocket = [] {
	Pattern p{};
	for (int i = 0; i < kMaxSteps; ++i) {
		if (i % 4 == 2) {
			p[i] = {8, 86, 0};
		}
		if (i % 4 == 3) {
			p[i] = {13, 78, 0};
		}
		if (i % 8 == 4) {
			p[i] = {15, 112, 0};
		}
	}
	p[3].ghostPercent = 29;
	p[19].ghostPercent = 35;
	p[27].ghostPercent = 26;
	return p;
}();

inline constexpr Pattern kShuffle = [] {
	Pattern p{};
	for (int i = 1; i < kMaxSteps; i += 2) {
		p[i] = {29, 76, 0};
	}
	p[3].ghostPercent = 32;
	p[11].ghostPercent = 27;
	p[19].ghostPercent = 32;
	p[27].ghostPercent = 38;
	return p;
}();

inline constexpr std::array<Template, kBuiltInCount> kBuiltIns{builtIn(kBrokenPocket), builtIn(kLatePocket),
                                                               builtIn(kShuffle)};

constexpr Template const& builtInTemplate(TemplateId id) {
	return kBuiltIns[isBuiltIn(id) ? static_cast<int32_t>(id) : 0];
}

// The single pattern of a built-in template.
constexpr Pattern const& templateFor(TemplateId id) {
	return builtInTemplate(id).lane(Lane::All);
}

// ---- Matching kit rows to lanes ----------------------------------------------------------

// General MIDI percussion, which is also how external drum modules are usually mapped.
constexpr Lane laneForMidiNote(int32_t note) {
	switch (note) {
	case 35:
	case 36:
		return Lane::Kick;
	case 37:
	case 38:
	case 39:
	case 40:
		return Lane::Snare;
	case 42:
	case 44:
	case 46:
		return Lane::Hat;
	case 51:
	case 53:
	case 59:
		return Lane::Ride;
	case 41:
	case 43:
	case 45:
	case 47:
	case 48:
	case 50:
		return Lane::Tom;
	default:
		return Lane::Other;
	}
}

namespace detail {
constexpr char upper(char c) {
	return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

constexpr bool isAlpha(char c) {
	c = upper(c);
	return c >= 'A' && c <= 'Z';
}

constexpr bool equalsUpper(std::string_view text, size_t at, std::string_view word) {
	for (size_t j = 0; j < word.size(); ++j) {
		if (upper(text[at + j]) != word[j]) {
			return false;
		}
	}
	return true;
}

constexpr bool contains(std::string_view text, std::string_view word) {
	for (size_t i = 0; i + word.size() <= text.size(); ++i) {
		if (equalsUpper(text, i, word)) {
			return true;
		}
	}
	return false;
}

// True if a run of letters in text is exactly the abbreviation, e.g. "BD" in "808 BD 02".
constexpr bool hasToken(std::string_view text, std::string_view token) {
	size_t i = 0;
	while (i < text.size()) {
		while (i < text.size() && !isAlpha(text[i])) {
			++i;
		}
		size_t start = i;
		while (i < text.size() && isAlpha(text[i])) {
			++i;
		}
		if (i - start == token.size() && equalsUpper(text, start, token)) {
			return true;
		}
	}
	return false;
}
} // namespace detail

// Guess a lane from a sample or row name. nullopt when nothing in the name says what it is.
constexpr std::optional<Lane> laneForName(std::string_view name) {
	using detail::contains;
	using detail::hasToken;
	// Percussion and crashes first, so "COWBELL" isn't a ride bell and "CRASH CYM" isn't a ride.
	if (contains(name, "COWB") || contains(name, "CRASH") || contains(name, "CHINA") || contains(name, "SPLASH")
	    || contains(name, "SHAK") || contains(name, "TAMB") || contains(name, "PERC")) {
		return Lane::Other;
	}
	if (contains(name, "KICK") || contains(name, "KIK") || contains(name, "BASS DRUM") || contains(name, "BASSDRUM")
	    || hasToken(name, "BD")) {
		return Lane::Kick;
	}
	if (contains(name, "SNARE") || contains(name, "SNR") || contains(name, "CLAP") || contains(name, "RIM")
	    || contains(name, "STICK") || hasToken(name, "SD") || hasToken(name, "SN") || hasToken(name, "CP")) {
		return Lane::Snare;
	}
	if (contains(name, "HAT") || hasToken(name, "HH") || hasToken(name, "CH") || hasToken(name, "OH")
	    || hasToken(name, "PH")) {
		return Lane::Hat;
	}
	if (contains(name, "RIDE") || contains(name, "BELL") || hasToken(name, "RD")) {
		return Lane::Ride;
	}
	if (contains(name, "TOM") || contains(name, "CONGA") || contains(name, "BONGO") || hasToken(name, "LT")
	    || hasToken(name, "MT") || hasToken(name, "HT") || hasToken(name, "FT")) {
		return Lane::Tom;
	}
	if (contains(name, "CYM")) {
		return Lane::Other;
	}
	return std::nullopt;
}

// Lane names in groove files, as written by scripts/groove/midi_to_groove.py.
constexpr std::optional<Lane> laneForFileName(std::string_view name) {
	constexpr std::array<std::pair<std::string_view, Lane>, 7> names{{
	    {"kick", Lane::Kick},
	    {"snare", Lane::Snare},
	    {"hat", Lane::Hat},
	    {"ride", Lane::Ride},
	    {"tom", Lane::Tom},
	    {"other", Lane::Other},
	    {"all", Lane::All},
	}};
	for (auto const& [text, lane] : names) {
		if (text == name) {
			return lane;
		}
	}
	return std::nullopt;
}

// ---- Playback -------------------------------------------------------------------------------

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

// Blend the step's velocity scale towards 100% as the strength goes down.
constexpr uint8_t scaleVelocity(Step step, uint8_t strength, uint8_t velocity) {
	if (strength == 0 || velocity == 0) {
		return velocity;
	}
	auto scale = 10000 + (static_cast<int32_t>(step.velocityPercent) - 100) * amount(strength);
	auto scaled = roundedRatio(static_cast<int64_t>(velocity) * scale, 10000);
	return static_cast<uint8_t>(std::clamp<int32_t>(scaled, 1, 127));
}

constexpr uint8_t ghostVelocity(Step step, uint8_t strength, int32_t referenceVelocity) {
	auto reference = static_cast<int64_t>(std::clamp<int32_t>(referenceVelocity, 1, 127));
	auto velocity = roundedRatio(reference * step.ghostPercent * amount(strength), 10000);
	return static_cast<uint8_t>(std::clamp<int32_t>(velocity, 1, 127));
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
	auto const& step = pattern.at(nearestStep(authored.tick, stepTicks));
	auto move = timingOffset(step, settings.timing, stepTicks);
	auto left = std::max<int32_t>(0, previousGap) / 2;
	auto right = (std::max<int32_t>(1, nextGap) - 1) / 2;
	if (move < -left || move > right) {
		move = 0;
	}
	return {static_cast<int64_t>(authored.tick) + move, scaleVelocity(step, settings.velocity, authored.velocity)};
}

constexpr Hit applyToHit(Pattern const& pattern, Amounts settings, Hit authored, int32_t stepTicks, int32_t loopTicks,
                         int32_t previousGap, int32_t nextGap) {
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
                                         int32_t stepTicks, int32_t loopTicks, int32_t referenceVelocity,
                                         Occupied&& occupied) {
	if (settings.ghosts == 0 || absoluteStep < 0 || stepTicks <= 0 || loopTicks <= 0) {
		return std::nullopt;
	}
	auto nominal = static_cast<int64_t>(absoluteStep) * stepTicks;
	if (nominal >= loopTicks) {
		return std::nullopt;
	}
	auto const& step = pattern.at(absoluteStep);
	if (step.ghostPercent == 0) {
		return std::nullopt;
	}
	auto tick = wrapTick(nominal + timingOffset(step, settings.timing, stepTicks), loopTicks);
	if (occupied(static_cast<int32_t>(nominal)) || (tick != nominal && occupied(tick))) {
		return std::nullopt;
	}
	return Hit{tick, ghostVelocity(step, settings.ghosts, referenceVelocity)};
}

struct GhostCandidate {
	Hit hit;
	int32_t nominalTick;
};

// Inspect no more than one template cycle plus the loop edges, regardless of loop length.
// Occupancy is checked at dispatch so a busy row never requires an unbounded search.
// The velocity assumes referenceVelocity; the caller recomputes it for the actual row.
constexpr std::optional<GhostCandidate> nextGhost(Pattern const& pattern, Amounts settings, int32_t stepTicks,
                                                  int32_t loopTicks, int32_t fromTick,
                                                  int32_t referenceVelocity = 100) {
	if (settings.ghosts == 0 || stepTicks <= 0 || loopTicks <= 0 || fromTick < 0 || fromTick >= loopTicks) {
		return std::nullopt;
	}
	auto last = (loopTicks - 1) / stepTicks;
	std::optional<GhostCandidate> best;
	auto consider = [&](int32_t slot) {
		auto hit = ghostAtStep(pattern, settings, slot, stepTicks, loopTicks, referenceVelocity,
		                       [](int32_t) { return false; });
		if (hit && hit->tick >= fromTick && (!best || hit->tick < best->hit.tick)) {
			best = GhostCandidate{*hit, slot * stepTicks};
		}
	};
	consider(0);
	consider(last);
	auto first = std::max<int32_t>(0, fromTick / stepTicks - 1);
	// Slots first..first+2 may all fall before fromTick, so cover a full template cycle past them.
	auto count = std::min<int32_t>(last - first + 1, pattern.cycle() + 3);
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
