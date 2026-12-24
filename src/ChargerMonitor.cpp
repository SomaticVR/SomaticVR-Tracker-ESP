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

#include "ChargerMonitor.h"

#include "GlobalVars.h"
#include "USBPDMonitor.h"
#include "status/Status.h"

extern SlimeVR::USBPDMonitor usbPDMonitor;

namespace SlimeVR {
namespace {
// Charger settings; change values here, not in the code below.
constexpr float inputCurrentLimitAmps = 1.5f;
constexpr float inputVoltageLimitVolts = 4.36f;
constexpr float minimumSystemVolts = 3.3f;
constexpr float chargeVolts = 4.2f;
constexpr float chargeCurrentAmps = 1.0f;
// full tracker starts a top-up charge only after dropping
// this far below the charge voltage.
constexpr float rechargeThresholdVolts = 0.3f;
constexpr int thermalRegulationCelsius = 60;

constexpr unsigned long pollIntervalMillis = 250;
constexpr unsigned long settingsRetryMillis = 2000;
// After start-up every tracker feeds the one above it in the stack
// for this long, so all wake up before charging starts at the bottom.
constexpr unsigned long stackWakeMillis = 5000;
// Power counts as lost only after this many polls in a row.
constexpr uint8_t pollsToConfirmPowerLoss = 3;
// A charger that cannot be read for this many polls is treated as blocked.
constexpr uint8_t failedPollsBeforeBlocked = 20;
// A tracker that has power but is not charging after this long is blocked
// (battery too hot or cold, timer expired) and lets the stack carry on.
constexpr unsigned long blockedAfterMillis = 15000;

// Stack policy: a tracker feeds the one above it once it has finished.
// These two decide the cases the old code got stuck in.
constexpr bool keepFeedingDuringTopUp = true;
constexpr bool feedWhenBlocked = true;

constexpr unsigned long usbPdRestartIntervalMillis = 3000;
constexpr uint8_t usbPdRestartLimit = 3;
constexpr uint16_t usbPdFiveVolts = 100;  // in 50 mV units

// System status register
constexpr int powerGoodBit = 0x04;
constexpr int chargeStateMask = 0x30;
// Fault register
constexpr int chargeFaultMask = 0x30;
constexpr int batteryOverVoltageBit = 0x08;
constexpr int temperatureFaultMask = 0x07;
}  // namespace

void ChargerMonitor::setup() {
	m_Logger.info("Setting up Charger interface...");
	pinMode(m_InterruptPin, INPUT_PULLUP);
	pinMode(PIN_CHRG_DONE, OUTPUT);
	digitalWrite(PIN_CHRG_DONE, LOW);

	// Charging stays off while the stack wakes up
	m_SettingsApplied = applySettings(false);
	m_LastSettingsAttempt = millis();
	if (!m_SettingsApplied) {
		m_Logger.warn("Charger setup failed, will retry");
	}

	// Do the initial pull of the state
	pollCharger(millis());
}

bool ChargerMonitor::applySettings(bool chargingAllowed) {
	bool ok = PMIC.begin();
	ok = ok && PMIC.setInputCurrentLimit(inputCurrentLimitAmps);
	ok = ok && PMIC.setInputVoltageLimit(inputVoltageLimitVolts);
	ok = ok && PMIC.setMinimumSystemVoltage(minimumSystemVolts);
	ok = ok && PMIC.setChargeVoltage(chargeVolts);
	ok = ok && PMIC.setRechargeThreshold(rechargeThresholdVolts);
	ok = ok && PMIC.setThermalRegulationTemperature(thermalRegulationCelsius);
	ok = ok && PMIC.setChargeCurrent(chargeCurrentAmps);
	// Without this the charger falls back to its own defaults (2 A) after 40 s
	ok = ok && PMIC.disableWatchdog();
	// enableCharge() also turns charge termination on. 
	// A charge started without it never reports done.
	ok = ok && (chargingAllowed ? PMIC.enableCharge() : PMIC.disableCharge());
	if (ok) {
		m_ChargingAllowed = chargingAllowed;
	}
	return ok;
}

void ChargerMonitor::update() {
	const unsigned long time = millis();

	// NEVER leave the charger on its power-on defaults
	if (!m_SettingsApplied && time - m_LastSettingsAttempt >= settingsRetryMillis) {
		m_LastSettingsAttempt = time;
		m_SettingsApplied = applySettings(time >= stackWakeMillis);
		if (m_SettingsApplied) {
			m_Logger.info("Charger settings applied");
		}
	}

	if (time - m_LastPoll < pollIntervalMillis) {
		return;
	}
	pollCharger(time);
}

void ChargerMonitor::pollCharger(unsigned long time) {
	m_LastPoll = time;

	const int systemStatus = PMIC.systemStatus();
	if (systemStatus < 0) {
		// A failed read says nothing about the power. Keep the last state.
		if (m_FailedPolls < UINT8_MAX) {
			m_FailedPolls++;
		}
		if (m_FailedPolls == failedPollsBeforeBlocked) {
			m_Logger.warn("Charger is not answering");
			m_SettingsApplied = false;
		}
		publish(time);
		return;
	}
	m_FailedPolls = 0;

	if (systemStatus & powerGoodBit) {
		m_PollsWithoutPower = 0;
		if (m_InputPower != InputPower::Present) {
			inputPowerArrived(time);
		}
	} else if (m_InputPower == InputPower::Present) {
		if (++m_PollsWithoutPower < pollsToConfirmPowerLoss) {
			return;
		}
		inputPowerLost();
	} else {
		m_InputPower = InputPower::Absent;
		m_RanWithoutPower = true;
	}

	if (m_InputPower == InputPower::Present) {
		// Charging starts when the stack has had time to wake up
		if (!m_ChargingAllowed && time >= stackWakeMillis && m_SettingsApplied) {
			m_SettingsApplied = applySettings(true);
			m_NotChargingSince = time;
		}
		m_ChargeState = readChargeState(systemStatus, time);
		if (m_ChargeState == ChargeState::Complete) {
			m_CompletedSincePowerArrived = true;
		}
		retryUsbPdIfNeeded(time);
	} else {
		m_ChargeState = ChargeState::Idle;
	}

	publish(time);
}

void ChargerMonitor::inputPowerArrived(unsigned long time) {
	m_InputPower = InputPower::Present;
	m_PollsWithoutPower = 0;
	m_CompletedSincePowerArrived = false;
	m_InputFault = false;
	m_NotChargingSince = time;

	// The charger resets its input limit when power is connected, and a
	// tracker that was already running has charging switched off. Apply
	// everything again, the same as a start on the charger.
	m_SettingsApplied = applySettings(time >= stackWakeMillis);
	m_LastSettingsAttempt = time;
	m_Logger.info("Input power connected");

	// USB PD was set up with nothing attached. Allow it a few restarts.
	if (m_RanWithoutPower) {
		m_RanWithoutPower = false;
		m_PdRestartsLeft = usbPdRestartLimit;
		m_LastPdRestart = time - usbPdRestartIntervalMillis;
	}
}

void ChargerMonitor::inputPowerLost() {
	m_InputPower = InputPower::Absent;
	m_RanWithoutPower = true;
	m_PdRestartsLeft = 0;
	m_CompletedSincePowerArrived = false;
	m_Logger.info("Input power removed");
}

ChargerMonitor::ChargeState
ChargerMonitor::readChargeState(int systemStatus, unsigned long time) {
	// First read: what happened since the last poll. Second: what is wrong now.
	const int pastFaults = PMIC.faultStatus();
	const int faults = PMIC.faultStatus();
	if (pastFaults > 0 && pastFaults != faults) {
		m_Logger.debug("Charger reported a passing fault: 0x%02x", pastFaults);
	}
	if (faults < 0) {
		return m_ChargeState;
	}

	const int chargeFault = faults & chargeFaultMask;
	const bool wasFaulted = m_ChargeState == ChargeState::Blocked;
	if (chargeFault != NO_CHARGE_FAULT || (faults & batteryOverVoltageBit)) {
		if (!wasFaulted) {
			m_Logger.warn("Charger fault: 0x%02x", faults);
		}
		m_InputFault = chargeFault == INPUT_OVER_VOLTAGE;
		return ChargeState::Blocked;
	}
	m_InputFault = false;

	switch (systemStatus & chargeStateMask) {
		case CHARGE_TERMINATION_DONE:
			return ChargeState::Complete;
		case PRE_CHARGING:
		case FAST_CHARGING:
			m_NotChargingSince = time;
			return ChargeState::Charging;
		default:
			break;
	}

	// Power is good and the charger is idle
	if (!m_ChargingAllowed) {
		return ChargeState::Idle;
	}
	if (time - m_NotChargingSince < blockedAfterMillis) {
		return ChargeState::Waiting;
	}
	if (!wasFaulted) {
		m_Logger.warn(
			"Not charging with power connected, temperature fault bits: 0x%02x",
			faults & temperatureFaultMask
		);
	}
	return ChargeState::Blocked;
}

bool ChargerMonitor::nextTrackerShouldBeFed(unsigned long time) const {
	if (m_FailedPolls >= failedPollsBeforeBlocked) {
		return feedWhenBlocked;
	}
	if (m_InputPower != InputPower::Present) {
		return false;
	}
	if (time < stackWakeMillis) {
		return true;
	}
	switch (m_ChargeState) {
		case ChargeState::Complete:
			return true;
		case ChargeState::Blocked:
			return feedWhenBlocked && !m_InputFault;
		case ChargeState::Charging:
		case ChargeState::Waiting:
			return keepFeedingDuringTopUp && m_CompletedSincePowerArrived;
		default:
			return false;
	}
}

void ChargerMonitor::retryUsbPdIfNeeded(unsigned long time) {
	if (m_PdRestartsLeft == 0 || time - m_LastPdRestart < usbPdRestartIntervalMillis) {
		return;
	}
	if (usbPDMonitor.getVoltage() > usbPdFiveVolts) {
		m_PdRestartsLeft = 0;
		return;
	}
	m_PdRestartsLeft--;
	m_LastPdRestart = time;
	usbPDMonitor.reinit();
}

void ChargerMonitor::publish(unsigned long time) {
	const bool powered = m_InputPower == InputPower::Present;
	const bool wakingStack = powered && time < stackWakeMillis;
	const bool charging = powered && !wakingStack
					   && (m_ChargeState == ChargeState::Charging
						   || m_ChargeState == ChargeState::Waiting);
	const bool complete
		= powered && (wakingStack || m_ChargeState == ChargeState::Complete);

	statusManager.setStatus(Status::BATTERY_CHARGING, charging);
	statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, complete);
	digitalWrite(PIN_CHRG_DONE, nextTrackerShouldBeFed(time) ? HIGH : LOW);
}

void ChargerMonitor::stopFeedingNextTracker() { digitalWrite(PIN_CHRG_DONE, LOW); }

void ChargerMonitor::turnFETOff() {
	PMIC.disableWatchdog();
	PMIC.disableBATFET();
}
}  // namespace SlimeVR
