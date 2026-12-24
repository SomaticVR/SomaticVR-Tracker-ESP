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
#ifndef SLIMEVR_LEDMANAGER_H
#define SLIMEVR_LEDMANAGER_H

#include <Arduino.h>

#include "../globals.h"
#include "../logging/Logger.h"

#define ENABLE_LEDC true

namespace SlimeVR {
class LEDManager {
public:
	// action for one status (ms, %)
	struct Pattern {
		enum class Kind : uint8_t { Off, Blink, Breathe, Hold };
		Kind kind;
		uint16_t onMillis;  // Blink: length of one flash
		uint16_t gapMillis;  // Blink: dark time between flashes in a group
		uint16_t intervalMillis;  // Blink: dark time between groups
		uint8_t flashes;  // Blink: flashes in a group
		uint8_t lowLevel;  // Breathe: dimmest point
		uint8_t highLevel;  // Breathe: brightest point. Hold: the level held
		uint16_t rampMillis;  // Breathe: time from low to high. Hold: fade-in time
	};

	void setup();

	/*!
	 *  @brief Turns the LED on
	 */
	void on();

	/*!
	 *  @brief Turns the LED off
	 */
	void off();

	/*!
	 *  @brief Sets the LED level, 0 to 100 percent
	 */
	void setBrightness(float percent);

	/*!
	 *  @brief Blink the LED for [time]ms. *Can* cause lag
	 *  @param time Amount of ms to turn the LED on
	 */
	void blink(unsigned long time);

	/*!
	 *  @brief Show a pattern on the LED. *Can* cause lag
	 *  @param timeon Amount of ms to turn the LED on
	 *  @param timeoff Amount of ms to turn the LED off
	 *  @param times Amount of times to display the pattern
	 */
	void pattern(unsigned long timeon, unsigned long timeoff, int times);

	void update();

private:
	const Pattern& selectPattern() const;
	float levelAt(const Pattern& pattern, unsigned long elapsed) const;

	const Pattern* m_ActivePattern = nullptr;
	unsigned long m_PatternStart = 0;
	float m_LevelAtPatternStart = 0.0f;
	float m_Level = -1.0f;
	unsigned long m_LastUpdate = millis();

	uint8_t m_Pin = LED_PIN;
	bool m_Enabled = m_Pin >= 0 && m_Pin < LED_PIN_NONE;
	bool m_On = LED_INVERTED ? LOW : HIGH;
	bool m_Off = !m_On;

	Logging::Logger m_Logger = Logging::Logger("LEDManager");
};
}  // namespace SlimeVR

#endif
