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
#pragma once

#include "BQ24195.h"
#include "globals.h"
#include "logging/Logger.h"

namespace SlimeVR {
class ChargerMonitor {
public:
	explicit ChargerMonitor(uint8_t interruptPin)
		: m_InterruptPin(interruptPin) {}

	void setup();

	void update();

	void turnFETOff();

	// True once the charger has confirmed power on USB or the stack contacts
	bool hasInputPower() const { return m_InputPower == InputPower::Present; }

	// Switches off the supply to the tracker stacked on top of this one.
	// Call before the processor powers down or sleeps: the switch keeps its
	// last state while the processor is off.
	void stopFeedingNextTracker();

private:
	enum class InputPower : uint8_t { Unknown, Absent, Present };
	enum class ChargeState : uint8_t { Idle, Waiting, Charging, Complete, Blocked };

	bool applySettings(bool chargingAllowed);
	void pollCharger(unsigned long time);
	void inputPowerArrived(unsigned long time);
	void inputPowerLost();
	ChargeState readChargeState(int systemStatus, unsigned long time);
	bool nextTrackerShouldBeFed(unsigned long time) const;
	void retryUsbPdIfNeeded(unsigned long time);
	void publish(unsigned long time);

	uint8_t m_InterruptPin;

	bool m_SettingsApplied = false;
	unsigned long m_LastSettingsAttempt = 0;
	unsigned long m_LastPoll = 0;

	InputPower m_InputPower = InputPower::Unknown;
	uint8_t m_PollsWithoutPower = 0;
	uint8_t m_FailedPolls = 0;
	bool m_RanWithoutPower = false;

	ChargeState m_ChargeState = ChargeState::Idle;
	bool m_ChargingAllowed = false;
	bool m_CompletedSincePowerArrived = false;
	bool m_InputFault = false;
	unsigned long m_NotChargingSince = 0;

	unsigned long m_LastPdRestart = 0;
	uint8_t m_PdRestartsLeft = 0;

	Logging::Logger m_Logger = Logging::Logger("ChargerMonitor");
};
}  // namespace SlimeVR
