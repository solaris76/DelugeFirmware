#include "CppUTest/TestHarness.h"
#include "model/groove/clip_groove.h"

using deluge::groove::Settings;
using deluge::groove::Template;
using deluge::groove::applyVelocity;
using deluge::groove::calculateDelayTicks;
using deluge::groove::getStep;
using deluge::groove::kGrooveSteps;

TEST_GROUP(ClipGroove){};

TEST(ClipGroove, OffTemplateProducesNoDelayOrVelocityChange) {
	Settings settings{};
	settings.template_ = Template::OFF;
	settings.amount = 50;
	settings.velVariation = 50;

	LONGS_EQUAL(0, calculateDelayTicks(settings, 0, 48));
	LONGS_EQUAL(100, applyVelocity(settings, 0, 48, 100));
}

TEST(ClipGroove, ZeroAmountProducesNoDelay) {
	Settings settings{};
	settings.template_ = Template::SWING_16;
	settings.amount = 0;

	// Odd 16ths are late in SWING_16
	LONGS_EQUAL(0, calculateDelayTicks(settings, 48, 48));
}

TEST(ClipGroove, Swing16DelaysOddSteps) {
	Settings settings{};
	settings.template_ = Template::SWING_16;
	settings.amount = 50; // full
	settings.random = 0;

	int32_t sixteenth = 48;
	// step 0 on grid
	LONGS_EQUAL(0, calculateDelayTicks(settings, 0, sixteenth));
	// step 1 late (timing 90 => lateAmount 26)
	// delay = 26 * 50 * 48 / (64 * 50) = 26 * 48 / 64 = 19
	LONGS_EQUAL(19, calculateDelayTicks(settings, sixteenth, sixteenth));
}

TEST(ClipGroove, VelocityAccentScalesWithVelVariation) {
	Settings settings{};
	settings.template_ = Template::SWING_16;
	settings.velVariation = 50; // full — step 0 velocity accent is +10

	LONGS_EQUAL(110, applyVelocity(settings, 0, 48, 100));

	settings.velVariation = 25; // half
	LONGS_EQUAL(105, applyVelocity(settings, 0, 48, 100));
}

TEST(ClipGroove, VelocityClampedToMidiRange) {
	Settings settings{};
	settings.template_ = Template::MPC_16;
	settings.velVariation = 50;

	LONGS_EQUAL(1, applyVelocity(settings, 48, 48, 1));   // ghost note shouldn't go below 1
	LONGS_EQUAL(127, applyVelocity(settings, 0, 48, 127)); // accent shouldn't exceed 127
}

TEST(ClipGroove, StepIndexWrapsAcrossBars) {
	auto step0 = getStep(Template::FUNK, 0, 48);
	auto step0NextBar = getStep(Template::FUNK, 48 * kGrooveSteps, 48);
	LONGS_EQUAL(step0.timing, step0NextBar.timing);
	LONGS_EQUAL(step0.velocity, step0NextBar.velocity);
}
