/*
 * LedDeviceAdalight.hpp
 *
 *	Created on: 17.04.2011
 *		Author: Timur Sattarov && Mike Shatohin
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

#pragma once

#include "AbstractLedDeviceSerial.hpp"

class LedDeviceAdalight : public AbstractLedDeviceSerial
{
	Q_OBJECT
public:
	LedDeviceAdalight(const QString &portName, const int baudRate, QObject *parent = nullptr);
	~LedDeviceAdalight() override;
	QString name() const override { return QStringLiteral("adalight"); }
	int maxLedsCount() override;

public slots:
	void requestFirmwareVersion() override;
	void updateDeviceSettings(bool updateColors = true) override;

protected:
	void resizeColorsBuffer(int buffSize) override;

private:
	void reinitBufferHeader(int ledsCount);
};
