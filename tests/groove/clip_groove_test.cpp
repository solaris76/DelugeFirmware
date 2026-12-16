// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/clip/sequencer/groove/clip_groove.h"

#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

using namespace deluge::model::clip::sequencer::groove;
constexpr int step = 24;
constexpr int loop = kSteps * step;
constexpr auto empty = [](int) { return false; };

static void check(bool condition, char const* message) {
	if (!condition) {
		std::cerr << message << '\n';
		std::exit(1);
	}
}

int main() {
	const Hit recorded{75, 80}; // Already 3 ticks late on step 3.
	check(applyToHit(kBrokenPocket, {}, recorded, step, loop, 20, 20) == recorded, "off is identity");
	check(applyToHit(kBrokenPocket, {100, 0, 0}, recorded, step, loop, 20, 20) == Hit{72, 80},
	      "pocket adds timing to the authored hit; no quantizing first");
	check(applyToHit(kBrokenPocket, {0, 50, 0}, recorded, step, loop, 20, 20) == Hit{75, 75},
	      "velocity can be edited independently");
	check(applyToHit(kBrokenPocket, {255, 255, 0}, recorded, step, loop, 20, 20) == Hit{72, 70},
	      "amounts clamp");
	check(applyToHit(kBrokenPocket, {0, 100, 0}, {75, 4}, step, loop, 20, 20).velocity == 1,
	      "a quiet live hit must not turn into velocity-zero note-off");
	check(applyToHit(kBrokenPocket, {0, 100, 0}, {96, 126}, step, loop, 20, 20).velocity == 127,
	      "accent is clamped at MIDI maximum");
	auto effective = resolve({75, 45, 0}, RowOverride{uint8_t{0}, std::nullopt, uint8_t{35}});
	check(effective.timing == 0 && effective.velocity == 45 && effective.ghosts == 35,
	      "row inherits each control separately; explicit zero is a bypass");

	check(!ghostAtStep(kBrokenPocket, {}, 3, step, loop, empty), "ghosts are off by default");
	check(ghostAtStep(kBrokenPocket, {100, 0, 50}, 3, step, loop, empty) == Hit{69, 13},
	      "ghost velocity and timing are deterministic");
	check(!ghostAtStep(kBrokenPocket, {100, 0, 50}, 3, step, loop, [](int tick) { return tick == 69; }),
	      "effective primary hits win");
	check(!ghostAtStep(kBrokenPocket, {100, 0, 50}, 3, step, loop, [](int tick) { return tick == 72; }),
	      "ghost won't fill over an authored slot");
	check(!ghostAtStep(kBrokenPocket, {100, 0, 100}, 3, step, 60, empty),
	      "a short row doesn't play slots outside its loop");
	check(ghostAtStep(kBrokenPocket, {100, 0, 100}, 35, step, 2 * loop, empty) == Hit{loop + 69, 25},
	      "two-bar template repeats consistently in longer rows");
	check(!ghostAtStep(kBrokenPocket, {100, 0, 100}, 3, 0, loop, empty), "invalid step is inert");

	Pattern boundary{};
	boundary[0] = {-49, 0, 0};
	check(applyToHit(boundary, {100, 0, 0}, {0, 80}, step, loop, 30, 30).tick == loop - 12,
	      "early hits wrap across the row boundary");
	check(applyToHit(boundary, {100, 0, 0}, {0, 80}, step, loop, 1, 30).tick == 0,
	      "an adjacent hit at the loop boundary is retained");

	// Exercise all short gap pairs and both offset signs. Check the order in
	// unwrapped coordinates so the same property also holds across tick zero.
	for (int a = 1; a <= 24; ++a) {
		for (int b = 1; b <= 24; ++b) {
			for (int direction : {-49, 49}) {
				Pattern p{};
				p.fill({static_cast<int8_t>(direction), 0, 0});
				for (int otherDirection : {-49, 49}) {
					Pattern q{};
					q.fill({static_cast<int8_t>(otherDirection), 0, 0});
					auto first = applyToHit(p, {100, 0, 0}, {100, 80}, step, loop, a, b);
					auto second = applyToHit(q, {100, 0, 0}, {100 + b, 80}, step, loop, b, a);
					check(first.tick < second.tick, "dense hits must never collide or change order");
				}
			}
		}
	}
	// Check the playback searches against linear ground truth, including both seam
	// directions, short independent row lengths, sparse templates and dense rows.
	std::mt19937 rng(0xD31163u);
	for (int trial = 0; trial < 15000; ++trial) {
		auto random = [&](int n) { return static_cast<int>(rng() % n); };
		int32_t length = 2 + random(4000);
		int32_t stepTicks = 1 + random(48);
		int32_t from = random(length);
		Pattern sparse{};
		sparse[random(kSteps)] = {static_cast<int8_t>(random(99) - 49), 0, 24};
		auto const& pattern = trial % 4 == 0 ? sparse : templateFor(static_cast<TemplateId>(trial % 3));
		Amounts settings{static_cast<uint8_t>(random(101)), 76, 50};
		std::vector<int32_t> authored;
		for (int i = random(10); i < length; i += 1 + random(40)) {
			authored.push_back(i);
		}
		int32_t count = static_cast<int32_t>(authored.size());
		auto hitAt = [&](int32_t i) {
			auto prev = (i == 0 ? authored.back() - length : authored[i - 1]);
			auto next = (i + 1 == count ? authored.front() + length : authored[i + 1]);
			return applyUnwrapped(pattern, settings, {authored[i], 85}, stepTicks, length, authored[i] - prev,
			                      next - authored[i]);
		};
		std::optional<IndexedHit> reference;
		for (int32_t i = 0; i < count; ++i) {
			auto hit = hitAt(i);
			auto tick = wrapTick(hit.tick, length);
			if (tick >= from && (!reference || tick < reference->hit.tick)) {
				reference = IndexedHit{i, {tick, hit.velocity}};
			}
		}
		auto found = nextAuthored(count, length, from, hitAt);
		check(found.has_value() == reference.has_value(), "authored search disagrees with linear existence");
		if (found) {
			check(found->index == reference->index && found->hit == reference->hit,
			      "authored search picked a different onset");
		}
		std::optional<Hit> expectedGhost;
		for (int32_t i = 0; i <= (length - 1) / stepTicks; ++i) {
			auto hit = ghostAtStep(pattern, settings, i, stepTicks, length, empty);
			if (hit && hit->tick >= from && (!expectedGhost || hit->tick < expectedGhost->tick)) {
				expectedGhost = *hit;
			}
		}
		auto foundGhost = nextGhost(pattern, settings, stepTicks, length, from);
		check(foundGhost.has_value() == expectedGhost.has_value(), "ghost search disagrees with linear existence");
		if (foundGhost) {
			check(foundGhost->hit == *expectedGhost, "ghost search picked a different onset");
		}
	}
	std::cout << "Clip groove tests passed\n";
}
