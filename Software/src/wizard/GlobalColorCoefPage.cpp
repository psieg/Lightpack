/*
 * MonitorsConfigurationPage.cpp
 *
 *	Created on: 15.2.2017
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

#include <QEvent>
#include <QRadioButton>
#include <QSignalBlocker>
#include <algorithm>
#include "GlobalColorCoefPage.hpp"
#include "ui_GlobalColorCoefPage.h"
#include "MonitorIdForm.hpp"
#include "WizardThemeHelper.hpp"
#include "AbstractLedDevice.hpp"
#include "Settings.hpp"
#include "debug.h"
#include "PrismatikMath.hpp"
#include "GrabWidget.hpp"

GlobalColorCoefPage::GlobalColorCoefPage(bool isInitFromSettings, const QSharedPointer<TransientSettings> &ts, QWidget *parent) :
	WizardPageUsingDevice(isInitFromSettings, ts, parent),
	_ui(new Ui::GlobalColorCoefPage)
{
	_ui->setupUi(this);
	updateThemeIcons();
}

GlobalColorCoefPage::~GlobalColorCoefPage()
{
	cleanupPage();
	delete _ui;
	_ui = nullptr;
}

void GlobalColorCoefPage::changeEvent(QEvent *e)
{
	WizardPageUsingDevice::changeEvent(e);
	switch (e->type()) {
	case QEvent::LanguageChange:
		if (_ui)
			_ui->retranslateUi(this);
		updateThemeIcons();
		break;
	case QEvent::PaletteChange:
	case QEvent::ApplicationPaletteChange:
		updateThemeIcons();
		break;
	default:
		break;
	}
}

void GlobalColorCoefPage::updateThemeIcons()
{
	if (!_ui)
		return;
	_ui->label->setText(WizardThemeHelper::adaptSettingsIconInHtml(_ui->label->text(), palette()));
}

void GlobalColorCoefPage::initializePage()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	cleanupPage();

	if (!_transSettings)
		return;

	{
		const QSignalBlocker sbRedBlocker(_ui->sbRed);
		const QSignalBlocker hsRedBlocker(_ui->hsRed);
		const QSignalBlocker sbGreenBlocker(_ui->sbGreen);
		const QSignalBlocker hsGreenBlocker(_ui->hsGreen);
		const QSignalBlocker sbBlueBlocker(_ui->sbBlue);
		const QSignalBlocker hsBlueBlocker(_ui->hsBlue);
		const QSignalBlocker hsCtBlocker(_ui->hsColorTemperature);
		_ui->sbRed->setValue(100);
		_ui->hsRed->setValue(100);
		_ui->sbGreen->setValue(100);
		_ui->hsGreen->setValue(100);
		_ui->sbBlue->setValue(100);
		_ui->hsBlue->setValue(100);
		_ui->hsColorTemperature->setValue(6500);
	}

	int i = 0;
	for (QScreen* const screen : QGuiApplication::screens()) {
		if (!screen)
			continue;
		const QString& displayName = QStringLiteral("Display %1").arg(QString::number(i + 1));
		MonitorIdForm* const monitorIdForm = new MonitorIdForm(displayName, screen->geometry());
		monitorIdForm->show();
		_monitorForms.append(monitorIdForm);

		_ui->cbMonitorSelect->addItem(displayName, i);
		MonitorSettings settings;
		settings.screen = screen;
		settings.red = _ui->sbRed->value();
		settings.green = _ui->sbGreen->value();
		settings.blue = _ui->sbBlue->value();
		settings.colorTemp = _ui->hsColorTemperature->value();
		_screens.insert(i, settings);
		++i;
	}
	this->activateWindow();

	// RESETS WBA
	resetDeviceSettings();

	for (int id = 0; id < _transSettings->ledCount; id++) {
		if (_transSettings->zonePositions.contains(id))
			addGrabArea(id);
	}

	for (MonitorSettings& settings : _screens) {
		if (!settings.screen)
			continue;
		const QRect screenGeom = settings.screen->geometry();
		int firstId = -1;
		for (int id = 0; id < _transSettings->ledCount; id++) {
			if (_transSettings->zonePositions.contains(id) &&
				screenGeom.contains(_transSettings->zonePositions.value(id))) {
				firstId = firstId < 0 ? id : std::min(firstId, id);
			}
		}
		if (firstId > -1 && _grabAreas.contains(firstId)) {
			const GrabWidget* const firstWidget = _grabAreas.value(firstId);
			settings.red = qRound(firstWidget->getCoefRed() * _ui->sbRed->maximum());
			settings.green = qRound(firstWidget->getCoefGreen() * _ui->sbGreen->maximum());
			settings.blue = qRound(firstWidget->getCoefBlue() * _ui->sbBlue->maximum());
		}
	}

	onMonitor_currentIndexChanged(_ui->cbMonitorSelect->currentIndex());

	connect(_ui->sbRed, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
	connect(_ui->sbGreen, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
	connect(_ui->sbBlue, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
	connect(_ui->hsColorTemperature, &QSlider::valueChanged, this, &GlobalColorCoefPage::onColorTemperatureValueChanged);
	connect(_ui->cbMonitorSelect, qOverload<int>(&QComboBox::currentIndexChanged), this, &GlobalColorCoefPage::onMonitor_currentIndexChanged);

	turnLightsOn(qRgb(255, 255, 255));

	// prevent some firmwares/devices from timing out during this phase
	// also avoids tracking widget coef signals
	connect(&_keepAlive, &QTimer::timeout, this, &GlobalColorCoefPage::updateDevice);
	using namespace std::chrono_literals;
	_keepAlive.start(200ms);
}

bool GlobalColorCoefPage::validatePage()
{
	if (!device() || !_transSettings)
		return false;

	using namespace SettingsScope;
	const QString deviceName = device()->name();
	SupportedDevices::DeviceType devType;
	if (deviceName.compare(QStringLiteral("lightpack"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeLightpack;
	}
	else if (deviceName.compare(QStringLiteral("adalight"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeAdalight;
		Settings::setAdalightSerialPortName(field(QStringLiteral("serialPort")).toString());
		Settings::setAdalightSerialPortBaudRate(field(QStringLiteral("baudRate")).toString());
		Settings::setColorSequence(devType, field(QStringLiteral("colorFormat")).toString());

	}
	else if (deviceName.compare(QStringLiteral("ardulight"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeArdulight;
		Settings::setArdulightSerialPortName(field(QStringLiteral("serialPort")).toString());
		Settings::setArdulightSerialPortBaudRate(field(QStringLiteral("baudRate")).toString());
		Settings::setColorSequence(devType, field(QStringLiteral("colorFormat")).toString());

	}
	else if (deviceName.compare(QStringLiteral("drgb"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeDrgb;
		Settings::setDrgbAddress(field(QStringLiteral("address")).toString());
		Settings::setDrgbPort(field(QStringLiteral("port")).toString());
		Settings::setDrgbTimeout(field(QStringLiteral("timeout")).toInt());
	}
	else if (deviceName.compare(QStringLiteral("dnrgb"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeDnrgb;
		Settings::setDnrgbAddress(field(QStringLiteral("address")).toString());
		Settings::setDnrgbPort(field(QStringLiteral("port")).toString());
		Settings::setDnrgbTimeout(field(QStringLiteral("timeout")).toInt());
	}
	else if (deviceName.compare(QStringLiteral("warls"), Qt::CaseInsensitive) == 0) {
		devType = SupportedDevices::DeviceTypeWarls;
		Settings::setWarlsAddress(field(QStringLiteral("address")).toString());
		Settings::setWarlsPort(field(QStringLiteral("port")).toString());
		Settings::setWarlsTimeout(field(QStringLiteral("timeout")).toInt());
	}
	else {
		devType = SupportedDevices::DeviceTypeVirtual;
	}
	Settings::setConnectedDevice(devType);
	Settings::setNumberOfLeds(devType, _transSettings->zonePositions.size());

	for (const GrabWidget * const widget : _grabAreas) {
		const int id = widget->getId();
		Settings::setLedPosition(id, _transSettings->zonePositions.value(id));
		Settings::setLedSize(id, _transSettings->zoneSizes.value(id));
		Settings::setLedEnabled(id, _transSettings->zoneEnabled.value(id, false));
		Settings::setLedCoefRed(id, widget->getCoefRed());
		Settings::setLedCoefGreen(id, widget->getCoefGreen());
		Settings::setLedCoefBlue(id, widget->getCoefBlue());
	}

	cleanupPage();
	return true;
}

void GlobalColorCoefPage::cleanupPage()
{
	_keepAlive.stop();
	disconnect(&_keepAlive, &QTimer::timeout, this, &GlobalColorCoefPage::updateDevice);
	if (_ui) {
		disconnect(_ui->sbRed, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
		disconnect(_ui->sbGreen, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
		disconnect(_ui->sbBlue, qOverload<int>(&QSpinBox::valueChanged), this, &GlobalColorCoefPage::onCoefValueChanged);
		disconnect(_ui->hsColorTemperature, &QSlider::valueChanged, this, &GlobalColorCoefPage::onColorTemperatureValueChanged);
		disconnect(_ui->cbMonitorSelect, qOverload<int>(&QComboBox::currentIndexChanged), this, &GlobalColorCoefPage::onMonitor_currentIndexChanged);

		const QSignalBlocker comboBlocker(_ui->cbMonitorSelect);
		_ui->cbMonitorSelect->clear();
	}
	_screens.clear();
	cleanupMonitors();
	cleanupGrabAreas();
}

void GlobalColorCoefPage::updateDevice()
{
	AbstractLedDevice * const ledDevice = device();
	if (!ledDevice || !_transSettings)
		return;

	QList<WBAdjustment> wblist;
	wblist.reserve(_transSettings->ledCount);

	constexpr const WBAdjustment defaultWB;
	for (int i = 0; i < _transSettings->ledCount; ++i) {
		if (_grabAreas.contains(i))
			wblist.append(_grabAreas[i]->getCoefs());
		else
			wblist.append(defaultWB);
	}

	ledDevice->updateWBAdjustments(wblist, true);
}

void GlobalColorCoefPage::onCoefValueChanged(int value)
{
	Q_UNUSED(value);

	const int idx = _ui->cbMonitorSelect->currentIndex();
	auto it = _screens.find(idx);
	if (it == _screens.end())
		return;

	WBAdjustment wba;
	wba.red = _ui->sbRed->value() / (double)_ui->sbRed->maximum();
	wba.green = _ui->sbGreen->value() / (double)_ui->sbGreen->maximum();
	wba.blue = _ui->sbBlue->value() / (double)_ui->sbBlue->maximum();

	MonitorSettings& settings = it.value();
	if (settings.screen) {
		const QRect screenGeom = settings.screen->geometry();
		for (GrabWidget * const widget : _grabAreas) {
			if (screenGeom.contains(widget->geometry().center()))
				widget->setCoefs(wba);
		}
	}

	settings.red = _ui->sbRed->value();
	settings.green = _ui->sbGreen->value();
	settings.blue = _ui->sbBlue->value();
	settings.colorTemp = _ui->hsColorTemperature->value();
}

void GlobalColorCoefPage::onColorTemperatureValueChanged(int value)
{
	const int idx = _ui->cbMonitorSelect->currentIndex();
	if (!_screens.contains(idx))
		return;

	const StructRgb whitePoint = PrismatikMath::whitePoint(value);
	_ui->sbRed->setValue(qRound(whitePoint.r / 2.55));
	_ui->sbGreen->setValue(qRound(whitePoint.g / 2.55));
	_ui->sbBlue->setValue(qRound(whitePoint.b / 2.55));

	auto it = _screens.find(idx);
	if (it == _screens.end())
		return;
	MonitorSettings& settings = it.value();
	settings.red = _ui->sbRed->value();
	settings.green = _ui->sbGreen->value();
	settings.blue = _ui->sbBlue->value();
	settings.colorTemp = value;
}

void GlobalColorCoefPage::cleanupMonitors()
{
	qDeleteAll(_monitorForms);
	_monitorForms.clear();
}

void GlobalColorCoefPage::addGrabArea(const int id)
{
	GrabWidget* const zone = new GrabWidget(id, AllowCoefConfig);

	zone->move(_transSettings->zonePositions.value(id));
	zone->resize(_transSettings->zoneSizes.value(id));
	if (_isInitFromSettings) {
		zone->setCoefRed(SettingsScope::Settings::getLedCoefRed(id));
		zone->setCoefGreen(SettingsScope::Settings::getLedCoefGreen(id));
		zone->setCoefBlue(SettingsScope::Settings::getLedCoefBlue(id));
	}
	zone->setAreaEnabled(_transSettings->zoneEnabled.value(id, false));
	zone->fillBackgroundWhite();
	zone->show();
	_grabAreas.insert(id, zone);
}

void GlobalColorCoefPage::cleanupGrabAreas()
{
	qDeleteAll(_grabAreas);
	_grabAreas.clear();
}

void GlobalColorCoefPage::onMonitor_currentIndexChanged(int idx)
{
	int i = 0;
	for (MonitorIdForm* const monitorId : _monitorForms)
		monitorId->setActive(idx == i++);

	const auto it = _screens.constFind(idx);
	if (it == _screens.constEnd())
		return;

	const MonitorSettings& settings = it.value();
	{
		const QSignalBlocker sbRedBlocker(_ui->sbRed);
		const QSignalBlocker hsRedBlocker(_ui->hsRed);
		_ui->hsRed->setValue(settings.red);
		_ui->sbRed->setValue(settings.red);
	}
	{
		const QSignalBlocker sbGreenBlocker(_ui->sbGreen);
		const QSignalBlocker hsGreenBlocker(_ui->hsGreen);
		_ui->hsGreen->setValue(settings.green);
		_ui->sbGreen->setValue(settings.green);
	}
	{
		const QSignalBlocker sbBlueBlocker(_ui->sbBlue);
		const QSignalBlocker hsBlueBlocker(_ui->hsBlue);
		_ui->hsBlue->setValue(settings.blue);
		_ui->sbBlue->setValue(settings.blue);
	}
	{
		const QSignalBlocker hsCtBlocker(_ui->hsColorTemperature);
		_ui->hsColorTemperature->setValue(settings.colorTemp);
	}
}
