/*
 * AbstractLedDeviceSerial.hpp
 *
 *	Created on: 06.09.2011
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

#include "AbstractLedDevice.hpp"
#include "colorspace_types.h"
#include <QTimer>
#include <QtSerialPort/QSerialPort>

/*!
	Shared base class for serial LED devices (Adalight, Ardulight).
	Monitors QSerialPort::errorOccurred and TX write progress so stalled or
	disconnected ports are purged, closed, and reported to LedDeviceManager
	for recovery instead of silently dropping frames forever.
*/
class AbstractLedDeviceSerial : public AbstractLedDevice
{
	Q_OBJECT
public:
	static constexpr int kDefaultWriteStallTimeoutMs = 2000;
	static constexpr int kDefaultFlushTimeoutMs = 250;

	AbstractLedDeviceSerial(const QString &portName, int baudRate, QObject *parent = nullptr);
	virtual ~AbstractLedDeviceSerial();

	int defaultLedsCount() override { return 25; }
	bool confirmsIoAsynchronously() const override { return true; }

public slots:
	void open() override;
	void close() override;
	void setColors(const QList<QRgb> &colors) override;
	void switchOffLeds() override;
	void setRefreshDelay(int value) override;
	void setColorDepth(int value) override;
	void setSmoothSlowdown(int value) override;
	void setColorSequence(const QString &value, bool updateColors = true) override;
	void updateWBAdjustments() override { AbstractLedDevice::updateWBAdjustments(); }
	void updateWBAdjustments(const QList<WBAdjustment> &coefs, bool updateColors = true) override;
	void updateLedEnabled() override { AbstractLedDevice::updateLedEnabled(); }
	void updateLedEnabled(const QList<bool> &enabled, bool updateColors = true) override;
	void writeLastWill();
	void writeLastWill(const bool force);

protected:
	virtual QSerialPort *createSerialPort();
	virtual bool openSerialPort(QSerialPort *port);
	virtual bool configureSerialPort(QSerialPort *port);
	virtual bool setSerialBaudRate(QSerialPort *port, int baudRate);
	virtual bool setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits);
	virtual bool setSerialDataTerminalReady(QSerialPort *port, bool set);
	virtual bool setSerialRequestToSend(QSerialPort *port, bool set);
	virtual QSerialPort::SerialPortError serialPortError(const QSerialPort *port) const;
	virtual void clearSerialError(QSerialPort *port);
	virtual void clearSerialOutput(QSerialPort *port);
	virtual bool waitForSerialBytesWritten(QSerialPort *port, int msecs);
	virtual void resizeColorsBuffer(int buffSize);
	virtual void applyProtocolColorAdjustments(QList<StructRgb> &colors);

	void setWriteStallTimeoutMs(int timeoutMs) { m_writeStallTimeoutMs = timeoutMs; }
	void closeSerialPort(bool sendLastWill, bool clearOutput = true);

	QByteArray m_writeBufferHeader;
	QByteArray m_writeBuffer;
	QString m_portName;
	int m_baudRate{ 0 };

private slots:
	void onSerialError(quint64 generation, QSerialPort::SerialPortError error);
	void onBytesWritten(qint64 bytes);
	void onWriteStallTimeout();

private:
	void handleSerialFailure(const QString &reason);
	void confirmTxIfNeeded();
	void flushSerialOutput(QSerialPort *port, int timeoutMs);
	bool writeColors(const QList<QRgb> &colors, bool force = false);
	bool writeBuffer(const QByteArray &buff, bool force = false);

	QSerialPort *m_serialDevice{ nullptr };
	QTimer *m_lastWillTimer{ nullptr };
	QTimer *m_writeStallTimer{ nullptr };
	int m_writeStallTimeoutMs{ kDefaultWriteStallTimeoutMs };
	quint64 m_portGeneration{ 0 };
	bool m_confirmedTxSinceOpen{ false };
	bool m_isClosing{ false };
	bool m_loggedMaxLedsClamp{ false };

	friend class LedDeviceManagerTest;
};
