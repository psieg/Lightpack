/*
 * GlobalColorCoefPage.hpp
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

#ifndef GLOBALCOLORCOEFPAGE_HPP
#define GLOBALCOLORCOEFPAGE_HPP

#include <QList>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include "WizardPageUsingDevice.hpp"
#include "SettingsAwareTrait.hpp"

namespace Ui {
class GlobalColorCoefPage;
}
class MonitorIdForm;

class GlobalColorCoefPage : public WizardPageUsingDevice
{
	Q_OBJECT

public:
	explicit GlobalColorCoefPage(bool isInitFromSettings, const QSharedPointer<TransientSettings> &ts, QWidget *parent = 0);
	~GlobalColorCoefPage();

protected:
	void initializePage() override;
	void cleanupPage() override;
	bool validatePage() override;
	void changeEvent(QEvent *e) override;

private slots:
	void onCoefValueChanged(int value);
	void updateDevice();
	void onColorTemperatureValueChanged(int value);
	void onMonitor_currentIndexChanged(int idx);

private:
	void cleanupMonitors();
	void addGrabArea(const int id);
	void cleanupGrabAreas();
	void updateThemeIcons();

	struct MonitorSettings {
		int red{ 100 };
		int green{ 100 };
		int blue{ 100 };
		int colorTemp{ 6500 };

		QPointer<QScreen> screen;
	};

	Ui::GlobalColorCoefPage *_ui;
	QList<MonitorIdForm*> _monitorForms;
	QMap<int, GrabWidget*> _grabAreas;
	QTimer _keepAlive;
	QMap<int, MonitorSettings> _screens;
};

#endif // GLOBALCOLORCOEFPAGE_HPP
