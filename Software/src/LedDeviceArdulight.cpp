/*
 * LedDeviceAdalight.cpp
 *
 *	Created on: 08.11.2011
 *		Author: Isupov Andrei
 *		Project: Lightpack
 *
 *	Lightpack is very simple implementation of the backlight for a laptop
 *
 *	Copyright (c) 2011 Mike Shatohin, mikeshatohin [at] gmail.com
 *
 *	Lightpack is free software: you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Lightpack is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "LedDeviceArdulight.hpp"
#include "PrismatikMath.hpp"
#include "Settings.hpp"
#include "debug.h"

using namespace SettingsScope;

LedDeviceArdulight::LedDeviceArdulight(const QString &portName, const int baudRate, QObject *parent)
	: AbstractLedDeviceSerial(portName, baudRate, parent)
{
	m_writeBufferHeader.append(static_cast<char>(255));
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "initialized";
}

LedDeviceArdulight::~LedDeviceArdulight()
{
	close();
}

int LedDeviceArdulight::maxLedsCount()
{
	return MaximumNumberOfLeds::Ardulight;
}

void LedDeviceArdulight::requestFirmwareVersion()
{
	emit firmwareVersion(QStringLiteral("unknown (ardulight device)"));
	ack(true);
}

void LedDeviceArdulight::updateDeviceSettings(bool updateColors)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "updateColors:" << updateColors;

	AckBatch batch(this);
	m_colorSequence = Settings::getColorSequence(SupportedDevices::DeviceTypeArdulight);
	AbstractLedDevice::updateDeviceSettings(updateColors);
}

void LedDeviceArdulight::applyProtocolColorAdjustments(QList<StructRgb> &colors)
{
	for (int i = 0; i < colors.count(); i++) {
		PrismatikMath::maxCorrection(254, colors[i]);
	}
}
