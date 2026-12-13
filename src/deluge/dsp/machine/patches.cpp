#include "dsp/machine/patches.h"

namespace deluge::dsp::machine {

void WaveTonePatch::initDefaults() {
	*this = WaveTonePatch{};
}

void MachineVoiceState::reset() {
	*this = MachineVoiceState{};
}

} // namespace deluge::dsp::machine
