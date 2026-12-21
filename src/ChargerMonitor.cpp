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
#include "status/Status.h"
#include "USBPDMonitor.h"

extern SlimeVR::USBPDMonitor usbPDMonitor;

namespace SlimeVR {
// Sets the charger's recharge threshold to 300 mV below the charge voltage
// (REG04 bit 0). The chip default is 100 mV. The library has no call for
// this, so the register is read and written directly.
static bool setRechargeThreshold300mV() {
	Wire.beginTransmission(0x6B);
	Wire.write(0x04);
	if (Wire.endTransmission(true) != 0) {
		return false;
	}
	if (Wire.requestFrom(static_cast<uint16_t>(0x6B), static_cast<uint8_t>(1), true)
		!= 1) {
		return false;
	}
	uint8_t value = Wire.read();

	Wire.beginTransmission(0x6B);
	Wire.write(0x04);
	Wire.write(value | 0x01);
	return Wire.endTransmission(true) == 0;
}

void ChargerMonitor::setup() {
	m_Logger.info("Setting up Charger interface...");
	pinMode(m_Pin, INPUT_PULLUP);
	pinMode(PIN_CHRG_DONE, OUTPUT);

	if (!PMIC.begin()) {
		isSetup = false;
		m_Logger.warn("Failed to initialize PMIC!");
	} else {
		isSetup = true;
	}

	// Set the input current limit to 2 A and the overload input voltage to 3.88 V
	if (!PMIC.setInputCurrentLimit(1.5)) {
		isSetup = false;
		m_Logger.warn("Error in set input current limit");
	}

	if (!PMIC.setInputVoltageLimit(4.36)) {
		isSetup = false;
		m_Logger.warn("Error in set input voltage limit");
	}

	// set the minimum voltage used to feeding the module embed on Board
	if (!PMIC.setMinimumSystemVoltage(3.3)) {
		isSetup = false;
		m_Logger.warn("Error in set minimum system volage");
	}

	// Set the desired charge voltage to 4.2 V
	if (!PMIC.setChargeVoltage(4.2)) {
		isSetup = false;
		m_Logger.warn("Error in set charge volage");
	}

	// Recharge only when the battery falls 300 mV below the charge voltage
	// (default is 100 mV), so a full tracker tops up less often.
	if (!setRechargeThreshold300mV()) {
		m_Logger.warn("Error in set recharge threshold");
	} else {
		m_Logger.info("Recharge threshold set to 300 mV");
	}

	// Set the max die temperature for thermal current regulation in deg C
	// only works for 60, 80, 100, 120 degrees C
	if (!PMIC.setThermalRegulationTemperature(60)) {
		isSetup = false;
		m_Logger.warn("Error in set thermal regulation");
	}
	// Set the charge current to 1000 mA
	// the charge current should be defined as maximum at (C for hour)/1h
	// to avoid battery explosion (for example for a 750 mAh battery set to 0.750 A)
	if (!PMIC.setChargeCurrent(1.0)) {
		isSetup = false;
		m_Logger.warn("Error in set charge current");
	}

	if (!PMIC.disableCharge()) {
		isSetup = false;
		m_Logger.warn("Error disabling Charge mode");
	}

	if (!PMIC.disableWatchdog()) {
		isSetup = false;
		m_Logger.warn("Error disabling Watchdog");
	}

	if (!isSetup) {
		isSetup = false;
		m_Logger.warn("Charger Setup Failed");
	}

	statusManager.setStatus(Status::BATTERY_CHARGING, false);
	statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, true);
	digitalWrite(PIN_CHRG_DONE, HIGH);

	// Do the initial pull of the state
	update();
}

void ChargerMonitor::update() {
	if (isSetup) {
		unsigned long time = millis();
		unsigned long diff = time - m_LastUpdate;

		// Don't tick the ChargerManager *too* often, unless an Interrupt occurred
		if ((diff < 250) || (digitalRead(PIN_CHARGER_INT) == LOW)
			|| (time < POWERTESTSTARTUPTIME)) {
			return;
		}
		
		m_LastUpdate = time;
		if (PMIC.isPowerGood() && time >= POWERTESTSTARTUPTIME) {
			digitalWrite(PIN_ENABLE_LATCH, HIGH);

			// Power has just appeared, or this is the first pass after boot.
			// Re-apply the charge settings so termination is on, the same as
			// a cold boot on the charger.
			if (!m_PowerWasGood) {
				m_PowerWasGood = true;
				if (!PMIC.setInputCurrentLimit(1.5)) {
					m_Logger.warn("Error in set input current limit on power good");
				}
				if (!PMIC.enableCharge()) {
					m_Logger.warn("Error enabling Charge mode on power good");
				}
				m_Logger.info("Power good: charge settings re-applied");

				// If the tracker was already running on battery when power
				// arrived, allow up to 3 USB PD restarts (done just below).
				if (m_SeenNoPower) {
					m_SeenNoPower = false;
					m_PDRetriesLeft = 3;
					m_LastPDReinit = 0;
				}
			}
			// USB PD: restart negotiation until it reports more than 5 V,
			// at most 3 tries, 3 seconds apart. 100 means 5 V (50 mV units).
			if (m_PDRetriesLeft > 0 && time - m_LastPDReinit > 3000) {
				if (usbPDMonitor.getVoltage() > 100) {
					m_PDRetriesLeft = 0;
				} else {
					m_PDRetriesLeft--;
					m_LastPDReinit = time;
					usbPDMonitor.reinit();
				}
			}


			// getChargeFault() returns the charge fault state, the fault could be:
			//   - Thermal shutdown: occurs if internal junction temperature exceeds
			//     the preset limit;
			//   - input over voltage: occurs if VBUS voltage exceeds 18 V;
			//   - charge safety timer expiration: occurs if the charge timer expires.
			switch (PMIC.getChargeFault()) {
				case INPUT_OVER_VOLTAGE:
					m_Logger.warn("Input over voltage fault occurred");
					statusManager.setStatus(Status::BATTERY_CHARGING, false);
					statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, false);
					digitalWrite(PIN_CHRG_DONE, LOW);
					break;
				case THERMAL_SHUTDOWN:
					m_Logger.warn("Thermal shutdown occurred");
					statusManager.setStatus(Status::BATTERY_CHARGING, false);
					statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, false);
					digitalWrite(PIN_CHRG_DONE, LOW);
					break;
				case CHARGE_SAFETY_TIME_EXPIRED:
					m_Logger.warn("Charge safety timer expired");
					statusManager.setStatus(Status::BATTERY_CHARGING, false);
					statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, false);
					digitalWrite(PIN_CHRG_DONE, LOW);
					break;
				case NO_CHARGE_FAULT:
					switch (PMIC.chargeStatus()) {
						case NOT_CHARGING:
							if (!PMIC.enableCharge()) {
								m_Logger.warn("Error enabling Charge mode");
								statusManager.setStatus(
									Status::BATTERY_CHARGING,
									false
								);
							} else {
								statusManager.setStatus(Status::BATTERY_CHARGING, true);
							}
							statusManager.setStatus(
								Status::BATTERY_CHARGE_COMPLETE,
								false
							);
							digitalWrite(PIN_CHRG_DONE, LOW);
							break;
						case PRE_CHARGING:
						case FAST_CHARGING:
							statusManager.setStatus(Status::BATTERY_CHARGING, true);
							statusManager.setStatus(
								Status::BATTERY_CHARGE_COMPLETE,
								false
							);
							digitalWrite(PIN_CHRG_DONE, LOW);
							break;
						case CHARGE_TERMINATION_DONE:
							// if (!PMIC.disableCharge())
							//     m_Logger.warn("Error disabling Charge mode");
							statusManager.setStatus(Status::BATTERY_CHARGING, false);
							statusManager.setStatus(
								Status::BATTERY_CHARGE_COMPLETE,
								true
							);
							digitalWrite(PIN_CHRG_DONE, HIGH);
							break;
						default:
							statusManager.setStatus(Status::BATTERY_CHARGING, false);
							statusManager.setStatus(
								Status::BATTERY_CHARGE_COMPLETE,
								false
							);
							digitalWrite(PIN_CHRG_DONE, LOW);
							break;
					}
					break;
				default:
					break;
			}
		} else {
			statusManager.setStatus(Status::BATTERY_CHARGING, false);
			statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, false);
			digitalWrite(PIN_CHRG_DONE, LOW);
			m_PowerWasGood = false;
			m_SeenNoPower = true;
			m_PDRetriesLeft = 0;
		}

		// The isBatteryInOverVoltage() returns if battery over-voltage fault occurs.
		// When battery over voltage occurs, the charger device immediately disables
		// charge and sets the battery fault bit, in fault register, to high.
		if (PMIC.isBatteryInOverVoltage()) {
			m_Logger.warn("Error: battery over voltage fault");
			statusManager.setStatus(Status::BATTERY_CHARGING, false);
			statusManager.setStatus(Status::BATTERY_CHARGE_COMPLETE, false);
			digitalWrite(PIN_CHRG_DONE, LOW);
		}

		int batTempfault = PMIC.hasBatteryTemperatureFault();
		switch (batTempfault) {
			case NO_TEMPERATURE_FAULT:
				// m_Logger.warn("No temperature fault");
				break;
			case LOWER_THRESHOLD_TEMPERATURE_FAULT:
				m_Logger.warn("Lower threshold Battery temperature fault");
				break;
			case HIGHER_THRESHOLD_TEMPERATURE_FAULT:
				m_Logger.warn("Higher threshold Battery temperature fault");
				break;
			default:
				break;
		}
	}
}

void ChargerMonitor::turnFETOff() {
	if (isSetup) {
		PMIC.disableWatchdog();
		PMIC.disableBATFET();
	}
}
}  // namespace SlimeVR
