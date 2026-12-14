/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "io/midi/midi_device_manager.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/mpe/zone_num_member_channels.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "io/midi/cable_types/usb_common.h"
#include "io/midi/cable_types/usb_device_cable.h"
#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/device_specific/launchpad_cable.h"
#include "io/midi/device_specific/midi_device_launchpad_mk3.h"
#include "io/midi/device_specific/novation_launchpad_mk3.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_helper.h"
#include "io/midi/midi_engine.h"
#include "io/midi/root_complex/usb_peripheral.h"
#include "io/usb/usb_state.h"
#include "mem_functions.h"
#include "memory/general_memory_allocator.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/container/vector/named_thing_vector.h"
#include "util/misc.h"
#include <cstring>
#include <memory>
#include <new>

using namespace deluge::io::usb;

extern "C" {
#include "RZA1/usb/r_usb_basic/src/driver/inc/r_usb_basic_define.h"
#include "RZA1/usb/r_usb_hmidi/src/inc/r_usb_hmidi.h"
#include "drivers/uart/uart.h"
}
#pragma GCC diagnostic push
// This is supported by GCC and other compilers should error (not warn), so turn off for this file
#pragma GCC diagnostic ignored "-Winvalid-offsetof"

#define SETTINGS_FOLDER "SETTINGS"
#define MIDI_DEVICES_XML "SETTINGS/MIDIDevices.XML"

PLACE_SDRAM_BSS ConnectedUSBMIDIDevice connectedUSBMIDIDevices[USB_NUM_USBIP][MAX_NUM_USB_MIDI_DEVICES];

namespace MIDIDeviceManager {

namespace {
void applyUsbReceiveClockDefaults();
}

bool differentiatingInputsByDevice = true;

struct USBDev {
	String name{};
	uint16_t vendorId;
	uint16_t productId;
};
std::array<USBDev, USB_NUM_USBIP> usbDeviceCurrentlyBeingSetUp{};

PLACE_SDRAM_BSS DINRootComplex root_din{};
gsl::owner<MIDIRootComplex*> root_usb{nullptr};

uint8_t lowestLastMemberChannelOfLowerZoneOnConnectedOutput = 15;
uint8_t highestLastMemberChannelOfUpperZoneOnConnectedOutput = 0;

bool anyChangesToSave = false;

// Gets called within UITimerManager, which may get called during SD card routine.
void slowRoutine() {
	if (!root_usb) {
		// Nothing to do if there's no USB device connected.
		return;
	}

	for (auto& usbCable : root_usb->getCables()) {
		auto& cable = static_cast<MIDICableUSB&>(usbCable);
		cable.sendMCMsNowIfNeeded();

		if (root_usb->getType() == RootComplexType::RC_USB_HOST) {
			auto& hostCable = static_cast<MIDICableUSBHosted&>(cable);
			if (hostCable.freshly_connected && hostCable.connectionFlags) {
				hostCable.hookOnConnected();
				hostCable.freshly_connected = false;
			}
		}
	}
}

extern "C" void giveDetailsOfDeviceBeingSetUp(int32_t ip, char const* name, uint16_t vendorId, uint16_t productId) {

	usbDeviceCurrentlyBeingSetUp[ip].name.set(name); // If that fails, it'll just have a 0-length name
	usbDeviceCurrentlyBeingSetUp[ip].vendorId = vendorId;
	usbDeviceCurrentlyBeingSetUp[ip].productId = productId;

	uartPrint("name: ");
	uartPrintln(name);
	uartPrint("vendor: ");
	uartPrintNumber(vendorId);
	uartPrint("product: ");
	uartPrintNumber(productId);
}

// name can be NULL, or an empty String
MIDICableUSBHosted* getOrCreateHostedMIDIDeviceFromDetails(String* name, uint16_t vendorId, uint16_t productId) {
	MIDIRootComplexUSBHosted* root = getHosted();
	if (getHosted() == nullptr) {
		return nullptr;
	}

	auto& hostedMIDIDevices = root->getHostedMIDIDevices();

	// Do we know any details about this device already?

	bool gotAName = (name && !name->isEmpty());
	int32_t i = 0; // Need default value for below if we skip first bit because !gotAName

	if (gotAName) {
		// Search by name first
		bool foundExact;
		i = hostedMIDIDevices.search(name->get(), GREATER_OR_EQUAL, &foundExact);

		// If we'd already seen it before...
		if (foundExact) {
			auto* device = static_cast<MIDICableUSBHosted*>(hostedMIDIDevices.getElement(i));

			// Update vendor and product id, if we have those
			if (vendorId != 0u) {
				device->vendorId = vendorId;
				device->productId = productId;
			}

			return device;
		}
	}

	// If we have a name, do not merge by vendor/product IDs — allow multiple entries per VID:PID (multi-port devices).
	if (!gotAName) {
		for (int32_t j = 0; j < hostedMIDIDevices.getNumElements(); j++) {
			auto* candidate = static_cast<MIDICableUSBHosted*>(hostedMIDIDevices.getElement(j));

			if (candidate->vendorId == vendorId && candidate->productId == productId) {
				return candidate;
			}
		}
	}

	bool success = hostedMIDIDevices.ensureEnoughSpaceAllocated(1);
	if (!success) {
		return nullptr;
	}

	MIDICableUSBHosted* device = nullptr;

	SpecificMidiDeviceType devType = getSpecificMidiDeviceType(vendorId, productId);
	if (devType == SpecificMidiDeviceType::LAUNCHPAD_MK3
	    && (!gotAName || !novation_launchpad_mk3::nameIsMidiPort(name->get()))) {
		devType = SpecificMidiDeviceType::NONE;
	}
	if (devType == SpecificMidiDeviceType::LUMI_KEYS) {
		void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(MIDIDeviceLumiKeys));
		if (!memory) {
			return nullptr;
		}

		MIDIDeviceLumiKeys* instDevice = new (memory) MIDIDeviceLumiKeys();
		device = instDevice;
	}
	else if (devType == SpecificMidiDeviceType::LAUNCHPAD_MK3) {
		void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(MIDIDeviceLaunchpadMK3));
		if (!memory) {
			return nullptr;
		}

		MIDIDeviceLaunchpadMK3* instDevice = new (memory) MIDIDeviceLaunchpadMK3();
		device = instDevice;
	}
	else {
		void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(MIDICableUSBHosted));
		if (!memory) {
			return nullptr;
		}

		MIDICableUSBHosted* instDevice = new (memory) MIDICableUSBHosted();
		device = instDevice;
	}

	if (gotAName) {
		device->name.set(name);
	}
	device->vendorId = vendorId;
	device->productId = productId;

	// Store record of this device
	Error error = hostedMIDIDevices.insertElement(device, i); // We made sure, above, that there's space
#if ALPHA_OR_BETA_VERSION
	if (error != Error::NONE) {
		FREEZE_WITH_ERROR("E405");
	}
#endif

	return device;
}

void recountSmallestMPEZonesForCable(MIDICable& cable) {
	if (!cable.connectionFlags) {
		return;
	}

	if (cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeLowerZoneLastMemberChannel
	    && cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeLowerZoneLastMemberChannel
	           < lowestLastMemberChannelOfLowerZoneOnConnectedOutput) {

		lowestLastMemberChannelOfLowerZoneOnConnectedOutput =
		    cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeLowerZoneLastMemberChannel;
	}

	if (cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeUpperZoneLastMemberChannel != 15
	    && cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeUpperZoneLastMemberChannel
	           > highestLastMemberChannelOfUpperZoneOnConnectedOutput) {

		highestLastMemberChannelOfUpperZoneOnConnectedOutput =
		    cable.ports[MIDI_DIRECTION_OUTPUT_FROM_DELUGE].mpeUpperZoneLastMemberChannel;
	}
}

void recountSmallestMPEZones() {
	lowestLastMemberChannelOfLowerZoneOnConnectedOutput = 15;
	highestLastMemberChannelOfUpperZoneOnConnectedOutput = 0;

	if (root_usb) {
		for (auto& cable : root_usb->getCables()) {
			recountSmallestMPEZonesForCable(cable);
		}
	}

	recountSmallestMPEZonesForCable(root_din.cable);
}

static void rematchSongOutputDevices() {
	if (currentSong == nullptr) {
		return;
	}

	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		if (output->type == OutputType::MIDI_OUT) {
			auto* instrument = static_cast<MIDIInstrument*>(output);
			if (!instrument->outputDeviceName.isEmpty()) {
				instrument->outputDevice = deluge::io::midi::findDeviceIndexByName(instrument->outputDeviceName.get(),
				                                                                   instrument->outputDevice);
			}
		}
		else if (output->type == OutputType::KIT) {
			for (Drum* drum = static_cast<Kit*>(output)->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type != DrumType::MIDI) {
					continue;
				}
				auto* midi_drum = static_cast<MIDIDrum*>(drum);
				if (!midi_drum->outputDeviceName.isEmpty()) {
					midi_drum->outputDevice = deluge::io::midi::findDeviceIndexByName(midi_drum->outputDeviceName.get(),
					                                                                  midi_drum->outputDevice);
				}
			}
		}
	}
}

// Hosted entries are sorted by name, so plugging a multi-port box shifts outputDevice
// indices. Re-resolve saved names and refresh the Output Device menu if it's open.
static void reloadUSBDeviceNamesAfterChange() {
	rematchSongOutputDevices();

	MenuItem* item = soundEditor.getCurrentMenuItem();
	if (item == nullptr) {
		return;
	}
	item->readCurrentValue();
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		item->drawName();
	}
}

static void clearUSBDeviceBeingSetUp(int32_t ip) {
	usbDeviceCurrentlyBeingSetUp[ip].name.clear();
	usbDeviceCurrentlyBeingSetUp[ip].vendorId = 0;
	usbDeviceCurrentlyBeingSetUp[ip].productId = 0;
}

// Create the midi device configuration and add to the USB midi array
extern "C" void hostedDeviceConfigured(int32_t ip, int32_t midiDeviceNum) {
	MIDIRootComplexUSBHosted* root = getHosted();
	if (!root) {
		return;
	}

	auto& hostedMIDIDevices = root->getHostedMIDIDevices();

	String baseName;
	baseName.set(&usbDeviceCurrentlyBeingSetUp[ip].name);
	uint16_t vendorId = usbDeviceCurrentlyBeingSetUp[ip].vendorId;
	uint16_t productId = usbDeviceCurrentlyBeingSetUp[ip].productId;

	// Determine number of embedded MIDI jacks (virtual cables) from configuration descriptor, if available.
	int32_t detectedCables = 0;
	if (g_p_usb_hmidi_config_table[ip]) {
		uint8_t const* cfg = g_p_usb_hmidi_config_table[ip];
		uint16_t totalLen = cfg[2] | (cfg[3] << 8);
		if (totalLen > USB_CONFIGSIZE) {
			totalLen = USB_CONFIGSIZE;
		}
		uint16_t pos = 0;
		while (pos + 2 < totalLen) {
			uint8_t bLen = cfg[pos];
			uint8_t bType = cfg[pos + 1];
			if (bLen == 0) {
				break;
			}
			// Class-Specific Endpoint (MS_GENERAL): parse bNumEmbMIDIJack
			if (bType == 0x25 && bLen >= 5) {
				uint8_t subType = cfg[pos + 2];
				if (subType == 0x01) {
					uint8_t numJacks = cfg[pos + 3];
					if (numJacks > detectedCables) {
						detectedCables = numJacks;
					}
				}
			}
			pos += bLen;
		}
	}

	clearUSBDeviceBeingSetUp(ip);

	ConnectedUSBMIDIDevice* connectedDevice = &connectedUSBMIDIDevices[ip][midiDeviceNum];

	connectedDevice->setup();
	// Prefer exact count from descriptor; fall back to driver-reported maxPortConnected; cap to 6 cables.
	int32_t ports = (detectedCables > 0) ? (detectedCables - 1) : connectedDevice->maxPortConnected;
	if (ports > 5) {
		ports = 5;
	}
	if (ports < 0) {
		ports = 0;
	}

	int32_t remainingSlots = 6 - hostedMIDIDevices.getNumElements();
	if (remainingSlots < 0) {
		remainingSlots = 0;
	}

	int32_t cablesToCreate = ports + 1;
	if (cablesToCreate > remainingSlots) {
		cablesToCreate = remainingSlots;
	}

	// Session grid mirror uses port 2 (Programmer) only — omit port 1 (DAW) from routing and MIDI Devices menu.
	bool omitLaunchpadDawPort = runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnableLaunchpadGridMirror)
	                            && novation_launchpad_mk3::matchesVendorProduct(vendorId, productId);

	for (int32_t i = 0; i < cablesToCreate; i++) {
		if (omitLaunchpadDawPort && i == 0 && cablesToCreate > 1) {
			continue;
		}

		String perPortName;
		perPortName.set(&baseName);
		if (cablesToCreate > 1) {
			perPortName.concatenate(" port ");
			char numBuf[8];
			snprintf(numBuf, sizeof numBuf, "%d", i + 1);
			perPortName.concatenate(numBuf);
		}

		MIDICableUSBHosted* perPortDevice = getOrCreateHostedMIDIDeviceFromDetails(&perPortName, vendorId, productId);
		if (!perPortDevice) {
			continue;
		}

		perPortDevice->portNumber = static_cast<uint8_t>(i);
		perPortDevice->receiveClock = (i == 0);
		connectedDevice->cable[i] = perPortDevice;
	}

	connectedDevice->maxPortConnected = (cablesToCreate > 0) ? (cablesToCreate - 1) : 0;

	connectedDevice->sq = 0;
	connectedDevice->canHaveMIDISent = (bool)strcmp(baseName.get(), "Synthstrom MIDI Foot Controller");
	connectedDevice->canHaveMIDISent = (bool)strcmp(baseName.get(), "LUMI Keys BLOCK");

	for (int32_t i = 0; i < cablesToCreate; i++) {
		if (connectedDevice->cable[i]) {
			connectedDevice->cable[i]->connectedNow(midiDeviceNum);
			static_cast<MIDICableUSBHosted*>(connectedDevice->cable[i])->freshly_connected = true;
		}
	}
	recountSmallestMPEZones(); // Must be called after setting device->connectionFlags

	// Flash MIDI > Commands refs are VID/PID(/port) only and were resolved before this device
	// existed (or against a nameless stub). Re-bind now that real per-port cables are present.
	FlashStorage::reResolveMIDIDeviceReferencesAfterUSBInit();
	reloadUSBDeviceNamesAfterChange();

	if (display->haveOLED()) {
		String text;
		text.set(&baseName);
		Error error = text.concatenate(" attached");
		if (error == Error::NONE) {
			consoleTextIfAllBootedUp(text.get());
		}
	}
	else {
		consoleTextIfAllBootedUp("MIDI");
	}
}

extern "C" void hostedDeviceDetached(int32_t ip, int32_t midiDeviceNum) {

	// Not one of ours (e.g. hmidi_detach() didn't find it) - indexing connectedUSBMIDIDevices with it would write out
	// of bounds
	if (midiDeviceNum < 0 || midiDeviceNum >= MAX_NUM_USB_MIDI_DEVICES) {
#if ALPHA_OR_BETA_VERSION
		FREEZE_WITH_ERROR("E367");
#endif
		return;
	}

	uartPrint("detached MIDI device: ");
	uartPrintNumber(midiDeviceNum);
	ConnectedUSBMIDIDevice* connectedDevice = &connectedUSBMIDIDevices[ip][midiDeviceNum];
	int32_t ports = connectedDevice->maxPortConnected;
	if (ports > 5) {
		ports = 5;
	}
	for (int32_t i = 0; i <= ports; i++) {
		MIDICableUSB* device = connectedDevice->cable[i];
		if (device) { // Surely always has one?
			device->connectionFlags &= ~(1 << midiDeviceNum);
		}
		connectedDevice->cable[i] = nullptr;
	}
	clearUSBDeviceBeingSetUp(ip);
	recountSmallestMPEZones();
	reloadUSBDeviceNamesAfterChange();
}

extern "C" void configuredAsPeripheral(int32_t ip) {
	// Leave this - we'll use this device for all upstream ports
	ConnectedUSBMIDIDevice* connectedDevice = &connectedUSBMIDIDevices[ip][0];

	auto* root = new MIDIRootComplexUSBPeripheral();
	MIDIDeviceManager::setUSBRoot(root);

	// add second port here
	connectedDevice->setup();
	for (auto i = 0; i < 3; ++i) {
		auto* cable = static_cast<MIDICableUSB*>(root->getCable(i));
		cable->connectedNow(0);
		connectedDevice->cable[i] = cable;
	}

	connectedDevice->maxPortConnected = 2;
	connectedDevice->canHaveMIDISent = 1;

	anyUSBSendingStillHappening[ip] = 0; // Initialize this. There's obviously nothing sending yet right now.

	applyUsbReceiveClockDefaults();
	recountSmallestMPEZones();
	reloadUSBDeviceNamesAfterChange();

	// Upstream cables only exist once the host configures us. Re-bind MIDI > Commands device
	// refs here — boot-time reResolve after openUSBPeripheral() is too early.
	FlashStorage::reResolveMIDIDeviceReferencesAfterUSBInit();
}

extern "C" void detachedAsPeripheral(int32_t ip) {
	// will need to reset all devices if more are added
	int32_t ports = connectedUSBMIDIDevices[ip][0].maxPortConnected;
	for (int32_t i = 0; i <= ports; i++) {
		auto* cable = connectedUSBMIDIDevices[ip][0].cable[i];
		if (cable != nullptr) {
			cable->connectionFlags = 0;
		}
		connectedUSBMIDIDevices[ip][0].cable[i] = nullptr;
	}
	anyUSBSendingStillHappening[ip] = 0; // Reset this again. Been meaning to do this, and can no longer quite remember
	                                     // reason or whether technically essential, but adds to safety at least.

	recountSmallestMPEZones();
	reloadUSBDeviceNamesAfterChange();
}

// Returns NULL if insufficient details found, or not enough RAM to create
MIDICable* readDeviceReferenceFromFile(Deserializer& reader) {

	uint16_t vendorId = 0;
	uint16_t productId = 0;
	String name;
	MIDICable* device = nullptr;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "vendorId")) {
			vendorId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "productId")) {
			productId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "name")) {
			reader.readTagOrAttributeValueString(&name);
		}
		else if (!strcmp(tagName, "port")) {
			char const* port = reader.readTagOrAttributeValue();
			constexpr char const* const kUpstreamUSB = "upstreamUSB";
			constexpr auto kUpstreamUSBLen = (std::string{kUpstreamUSB}).length();

			if (root_usb && root_usb->getType() == RootComplexType::RC_USB_PERIPHERAL
			    && !strncmp(kUpstreamUSB, port, strlen(kUpstreamUSB))) {
				switch (port[kUpstreamUSBLen]) {
				case '\0':
					device = root_usb->getCable(0);
					break;
				case '2':
					device = root_usb->getCable(1);
					break;
				case '3':
					device = root_usb->getCable(2);
					break;
				default:
					break;
				}
			}
			else if (!strcmp(port, "din")) {
				device = &root_din.cable;
			}
		}

		reader.exitTag();
	}

	if (device) {
		return device;
	}

	// If we got something, go use it
	if (!name.isEmpty() || vendorId) {
		return getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId, productId); // Will return NULL if error.
	}

	return nullptr;
}

static bool isUpstreamUSBVendorId(uint16_t vendor_id) {
	return vendor_id == VENDOR_ID_UPSTREAM_USB || vendor_id == VENDOR_ID_UPSTREAM_USB2
	       || vendor_id == VENDOR_ID_UPSTREAM_USB3;
}

// Hosted flash refs pack port in productId[15:13] when productId <= 0x1FFF (see writeToFlash).
// Prefer connected / named cables so a nameless flash stub created at boot doesn't win over
// the real "Device port N" entry created on enumerate.
static MIDICableUSBHosted* findHostedMIDIDeviceByVidPidPort(uint16_t vendorId, uint16_t productId, uint8_t portNumber) {
	MIDIRootComplexUSBHosted* root = getHosted();
	if (root == nullptr) {
		return nullptr;
	}

	auto& hostedMIDIDevices = root->getHostedMIDIDevices();
	MIDICableUSBHosted* portConnected = nullptr;
	MIDICableUSBHosted* portNamed = nullptr;
	MIDICableUSBHosted* portAny = nullptr;
	MIDICableUSBHosted* vidConnected = nullptr;
	MIDICableUSBHosted* vidAny = nullptr;

	for (int32_t j = 0; j < hostedMIDIDevices.getNumElements(); j++) {
		auto* candidate = static_cast<MIDICableUSBHosted*>(hostedMIDIDevices.getElement(j));
		if (candidate->vendorId != vendorId || candidate->productId != productId) {
			continue;
		}

		bool const connected = candidate->connectionFlags != 0;
		bool const named = !candidate->name.isEmpty();

		if (candidate->portNumber == portNumber) {
			if (connected && portConnected == nullptr) {
				portConnected = candidate;
			}
			else if (named && portNamed == nullptr) {
				portNamed = candidate;
			}
			else if (portAny == nullptr) {
				portAny = candidate;
			}
		}
		else if (connected && vidConnected == nullptr) {
			vidConnected = candidate;
		}
		else if (vidAny == nullptr) {
			vidAny = candidate;
		}
	}

	if (portConnected != nullptr) {
		return portConnected;
	}
	if (portNamed != nullptr) {
		return portNamed;
	}
	if (portAny != nullptr) {
		return portAny;
	}
	if (vidConnected != nullptr) {
		return vidConnected;
	}
	return vidAny;
}

static MIDICable* readHostedCableFromFlash(uint16_t vendor_id, uint16_t raw_product) {
	uint8_t port = static_cast<uint8_t>((raw_product >> 13) & 0x7);
	uint16_t product_low = static_cast<uint16_t>(raw_product & 0x1FFF);

	// New format / port 0 with low product IDs.
	if (MIDICableUSBHosted* match = findHostedMIDIDeviceByVidPidPort(vendor_id, product_low, port)) {
		return match;
	}

	// Legacy full 16-bit productId (no port packing), or productId > 0x1FFF.
	if (raw_product != product_low) {
		if (MIDICableUSBHosted* match = findHostedMIDIDeviceByVidPidPort(vendor_id, raw_product, 0)) {
			return match;
		}
	}

	uint16_t product_id = (port != 0) ? product_low : raw_product;
	MIDICableUSBHosted* created = getOrCreateHostedMIDIDeviceFromDetails(nullptr, vendor_id, product_id);
	if (created != nullptr) {
		created->portNumber = port;
	}
	return created;
}

static MIDICable* readCableFromFlash(uint8_t const* memory) {
	uint16_t vendor_id = *(uint16_t const*)memory;

	if (vendor_id == VENDOR_ID_NONE) {
		return nullptr;
	}

	if (vendor_id == VENDOR_ID_DIN) {
		return &root_din.cable;
	}

	// Upstream port sentinels (computer DAW over USB-B). Never fall through to hosted-device
	// creation — vendor IDs 1/3/4 are not real USB IDs. If peripheral cables aren't ready yet,
	// return null and let a later reResolve bind them.
	if (isUpstreamUSBVendorId(vendor_id)) {
		if (root_usb == nullptr || root_usb->getType() != RootComplexType::RC_USB_PERIPHERAL) {
			return nullptr;
		}
		if (vendor_id == VENDOR_ID_UPSTREAM_USB) {
			return root_usb->getCable(0);
		}
		if (vendor_id == VENDOR_ID_UPSTREAM_USB2) {
			return root_usb->getCable(1);
		}
		return root_usb->getCable(2);
	}

	uint16_t product_id = *(reinterpret_cast<uint16_t const*>(memory + 2));
	return readHostedCableFromFlash(vendor_id, product_id);
}

namespace {

void discardCableDefinitionFromFile(Deserializer& reader) {
	MIDICableUSBUpstream discard{0, false, false};
	discard.readFromFile(reader);
}

void discardHostedUSBDeviceFromFile(Deserializer& reader) {
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "vendorId")) {
			reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "productId")) {
			reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "name")) {
			String discard;
			reader.readTagOrAttributeValueString(&discard);
		}
		else if (!strcmp(tagName, "input") || !strcmp(tagName, "output")) {
			MIDIPort discardPort;
			discardPort.readFromFile(reader, nullptr);
		}
		else if (!strcmp(tagName, "defaultVolumeVelocitySensitivity") || !strcmp(tagName, "sendClock")
		         || !strcmp(tagName, "receiveClock")) {
			reader.readTagOrAttributeValueInt();
		}

		reader.exitTag();
	}
}

void readUpstreamUSBDeviceFromFile(Deserializer& reader, char const* tagName) {
	constexpr char const* const kUpstreamUSB = "upstreamUSBDevice";
	constexpr auto kUpstreamUSBLen = (std::string{kUpstreamUSB}).length();

	MIDICable* cable = nullptr;
	if (root_usb != nullptr && root_usb->getType() == RootComplexType::RC_USB_PERIPHERAL
	    && strncmp(kUpstreamUSB, tagName, kUpstreamUSBLen) == 0) {
		switch (tagName[kUpstreamUSBLen]) {
		case '\0':
			cable = root_usb->getCable(0);
			break;
		case '2':
			cable = root_usb->getCable(1);
			break;
		case '3':
			cable = root_usb->getCable(2);
			break;
		default:
			break;
		}
	}

	if (cable != nullptr) {
		cable->readFromFile(reader);
	}
	else {
		discardCableDefinitionFromFile(reader);
	}
}

void ensureSettingsFolderExists() {
	f_mkdir(SETTINGS_FOLDER);
}

void applyUsbReceiveClockDefaults() {
	if (root_usb == nullptr) {
		return;
	}

	if (root_usb->getType() == RootComplexType::RC_USB_PERIPHERAL) {
		if (MIDICable* cable0 = root_usb->getCable(0)) {
			cable0->receiveClock = true;
		}
		for (size_t i = 1; i < 3; i++) {
			if (MIDICable* cable = root_usb->getCable(i)) {
				cable->receiveClock = false;
			}
		}
	}
	else if (root_usb->getType() == RootComplexType::RC_USB_HOST) {
		auto& devices = static_cast<MIDIRootComplexUSBHosted*>(root_usb)->getHostedMIDIDevices();
		for (int32_t j = 0; j < devices.getNumElements(); j++) {
			auto* hosted = static_cast<MIDICableUSBHosted*>(devices.getElement(j));
			hosted->receiveClock = (hosted->portNumber == 0);
		}
	}
}

bool cableBelongsToRoot(MIDICable* cable, MIDIRootComplex* root) {
	if (cable == nullptr || root == nullptr) {
		return false;
	}

	if (root->getType() == RootComplexType::RC_USB_HOST) {
		auto& devices = static_cast<MIDIRootComplexUSBHosted*>(root)->getHostedMIDIDevices();
		for (int32_t j = 0; j < devices.getNumElements(); j++) {
			if (devices.getElement(j) == cable) {
				return true;
			}
		}
	}

	size_t numCables = root->getNumCables();
	if (root->getType() == RootComplexType::RC_USB_PERIPHERAL) {
		numCables = 3;
	}

	for (size_t i = 0; i < numCables; i++) {
		if (root->getCable(i) == cable) {
			return true;
		}
	}

	return false;
}

void clearStaleRootUSBCableReferences(MIDIRootComplex* rootBeingDestroyed) {
	if (rootBeingDestroyed == nullptr) {
		return;
	}

	for (auto& command : midiEngine.globalMIDICommands) {
		if (cableBelongsToRoot(command.cable, rootBeingDestroyed)) {
			command.cable = nullptr;
		}
	}

	for (auto& channelType : midiEngine.midiFollowChannelType) {
		if (cableBelongsToRoot(channelType.cable, rootBeingDestroyed)) {
			channelType.cable = nullptr;
		}
	}
}

} // namespace

void nullIfStaleCablePointer(MIDICable*& cable) {
	if (cable == nullptr || cable == &root_din.cable) {
		return;
	}

	if (root_usb != nullptr) {
		if (root_usb->getType() == RootComplexType::RC_USB_HOST) {
			auto& devices = static_cast<MIDIRootComplexUSBHosted*>(root_usb)->getHostedMIDIDevices();
			for (int32_t j = 0; j < devices.getNumElements(); j++) {
				if (devices.getElement(j) == cable) {
					return;
				}
			}
		}

		size_t numCables = root_usb->getNumCables();
		if (root_usb->getType() == RootComplexType::RC_USB_PERIPHERAL) {
			numCables = 3;
		}

		for (size_t i = 0; i < numCables; i++) {
			if (root_usb->getCable(i) == cable) {
				return;
			}
		}
	}

	cable = nullptr;
}

void readDeviceReferenceFromFlash(GlobalMIDICommand whichCommand, uint8_t const* memory) {
	midiEngine.globalMIDICommands[util::to_underlying(whichCommand)].cable = readCableFromFlash(memory);
}

void writeDeviceReferenceToFlash(GlobalMIDICommand whichCommand, uint8_t* memory, uint8_t const* previousMemory) {
	auto& command = midiEngine.globalMIDICommands[util::to_underlying(whichCommand)];
	MIDICable* cable = command.cable;
	nullIfStaleCablePointer(cable);
	command.cable = cable;
	if (cable != nullptr) {
		cable->writeToFlash(memory);
	}
	else if (previousMemory != nullptr && command.containsSomething()) {
		// writeSettings() zero-fills the buffer first. If the upstream cable isn't attached yet
		// (or was cleared as stale during a USB role switch), keep the previous device sentinel
		// so a Settings save doesn't wipe a still-valid note/channel mapping.
		memcpy(memory, previousMemory, 4);
		// Re-bind so the Commands menu doesn't show "Any MIDI device" after save when the
		// live pointer was only temporarily stale.
		command.cable = readCableFromFlash(memory);
	}
}

// Read-only counterpart of the MIDI-follow device references that lived in flash before c1.3 moved those settings
// into MIDIFollow.XML. Only used by the one-time migration in FlashStorage::readSettings() - we never write these
// bytes again.
void readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType whichType, uint8_t const* memory) {
	midiEngine.midiFollowChannelType[util::to_underlying(whichType)].cable = readCableFromFlash(memory);
}

void writeMidiFollowDeviceReferenceToFlash(MIDIFollowChannelType whichType, uint8_t* memory) {
	MIDICable* cable = midiEngine.midiFollowChannelType[util::to_underlying(whichType)].cable;
	nullIfStaleCablePointer(cable);
	midiEngine.midiFollowChannelType[util::to_underlying(whichType)].cable = cable;
	if (cable != nullptr) {
		cable->writeToFlash(memory);
	}
}

void writeDevicesToFile() {
	if (!anyChangesToSave) {
		return;
	}
	anyChangesToSave = false;

	bool anyWorthWritting = root_din.cable.worthWritingToFile();

	// First, see if it's even worth writing anything
	if (!anyWorthWritting && root_usb != nullptr) {
		for (size_t i = 0; i < root_usb->getNumCables(); i++) {
			MIDICable* cable = root_usb->getCable(i);
			if (cable != nullptr && cable->worthWritingToFile()) {
				anyWorthWritting = true;
				break;
			}
		}
	}

	if (!anyWorthWritting) {
		// If still here, nothing worth writing. Delete the file if there was one.
		f_unlink(MIDI_DEVICES_XML); // May give error, but no real consequence from that.
		return;
	}

	ensureSettingsFolderExists();

	Error error = StorageManager::createXMLFile(MIDI_DEVICES_XML, smSerializer, true);
	if (error != Error::NONE) {
		return;
	}

	Serializer& writer = GetSerializer();
	writer.writeOpeningTagBeginning("midiDevices");
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.0.0");
	writer.writeOpeningTagEnd();

	if (root_din.cable.worthWritingToFile()) {
		root_din.cable.writeToFile(writer, "dinPorts");
	}

	if (root_usb != nullptr) {
		switch (root_usb->getType()) {
		case RootComplexType::RC_DIN:
			// illegal
			break;
		case RootComplexType::RC_USB_PERIPHERAL: {
			MIDICable* upstream1 = root_usb->getCable(0);
			MIDICable* upstream2 = root_usb->getCable(1);
			MIDICable* upstream3 = root_usb->getCable(2);
			if (upstream1 != nullptr && upstream1->worthWritingToFile()) {
				upstream1->writeToFile(writer, "upstreamUSBDevice");
			}
			if (upstream2 != nullptr && upstream2->worthWritingToFile()) {
				upstream2->writeToFile(writer, "upstreamUSBDevice2");
			}
			if (upstream3 != nullptr && upstream3->worthWritingToFile()) {
				upstream3->writeToFile(writer, "upstreamUSBDevice3");
			}
			break;
		}
		case RootComplexType::RC_USB_HOST:
			for (size_t i = 0; i < root_usb->getNumCables(); i++) {
				MIDICable* cable = root_usb->getCable(i);
				if (cable == nullptr) {
					continue;
				}
				auto& cableHosted = static_cast<MIDICableUSBHosted&>(*cable);
				if (cableHosted.worthWritingToFile()) {
					cableHosted.writeToFile(writer, "hostedUSBDevice");
				}
				cableHosted.hookOnWriteHostedDeviceToFile();
			}
			break;
		}
	}

	writer.writeClosingTag("midiDevices");

	writer.closeFileAfterWriting();
}

bool successfullyReadDevicesFromFile = false; // We'll only do this one time

void factoryReset(bool showPopup) {
	if (showPopup) {
		display->displayPopup(display->haveOLED()
		                          ? deluge::l10n::get(deluge::l10n::String::STRING_FOR_RESET_MIDI_DEVICES)
		                          : deluge::l10n::get(deluge::l10n::String::STRING_FOR_FACTORY_RESET));
	}

	f_unlink(MIDI_DEVICES_XML);

	new (&root_din.cable) MIDICableDINPorts{};

	if (root_usb != nullptr && root_usb->getType() == RootComplexType::RC_USB_PERIPHERAL) {
		if (MIDICable* cable = root_usb->getCable(0)) {
			new (cable) MIDICableUSBUpstream{0, false, true};
		}
		if (MIDICable* cable = root_usb->getCable(1)) {
			new (cable) MIDICableUSBUpstream{1, true, false};
		}
		if (MIDICable* cable = root_usb->getCable(2)) {
			new (cable) MIDICableUSBUpstream{2, false, false};
		}
	}
	else if (root_usb != nullptr && root_usb->getType() == RootComplexType::RC_USB_HOST) {
		for (size_t i = 0; i < root_usb->getNumCables(); i++) {
			MIDICable* cable = root_usb->getCable(i);
			if (cable == nullptr) {
				continue;
			}
			uint8_t connected = cable->connectionFlags;
			cable->ports[0] = MIDIPort{};
			cable->ports[1] = MIDIPort{};
			cable->defaultVelocityToLevel = 0;
			cable->sendClock = true;
			cable->receiveClock = true;
			cable->is_relative = false;
			cable->mpeZoneBendRanges[MPE_ZONE_LOWER_NUMBERED_FROM_0][BEND_RANGE_MAIN] = 2;
			cable->mpeZoneBendRanges[MPE_ZONE_UPPER_NUMBERED_FROM_0][BEND_RANGE_MAIN] = 2;
			cable->mpeZoneBendRanges[MPE_ZONE_LOWER_NUMBERED_FROM_0][BEND_RANGE_FINGER_LEVEL] = 48;
			cable->mpeZoneBendRanges[MPE_ZONE_UPPER_NUMBERED_FROM_0][BEND_RANGE_FINGER_LEVEL] = 48;
			for (auto& channel : cable->inputChannels) {
				channel = MIDIInputChannel{};
			}
			cable->connectionFlags = connected;
		}
	}

	recountSmallestMPEZones();
	anyChangesToSave = false;
	successfullyReadDevicesFromFile = false;
	readDevicesFromFile();
}

void readDevicesFromFile() {
	if (successfullyReadDevicesFromFile) {
		return; // Yup, we only want to do this once
	}

	FilePointer fp;
	bool success = StorageManager::fileExists(MIDI_DEVICES_XML, &fp);
	if (!success) {
		// since we changed the file path for the MIDIDevices.XML in c1.3, it's possible
		// that a MIDIDevice file may exists in the root of the SD card
		// if so, let's move it to the new SETTINGS folder (but first make sure folder exists)
		FRESULT result = f_mkdir(SETTINGS_FOLDER);
		if (result == FR_OK || result == FR_EXIST) {
			result = f_rename("MIDIDevices.XML", MIDI_DEVICES_XML);
			if (result == FR_OK) {
				// this means we moved it
				// now let's open it
				success = StorageManager::fileExists(MIDI_DEVICES_XML, &fp);
			}
		}
		if (!success) {
			return;
		}
	}

	Error error = StorageManager::openXMLFile(&fp, smDeserializer, "midiDevices");
	if (error != Error::NONE) {
		return;
	}
	Deserializer& reader = *activeDeserializer;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "dinPorts")) {
			root_din.cable.readFromFile(reader);
		}
		else if (!strncmp(tagName, "upstreamUSBDevice", strlen("upstreamUSBDevice"))) {
			readUpstreamUSBDeviceFromFile(reader, tagName);
		}
		else if (!strcmp(tagName, "hostedUSBDevice")) {
			readAHostedDeviceFromFile(reader);
		}

		reader.exitTag();
	}

	activeDeserializer->closeWriter();

	applyUsbReceiveClockDefaults();

	recountSmallestMPEZones();

	soundEditor.mpeZonesPotentiallyUpdated();

	successfullyReadDevicesFromFile = true;
}

/// Read a single hosted USB device. This assumes the root complex is a MIDIRootComplexUSBHosted
void readAHostedDeviceFromFile(Deserializer& reader) {
	if (getHosted() == nullptr) {
		discardHostedUSBDeviceFromFile(reader);
		return;
	}

	MIDICableUSBHosted* device = nullptr;

	String name;
	uint16_t vendorId = 0;
	uint16_t productId = 0;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {

		int32_t whichPort;

		if (!strcmp(tagName, "vendorId")) {
			vendorId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "productId")) {
			productId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "name")) {
			reader.readTagOrAttributeValueString(&name);
		}
		else if (!strcmp(tagName, "input")) {
			whichPort = MIDI_DIRECTION_INPUT_TO_DELUGE;
checkDevice:
			if (!device) {
				if (!name.isEmpty() || vendorId) {
					device = getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId,
					                                                productId); // Will return NULL if error.
				}
			}

			if (device) {
				device->ports[whichPort].readFromFile(
				    reader, (whichPort == MIDI_DIRECTION_OUTPUT_FROM_DELUGE) ? device : nullptr);
			}
			else {
				MIDIPort discardPort;
				discardPort.readFromFile(reader, nullptr);
			}
		}
		else if (!strcmp(tagName, "output")) {
			whichPort = MIDI_DIRECTION_OUTPUT_FROM_DELUGE;
			goto checkDevice;
		}
		else if (!strcmp(tagName, "defaultVolumeVelocitySensitivity")) {

			// Sorry, I cloned this code from above.
			if (!device) {
				if (!name.isEmpty() || vendorId) {
					device = getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId,
					                                                productId); // Will return NULL if error.
				}
			}

			int32_t value = reader.readTagOrAttributeValueInt();
			if (device) {
				device->defaultVelocityToLevel = value;
			}
		}
		else if (!strcmp(tagName, "sendClock")) {
			// this is actually not much duplicated code, just checks for nulls and then an attempt to create a device
			if (!device) {
				if (!name.isEmpty() || vendorId) {
					device = getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId,
					                                                productId); // Will return NULL if error.
				}
			}

			int32_t value = reader.readTagOrAttributeValueInt();
			if (device) {
				device->sendClock = value;
			}
		}
		else if (!strcmp(tagName, "receiveClock")) {
			if (!device) {
				if (!name.isEmpty() || vendorId) {
					device = getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId,
					                                                productId); // Will return NULL if error.
				}
			}

			int32_t value = reader.readTagOrAttributeValueInt();
			if (device) {
				device->receiveClock = value;
			}
		}
		else if (strcmp(tagName, "midi_thru") == 0) {
			// this is actually not much duplicated code, just checks for nulls and then an attempt to create a device
			if (device == nullptr) {
				if (!name.isEmpty() || vendorId != 0) {
					device = getOrCreateHostedMIDIDeviceFromDetails(&name, vendorId,
					                                                productId); // Will return NULL if error.
				}
			}

			if (device != nullptr) {
				device->midi_thru = reader.readTagOrAttributeValueInt() != 0;
			}
		}

		reader.exitTag();
	}

	// Hook point!
	if (device) {}
}

void setUSBRoot(gsl::owner<MIDIRootComplex*> root) {
	clearStaleRootUSBCableReferences(root_usb);
	launchpad_cable::invalidatePort2();
	delete root_usb;
	root_usb = root;
}

MIDIRootComplexUSBHosted* getHosted() {
	if (root_usb == nullptr) {
		return nullptr;
	}
	if (root_usb->getType() != RootComplexType::RC_USB_HOST) {
		return nullptr;
	}

	return static_cast<MIDIRootComplexUSBHosted*>(root_usb);
}

} // namespace MIDIDeviceManager

void ConnectedUSBMIDIDevice::bufferMessage(uint32_t fullMessage) {
	uint32_t queued = ringBufWriteIdx - ringBufReadIdx;
	if (queued > 16) {
		if (!anyUSBSendingStillHappening[0]) {
			midiEngine.flushMIDI();
		}
		queued = ringBufWriteIdx - ringBufReadIdx;
	}
	if (queued >= MIDI_SEND_BUFFER_LEN_RING) {
		// TODO: show some error message
		return;
	}

	sendDataRingBuf[ringBufWriteIdx & MIDI_SEND_RING_MASK] = fullMessage;
	ringBufWriteIdx++;

	deluge::io::usb::anythingInUSBOutputBuffer = true;
}

bool ConnectedUSBMIDIDevice::hasBufferedSendData() {
	// must be the same unsigned type as ringBufWriteIdx/ringBufReadIdx
	uint32_t queued = ringBufWriteIdx - ringBufReadIdx;
	return queued > 0;
}

int ConnectedUSBMIDIDevice::sendBufferSpace() {
	// must be the same unsigned type as ringBufWriteIdx/ringBufReadIdx
	uint32_t queued = ringBufWriteIdx - ringBufReadIdx;
	// each 4-byte MIDI-USB message contains 3 bytes of serial MIDI data
	return (MIDI_SEND_BUFFER_LEN_RING - queued) * 3;
}

// This tries to read data from the ring buffer, and
// moves data into the smaller "dataSendingNow" buffer where
// it is ready to be used by the hardware driver.
bool ConnectedUSBMIDIDevice::consumeSendData() {
	uint32_t queued = ringBufWriteIdx - ringBufReadIdx;
	if (queued == 0) {
		return false;
	}

	int32_t i = 0;
	uint32_t max_size = MIDI_SEND_BUFFER_LEN_INNER;
	if (g_usb_usbmode == USB_HOST) {
		// many devices do not accept more than 64 bytes of data at a time
		// likely this can be inferred from the device metadata somehow?

		// some seem to take even less, especially with hubs involved. The hydrasynth seems to only respond to a max of
		// 2 messages per transfer, the third gets blocked. For MPE this leads to ignoring note ons as the x and y
		// resets are sent before the note on
		max_size = MIDI_SEND_BUFFER_LEN_INNER_HOST;
	}

	int32_t to_send = std::min(queued, max_size);
	for (i = 0; i < to_send; i++) {
		memcpy(dataSendingNow + (i * 4), &sendDataRingBuf[ringBufReadIdx & MIDI_SEND_RING_MASK], 4);
		ringBufReadIdx++;
	}

	numBytesSendingNow = to_send * 4;
	return true;
}

void ConnectedUSBMIDIDevice::setup() {
	numBytesSendingNow = 0;
	currentlyWaitingToReceive = false;
	numBytesReceived = 0;

	// default to only a single port
	maxPortConnected = 0;
}
ConnectedUSBMIDIDevice::ConnectedUSBMIDIDevice() {
	currentlyWaitingToReceive = 0;
	sq = 0;
	canHaveMIDISent = 0;
	numBytesReceived = 0;
	memset(receiveData, 0, sizeof(receiveData));
	memset(dataSendingNow, 0, MIDI_SEND_BUFFER_LEN_INNER * 4);
	numBytesSendingNow = 0;
	memset(sendDataRingBuf, 0, MIDI_SEND_BUFFER_LEN_RING);
	ringBufWriteIdx = 0;
	ringBufReadIdx = 0;

	maxPortConnected = 0;
}

/*
    for (int32_t d = 0; d < hostedMIDIDevices.getNumElements(); d++) {
        MIDIDeviceUSBHosted* device = (MIDIDeviceUSBHosted*)hostedMIDIDevices.getElement(d);

    }
 */
#pragma GCC diagnostic pop
