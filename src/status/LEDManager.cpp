/*
	SlimeVR Code is placed under the MIT license
	Copyright (c) 2022 TheDevMinerTV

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

#include "LEDManager.h"

#include "../GlobalVars.h"
#include "Status.h"

namespace SlimeVR {
namespace {
using Pattern = LEDManager::Pattern;
using Kind = LEDManager::Pattern::Kind;

constexpr unsigned long updateIntervalMillis = 10;
// limit max brightness
constexpr float fullLevelDuty = 0.10f;

struct StatusPattern {
	Status::Status status;
	Pattern pattern;
};
constexpr StatusPattern statusPatterns[] = {
	//                                kind           on   gap  interval n  low high ramp
	{Status::SHUTDOWN,               {Kind::Blink,   150, 500,   150,   1,   0, 100,    0}},
	{Status::BATTERY_CHARGE_COMPLETE,{Kind::Hold,      0,   0,     0,   0,   0,  50, 1000}},
	{Status::BATTERY_CHARGING,       {Kind::Breathe,   0,   0,     0,   0,  10, 100, 2000}},
	{Status::LOW_BATTERY,            {Kind::Blink,   300, 500,   300,   1,   0, 100,    0}},
	{Status::IMU_ERROR,              {Kind::Blink,   300, 500,  1000,   5,   0, 100,    0}},
	{Status::WIFI_CONNECTING,        {Kind::Blink,   300, 500,  3000,   3,   0, 100,    0}},
	{Status::SERVER_CONNECTING,      {Kind::Blink,   300, 500,  3000,   2,   0, 100,    0}},
};
#if defined(LED_INTERVAL_STANDBY) && LED_INTERVAL_STANDBY > 0
constexpr Pattern idlePattern
	= {Kind::Blink, 300, 500, LED_INTERVAL_STANDBY, 1, 0, 100, 0};
#else
constexpr Pattern idlePattern = {Kind::Off, 0, 0, 0, 0, 0, 0, 0};
#endif
}  // namespace

void LEDManager::setup() {
	if (m_Enabled) {
#if ESP32 && ENABLE_LEDC
		ledcAttach(m_Pin, LEDC_FREQ_LED, LEDC_BITS_LED);
		ledcOutputInvert(m_Pin, LED_INVERTED);
#else
		pinMode(m_Pin, OUTPUT);
#endif
	}

	// Do the initial pull of the state
	update();
}

void LEDManager::on() { setBrightness(100.0f); }

void LEDManager::off() { setBrightness(0.0f); }

void LEDManager::setBrightness(float percent) {
	percent = constrain(percent, 0.0f, 100.0f);
	if (!m_Enabled || percent == m_Level) {
		return;
	}
	m_Level = percent;
#if ESP32 && ENABLE_LEDC
	const uint32_t dutyRange = (1u << LEDC_BITS_LED) - 1;
	ledcWrite(m_Pin, static_cast<uint32_t>(percent / 100.0f * fullLevelDuty * dutyRange));
#else
	digitalWrite(m_Pin, percent > 0.0f ? m_On : m_Off);
#endif
}

void LEDManager::blink(unsigned long time) {
	on();
	delay(time);
	off();
}

void LEDManager::pattern(unsigned long timeon, unsigned long timeoff, int times) {
	for (int i = 0; i < times; i++) {
		blink(timeon);
		delay(timeoff);
	}
}

const LEDManager::Pattern& LEDManager::selectPattern() const {
	for (const auto& entry : statusPatterns) {
		if (statusManager.hasStatus(entry.status)) {
			return entry.pattern;
		}
	}
	return idlePattern;
}

float LEDManager::levelAt(const Pattern& pattern, unsigned long elapsed) const {
	switch (pattern.kind) {
		case Kind::Blink: {
			const unsigned long flashSlot = pattern.onMillis + pattern.gapMillis;
			const unsigned long cycle = pattern.flashes * flashSlot - pattern.gapMillis
									  + pattern.intervalMillis;
			const unsigned long position = elapsed % cycle;
			const bool inGroup = position < pattern.flashes * flashSlot;
			return inGroup && position % flashSlot < pattern.onMillis ? 100.0f : 0.0f;
		}
		case Kind::Breathe: {
			// matches prior level to prevent jump
			const float span = pattern.highLevel - pattern.lowLevel;
			const float entry
				= constrain((m_LevelAtPatternStart - pattern.lowLevel) / span, 0.0f, 1.0f);
			const unsigned long offset
				= static_cast<unsigned long>(entry * pattern.rampMillis);
			const unsigned long position = (elapsed + offset) % (2ul * pattern.rampMillis);
			const float phase = position < pattern.rampMillis
								  ? static_cast<float>(position) / pattern.rampMillis
								  : 2.0f - static_cast<float>(position) / pattern.rampMillis;
			return pattern.lowLevel + span * phase;
		}
		case Kind::Hold: {
			if (elapsed >= pattern.rampMillis) {
				return pattern.highLevel;
			}
			const float progress = static_cast<float>(elapsed) / pattern.rampMillis;
			return m_LevelAtPatternStart
				 + (pattern.highLevel - m_LevelAtPatternStart) * progress;
		}
		case Kind::Off:
		default:
			return 0.0f;
	}
}

void LEDManager::update() {
	const unsigned long time = millis();

	// Don't tick the LEDManager *too* often
	if (time - m_LastUpdate < updateIntervalMillis) {
		return;
	}
	m_LastUpdate = time;

	const Pattern& pattern = selectPattern();
	if (&pattern != m_ActivePattern) {
		m_ActivePattern = &pattern;
		m_PatternStart = time;
		m_LevelAtPatternStart = max(m_Level, 0.0f);
	}

	setBrightness(levelAt(pattern, time - m_PatternStart));
}
}  // namespace SlimeVR
