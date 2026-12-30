/*
 * ZoneConfiguration.cpp
 *
 *	Created on: 10/25/2013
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

#include <QEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <algorithm>
#include "ZonePlacementPage.hpp"
#include "ui_ZonePlacementPage.h"
#include "WizardThemeHelper.hpp"
#include "AbstractLedDevice.hpp"
#include "Settings.hpp"
#include "CustomDistributor.hpp"
#include "GrabWidget.hpp"
#include "LedDeviceLightpack.hpp"
#include "MonitorIdForm.hpp"


ZonePlacementPage::ZonePlacementPage(bool isInitFromSettings, const QSharedPointer<TransientSettings> &ts, QWidget *parent):
	WizardPageUsingDevice(isInitFromSettings, ts, parent),
	_ui(new Ui::ZonePlacementPage)
{
	_ui->setupUi(this);
	_ledNumberUpdate.setSingleShot(true);
	updateThemeIcons();
}

ZonePlacementPage::~ZonePlacementPage()
{
	cleanupPage();
	delete _ui;
	_ui = nullptr;
}

void ZonePlacementPage::changeEvent(QEvent *e)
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
		for (MonitorIdForm* const monitorId : _monitorForms) {
			if (monitorId)
				monitorId->setBackgroundColor(palette().color(QPalette::Window));
		}
		break;
	default:
		break;
	}
}

void ZonePlacementPage::showEvent(QShowEvent *e)
{
	WizardPageUsingDevice::showEvent(e);
	if (_overlaysHidden)
		showOverlays();
}

void ZonePlacementPage::updateThemeIcons()
{
	if (!_ui)
		return;
	_ui->label_8->setText(WizardThemeHelper::adaptSettingsIconInHtml(_ui->label_8->text(), palette()));
}

void ZonePlacementPage::initializePage()
{
	using namespace SettingsScope;

	cleanupPage();

	if (!device() || !_transSettings)
		return;

	int i = 0;
	const QColor monitorBgColor = palette().color(QPalette::Window);
	for (QScreen* const screen : QGuiApplication::screens()) {
		if (!screen)
			continue;
		const QString& displayName = QStringLiteral("Display %1").arg(QString::number(i + 1));
		MonitorIdForm* const monitorIdForm = new MonitorIdForm(displayName, screen->geometry(), Qt::gray, monitorBgColor);
		monitorIdForm->show();
		_monitorForms.append(monitorIdForm);

		_ui->cbMonitorSelect->addItem(displayName, i);
		MonitorSettings settings;
		settings.screen = screen;
		saveMonitorSettings(settings);
		_screens.insert(i, settings);
		++i;
	}
	this->activateWindow();
	const int currentIdx = _ui->cbMonitorSelect->currentIndex();
	if (currentIdx >= 0 && currentIdx < _monitorForms.size())
		_monitorForms[currentIdx]->setActive(true);
	resetNewAreaRect();

	device()->setSmoothSlowdown(70);

	connect(_ui->pbAndromeda, &QPushButton::clicked, this, &ZonePlacementPage::onAndromeda_clicked);
	connect(_ui->pbCassiopeia, &QPushButton::clicked, this, &ZonePlacementPage::onCassiopeia_clicked);
	connect(_ui->pbPegasus, &QPushButton::clicked, this, &ZonePlacementPage::onPegasus_clicked);
	connect(_ui->pbApply, &QPushButton::clicked, this, &ZonePlacementPage::onApply_clicked);
	connect(_ui->pbClearDisplay, &QPushButton::clicked, this, &ZonePlacementPage::onClearDisplay_clicked);
	connect(_ui->cbMonitorSelect, qOverload<int>(&QComboBox::currentIndexChanged), this, &ZonePlacementPage::onMonitor_currentIndexChanged);

	connect(_ui->sbNumberOfLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onNumberOfLeds_valueChanged);
	connect(_ui->sbTopLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onTopLeds_valueChanged);
	connect(_ui->sbSideLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onSideLeds_valueChanged);

	{
		const QSignalBlocker numLedsBlocker(_ui->sbNumberOfLeds);
		_ui->sbNumberOfLeds->setMaximum(device()->maxLedsCount());
		_ui->sbStartingLed->setMaximum(std::max(1, device()->maxLedsCount() - 1));

		int monitorLedCount = 0;
		if (_isInitFromSettings) {
			const int ledCount = Settings::getNumberOfLeds(Settings::getConnectedDevice());
			_transSettings->ledCount = ledCount;
			_zonePool.reserve(_transSettings->ledCount);
			for (MonitorSettings& settings : _screens) {
				if (!settings.screen)
					continue;
				const QRect screenGeom = settings.screen->geometry();
				int startingLed = -1;
				for (int led = 0; led < ledCount; led++) {
					const QRect areaGeometry(Settings::getLedPosition(led), Settings::getLedSize(led));
					if (screenGeom.contains(areaGeometry.center())) {
						addGrabArea(settings.grabAreas, led, areaGeometry, Settings::isLedEnabled(led));
						startingLed = startingLed < 0 ? led : std::min(led, startingLed);
					}
				}
				settings.startingLed = startingLed;
			}
			const auto it = _screens.constFind(currentIdx);
			if (it != _screens.constEnd()) {
				monitorLedCount = it.value().grabAreas.count();
				_ui->sbStartingLed->setValue(it.value().startingLed + 1);
			}
			if (monitorLedCount == 0)
				monitorLedCount = device()->defaultLedsCount();
			_ui->sbNumberOfLeds->setValue(monitorLedCount);
		} else {
			monitorLedCount = device()->defaultLedsCount();
			_transSettings->ledCount = monitorLedCount;
			_ui->sbNumberOfLeds->setValue(monitorLedCount);
			onAndromeda_clicked();
		}
	}
	resetDeviceSettings();
	turnLightsOff();
	checkZoneIssues();

	connect(&_ledNumberUpdate, &QTimer::timeout, this, &ZonePlacementPage::onNumberOfLeds_timeout);
}

void ZonePlacementPage::cleanupPage()
{
	_overlaysHidden = false;
	_ledNumberUpdate.stop();
	disconnect(&_ledNumberUpdate, &QTimer::timeout, this, &ZonePlacementPage::onNumberOfLeds_timeout);
	if (_ui) {
		disconnect(_ui->pbAndromeda, &QPushButton::clicked, this, &ZonePlacementPage::onAndromeda_clicked);
		disconnect(_ui->pbCassiopeia, &QPushButton::clicked, this, &ZonePlacementPage::onCassiopeia_clicked);
		disconnect(_ui->pbPegasus, &QPushButton::clicked, this, &ZonePlacementPage::onPegasus_clicked);
		disconnect(_ui->pbApply, &QPushButton::clicked, this, &ZonePlacementPage::onApply_clicked);
		disconnect(_ui->pbClearDisplay, &QPushButton::clicked, this, &ZonePlacementPage::onClearDisplay_clicked);
		disconnect(_ui->cbMonitorSelect, qOverload<int>(&QComboBox::currentIndexChanged), this, &ZonePlacementPage::onMonitor_currentIndexChanged);
		disconnect(_ui->sbNumberOfLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onNumberOfLeds_valueChanged);
		disconnect(_ui->sbTopLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onTopLeds_valueChanged);
		disconnect(_ui->sbSideLeds, qOverload<int>(&QSpinBox::valueChanged), this, &ZonePlacementPage::onSideLeds_valueChanged);

		const QSignalBlocker comboBlocker(_ui->cbMonitorSelect);
		_ui->cbMonitorSelect->clear();
	}
	qDeleteAll(_zonePool);
	_zonePool.clear();
	cleanupGrabAreas();
	_screens.clear();
	cleanupMonitors();
}

void ZonePlacementPage::hideOverlays()
{
	_ledNumberUpdate.stop();
	for (MonitorIdForm* const monitorId : _monitorForms) {
		if (monitorId)
			monitorId->hide();
	}
	for (MonitorSettings& settings : _screens) {
		for (GrabWidget* const grabArea : settings.grabAreas) {
			if (grabArea)
				grabArea->hide();
		}
	}
	_overlaysHidden = true;
}

void ZonePlacementPage::showOverlays()
{
	_overlaysHidden = false;
	for (auto it = _screens.begin(); it != _screens.end(); ++it) {
		if (!it.value().screen)
			continue;
		const int idx = it.key();
		if (idx >= 0 && idx < _monitorForms.size() && _monitorForms[idx])
			_monitorForms[idx]->show();
		for (GrabWidget* const grabArea : it.value().grabAreas) {
			if (grabArea)
				grabArea->show();
		}
	}
	this->activateWindow();
	turnLightsOff();
}

void ZonePlacementPage::cleanupMonitors()
{
	qDeleteAll(_monitorForms);
	_monitorForms.clear();
}

void ZonePlacementPage::cleanupGrabAreas(int idx)
{
	QMap<int, MonitorSettings>::iterator it = _screens.begin();
	while (it != _screens.end()) {
		if (idx < 0 || idx == it.key()) {
			qDeleteAll(it.value().grabAreas);
			it.value().grabAreas.clear();
		}
		++it;
	}
}

void ZonePlacementPage::onClearDisplay_clicked()
{
	cleanupGrabAreas(_ui->cbMonitorSelect->currentIndex());
	checkZoneIssues();
}

bool ZonePlacementPage::checkZoneIssues()
{
	QMultiMap<int, std::nullptr_t> ids;
	// get all IDs (even repeating ones)
	for (const MonitorSettings& settings : _screens) {
		for (const GrabWidget* const widget : settings.grabAreas)
			ids.insert(widget->getId(), nullptr);
	}

	// build gap string list and gather overlaping IDs (no repeats)
	QStringList gapStrs;
	int prevId = -1;
	QList<int> overlapIds;
	QMultiMap<int, std::nullptr_t>::const_iterator idIt = ids.constBegin();
	while (idIt != ids.constEnd()) {
		const int id = idIt.key();
		const int delta = id - prevId;
		if (delta == 2)
			gapStrs << QString::number(id);
		else if (delta > 2)
			gapStrs << QStringLiteral("%1-%2").arg(QString::number(id - delta + 2), QString::number(id));
		else if (delta == 0)
			overlapIds << id;
		prevId = id;
		++idIt;
	}

	// condense overlapping IDs into "X-Y" ranges when possible and build the string list
	QStringList overlapStrs;
	prevId = -1;
	int overlapStart = -1;
	auto addOverlap = [&overlapStrs](const int overlapStart, const int prevId) {
		if (overlapStart == prevId)
			overlapStrs << QString::number(prevId + 1);
		else
			overlapStrs << QStringLiteral("%1-%2").arg(QString::number(overlapStart + 1), QString::number(prevId + 1));
	};
	for (const int id : overlapIds) {
		if (prevId > -1) {
			if (id - prevId > 1) {
				addOverlap(overlapStart, prevId);
				overlapStart = id;
			}
		} else
			overlapStart = id;
		prevId = id;
	}
	if (prevId > -1 && overlapStart > -1)
		addOverlap(overlapStart, prevId);

	QStringList errors;
	if (!gapStrs.isEmpty())
		errors << QStringLiteral("Missing LEDs: %1").arg(gapStrs.join(QStringLiteral(", ")));
	if (!overlapStrs.isEmpty())
		errors << QStringLiteral("LEDs on multiple displays: %1").arg(overlapStrs.join(QStringLiteral(", ")));
	if (!errors.isEmpty())
		errors << QStringLiteral("Adjust the number of LEDs and/or the starting LED for concerned displays");
	_ui->labelZoneIssues->setText(errors.join('\n'));
	return errors.isEmpty();
}

bool ZonePlacementPage::validatePage()
{
	if (!_transSettings)
		return false;

	if (_ledNumberUpdate.isActive()) {
		_ledNumberUpdate.stop();
		onNumberOfLeds_timeout();
	}

	if (!checkZoneIssues())
		return false;

	_transSettings->zonePositions.clear();
	_transSettings->zoneSizes.clear();
	_transSettings->zoneEnabled.clear();
	_transSettings->ledCount = 0;
	for (const MonitorSettings& settings : _screens) {
		for (const GrabWidget* const grabArea : settings.grabAreas) {
			_transSettings->zonePositions.insert(grabArea->getId(), grabArea->geometry().topLeft());
			_transSettings->zoneSizes.insert(grabArea->getId(), grabArea->geometry().size());
			_transSettings->zoneEnabled.insert(grabArea->getId(), grabArea->isAreaEnabled());
			_transSettings->ledCount = std::max(grabArea->getId() + 1, _transSettings->ledCount);
		}
	}

	hideOverlays();
	return true;
}

void ZonePlacementPage::resetNewAreaRect()
{
	const QRect screen = screenRect();
	_newAreaRect.setX(screen.left() + 150);
	_newAreaRect.setY(screen.top() + 150);
	_newAreaRect.setWidth(100);
	_newAreaRect.setHeight(100);
}

void ZonePlacementPage::distributeAreas(AreaDistributor *distributor, bool invertIds, int idOffset)
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	if (it == _screens.end())
		return;
	QList<GrabWidget*>& grabAreas = it.value().grabAreas;
	const int startId = _ui->sbStartingLed->value() - 1;

	for (GrabWidget* const widget : grabAreas)
		widget->hide();
	_zonePool.append(grabAreas);

	grabAreas.clear();
	grabAreas.reserve(distributor->areaCount());
	for(int i = 0; i < distributor->areaCount(); i++) {
		const ScreenArea * const sf = distributor->next();
		qDebug() << sf->hScanStart() << sf->vScanStart();

		const QRect r(sf->hScanStart(),
				sf->vScanStart(),
				(sf->hScanEnd() - sf->hScanStart()),
				(sf->vScanEnd() - sf->vScanStart()));
		int id = ((invertIds ? distributor->areaCount() - (i + 1) : i) + idOffset) % distributor->areaCount();
		id = (id + distributor->areaCount()) % distributor->areaCount();
		addGrabArea(grabAreas, id + startId, r);
		delete sf;
	}
	resetNewAreaRect();

	_transSettings->ledCount = 0;
	for (const MonitorSettings& settings : _screens) {
		for (const GrabWidget* const widget : settings.grabAreas)
			_transSettings->ledCount = std::max(widget->getId() + 1, _transSettings->ledCount);
	}
	checkZoneIssues();
}

void ZonePlacementPage::addGrabArea(QList<GrabWidget*>& list, int id, const QRect &r, const bool enabled)
{
	const bool reuse = !_zonePool.isEmpty();
	GrabWidget * const zone = reuse ? _zonePool.takeLast() : new GrabWidget(id, DimUntilInteractedWith | AllowEnableConfig | AllowMove | AllowResize, &list);

	zone->move(r.topLeft());
	zone->resize(r.size());
	zone->setAreaEnabled(enabled);
	if (reuse) {
		zone->setId(id);
		zone->setFellows(&list);
	} else {
		connect(zone, &GrabWidget::resizeOrMoveStarted, this, &ZonePlacementPage::turnLightOn);
		connect(zone, &GrabWidget::resizeOrMoveCompleted, this, qOverload<>(&ZonePlacementPage::turnLightsOff));
	}
	zone->show();
	list.append(zone);
}

void ZonePlacementPage::removeLastGrabArea()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	if (it == _screens.end() || it.value().grabAreas.isEmpty())
		return;
	QList<GrabWidget*>& grabAreas = it.value().grabAreas;
	_zonePool.append(grabAreas.takeLast());
	_zonePool.last()->hide();
}

QRect ZonePlacementPage::screenRect() const
{
	const int idx = _ui->cbMonitorSelect->currentIndex();
	const QScreen *s = nullptr;
	const auto it = _screens.constFind(idx);
	if (it != _screens.constEnd()) {
		if (!it.value().screen)
			return QRect();
		s = it.value().screen.data();
	} else {
		s = QGuiApplication::screens().value(idx, QGuiApplication::primaryScreen());
	}
	if (!s)
		return QRect();
	QRect screen = s->geometry();
	const int topMargin = std::floor(screen.height() * _ui->doubleSpinBox_topMargin->value() / 100.0);
	const int sideMargin = std::floor(screen.width() * _ui->doubleSpinBox_sideMargin->value() / 100.0);
	const int bottomMargin = std::floor(screen.height() * _ui->doubleSpinBox_bottomMargin->value() / 100.0);
	screen.setTopLeft(QPoint(screen.left() + sideMargin, screen.top() + topMargin));
	screen.setBottomRight(QPoint(screen.right() - sideMargin, screen.bottom() - bottomMargin));
	return screen;
}

void ZonePlacementPage::onAndromeda_clicked()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	const QRect screen = screenRect();
	const int numLeds = _ui->sbNumberOfLeds->value();
	if (it == _screens.end() || screen.isEmpty() || numLeds <= 0)
		return;
	const int bottomWidth = screen.width() * (1.0 - _ui->sbStandWidth->value() / 100.0);
	const int perimeter = screen.width() + screen.height() * 2 + bottomWidth;
	const int ledSize = std::max(1, perimeter / numLeds);

	const int bottomLeds = ((bottomWidth / ledSize) + 1) & ~1;//round up / down to next even number
	const int sideLeds = screen.height() / ledSize;
	const int topLeds = numLeds - bottomLeds - sideLeds * 2;
	CustomDistributor custom(
		screen,
		topLeds,
		sideLeds,
		bottomLeds,
		_ui->sbThickness->value() / 100.0,
		_ui->sbStandWidth->value() / 100.0,
		_ui->checkBox_skipCorners->isChecked()
	);

	distributeAreas(&custom, _ui->cbInvertOrder->isChecked(), _ui->sbNumberingOffset->value());
	_ui->sbTopLeds->setValue(topLeds);
	_ui->sbSideLeds->setValue(sideLeds);
	_ui->sbBottomLeds->setValue(bottomLeds);

	saveMonitorSettings(it.value());
}

void ZonePlacementPage::onCassiopeia_clicked()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	const QRect screen = screenRect();
	const int numLeds = _ui->sbNumberOfLeds->value();
	if (it == _screens.end() || screen.isEmpty() || numLeds <= 0)
		return;
	const int perimeter = screen.width() + screen.height() * 2;
	const int ledSize = std::max(1, perimeter / numLeds);
	const int sideLeds = screen.height() / ledSize;
	const int topLeds = numLeds - sideLeds * 2;
	CustomDistributor custom(
		screen,
		topLeds,
		sideLeds,
		0,
		_ui->sbThickness->value() / 100.0,
		_ui->sbStandWidth->value() / 100.0,
		_ui->checkBox_skipCorners->isChecked()
	);

	distributeAreas(&custom, _ui->cbInvertOrder->isChecked(), _ui->sbNumberingOffset->value());
	_ui->sbTopLeds->setValue(topLeds);
	_ui->sbSideLeds->setValue(sideLeds);
	_ui->sbBottomLeds->setValue(0);

	saveMonitorSettings(it.value());
}

void ZonePlacementPage::onPegasus_clicked()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	const QRect screen = screenRect();
	if (it == _screens.end() || screen.isEmpty())
		return;
	const int sideLeds = _ui->sbNumberOfLeds->value() / 2;
	CustomDistributor custom(
		screen,
		0,
		sideLeds,
		0,
		_ui->sbThickness->value() / 100.0,
		_ui->sbStandWidth->value() / 100.0,
		_ui->checkBox_skipCorners->isChecked()
	);

	distributeAreas(&custom, _ui->cbInvertOrder->isChecked(), _ui->sbNumberingOffset->value());
	_ui->sbTopLeds->setValue(0);
	_ui->sbSideLeds->setValue(sideLeds);
	_ui->sbBottomLeds->setValue(0);

	saveMonitorSettings(it.value());
}


void ZonePlacementPage::onApply_clicked()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	const QRect screen = screenRect();
	if (it == _screens.end() || screen.isEmpty())
		return;
	CustomDistributor custom(
		screen,
		_ui->sbTopLeds->value(),
		_ui->sbSideLeds->value(),
		_ui->sbBottomLeds->value(),
		_ui->sbThickness->value() / 100.0,
		_ui->sbStandWidth->value() / 100.0,
		_ui->checkBox_skipCorners->isChecked()
	);

	distributeAreas(&custom, _ui->cbInvertOrder->isChecked(), _ui->sbNumberingOffset->value());

	MonitorSettings& settings = it.value();
	_ui->sbNumberOfLeds->setValue(settings.grabAreas.size());
	saveMonitorSettings(settings);
}

void ZonePlacementPage::onNumberOfLeds_timeout()
{
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	if (it == _screens.end())
		return;

	const int numOfLed = _ui->sbNumberOfLeds->value();

	QList<GrabWidget*>& grabAreas = it.value().grabAreas;
	while (numOfLed < grabAreas.size())
		removeLastGrabArea();

	int maxId = 0;
	for (const GrabWidget* const widget : grabAreas)
		maxId = std::max(maxId, widget->getId());

	const QRect screen = screenRect();

	const int dx = 10;
	const int dy = 10;
	grabAreas.reserve(numOfLed);
	while (numOfLed > grabAreas.size()) {
		addGrabArea(grabAreas, ++maxId, _newAreaRect);
		if (_newAreaRect.right() + dx < screen.right()) {
			_newAreaRect.moveTo(_newAreaRect.x() + dx, _newAreaRect.y());
		} else if (_newAreaRect.bottom() + dy < screen.bottom()) {
			_newAreaRect.moveTo(screen.left() + 150, _newAreaRect.y() + dy);
		} else {
			_newAreaRect.moveTo(screen.left() + 150, screen.top() + 150);
		}
	}
	checkZoneIssues();
}

void ZonePlacementPage::onNumberOfLeds_valueChanged(int numOfLed)
{
	Q_UNUSED(numOfLed);
	// this delay is meant to leave the UI responsive while adjusting the number of leds
	// it has to be long enough to have the time to type 3-4 digits and/or adjust via spinbox controls
	// so the grab areas spawn/despawn has a higher chance of occurring when the user is done editing
	using namespace std::chrono_literals;
	_ledNumberUpdate.start(500ms);
}

void ZonePlacementPage::onTopLeds_valueChanged(int numOfLed)
{
	_ui->sbBottomLeds->setValue(_ui->sbNumberOfLeds->value() - numOfLed - _ui->sbSideLeds->value() * 2);
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	if (it != _screens.end())
		it.value().topLeds = numOfLed;
}

void ZonePlacementPage::onSideLeds_valueChanged(int numOfLed)
{
	_ui->sbBottomLeds->setValue(_ui->sbNumberOfLeds->value() - _ui->sbTopLeds->value() - numOfLed * 2);
	auto it = _screens.find(_ui->cbMonitorSelect->currentIndex());
	if (it != _screens.end())
		it.value().sideLeds = numOfLed;
}

void ZonePlacementPage::onMonitor_currentIndexChanged(int idx)
{
	int i = 0;
	for (MonitorIdForm* const monitorId : _monitorForms)
		monitorId->setActive(idx == i++);

	resetNewAreaRect();

	const auto it = _screens.constFind(idx);
	if (it == _screens.constEnd())
		return;

	const MonitorSettings& settings = it.value();
	_ui->sbStartingLed->setValue(settings.startingLed + 1);
	_ui->sbNumberOfLeds->blockSignals(true);
	const int ledCount = settings.grabAreas.count();
	const int defaultLedCount = device() ? device()->defaultLedsCount() : 0;
	_ui->sbNumberOfLeds->setValue(ledCount > 0 ? ledCount : defaultLedCount);
	_ui->sbNumberOfLeds->blockSignals(false);
	_ui->sbTopLeds->setValue(settings.topLeds);
	_ui->sbSideLeds->setValue(settings.sideLeds);
	_ui->sbNumberingOffset->setValue(settings.offset);
	_ui->sbThickness->setValue(settings.thickness);
	_ui->sbStandWidth->setValue(settings.standWidth);
	_ui->doubleSpinBox_topMargin->setValue(settings.topMargin);
	_ui->doubleSpinBox_sideMargin->setValue(settings.sideMargin);
	_ui->doubleSpinBox_bottomMargin->setValue(settings.bottomMargin);
	_ui->cbInvertOrder->setChecked(settings.invertOrder);
	_ui->checkBox_skipCorners->setChecked(settings.skipCorners);
}

void ZonePlacementPage::saveMonitorSettings(MonitorSettings& settings)
{
	settings.startingLed = _ui->sbStartingLed->value() - 1;
	settings.topLeds = _ui->sbTopLeds->value();
	settings.sideLeds = _ui->sbSideLeds->value();
	settings.offset = _ui->sbNumberingOffset->value();
	settings.thickness = _ui->sbThickness->value();
	settings.standWidth = _ui->sbStandWidth->value();
	settings.topMargin = _ui->doubleSpinBox_topMargin->value();
	settings.sideMargin = _ui->doubleSpinBox_sideMargin->value();
	settings.bottomMargin = _ui->doubleSpinBox_bottomMargin->value();
	settings.invertOrder = _ui->cbInvertOrder->isChecked();
	settings.skipCorners = _ui->checkBox_skipCorners->isChecked();
}
