/*
* ZoneConfiguration.cpp
*
*	Created on: 16.2.2017
*		Project: Prismatik
*
*	Copyright (c) 2017 Patrick Siegler
*
*	Lightpack is an open-source, USB content-driving ambient lighting
*	hardware.
*
*	Prismatik is a free, open-source software: you can redistribute it and/or
*	modify it under the terms of the GNU General Public License as published
*	by the Free Software Foundation, either version 2 of the License, or
*	(at your option) any later version.
*
*	Prismatik and Lightpack files is distributed in the hope that it will be
*	useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
*	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
*	General Public License for more details.
*
*	You should have received a copy of the GNU General Public License
*	along with this program.	If not, see <http://www.gnu.org/licenses/>.
*
*/

#include "WizardPageUsingDevice.hpp"
#include "AbstractLedDevice.hpp"
#include "SettingsDefaults.hpp"
#include "types.h"


WizardPageUsingDevice::WizardPageUsingDevice(bool isInitFromSettings, const QSharedPointer<TransientSettings> &ts, QWidget *parent) :
QWizardPage(parent),
SettingsAwareTrait(isInitFromSettings, ts)
{
}

WizardPageUsingDevice::~WizardPageUsingDevice()
{
}

void WizardPageUsingDevice::resetDeviceSettings()
{
	AbstractLedDevice * const ledDevice = device();
	if (!ledDevice)
		return;

	QList<WBAdjustment> adjustments;
	const int numOfLeds = ledDevice->maxLedsCount();
	adjustments.reserve(numOfLeds);

	for (int led = 0; led < numOfLeds; ++led) {
		WBAdjustment wba;
		wba.red = 1.0;
		wba.green = 1.0;
		wba.blue = 1.0;
		adjustments.append(wba);
	}

	ledDevice->updateWBAdjustments(adjustments);
	ledDevice->updateLedEnabled(QList<bool>(), false);
	ledDevice->setBrightness(SettingsScope::Profile::Device::BrightnessDefault);
	ledDevice->setSmoothSlowdown(SettingsScope::Profile::Device::SmoothDefault);
	ledDevice->setGamma(SettingsScope::Profile::Device::GammaDefault);
	ledDevice->setMinimumLuminosityThresholdEnabled(false);
}

AbstractLedDevice * WizardPageUsingDevice::device()
{
	return _transSettings ? _transSettings->ledDevice.data() : nullptr;
}

void WizardPageUsingDevice::turnLightOn(int id)
{
	AbstractLedDevice * const ledDevice = device();
	if (!ledDevice)
		return;

	QList<QRgb> lights;
	lights.reserve(_transSettings->ledCount);
	for (int i = 0; i < _transSettings->ledCount; i++)
	{
		if (i == id)
			lights.append(qRgb(255, 255, 255));
		else
			lights.append(0);
	}
	ledDevice->setColors(lights);
}

void WizardPageUsingDevice::turnLightsOn(QRgb color)
{
	AbstractLedDevice * const ledDevice = device();
	if (!ledDevice)
		return;

	QList<QRgb> lights;
	lights.reserve(_transSettings->ledCount);
	for (int i = 0; i < _transSettings->ledCount; i++)
	{
		if (_transSettings->zoneEnabled.value(i, false))
			lights.append(color);
		else
			lights.append(0);
	}
	ledDevice->setColors(lights);
}

void WizardPageUsingDevice::turnLightsOff()
{
	AbstractLedDevice * const ledDevice = device();
	if (!ledDevice)
		return;

	QList<QRgb> lights;
	lights.reserve(_transSettings->ledCount);
	for (int i = 0; i < _transSettings->ledCount; i++)
	{
		lights.append(0);
	}
	ledDevice->setColors(lights);
}

void WizardPageUsingDevice::turnLightsOff(int value)
{
	Q_UNUSED(value)
	turnLightsOff();
}
