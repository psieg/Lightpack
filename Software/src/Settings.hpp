/*
 * Settings.hpp
 *
 *	Created on: 29.07.2010
 *		Author: Mike Shatohin (brunql)
 *		Project: Lightpack
 *
 *	Lightpack is very simple implementation of the backlight for a laptop
 *
 *	Copyright (c) 2010, 2011 Mike Shatohin, mikeshatohin [at] gmail.com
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

#include <QSettings>
#include <QVariant>
#include <QMutex>
#include <QColor>

#include "SettingsDefaults.hpp"
#include "enums.hpp"
#include "../common/defs.h"
#include "debug.h"
#include "types.h"

class QScreen;
class QThread;

namespace SettingsScope
{

struct LedInfo {
	bool isEnabled;
	QPoint position;
	QSize size;
	double wbRed;
	double wbGreen;
	double wbBlue;
};

/*!
	Provides access to persistent settings.
*/
class Settings : public QObject
{
	Q_OBJECT

public:
	Settings();

	/*!
		* \brief Initialize reads settings file or create a new one and initializes it with default settings
		* \param applicationDirPath
		* \param isSetDebugLevelFromConfig
		* \return is settings file was present before initialization
		*/
	static bool Initialize(const QString & applicationDirPath, bool isSetDebugLevelFromConfig);
	static void resetDefaults();
	static const Settings * settingsSingleton() { return m_this; }
	static bool isPresent(const QString & applicationDirPath);

	static QStringList findAllProfiles();
	static bool isValidProfileName(const QString & profileName);
	static bool isSafeWindowsReparseTag(quint32 reparseTag);
	static bool isPathReparseOrSymlink(const QString &rawPath);
	static void loadOrCreateProfile(const QString & configName);
	static bool renameCurrentProfile(const QString & configName);
	static void removeCurrentProfile();
	static bool isProfileLoaded();
	static QThread *currentProfileThread();

	static QString getCurrentProfileName();
	static QString getCurrentProfileNameIfLoaded();
	/*!
		\see SettingsScope#Settings#getProfilesPath()
		\return QString path to current profile, or an empty QString if no profile is loaded
	*/
	static QString getCurrentProfilePath();
	static QString getProfilesPath();
	static QString getApplicationDirPath();
	static QString getMainConfigPath();
	static QPoint getDefaultPosition(int ledIndex);

	// Main
	static QString getLastProfileName();
	static QString getLanguage();
	static void setLanguage(const QString & language);
	static int getDebugLevel();
	static void setDebugLevel(int debugLvl);
	static bool isApiEnabled();
	static void setIsApiEnabled(bool isEnabled);
	static bool isListenOnlyOnLoInterface();
	static void setListenOnlyOnLoInterface(bool localOnly);
	static int getApiPort();
	static void setApiPort(int apiPort);
	static QString getApiAuthKey();
	static void setApiKey(const QString & apiKey);
	static void setIsApiAuthEnabled(bool isEnabled);
	static bool isKeepLightsOnAfterExit();
	static void setKeepLightsOnAfterExit(bool isEnabled);
	static bool isKeepLightsOnAfterLock();
	static void setKeepLightsOnAfterLock(bool isEnabled);
	static bool isKeepLightsOnAfterSuspend();
	static void setKeepLightsOnAfterSuspend(bool isEnabled);
	static bool isKeepLightsOnAfterScreenOff();
	static void setKeepLightsOnAfterScreenOff(bool isEnabled);
	static bool isPingDeviceEverySecond();
	static void setPingDeviceEverySecond(bool isEnabled);
	static bool isUpdateFirmwareMessageShown();
	static void setUpdateFirmwareMessageShown(bool isShown);
	static SupportedDevices::DeviceType getConnectedDevice();
	static void setConnectedDevice(SupportedDevices::DeviceType device);
	static QString getConnectedDeviceName();
	static void setConnectedDeviceName(const QString & deviceName);
	static QStringList getSupportedDevices();
	static QKeySequence getHotkey(const QString &actionName);
	static void setHotkey(const QString &actionName, const QKeySequence &keySequence);
	static QString getAdalightSerialPortName();
	static void setAdalightSerialPortName(const QString & port);
	static int getAdalightSerialPortBaudRate();
	static void setAdalightSerialPortBaudRate(const QString & baud);
	static QString getArdulightSerialPortName();
	static void setArdulightSerialPortName(const QString & port);
	static int getArdulightSerialPortBaudRate();
	static void setArdulightSerialPortBaudRate(const QString & baud);
	static QString getDrgbAddress();
	static void setDrgbAddress(const QString& address);
	static QString getDrgbPort();
	static void setDrgbPort(const QString& port);
	static int getDrgbTimeout();
	static void setDrgbTimeout(const int timeout);
	static QString getDnrgbAddress();
	static void setDnrgbAddress(const QString& address);
	static QString getDnrgbPort();
	static void setDnrgbPort(const QString& port);
	static int getDnrgbTimeout();
	static void setDnrgbTimeout(const int timeout);
	static QString getWarlsAddress();
	static void setWarlsAddress(const QString& address);
	static QString getWarlsPort();
	static void setWarlsPort(const QString& port);
	static int getWarlsTimeout();
	static void setWarlsTimeout(const int timeout);
	static int getDeviceLedMilliAmps(const SupportedDevices::DeviceType device);
	static void setDeviceLedMilliAmps(const SupportedDevices::DeviceType device, const int mamps);
	static double getDevicePowerSupplyAmps(const SupportedDevices::DeviceType device);
	static void setDevicePowerSupplyAmps(const SupportedDevices::DeviceType device, const double amps);
	static QStringList getSupportedSerialPortBaudRates();
	static bool isConnectedDeviceUsesSerialPort();
	// [Adalight | Ardulight | Lightpack | ... | Virtual]
	static void setNumberOfLeds(SupportedDevices::DeviceType device, int numberOfLeds);
	static int getNumberOfLeds(SupportedDevices::DeviceType device);

	static void setColorSequence(SupportedDevices::DeviceType device, const QString& colorSequence);
	static QString getColorSequence(SupportedDevices::DeviceType device);

	// Profile
	static int getGrabSlowdown();
	static void setGrabSlowdown(int value);
	static bool isBacklightEnabled();
	static void setIsBacklightEnabled(bool isEnabled);
	static bool isGrabAvgColorsEnabled();
	static void setGrabAvgColorsEnabled(bool isEnabled);
	static int getGrabOverBrighten();
	static void setGrabOverBrighten(int value);
	static bool isGrabApplyBlueLightReductionEnabled();
	static void setGrabApplyBlueLightReductionEnabled(bool value);
	static bool isGrabApplyColorTemperatureEnabled();
	static void setGrabApplyColorTemperatureEnabled(bool value);
	static int getGrabColorTemperature();
	static void setGrabColorTemperature(int value);
	static double getGrabGamma();
	static void setGrabGamma(double gamma);
	static bool isSendDataOnlyIfColorsChanges();
	static void setSendDataOnlyIfColorsChanges(bool isEnabled);
	static int getLuminosityThreshold();
	static void setLuminosityThreshold(int value);
	static bool isMinimumLuminosityEnabled();
	static void setMinimumLuminosityEnabled(bool value);
	// [Device]
	static int getDeviceRefreshDelay();
	static void setDeviceRefreshDelay(int value);
	static bool isDeviceUsbPowerLedDisabled();
	static void setDeviceUsbPowerLedDisabled(bool isDisabled);
	static int getDeviceBrightness();
	static void setDeviceBrightness(int value);
	static int getDeviceBrightnessCap();
	static void setDeviceBrightnessCap(int value);
	static int getDeviceSmooth();
	static void setDeviceSmooth(int value);
	static int getDeviceColorDepth();
	static void setDeviceColorDepth(int value);
	static double getDeviceGamma();
	static void setDeviceGamma(double gamma);
	static bool isDeviceDitheringEnabled();
	static void setDeviceDitheringEnabled(bool isEnabled);

	static Grab::GrabberType getGrabberType();
	static void setGrabberType(Grab::GrabberType grabMode);

#ifdef D3D10_GRAB_SUPPORT
	static bool isDx1011GrabberEnabled();
	static void setDx1011GrabberEnabled(bool isEnabled);
	static bool isDx9GrabbingEnabled();
	static void setDx9GrabbingEnabled(bool isEnabled);
#endif

	static Lightpack::Mode getLightpackMode();
	static void setLightpackMode(Lightpack::Mode mode);
	static bool isMoodLampLiquidMode();
	static void setMoodLampLiquidMode(bool isLiquidMode);
	static QColor getMoodLampColor();
	static void setMoodLampColor(QColor color);
	static int getMoodLampSpeed();
	static void setMoodLampSpeed(int value);
	static int getMoodLampLamp();
	static void setMoodLampLamp(int value);

#ifdef SOUNDVIZ_SUPPORT
	static int getSoundVisualizerDevice();
	static void setSoundVisualizerDevice(int value);
	static QString getSoundVisualizerDeviceId();
	static void setSoundVisualizerDeviceId(const QString &value);
	static int getSoundVisualizerVisualizer();
	static void setSoundVisualizerVisualizer(int value);
	static QColor getSoundVisualizerMinColor();
	static void setSoundVisualizerMinColor(QColor color);
	static QColor getSoundVisualizerMaxColor();
	static void setSoundVisualizerMaxColor(QColor color);
	static bool isSoundVisualizerLiquidMode();
	static void setSoundVisualizerLiquidMode(bool isLiquidMode);
	static int getSoundVisualizerLiquidSpeed();
	static void setSoundVisualizerLiquidSpeed(int value);
#endif

	static QList<WBAdjustment> getLedCoefs();

	static double getLedCoefRed(int ledIndex);
	static double getLedCoefGreen(int ledIndex);
	static double getLedCoefBlue(int ledIndex);

	static void setLedCoefRed(int ledIndex, double value);
	static void setLedCoefGreen(int ledIndex, double value);
	static void setLedCoefBlue(int ledIndex, double value);

	static QSize getLedSize(int ledIndex);
	static void setLedSize(int ledIndex, QSize size);
	static QPoint getLedPosition(int ledIndex);
	static void setLedPosition(int ledIndex, QPoint position);
	static bool isLedEnabled(int ledIndex);
	static QList<bool> getLedEnabled();
	static void setLedEnabled(int ledIndex, bool isEnabled);

	static bool isCheckForUpdatesEnabled();
	static void setCheckForUpdatesEnabled(bool isEnabled);
	static bool isInstallUpdatesEnabled();
	static void setInstallUpdatesEnabled(bool isEnabled);
	static QString getAutoUpdatingVersion();
	static void setAutoUpdatingVersion(const QString & version);

private:
	static int getValidDeviceRefreshDelay(int value);
	static int getValidDeviceBrightness(int value);
	static int getValidDeviceBrightnessCap(int value);
	static int getValidDeviceSmooth(int value);
	static int getValidDeviceColorDepth(int value);
	static double getValidDeviceGamma(double value);
	static int getValidGrabSlowdown(int value);
	static int getValidMoodLampSpeed(int value);
	static int getValidSoundVisualizerLiquidSpeed(int value);
	static int getValidLuminosityThreshold(int value);
	static int getValidGrabOverBrighten(int value);
	static void setValidLedCoef(int ledIndex, const QString & keyCoef, double coef);
	static double getValidLedCoef(int ledIndex, const QString & keyCoef);

	void installScreenSnapshotHooks();
	void hookScreenSignals(QScreen *screen);
	void onScreenAdded(QScreen *screen);
	void refreshScreenSnapshot();

	static void initCurrentProfile(bool isResetDefault);
	static int populateProfileDefaultsLocked(QSettings *profile, bool isResetDefault);
	static void initDevicesMap();

	static void migrateSettings();


public:
	static void migrateProfileCoordinates(QSettings *profile);
	static void migrateProfileSoundVisualizerDevice(QSettings *profile);
	static void setNewOption(const QString & name, const QVariant & value,
							bool isForceSetOption = false, QSettings * settings = nullptr);
	static void setNewOptionMain(const QString & name, const QVariant & value,
								bool isForceSetOption = false);
	// forwarding to m_mainConfig object
	static void setValueMain(const QString & key, const QVariant & value);
	static QVariant valueMain(const QString & key);
	// forwarding to m_currentProfile object
	static void setValue(const QString & key, const QVariant & value);
	static QVariant value(const QString & key);

signals:
	void currentProfileNameChanged(const QString &);
	void currentProfileRemoved();
	void currentProfileInited(const QString &);
	void apiServerSettingsChanged();
	void apiKeyChanged(const QString &);
	void expertModeEnabledChanged(bool);
	void keepLightsOnAfterExitChanged(bool isEnabled);
	void keepLightsOnAfterLockChanged(bool isEnabled);
	void keepLightsOnAfterSuspendChanged(bool isEnabled);
	void keepLightsOnAfterScreenOffChanged(bool isEnabled);
	void pingDeviceEverySecondEnabledChanged(bool);

	void languageChanged(const QString &);
	void debugLevelChanged(int);
	void updateFirmwareMessageShownChanged(bool isShown);
	void connectedDeviceChanged(const SupportedDevices::DeviceType device);
	void hotkeyChanged(const QString &actionName, const QKeySequence & newKeySequence, const QKeySequence &oldKeySequence);
	void adalightSerialPortNameChanged(const QString & port);
	void adalightSerialPortBaudRateChanged(const QString & baud);
	void adalightLedMilliAmpsChanged(const int mAmps);
	void adalightPowerSupplyAmpsChanged(const double amps);
	void ardulightSerialPortNameChanged(const QString & port);
	void ardulightSerialPortBaudRateChanged(const QString & baud);
	void ardulightLedMilliAmpsChanged(const int mAmps);
	void ardulightPowerSupplyAmpsChanged(const double amps);
	void drgbAddressChanged(const QString& address);
	void drgbPortChanged(const QString& port);
	void drgbTimeoutChanged(const int timeout);
	void drgbLedMilliAmpsChanged(const int mAmps);
	void drgbPowerSupplyAmpsChanged(const double amps);
	void dnrgbAddressChanged(const QString& address);
	void dnrgbPortChanged(const QString& port);
	void dnrgbTimeoutChanged(const int timeout);
	void dnrgbLedMilliAmpsChanged(const int mAmps);
	void dnrgbPowerSupplyAmpsChanged(const double amps);
	void warlsAddressChanged(const QString& address);
	void warlsPortChanged(const QString& port);
	void warlsTimeoutChanged(const int timeout);
	void warlsLedMilliAmpsChanged(const int mAmps);
	void warlsPowerSupplyAmpsChanged(const double amps);
	void lightpackNumberOfLedsChanged(int numberOfLeds);
	void lightpackLedMilliAmpsChanged(const int mAmps);
	void lightpackPowerSupplyAmpsChanged(const double amps);
	void adalightNumberOfLedsChanged(int numberOfLeds);
	void ardulightNumberOfLedsChanged(int numberOfLeds);
	void drgbNumberOfLedsChanged(int numberOfLeds);
	void dnrgbNumberOfLedsChanged(int numberOfLeds);
	void warlsNumberOfLedsChanged(int numberOfLeds);
	void virtualNumberOfLedsChanged(int numberOfLeds);
	void virtualLedMilliAmpsChanged(const int mAmps);
	void virtualPowerSupplyAmpsChanged(const double amps);
	void grabSlowdownChanged(int value);
	void backlightEnabledChanged(bool isEnabled);
	void grabAvgColorsEnabledChanged(bool isEnabled);
	void grabOverBrightenChanged(int value);
	void grabApplyBlueLightReductionChanged(bool isEnabled);
	void grabApplyColorTemperatureChanged(bool isEnabled);
	void grabColorTemperatureChanged(int value);
	void grabGammaChanged(double value);
	void sendDataOnlyIfColorsChangesChanged(bool isEnabled);
	void luminosityThresholdChanged(int value);
	void minimumLuminosityEnabledChanged(bool value);
	void deviceRefreshDelayChanged(int value);
	void deviceUsbPowerLedDisabledChanged(bool isDisabled);
	void deviceBrightnessChanged(int value);
	void deviceBrightnessCapChanged(int value);
	void deviceSmoothChanged(int value);
	void deviceColorDepthChanged(int value);
	void deviceGammaChanged(double gamma);
	void deviceDitheringEnabledChanged(bool isEnabled);
	void deviceColorSequenceChanged(QString value);
	void grabberTypeChanged(const Grab::GrabberType grabMode);
#ifdef D3D10_GRAB_SUPPORT
	void dx1011GrabberEnabledChanged(bool isEnabled);
	void dx9GrabberEnabledChanged(bool isEnabled);
#endif
	void lightpackModeChanged(const Lightpack::Mode mode);
	void moodLampLiquidModeChanged(bool isLiquidMode);
	void moodLampColorChanged(const QColor color);
	void moodLampSpeedChanged(int value);
	void moodLampLampChanged(int value);
#ifdef SOUNDVIZ_SUPPORT
	void soundVisualizerDeviceChanged(int value);
	void soundVisualizerDeviceIdChanged(const QString &value);
	void soundVisualizerVisualizerChanged(int value);
	void soundVisualizerMinColorChanged(const QColor color);
	void soundVisualizerMaxColorChanged(const QColor color);
	void soundVisualizerLiquidModeChanged(bool isLiquidMode);
	void soundVisualizerLiquidSpeedChanged(int value);
#endif
	void ledCoefRedChanged(int ledIndex, double value);
	void ledCoefGreenChanged(int ledIndex, double value);
	void ledCoefBlueChanged(int ledIndex, double value);
	void ledSizeChanged(int ledIndex, const QSize &size);
	void ledPositionChanged(int ledIndex, const QPoint &position);
	void ledEnabledChanged(int ledIndex, bool isEnabled);

private:
	static QMutex m_mutex; // for thread-safe access to QSettings* variables
	static QSettings * m_currentProfile; // using profile
	static QSettings * m_mainConfig;		// store last used profile name, locale and so on
	static QString m_configDirPath; // path to store app generated stuff
	static Settings *m_this;
	static QMap<SupportedDevices::DeviceType, QString> m_devicesTypeToNameMap;
	static QMap<SupportedDevices::DeviceType, QString> m_devicesTypeToKeyNumberOfLedsMap;
	static QMap<SupportedDevices::DeviceType, QString> m_devicesTypeToKeyLedMilliAmpsMap;
	static QMap<SupportedDevices::DeviceType, QString> m_devicesTypeToKeyPowerSupplyAmpsMap;
};
} /*SettingsScope*/
