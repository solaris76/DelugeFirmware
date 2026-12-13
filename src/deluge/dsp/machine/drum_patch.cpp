#include "dsp/machine/drum_patch.h"
#include <algorithm>
#include <cstring>

namespace deluge::dsp::machine {

namespace {
enum PresetIndex : int8_t {
	KICK_ANALOG,
	KICK_HEAD,
	TOM,
	SNARE,
	TABLA,
	CONGA,
	FM_PERC,
	STRUCK_STRING,
	MARIMBA,
	VIBES,
	BELL,
	CYMBAL,
	GONG,
	COWBELL,
	HAT,
	NUM_PRESETS,
};

constexpr int8_t m(DrumModel model) {
	return static_cast<int8_t>(model);
}
} // namespace

// Strike's preset pitches are MIDI notes; here they are relative to middle C, a kit row's default note.
const DrumPreset kDrumPresets[] = {
    {"Kick Analog",
     "KikA",
     {.model = m(DrumModel::Analog),
      .pitch = -27,
      .decay = 45,
      .spectra = 0,
      .freq = 35,
      .bend = 55,
      .bendTime = 25,
      .clickLevel = 50,
      .clickType = 4,
      .preset = KICK_ANALOG}},
    {"Kick Head",
     "KikH",
     {.model = m(DrumModel::Drumhead),
      .pitch = -29,
      .decay = 50,
      .spectra = 30,
      .freq = 35,
      .bend = 35,
      .bendTime = 30,
      .clickLevel = 40,
      .clickType = 7,
      .preset = KICK_HEAD}},
    {"Tom",
     "Tom",
     {.model = m(DrumModel::Drumhead),
      .pitch = -15,
      .decay = 55,
      .spectra = 45,
      .freq = 55,
      .bend = 15,
      .bendTime = 35,
      .preset = TOM}},
    {"Snare",
     "Snar",
     {.model = m(DrumModel::Drumhead),
      .pitch = -8,
      .decay = 35,
      .spectra = 60,
      .freq = 70,
      .noiseLevel = 80,
      .noiseFreq = 75,
      .noiseDecay = 35,
      .noiseRes = 20,
      .noiseType = 3,
      .clickLevel = 50,
      .clickType = 1,
      .preset = SNARE}},
    {"Tabla",
     "Tabl",
     {.model = m(DrumModel::TunedHead),
      .pitch = -3,
      .decay = 60,
      .spectra = 85,
      .freq = 60,
      .bend = -10,
      .preset = TABLA}},
    {"Conga",
     "Cnga",
     {.model = m(DrumModel::TBridge), .pitch = -10, .decay = 45, .spectra = 30, .freq = 50, .preset = CONGA}},
    {"FM Perc",
     "FM",
     {.model = m(DrumModel::FM), .pitch = -20, .decay = 50, .spectra = 42, .freq = 60, .bend = 20, .preset = FM_PERC}},
    {"Struck String",
     "Strg",
     {.model = m(DrumModel::Harmonic), .pitch = -5, .decay = 60, .spectra = 62, .freq = 60, .preset = STRUCK_STRING}},
    {"Marimba",
     "Mrmb",
     {.model = m(DrumModel::Bars), .pitch = 0, .decay = 55, .spectra = 0, .freq = 45, .preset = MARIMBA}},
    {"Vibes",
     "Vibe",
     {.model = m(DrumModel::Bars), .pitch = 4, .decay = 75, .spectra = 50, .freq = 50, .preset = VIBES}},
    {"Bell",
     "Bell",
     {.model = m(DrumModel::Bars), .pitch = 12, .decay = 80, .spectra = 100, .freq = 70, .preset = BELL}},
    {"Cymbal",
     "Cymb",
     {.model = m(DrumModel::Metal),
      .pitch = 10,
      .decay = 70,
      .spectra = 90,
      .freq = 80,
      .noiseLevel = 40,
      .noiseFreq = 90,
      .noiseDecay = 50,
      .noiseType = 5,
      .preset = CYMBAL}},
    {"Gong",
     "Gong",
     {.model = m(DrumModel::Metal), .pitch = -20, .decay = 85, .spectra = 15, .freq = 50, .preset = GONG}},
    {"Cowbell",
     "CowB",
     {.model = m(DrumModel::RingMod), .pitch = 2, .decay = 40, .spectra = 55, .freq = 80, .preset = COWBELL}},
    {"Hat",
     "Hat",
     {.model = m(DrumModel::Analog),
      .pitch = 20,
      .decay = 15,
      .spectra = 0,
      .freq = 0,
      .toneLevel = 0,
      .noiseLevel = 90,
      .noiseFreq = 85,
      .noiseDecay = 35,
      .noiseType = 5,
      .preset = HAT}},
};
const int32_t kNumDrumPresets = std::size(kDrumPresets);
static_assert(std::size(kDrumPresets) == NUM_PRESETS);

void DrumPatch::sanitize() {
	auto limit = [](int8_t& v, int32_t lo, int32_t hi) { v = static_cast<int8_t>(std::clamp<int32_t>(v, lo, hi)); };
	limit(model, 0, static_cast<int32_t>(DrumModel::COUNT) - 1);
	limit(pitch, -36, 36);
	limit(noiseType, 0, kNumDrumNoiseTypes - 1);
	limit(clickType, 0, kNumDrumClickTypes - 1);
	limit(preset, 0, kNumDrumPresets - 1);
	limit(bend, -100, 100);
	limit(noiseDynamics, -100, 100);
	for (int8_t* v : {&decay, &spectra, &freq, &bendTime, &dynamics, &drive, &motion, &toneLevel, &noiseLevel,
	                  &noiseFreq, &noiseDecay, &noiseRes, &clickLevel}) {
		limit(*v, 0, 100);
	}
}

void DrumPatch::loadPreset(int32_t index) {
	*this = kDrumPresets[std::clamp<int32_t>(index, 0, kNumDrumPresets - 1)].patch;
}

static constexpr RetiredDrumEngine kRetiredDrumEngines[] = {
    {"fmdrum", "fmdrumPatch", {KICK_ANALOG, KICK_ANALOG, KICK_ANALOG, KICK_ANALOG, KICK_ANALOG, KICK_ANALOG}},
    {"perc", "percPatch", {CYMBAL, BELL, HAT, FM_PERC, COWBELL, HAT}},              // Metal, Bell, 808, FM, XOR, Grains
    {"skin", "skinPatch", {KICK_HEAD, TOM, GONG, KICK_HEAD, KICK_HEAD, KICK_HEAD}}, // Skin, Liquid, Metal
    {"resonator",
     "resonatorPatch",
     {STRUCK_STRING, STRUCK_STRING, STRUCK_STRING, STRUCK_STRING, STRUCK_STRING, STRUCK_STRING}},
    {"syosc", "syOscPatch", {CONGA, FM_PERC, FM_PERC, COWBELL, SNARE, TOM}}, // Dual, Sync, FM, Ring, Noise, Sweep
};

RetiredDrumEngine const* findRetiredDrumEngine(char const* oscTypeOrPatchTag) {
	for (RetiredDrumEngine const& engine : kRetiredDrumEngines) {
		if (!strcmp(oscTypeOrPatchTag, engine.oscType) || !strcmp(oscTypeOrPatchTag, engine.patchTag)) {
			return &engine;
		}
	}
	return nullptr;
}

} // namespace deluge::dsp::machine
