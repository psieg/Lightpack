/*
 * LedDeviceManager.hpp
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

#include <optional>
#include <QHash>

#include "enums.hpp"
#include "AbstractLedDevice.hpp"
#include "SystemSession.hpp"

class QTimer;
/*!
	This class creates \a ILedDevice implementations and manages them after.
	It is always better way to interact with ILedDevice through \code LedDeviceManager \endcode.
 */
class LedDeviceManager : public QObject
{
	Q_OBJECT

public:
	explicit LedDeviceManager(QObject *parent = 0);
	virtual ~LedDeviceManager();

	/*!
		Turns off LEDs and waits up to \a timeoutMs for the OffLeds command to finish.
	*/
	Q_INVOKABLE void switchOffLedsSync(int timeoutMs = 1000);

	/*!
		Flushes LED switch-off (if requested or already pending) and closes the
		device on its worker thread, waiting up to \a timeoutMs total so OS sleep
		notifications do not return before the device has finished.
	*/
	Q_INVOKABLE void prepareForSleepSync(bool switchOff, int timeoutMs = 1000);

	/*!
		Flushes LED switch-off (if requested or already pending) and closes the
		device on its worker thread, waiting up to \a timeoutMs total so app exit
		and OS shutdown notifications do not return while the device is still open
		or scheduling reconnects. When \a isFinalQuit is true, latches final quit
		so late queued wake/recreate events cannot reopen the device during exit.
	*/
	Q_INVOKABLE void prepareForShutdownSync(bool switchOff, int timeoutMs = 1000, bool isFinalQuit = false);

signals:
	void openDeviceSuccess(bool isSuccess);
	void ioDeviceSuccess(bool isSuccess);
	void firmwareVersion(const QString & fwVersion);
	void firmwareVersionUnofficial(const int version);
	void setColors_VirtualDeviceCallback(const QList<QRgb> & colors);

	// This signals are directly connected to ILedDevice. Don't use outside.
	void ledDeviceOpen();
	void ledDeviceClose();
	void ledDeviceSetColors(const QList<QRgb> & colors);
	void ledDeviceOffLeds();
	void ledDeviceSetUsbPowerLedDisabled(bool isDisabled);
	void ledDeviceSetRefreshDelay(int value);
	void ledDeviceSetColorDepth(int value);
	void ledDeviceSetSmoothSlowdown(int value);
	void ledDeviceSetGamma(double value, bool);
	void ledDeviceSetBrightness(int value, bool);
	void ledDeviceSetBrightnessCap(int value, bool);
	void ledDeviceSetLuminosityThreshold(int value, bool);
	void ledDeviceSetMinimumLuminosityEnabled(bool, bool);
	void ledDeviceSetDitheringEnabled(bool isEnabled, bool);
	void ledDeviceSetColorSequence(QString value, bool updateColors);
	void ledDeviceRequestFirmwareVersion();
	void ledDeviceUpdateWBAdjustments(bool updateColors);
	void ledDeviceUpdateLedEnabled(bool updateColors);
	void ledDeviceSetBypassLedEnabled(bool bypass);
	void ledDeviceUpdateDeviceSettings(bool updateColors);

	// Internal signal used by switchOffLedsSync
	void offLedsWaitFinished();

public slots:
	void init();

	void recreateLedDevice();

	// This slots are protected from the overflow of queries
	void setColors(const QList<QRgb> & colors);
	void switchOffLeds();
	void switchOnLeds();
	void setUsbPowerLedDisabled(bool isDisabled);
	void setRefreshDelay(int value);
	void setColorDepth(int value);
	void setSmoothSlowdown(int value);
	void setGamma(double value);
	void setBrightness(int value);
	void setBrightnessCap(int value);
	void setLuminosityThreshold(int value);
	void setMinimumLuminosityEnabled(bool value);
	void setDitheringEnabled(bool isEnabled);
	void setColorSequence(const QString& value);
	void requestFirmwareVersion();
	void updateWBAdjustments();
	void updateLedEnabled();
	void setBypassLedEnabled(bool bypass);
	void updateDeviceSettings();
	void onSessionChange(SystemSession::Status status);

private slots:
	void ledDeviceCommandCompleted(bool ok);
	void ledDeviceCommandTimedOut();
	void ledDeviceOpenTimedOut();
	void ledDeviceOpenDeviceSuccess(bool isSuccess);
	void ledDeviceIoDeviceSuccess(bool isSuccess);
	void onRecreateTimerTimeout();

protected:
	virtual AbstractLedDevice * createLedDevice(SupportedDevices::DeviceType deviceType);

private:
	enum class LinkState {
		Closed,
		Opening,
		Ready
	};

	static constexpr int kMaxConsecutiveOpenTimeouts = 3;

	void initLedDevice();
	void switchOffLedsSyncInternal(int timeoutMs);
	void prepareForSuspendOrShutdownSync(bool switchOff, int timeoutMs, bool isShutdown, bool isFinalQuit = false);
	void connectSignalSlotsLedDevice();
	void disconnectSignalSlotsLedDevice();
	void resetCommandState();
	void enqueueSwitchOffLeds();
	void enqueueOrSendCommand(LedDeviceCommands::Cmd cmd);
	void sendCommand(LedDeviceCommands::Cmd cmd);
	void cmdQueueAppend(LedDeviceCommands::Cmd cmd);
	void cmdQueueProcessNext();
	void handleDeviceFailure();
	void onCommandSucceeded();
	void replayDeviceState();
	void triggerRecreateLedDevice();

	friend class LedDeviceManagerTest;
	friend class LedDeviceSerialTest;

private:
	LinkState m_linkState{ LinkState::Closed };
	QHash<AbstractLedDevice *, int> m_pendingOpens;
	QHash<AbstractLedDevice *, bool> m_deviceHasNonEmptyColors;
	QHash<AbstractLedDevice *, bool> m_deviceBypassLedEnabled;
	int m_consecutiveOpenTimeouts{ 0 };
	bool m_isSleeping{ false };
	bool m_isPreparingForSleep{ false };
	bool m_isShuttingDown{ false };
	bool m_isPreparingForShutdown{ false };
	bool m_isFinalQuit{ false };
	bool m_isLastCommandCompleted{ true };
	bool m_asyncIoConfirmed{ false };
	bool m_isColorsSaved{ false };
	bool m_firmwareVersionRequested{ false };
	Backlight::Status m_backlightStatus{ Backlight::StatusOn };
	std::optional<LedDeviceCommands::Cmd> m_inFlightCmd;

	QList<LedDeviceCommands::Cmd> m_cmdQueue;

	QList<QRgb> m_savedColors;
	bool m_savedUsbPowerLedDisabled{ false };
	int m_savedRefreshDelay{ 0 };
	int m_savedColorDepth{ 0 };
	int m_savedSmoothSlowdown{ 0 };
	double m_savedGamma{ SettingsScope::Profile::Device::GammaDefault };
	int m_savedBrightness{ SettingsScope::Profile::Device::BrightnessDefault };
	int m_savedBrightnessCap{ SettingsScope::Profile::Device::BrightnessCapDefault };
	int m_savedLuminosityThreshold{ SettingsScope::Profile::Grab::LuminosityThresholdDefault };
	bool m_savedIsMinimumLuminosityEnabled{ SettingsScope::Profile::Grab::IsMinimumLuminosityEnabledDefault };
	bool m_savedDitheringEnabled{ SettingsScope::Profile::Device::IsDitheringEnabledDefault };
	bool m_savedBypassLedEnabled{ false };
	QString m_savedColorSequence;

	QList<AbstractLedDevice *> m_ledDevices;
	AbstractLedDevice *m_ledDevice{ nullptr };
	QThread *m_ledDeviceThread{ nullptr };
	QTimer *m_cmdTimeoutTimer{ nullptr };
	QTimer *m_openTimeoutTimer{ nullptr };
	QTimer *m_recreateTimer{ nullptr };
	int m_failedCreationAttempts{ 0 };
	int m_cmdTimeoutMs{ 500 };
	int m_openTimeoutMs{ 3000 };
};
