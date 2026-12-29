/*
 * ConfigureDevicePowerPage.cpp
 *
 *	Created on: 15/02/2020
 *		Project: Prismatik
 *
 *	Copyright (c) 2013 Tim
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

#include <QMessageBox>

#include "ConfigureDevicePowerPage.hpp"
#include "ui_ConfigureDevicePowerPage.h"
#include "Settings.hpp"
#include "LedDeviceDrgb.hpp"
#include "LedDeviceDnrgb.hpp"
#include "LedDeviceWarls.hpp"
#include "Wizard.hpp"

using namespace SettingsScope;

ConfigureDevicePowerPage::ConfigureDevicePowerPage(bool isInitFromSettings, const QSharedPointer<TransientSettings> &ts, QWidget *parent):
	QWizardPage(parent),
	SettingsAwareTrait(isInitFromSettings, ts),
	ui(new Ui::ConfigureDevicePowerPage)
{
	ui->setupUi(this);
}

SupportedDevices::DeviceType ConfigureDevicePowerPage::resolveDeviceType() const
{
	if (field(QStringLiteral("isLightpack")).toBool())
		return SupportedDevices::DeviceTypeLightpack;
	if (field(QStringLiteral("isDrgb")).toBool())
		return SupportedDevices::DeviceTypeDrgb;
	if (field(QStringLiteral("isDnrgb")).toBool())
		return SupportedDevices::DeviceTypeDnrgb;
	if (field(QStringLiteral("isWarls")).toBool())
		return SupportedDevices::DeviceTypeWarls;
	if (field(QStringLiteral("isAdalight")).toBool())
		return SupportedDevices::DeviceTypeAdalight;
	if (field(QStringLiteral("isArdulight")).toBool())
		return SupportedDevices::DeviceTypeArdulight;
	if (field(QStringLiteral("isVirtual")).toBool())
		return SupportedDevices::DeviceTypeVirtual;
	if (field(QStringLiteral("isAlienFx")).toBool())
		return SupportedDevices::DeviceTypeAlienFx;
	return SupportedDevices::DefaultDeviceType;
}

void ConfigureDevicePowerPage::initializePage()
{
	const SupportedDevices::DeviceType device = resolveDeviceType();

	ui->sbLedMilliAmps->setValue(Settings::getDeviceLedMilliAmps(device));
	ui->sbPowerSupplyAmps->setValue(Settings::getDevicePowerSupplyAmps(device));
}


bool ConfigureDevicePowerPage::validatePage()
{
	const SupportedDevices::DeviceType device = resolveDeviceType();

	const int ledMilliAmps = ui->sbLedMilliAmps->value();
	const double powerSupplyAmps = ui->sbPowerSupplyAmps->value();

	Settings::setDeviceLedMilliAmps(device, ledMilliAmps);
	Settings::setDevicePowerSupplyAmps(device, powerSupplyAmps);

	if (_transSettings && _transSettings->ledDevice) {
		_transSettings->ledDevice->setLedMilliAmps(ledMilliAmps);
		_transSettings->ledDevice->setPowerSupplyAmps(powerSupplyAmps);
	}

	return true;
}

ConfigureDevicePowerPage::~ConfigureDevicePowerPage()
{
	delete ui;
}
