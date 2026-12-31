/*
 * AbstractLedDeviceSerial.cpp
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

#include "AbstractLedDeviceSerial.hpp"
#include "debug.h"
#include <QElapsedTimer>
#include <QScopedValueRollback>
#include <QtSerialPort/QSerialPortInfo>
#include <chrono>

AbstractLedDeviceSerial::AbstractLedDeviceSerial(const QString &portName, int baudRate, QObject *parent)
	: AbstractLedDevice(parent)
	, m_portName(portName)
	, m_baudRate(baudRate)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	m_lastWillTimer = new QTimer(this);
	m_lastWillTimer->setTimerType(Qt::PreciseTimer);
	connect(m_lastWillTimer, &QTimer::timeout, this, qOverload<>(&AbstractLedDeviceSerial::writeLastWill));

	m_writeStallTimer = new QTimer(this);
	m_writeStallTimer->setSingleShot(true);
	connect(m_writeStallTimer, &QTimer::timeout, this, &AbstractLedDeviceSerial::onWriteStallTimeout);
}

AbstractLedDeviceSerial::~AbstractLedDeviceSerial()
{
	// Do not call virtual close()/writeLastWill()/clearSerialOutput() after derived vtables are torn down.
	closeSerialPort(false, false);
}

void AbstractLedDeviceSerial::close()
{
	closeSerialPort(true);
}

void AbstractLedDeviceSerial::closeSerialPort(bool sendLastWill, bool clearOutput)
{
	QScopedValueRollback<bool> closingGuard(m_isClosing, true);

	if (m_writeStallTimer)
		m_writeStallTimer->stop();

	if (m_lastWillTimer && m_lastWillTimer->isActive()) {
		m_lastWillTimer->stop();
		if (sendLastWill && m_serialDevice != nullptr && m_serialDevice->isOpen())
			writeLastWill(true);
	}

	if (m_writeStallTimer)
		m_writeStallTimer->stop();
	if (m_lastWillTimer)
		m_lastWillTimer->stop();

	m_confirmedTxSinceOpen = false;
	++m_portGeneration;

	if (m_serialDevice == nullptr)
		return;

	disconnect(m_serialDevice, nullptr, this, nullptr);

	if (m_serialDevice->isOpen()) {
		if (sendLastWill)
			flushSerialOutput(m_serialDevice, kDefaultFlushTimeoutMs);
		else if (clearOutput)
			clearSerialOutput(m_serialDevice);
		m_serialDevice->close();
	}

	// Always replace QSerialPort on close: Qt 6's Windows backend leaves
	// writeChunkBuffer populated across close(), which would keep bytesToWrite() > 0.
	delete m_serialDevice;
	m_serialDevice = nullptr;
}

void AbstractLedDeviceSerial::setColors(const QList<QRgb> &colors)
{
	const bool ok = writeColors(colors);
	ack(ok);
}

bool AbstractLedDeviceSerial::writeColors(const QList<QRgb> &colors, bool force)
{
	// Save colors for showing changes of the brightness
	const int maxLeds = qMax(0, maxLedsCount());
	if (colors.size() > maxLeds) {
		if (!m_loggedMaxLedsClamp) {
			qCritical() << Q_FUNC_INFO << "colors.count() > maxLedsCount()" << colors.size() << ">" << maxLeds;
			m_loggedMaxLedsClamp = true;
		}
		m_colorsSaved = colors.mid(0, maxLeds);
	} else {
		if (&colors != &m_colorsSaved) {
			m_loggedMaxLedsClamp = false;
			m_colorsSaved = colors;
		}
	}

	const int ledCount = static_cast<int>(m_colorsSaved.size());
	resizeColorsBuffer(ledCount);

	applyColorModifications(m_colorsSaved, m_colorsBuffer);
	applyDithering(m_colorsBuffer, 8);
	applyProtocolColorAdjustments(m_colorsBuffer);

	m_writeBuffer.clear();
	m_writeBuffer.append(m_writeBufferHeader);

	const int bufferCount = static_cast<int>(m_colorsBuffer.size());
	for (int i = 0; i < bufferCount; i++) {
		const StructRgb color = m_colorsBuffer[i];

		if (m_colorSequence == QStringLiteral("RBG")) {
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.g);
		} else if (m_colorSequence == QStringLiteral("BRG")) {
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.g);
		} else if (m_colorSequence == QStringLiteral("BGR")) {
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.r);
		} else if (m_colorSequence == QStringLiteral("GRB")) {
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.b);
		} else if (m_colorSequence == QStringLiteral("GBR")) {
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.r);
		} else {
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.b);
		}
	}

	return writeBuffer(m_writeBuffer, force);
}

void AbstractLedDeviceSerial::switchOffLeds()
{
	const int maxLeds = qMax(0, maxLedsCount());
	const int count = qMin(static_cast<int>(m_colorsSaved.size()), maxLeds);
	m_colorsSaved.clear();
	m_colorsSaved.reserve(count);

	for (int i = 0; i < count; i++)
		m_colorsSaved << 0;

	resizeColorsBuffer(count);

	m_writeBuffer.clear();
	m_writeBuffer.append(m_writeBufferHeader);

	for (int i = 0; i < count; i++) {
		m_writeBuffer.append(static_cast<char>(0))
						.append(static_cast<char>(0))
						.append(static_cast<char>(0));
	}

	const bool ok = writeBuffer(m_writeBuffer, true);
	if (ok) {
		flushSerialOutput(m_serialDevice, kDefaultFlushTimeoutMs);
		if (m_serialDevice != nullptr && m_serialDevice->isOpen()) {
			if (m_serialDevice->bytesToWrite() > 0) {
				if (m_writeStallTimer && !m_writeStallTimer->isActive())
					m_writeStallTimer->start(m_writeStallTimeoutMs);
			} else {
				if (m_writeStallTimer)
					m_writeStallTimer->stop();
				if (!m_writeBuffer.isEmpty())
					confirmTxIfNeeded();
			}
		}
	}
	ack(ok);
}

void AbstractLedDeviceSerial::setRefreshDelay(int /*value*/)
{
	ack(true);
}

void AbstractLedDeviceSerial::setColorDepth(int /*value*/)
{
	ack(true);
}

void AbstractLedDeviceSerial::setSmoothSlowdown(int /*value*/)
{
	ack(true);
}

void AbstractLedDeviceSerial::setColorSequence(const QString &value, bool updateColors)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << value << "updateColors:" << updateColors;

	m_colorSequence = value;
	if (updateColors)
		setColors(m_colorsSaved);
	else
		ack(true);
}

void AbstractLedDeviceSerial::updateWBAdjustments(const QList<WBAdjustment> &coefs, bool updateColors)
{
	const int maxLeds = qMax(0, maxLedsCount());
	AbstractLedDevice::updateWBAdjustments(coefs.size() > maxLeds ? coefs.mid(0, maxLeds) : coefs, updateColors);
}

void AbstractLedDeviceSerial::updateLedEnabled(const QList<bool> &enabled, bool updateColors)
{
	const int maxLeds = qMax(0, maxLedsCount());
	AbstractLedDevice::updateLedEnabled(enabled.size() > maxLeds ? enabled.mid(0, maxLeds) : enabled, updateColors);
}

void AbstractLedDeviceSerial::open()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << sender();

	closeSerialPort(false);

	m_serialDevice = createSerialPort();
	if (m_serialDevice == nullptr) {
		emit openDeviceSuccess(false);
		return;
	}

	bool ok = openSerialPort(m_serialDevice);
	if (ok) {
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Serial device" << m_serialDevice->portName() << "open";
		ok = configureSerialPort(m_serialDevice);
		if (!ok)
			closeSerialPort(false);
	} else {
		qWarning() << Q_FUNC_INFO << "Serial device" << m_serialDevice->portName()
				   << "open fail. Error" << static_cast<int>(m_serialDevice->error())
				   << m_serialDevice->errorString();
		DEBUG_OUT << Q_FUNC_INFO << "Available ports:";
		const QList<QSerialPortInfo> availPorts = QSerialPortInfo::availablePorts();
		for (const QSerialPortInfo &info : availPorts)
			DEBUG_OUT << Q_FUNC_INFO << info.portName();
		closeSerialPort(false);
	}

	if (ok) {
		const quint64 generation = ++m_portGeneration;
		// Queued so errorOccurred never deletes QSerialPort while it is on the call stack.
		connect(m_serialDevice, &QSerialPort::errorOccurred, this,
				[this, generation](QSerialPort::SerialPortError error) {
					onSerialError(generation, error);
				},
				Qt::QueuedConnection);
		connect(m_serialDevice, &QSerialPort::bytesWritten,
				this, &AbstractLedDeviceSerial::onBytesWritten);
	}

	emit openDeviceSuccess(ok);
}

QSerialPort *AbstractLedDeviceSerial::createSerialPort()
{
	return new QSerialPort(this);
}

bool AbstractLedDeviceSerial::openSerialPort(QSerialPort *port)
{
	port->setPortName(m_portName);
	port->open(QIODevice::WriteOnly);
	bool ok = port->isOpen();

	// Ubuntu 10.04: on every second attempt to open the device leads to failure
	if (!ok) {
		qWarning() << Q_FUNC_INFO << "Serial device" << port->portName()
				   << "open fail, will retry. Error" << static_cast<int>(serialPortError(port))
				   << port->errorString();
		// Try one more time
		port->open(QIODevice::WriteOnly);
		ok = port->isOpen();
		if (ok)
			clearSerialError(port);
	}

	return ok;
}

bool AbstractLedDeviceSerial::configureSerialPort(QSerialPort *port)
{
	bool ok = setSerialBaudRate(port, m_baudRate);
	if (!ok) {
		qWarning() << Q_FUNC_INFO << "Set baud rate" << m_baudRate << "fail. Error"
				   << static_cast<int>(serialPortError(port)) << port->errorString();
		return false;
	}

	ok = setSerialDataBits(port, QSerialPort::Data8);
	if (!ok) {
		qWarning() << Q_FUNC_INFO << "Set data bits 8 fail. Error"
				   << static_cast<int>(serialPortError(port)) << port->errorString();
		return false;
	}

	// Assert DTR first, then RTS so Windows matches Linux/macOS (DTR=true, RTS=true)
	// without clamping GPIO0 LOW on ESP8266/ESP32 auto-reset boards or pulsing EN LOW.
	if (!setSerialDataTerminalReady(port, true)) {
		qWarning() << Q_FUNC_INFO << "Serial device" << port->portName()
				   << "set DTR fail. Error" << static_cast<int>(serialPortError(port))
				   << port->errorString();
		clearSerialError(port);
	}

	if (!setSerialRequestToSend(port, true)) {
		qWarning() << Q_FUNC_INFO << "Serial device" << port->portName()
				   << "set RTS fail. Error" << static_cast<int>(serialPortError(port))
				   << port->errorString();
		clearSerialError(port);
	}

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Baud rate\t:" << port->baudRate();
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Data bits\t:" << port->dataBits();
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Parity\t\t:" << port->parity();
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Stop bits\t:" << port->stopBits();
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Flow\t\t\t:" << port->flowControl();
	return true;
}

bool AbstractLedDeviceSerial::setSerialBaudRate(QSerialPort *port, int baudRate)
{
	return port != nullptr && port->setBaudRate(baudRate);
}

bool AbstractLedDeviceSerial::setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits)
{
	return port != nullptr && port->setDataBits(dataBits);
}

bool AbstractLedDeviceSerial::setSerialDataTerminalReady(QSerialPort *port, bool set)
{
	return port != nullptr && port->setDataTerminalReady(set);
}

bool AbstractLedDeviceSerial::setSerialRequestToSend(QSerialPort *port, bool set)
{
	return port != nullptr && port->setRequestToSend(set);
}

QSerialPort::SerialPortError AbstractLedDeviceSerial::serialPortError(const QSerialPort *port) const
{
	return port != nullptr ? port->error() : QSerialPort::NoError;
}

void AbstractLedDeviceSerial::clearSerialError(QSerialPort *port)
{
	if (port != nullptr)
		port->clearError();
}

void AbstractLedDeviceSerial::clearSerialOutput(QSerialPort *port)
{
	port->clear(QSerialPort::Output);
}

bool AbstractLedDeviceSerial::waitForSerialBytesWritten(QSerialPort *port, int msecs)
{
	return port != nullptr && port->waitForBytesWritten(msecs);
}

void AbstractLedDeviceSerial::flushSerialOutput(QSerialPort *port, int timeoutMs)
{
	if (port == nullptr || !port->isOpen() || timeoutMs <= 0)
		return;

	QElapsedTimer flushTimer;
	flushTimer.start();
	while (m_serialDevice == port && port->isOpen() && port->bytesToWrite() > 0) {
		const qint64 remaining = timeoutMs - flushTimer.elapsed();
		if (remaining <= 0)
			break;
		if (!waitForSerialBytesWritten(port, static_cast<int>(remaining))) {
			if (serialPortError(port) == QSerialPort::TimeoutError)
				clearSerialError(port);
			break;
		}
	}
}

void AbstractLedDeviceSerial::onSerialError(quint64 generation, QSerialPort::SerialPortError error)
{
	if (error == QSerialPort::NoError || error == QSerialPort::TimeoutError)
		return;

	if (generation != m_portGeneration || m_serialDevice == nullptr)
		return;

	// Treat every post-open error (including UnknownError, which Qt 6's Windows backend
	// emits for driver errors like ERROR_GEN_FAILURE before leaving writeChunkBuffer stuck)
	// as fatal so the device is closed and reopened cleanly.
	qWarning() << Q_FUNC_INFO << "Serial device" << m_portName
			   << "error:" << error << "(" << static_cast<int>(error) << ")"
			   << m_serialDevice->errorString()
			   << "bytesToWrite:" << m_serialDevice->bytesToWrite();

	handleSerialFailure(QStringLiteral("serial error"));
}

void AbstractLedDeviceSerial::onBytesWritten(qint64 bytes)
{
	if (bytes <= 0 || m_serialDevice == nullptr || !m_serialDevice->isOpen())
		return;

	confirmTxIfNeeded();

	if (m_serialDevice->bytesToWrite() == 0) {
		if (m_writeStallTimer)
			m_writeStallTimer->stop();
	} else if (m_writeStallTimer) {
		m_writeStallTimer->start(m_writeStallTimeoutMs);
	}
}

void AbstractLedDeviceSerial::onWriteStallTimeout()
{
	if (m_serialDevice == nullptr || !m_serialDevice->isOpen())
		return;

	const qint64 pending = m_serialDevice->bytesToWrite();
	if (pending <= 0)
		return;

	qWarning() << Q_FUNC_INFO << "Serial device" << m_portName
			   << "write buffer stalled with" << pending << "bytes pending for"
			   << m_writeStallTimeoutMs << "ms; last error:"
			   << m_serialDevice->error() << m_serialDevice->errorString();

	handleSerialFailure(QStringLiteral("write buffer stall"));
}

void AbstractLedDeviceSerial::handleSerialFailure(const QString &reason)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << m_portName << reason;
	closeSerialPort(false);
	emit ioDeviceSuccess(false);
}

void AbstractLedDeviceSerial::confirmTxIfNeeded()
{
	if (m_confirmedTxSinceOpen || m_isClosing || m_colorsSaved.isEmpty())
		return;
	if (m_serialDevice == nullptr || !m_serialDevice->isOpen())
		return;
	const QSerialPort::SerialPortError err = serialPortError(m_serialDevice);
	if (err != QSerialPort::NoError && err != QSerialPort::TimeoutError)
		return;
	m_confirmedTxSinceOpen = true;
	emit ioDeviceSuccess(true);
}

void AbstractLedDeviceSerial::writeLastWill()
{
	writeLastWill(false);
}

void AbstractLedDeviceSerial::writeLastWill(const bool force)
{
	if (m_serialDevice == nullptr || !m_serialDevice->isOpen())
		return;

	if (force || m_serialDevice->bytesToWrite() == 0) {
		DEBUG_MID_LEVEL << Q_FUNC_INFO << "Writing last will frame";
		if (!writeColors(m_colorsSaved, force) && !force)
			handleSerialFailure(QStringLiteral("last-will write failed"));
	}
}

bool AbstractLedDeviceSerial::writeBuffer(const QByteArray &buff, bool force)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << "Hex:" << buff.toHex();

	if (m_serialDevice == nullptr || !m_serialDevice->isOpen())
		return false;

	if (!force && m_serialDevice->bytesToWrite() > 0) {
		DEBUG_MID_LEVEL << Q_FUNC_INFO << "Serial bytesToWrite:" << m_serialDevice->bytesToWrite() << ", skipping current frame";
		// If no more writes will be done ("Send data only of colors changed")
		// re-schedule last skipped frame in case it's important (for ex a black frame to turn off)
		using namespace std::chrono_literals;
		m_lastWillTimer->start(100ms);
		if (m_writeStallTimer && !m_writeStallTimer->isActive())
			m_writeStallTimer->start(m_writeStallTimeoutMs);
		return true;
	}
	m_lastWillTimer->stop();
	if (!force && m_writeStallTimer)
		m_writeStallTimer->stop();

	const qint64 bytesWritten = m_serialDevice->write(buff);

	if (bytesWritten != buff.size()) {
		qWarning() << Q_FUNC_INFO << "bytesWritten != buff.size():" << bytesWritten << buff.size()
				   << "error:" << serialPortError(m_serialDevice) << m_serialDevice->errorString();
		closeSerialPort(false);
		return false;
	}

	if (!buff.isEmpty() && m_serialDevice->bytesToWrite() == 0)
		confirmTxIfNeeded();

	if (!force && m_writeStallTimer) {
		if (m_serialDevice->bytesToWrite() > 0)
			m_writeStallTimer->start(m_writeStallTimeoutMs);
		else
			m_writeStallTimer->stop();
	}

	return true;
}

void AbstractLedDeviceSerial::resizeColorsBuffer(int buffSize)
{
	if (buffSize < 0)
		buffSize = 0;

	const int maxLeds = qMax(0, maxLedsCount());
	if (buffSize > maxLeds) {
		qCritical() << Q_FUNC_INFO << "buffSize > maxLedsCount()" << buffSize << ">" << maxLeds;
		buffSize = maxLeds;
	}

	if (static_cast<int>(m_colorsBuffer.size()) == buffSize)
		return;

	m_colorsBuffer.clear();
	m_colorsBuffer.reserve(buffSize);
	for (int i = 0; i < buffSize; i++)
		m_colorsBuffer << StructRgb();
}

void AbstractLedDeviceSerial::applyProtocolColorAdjustments(QList<StructRgb> &/*colors*/)
{
}
