/*
	SomaticVR Code is placed under the MIT license
	Copyright (c) 2024 SomaticVR, LLC

	Permission is hereby granted, free of charge, to any person obtaining a copy
	of this software and associated documentation files (the "Software"), to deal
	in the Software without restriction, including without limitation the rights
	to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
	copies of the Software, and to permit persons to whom the Software is
	furnished to do so, subject to the following conditions:

	The above copyright notice and this permission notice shall be included in
	all copies or substantial portions of the Software.

	THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
	IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
	FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
	AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
	LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
	OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
	THE SOFTWARE.
*/

#include "PowerLatch.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_system.h"

namespace SlimeVR {
namespace PowerLatchState {
// Kept through every kind of reset, lost only when the processor loses power.
// It lets a restart tell whether the tracker was switched on before it.
struct Retained {
	uint32_t marker;
	uint8_t stayOn;
	uint8_t faultRestarts;
};
RTC_NOINIT_ATTR Retained retained;
}  // namespace PowerLatchState

namespace {
constexpr uint32_t retainedMarker = 0x4C415443;
// A tracker that keeps crashing or browning out gives up after this many
// restarts in a row instead of cycling until the battery is flat.
constexpr uint8_t maxFaultRestarts = 3;
constexpr unsigned long stableRunMillis = 60000;

bool isFaultReset(esp_reset_reason_t reason) {
	return reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT
		|| reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT
		|| reason == ESP_RST_BROWNOUT;
}
}  // namespace

void PowerLatch::begin(bool buttonPressed) {
	auto& retained = PowerLatchState::retained;
	const esp_reset_reason_t reason = esp_reset_reason();
	const bool powerApplied = reason == ESP_RST_POWERON;

	if (powerApplied) {
		retained = {retainedMarker, 0, 0};
	} else if (retained.marker != retainedMarker) {
		// A restart with nothing remembered: the firmware before this one did
		// not keep a record, which is the first start after an update from an
		// older version. Updates end in a software restart and the tracker
		// was running, so stay on.
		retained = {retainedMarker, reason == ESP_RST_SW ? uint8_t{1} : uint8_t{0}, 0};
	} else if (isFaultReset(reason) && retained.faultRestarts < UINT8_MAX) {
		retained.faultRestarts++;
	}

	// Power applied: stay on only if someone is holding the button.
	// Restart: carry on as before, whatever caused the restart.
	bool stayOn = buttonPressed || retained.stayOn;
	if (retained.faultRestarts >= maxFaultRestarts && !buttonPressed) {
		stayOn = false;
	}
	set(stayOn);
}

void PowerLatch::set(bool stayOn) {
	const auto pin = static_cast<gpio_num_t>(m_Pin);

	// Level first, pad second. While the hold is on, neither reaches the pad,
	// so releasing the hold moves the pad straight to the new level. The pad
	// is never driven low on the way to high: the enable line has no filter
	// and a low pulse of a few microseconds switches the tracker off.
	gpio_set_level(pin, stayOn ? 1 : 0);
	if (!m_PinConfigured) {
		pinMode(m_Pin, OUTPUT);
		gpio_set_level(pin, stayOn ? 1 : 0);
		m_PinConfigured = true;
	}
	gpio_hold_dis(pin);
	gpio_hold_en(pin);

	PowerLatchState::retained.stayOn = stayOn ? 1 : 0;
}

bool PowerLatch::isSet() const { return PowerLatchState::retained.stayOn != 0; }

void PowerLatch::update() {
	if (PowerLatchState::retained.faultRestarts != 0 && millis() > stableRunMillis) {
		PowerLatchState::retained.faultRestarts = 0;
	}
}
}  // namespace SlimeVR
