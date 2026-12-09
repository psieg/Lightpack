/*
 * LedDeviceAdalight.cpp
 *
 *	Created on: 06.09.2011
 *		Author: Mike Shatohin (brunql)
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

#include "LedDeviceAdalight.hpp"
#include "Settings.hpp"
#include "debug.h"

using namespace SettingsScope;

LedDeviceAdalight::LedDeviceAdalight(const QString &portName, const int baudRate, QObject *parent)
	: AbstractLedDeviceSerial(portName, baudRate, parent)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "initialized";
}

LedDeviceAdalight::~LedDeviceAdalight()
{
	close();
}

int LedDeviceAdalight::maxLedsCount()
{
	return MaximumNumberOfLeds::Adalight;
}

void LedDeviceAdalight::requestFirmwareVersion()
{
	emit firmwareVersion(QStringLiteral("unknown (adalight device)"));
	ack(true);
}

void LedDeviceAdalight::updateDeviceSettings()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	AckBatch batch(this);
	m_colorSequence = Settings::getColorSequence(SupportedDevices::DeviceTypeAdalight);
	AbstractLedDevice::updateDeviceSettings();
}

void LedDeviceAdalight::resizeColorsBuffer(int buffSize)
{
	if (m_colorsBuffer.count() == buffSize)
		return;

	AbstractLedDeviceSerial::resizeColorsBuffer(buffSize);
	reinitBufferHeader(m_colorsBuffer.count());
}

void LedDeviceAdalight::reinitBufferHeader(int ledsCount)
{
	m_writeBufferHeader.clear();

	// Initialize buffer header
	const int ledsCountHi = ((ledsCount - 1) >> 8) & 0xff;
	const int ledsCountLo = (ledsCount - 1) & 0xff;

	m_writeBufferHeader.append(static_cast<char>('A'));
	m_writeBufferHeader.append(static_cast<char>('d'));
	m_writeBufferHeader.append(static_cast<char>('a'));
	m_writeBufferHeader.append(static_cast<char>(ledsCountHi));
	m_writeBufferHeader.append(static_cast<char>(ledsCountLo));
	m_writeBufferHeader.append(static_cast<char>(ledsCountHi ^ ledsCountLo ^ 0x55));
}
