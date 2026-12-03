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
#include "PrismatikMath.hpp"
#include "Settings.hpp"
#include "debug.h"
#include "stdio.h"
#include <QtSerialPort/QSerialPortInfo>

using namespace SettingsScope;

LedDeviceAdalight::LedDeviceAdalight(const QString &portName, const int baudRate, QObject *parent) : AbstractLedDevice(parent)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	m_portName = portName;
	m_baudRate = baudRate;

//	m_gamma = Settings::getDeviceGamma();
//	m_brightness = Settings::getDeviceBrightness();
//	m_colorSequence =Settings::getColorSequence(SupportedDevices::DeviceTypeAdalight);
	initSerialPort();
	m_lastWillTimer = new QTimer(this);
	m_lastWillTimer->setTimerType(Qt::PreciseTimer);
	connect(m_lastWillTimer, &QTimer::timeout, this, qOverload<>(&LedDeviceAdalight::writeLastWill));

	m_txStallTimer = new QTimer(this);
	m_txStallTimer->setSingleShot(true);
	m_txStallTimer->setInterval(m_txStallTimeoutMs);
	connect(m_txStallTimer, &QTimer::timeout, this, &LedDeviceAdalight::onTxStallTimeout);
	// TODO: think about init m_savedColors in all ILedDevices

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "initialized";
}

LedDeviceAdalight::~LedDeviceAdalight()
{
	close();
}

void LedDeviceAdalight::initSerialPort()
{
	if (m_AdalightDevice != nullptr)
		return;

	m_AdalightDevice = new QSerialPort(this);
	connect(m_AdalightDevice, &QSerialPort::errorOccurred, this, &LedDeviceAdalight::onSerialError);
	connect(m_AdalightDevice, &QSerialPort::bytesWritten, this, &LedDeviceAdalight::onBytesWritten);
}

int LedDeviceAdalight::maxLedsCount()
{
	return MaximumNumberOfLeds::Adalight;
}

void LedDeviceAdalight::closeSerialPort()
{
	if (m_AdalightDevice == nullptr)
		return;

	if (m_AdalightDevice->isOpen())
		m_AdalightDevice->close();
	if (m_AdalightDevice->error() != QSerialPort::NoError)
		m_AdalightDevice->clearError();
}

void LedDeviceAdalight::close()
{
	if (m_isClosing)
		return;
	m_isClosing = true;

	if (m_txStallTimer)
		m_txStallTimer->stop();

	if (m_lastWillTimer && m_lastWillTimer->isActive()) {
		m_lastWillTimer->stop();
		writeLastWill(true);
	}

	closeSerialPort();

	m_isClosing = false;
}

void LedDeviceAdalight::handleSerialFailure()
{
	m_isClosing = true;
	if (m_txStallTimer)
		m_txStallTimer->stop();
	if (m_lastWillTimer)
		m_lastWillTimer->stop();

	closeSerialPort();
	m_isClosing = false;

	emit ioDeviceSuccess(false);
}

void LedDeviceAdalight::onSerialError(QSerialPort::SerialPortError error)
{
	if (m_isOpening || m_isClosing)
		return;

	switch (error) {
	case QSerialPort::ResourceError:
	case QSerialPort::WriteError:
	case QSerialPort::DeviceNotFoundError:
	case QSerialPort::PermissionError:
	case QSerialPort::OpenError:
	case QSerialPort::NotOpenError:
		break;
	default:
		return;
	}

	qWarning() << Q_FUNC_INFO << "Serial device" << m_portName << "error" << (int)error
			   << (m_AdalightDevice ? m_AdalightDevice->errorString() : QString());

	handleSerialFailure();
}

void LedDeviceAdalight::onBytesWritten(qint64 bytes)
{
	if (m_isOpening || m_isClosing || m_AdalightDevice == nullptr || !m_txStallTimer)
		return;

	if (!m_AdalightDevice->isOpen() || m_AdalightDevice->bytesToWrite() == 0) {
		m_txStallTimer->stop();
	} else if (bytes > 0) {
		m_txStallTimer->start(m_txStallTimeoutMs);
	}
}

void LedDeviceAdalight::onTxStallTimeout()
{
	if (m_isOpening || m_isClosing || m_AdalightDevice == nullptr)
		return;

	if (!m_AdalightDevice->isOpen() || m_AdalightDevice->bytesToWrite() == 0)
		return;

	qWarning() << Q_FUNC_INFO << "Serial device" << m_portName << "TX stalled with"
			   << m_AdalightDevice->bytesToWrite() << "bytes pending; closing port";

	handleSerialFailure();
}

void LedDeviceAdalight::setColors(const QList<QRgb> & colors)
{
	const bool ok = writeColors(colors);
	ack(ok);
}

bool LedDeviceAdalight::writeColors(const QList<QRgb> & colors, bool force)
{
	// Save colors for showing changes of the brightness
	m_colorsSaved = colors;

	resizeColorsBuffer(colors.count());

	applyColorModifications(colors, m_colorsBuffer);
	applyDithering(m_colorsBuffer, 8);

	m_writeBuffer.clear();
	m_writeBuffer.append(m_writeBufferHeader);

	for (int i = 0; i < m_colorsBuffer.count(); i++)
	{
		StructRgb color = m_colorsBuffer[i];

		if (m_colorSequence == QStringLiteral("RBG"))
		{
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.g);
		}
		else if (m_colorSequence == QStringLiteral("BRG"))
		{
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.g);
		}
		else if (m_colorSequence == QStringLiteral("BGR"))
		{
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.r);
		}
		else if (m_colorSequence == QStringLiteral("GRB"))
		{
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.b);
		}
		else if (m_colorSequence == QStringLiteral("GBR"))
		{
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.b);
			m_writeBuffer.append(color.r);
		}
		else
		{
			m_writeBuffer.append(color.r);
			m_writeBuffer.append(color.g);
			m_writeBuffer.append(color.b);
		}
	}

	return writeBuffer(m_writeBuffer, force);
}

void LedDeviceAdalight::switchOffLeds()
{
	int count = m_colorsSaved.count();
	m_colorsSaved.clear();

	for (int i = 0; i < count; i++)
		m_colorsSaved << 0;

	m_writeBuffer.clear();
	m_writeBuffer.append(m_writeBufferHeader);

	for (int i = 0; i < count; i++) {
		m_writeBuffer.append((char)0)
						.append((char)0)
						.append((char)0);
	}

	bool ok = writeBuffer(m_writeBuffer);
	ack(ok);
}

void LedDeviceAdalight::setRefreshDelay(int /*value*/)
{
	ack(true);
}

void LedDeviceAdalight::setColorDepth(int /*value*/)
{
	ack(true);
}

void LedDeviceAdalight::setSmoothSlowdown(int /*value*/)
{
	ack(true);
}

void LedDeviceAdalight::setColorSequence(const QString& value)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << value;

	m_colorSequence = value;
	setColors(m_colorsSaved);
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

void LedDeviceAdalight::open()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << sender();

//	m_gamma = Settings::getDeviceGamma();
//	m_brightness = Settings::getDeviceBrightness();

	m_isOpening = true;

	if (m_txStallTimer)
		m_txStallTimer->stop();
	if (m_lastWillTimer)
		m_lastWillTimer->stop();

	initSerialPort();
	closeSerialPort();

	m_AdalightDevice->setPortName(m_portName);// Settings::getAdalightSerialPortName());

	m_AdalightDevice->open(QIODevice::WriteOnly);
	bool ok = m_AdalightDevice->isOpen();

	// Ubuntu 10.04: on every second attempt to open the device leads to failure
	if (ok == false)
	{
		qWarning() << Q_FUNC_INFO << "Serial device" << m_AdalightDevice->portName() << "open fail, will retry. Error" << (int)m_AdalightDevice->error() << m_AdalightDevice->errorString();
		// Try one more time
		if (m_AdalightDevice->error() != QSerialPort::NoError)
			m_AdalightDevice->clearError();
		m_AdalightDevice->open(QIODevice::WriteOnly);
		ok = m_AdalightDevice->isOpen();
	}

	if (ok)
	{
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Serial device" << m_AdalightDevice->portName() << "open";
		ok = m_AdalightDevice->setBaudRate(m_baudRate);//Settings::getAdalightSerialPortBaudRate());
		if (ok)
		{
			ok = m_AdalightDevice->setDataBits(QSerialPort::Data8);
			if (ok)
			{
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Baud rate	:" << m_AdalightDevice->baudRate();
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Data bits	:" << m_AdalightDevice->dataBits();
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Parity		:" << m_AdalightDevice->parity();
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Stop bits	:" << m_AdalightDevice->stopBits();
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Flow			:" << m_AdalightDevice->flowControl();
			} else {
				qWarning() << Q_FUNC_INFO << "Set data bits 8 fail. Error" << (int)m_AdalightDevice->error() << m_AdalightDevice->errorString();
			}
		} else {
			qWarning() << Q_FUNC_INFO << "Set baud rate" << m_baudRate << "fail. Error" << (int)m_AdalightDevice->error() << m_AdalightDevice->errorString();
		}

		if (!ok)
			closeSerialPort();

	} else {
		qWarning() << Q_FUNC_INFO << "Serial device" << m_AdalightDevice->portName() << "open fail. Error" << (int)m_AdalightDevice->error() << m_AdalightDevice->errorString();
		DEBUG_OUT << Q_FUNC_INFO << "Available ports:";
		QList<QSerialPortInfo> availPorts = QSerialPortInfo::availablePorts();
		for(int i=0; i < availPorts.size(); i++) {
			DEBUG_OUT << Q_FUNC_INFO << availPorts[i].portName();
		}
		closeSerialPort();
	}

	m_isOpening = false;
	emit openDeviceSuccess(ok);
}

void LedDeviceAdalight::writeLastWill()
{
	writeLastWill(false);
}

void LedDeviceAdalight::writeLastWill(const bool force)
{
	if (m_AdalightDevice == nullptr || !m_AdalightDevice->isOpen())
		return;

	if (force || m_AdalightDevice->bytesToWrite() == 0) {
		DEBUG_MID_LEVEL << Q_FUNC_INFO << "Writing last will frame";
		if (!writeColors(m_colorsSaved, force) && !force && m_AdalightDevice->isOpen())
			emit ioDeviceSuccess(false);
	}
}

bool LedDeviceAdalight::writeBuffer(const QByteArray & buff, bool force)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << "Hex:" << buff.toHex();

	if (m_AdalightDevice == nullptr || m_AdalightDevice->isOpen() == false)
		return false;

	if (!force && m_AdalightDevice->bytesToWrite() > 0) {
		DEBUG_MID_LEVEL << Q_FUNC_INFO << "Serial bytesToWrite:" << m_AdalightDevice->bytesToWrite() << ", skipping current frame";
		// If no more writes will be done ("Send data only of colors changed")
		// re-schedule last skipped frame in case it's important (for ex a black frame to turn off)
		using namespace std::chrono_literals;
		m_lastWillTimer->start(100ms);
		return true;
	}
	m_lastWillTimer->stop();

	const qint64 bytesWritten = m_AdalightDevice->write(buff);

	if (bytesWritten != buff.size() || !m_AdalightDevice->isOpen())
	{
		qWarning() << Q_FUNC_INFO << "bytesWritten != buff.size():" << bytesWritten << buff.size() << " " << m_AdalightDevice->errorString();
		if (m_txStallTimer && m_txStallTimer->isActive())
			m_txStallTimer->stop();
		return false;
	}

	if (!m_isClosing && m_AdalightDevice->bytesToWrite() > 0) {
		if (m_txStallTimer && !m_txStallTimer->isActive())
			m_txStallTimer->start(m_txStallTimeoutMs);
	} else if (m_txStallTimer && m_txStallTimer->isActive()) {
		m_txStallTimer->stop();
	}

	return true;
}

void LedDeviceAdalight::resizeColorsBuffer(int buffSize)
{
	if (m_colorsBuffer.count() == buffSize)
		return;

	m_colorsBuffer.clear();

	if (buffSize > MaximumNumberOfLeds::Adalight)
	{
		qCritical() << Q_FUNC_INFO << "buffSize > MaximumNumberOfLeds::Adalight" << buffSize << ">" << MaximumNumberOfLeds::Adalight;

		buffSize = MaximumNumberOfLeds::Adalight;
	}

	for (int i = 0; i < buffSize; i++)
	{
		m_colorsBuffer << StructRgb();
	}

	reinitBufferHeader(buffSize);
}

void LedDeviceAdalight::reinitBufferHeader(int ledsCount)
{
	m_writeBufferHeader.clear();

	// Initialize buffer header
	int ledsCountHi = ((ledsCount - 1) >> 8) & 0xff;
	int ledsCountLo = (ledsCount	- 1) & 0xff;

	m_writeBufferHeader.append((char)'A');
	m_writeBufferHeader.append((char)'d');
	m_writeBufferHeader.append((char)'a');
	m_writeBufferHeader.append((char)ledsCountHi);
	m_writeBufferHeader.append((char)ledsCountLo);
	m_writeBufferHeader.append((char)(ledsCountHi ^ ledsCountLo ^ 0x55));
}
