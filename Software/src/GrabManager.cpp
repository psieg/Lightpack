/*
 * GrabManager.cpp
 *
 *	Created on: 26.07.2010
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

#include <QtMath>
#include <QApplication>

#include "debug.h"
#include "PrismatikMath.hpp"
#include "Settings.hpp"
#include "GrabWidget.hpp"
#include "GrabberContext.hpp"
#include "TimeEvaluations.hpp"
#include "WinAPIGrabber.hpp"
#include "DDuplGrabber.hpp"
#include "X11Grabber.hpp"
#include "MacOSCGGrabber.hpp"
#include "MacOSAVGrabber.h"
#include "D3D10Grabber.hpp"
#include "GrabManager.hpp"
#include "BlueLightReduction.hpp"
#ifdef Q_OS_WIN
#include "WinUtils.hpp"
#endif // Q_OS_WIN

using namespace SettingsScope;

using namespace std::chrono_literals;
constexpr const std::chrono::milliseconds FPS_UPDATE_INTERVAL = 500ms;
constexpr const std::chrono::milliseconds FAKE_GRAB_INTERVAL = 900ms;

#ifdef D3D10_GRAB_SUPPORT

#include "LightpackApplication.hpp"

static void *GetMainWindowHandle()
{
	return getLightpackApp()->getMainWindowHandle();
}
#endif

GrabManager::GrabManager(QWidget *parent) : QObject(parent)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	qRegisterMetaType<GrabResult>("GrabResult");

	m_parentWidget = parent;

	m_grabCountLastInterval = 0;
	m_grabCountThisInterval = 0;

	m_blueLightClient = nullptr;

	m_grabberContext = new GrabberContext();

	m_isSendDataOnlyIfColorsChanged = Settings::isSendDataOnlyIfColorsChanges();

	initGrabbers();
	m_grabber = queryGrabber(Settings::getGrabberType());

	m_timerUpdateFPS = new QTimer(this);
	m_timerUpdateFPS->setTimerType(Qt::PreciseTimer);
	connect(m_timerUpdateFPS, &QTimer::timeout, this, &GrabManager::timeoutUpdateFPS);
	m_timerUpdateFPS->setSingleShot(false);

	m_timerUpdateFPS->setInterval(FPS_UPDATE_INTERVAL);

	m_timerFakeGrab = new QTimer(this);
	m_timerFakeGrab->setTimerType(Qt::PreciseTimer);
	connect(m_timerFakeGrab, &QTimer::timeout, this, &GrabManager::timeoutFakeGrab);
	m_timerFakeGrab->setSingleShot(false);
	m_timerFakeGrab->setInterval(FAKE_GRAB_INTERVAL);

	m_dragPauseTracker.reset();
	m_isGrabWidgetsVisible = false;
	m_isGrabbingStarted = false;
	m_isScreenResizePending = false;

	initColorLists(MaximumNumberOfLeds::Default);
	initLedWidgets(MaximumNumberOfLeds::Default);

	setupScreenConnections();

	connect(qGuiApp, &QGuiApplication::screenAdded, this, &GrabManager::onScreenAdded);
	connect(qGuiApp, &QGuiApplication::screenRemoved, this, &GrabManager::onScreenRemoved);

	updateScreenGeometry();

	settingsProfileChanged(Settings::getCurrentProfileName());


	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "initialized";
}

GrabManager::~GrabManager()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	if (m_grabber != NULL && m_grabber->isGrabbingStarted())
		m_grabber->stopGrabbing();
	m_grabber = NULL;

#ifdef D3D10_GRAB_SUPPORT
	if (m_d3d10Grabber != NULL) {
		m_d3d10Grabber->disconnect(this);
		if (m_d3d10Grabber->isGrabbingStarted())
			m_d3d10Grabber->stopGrabbing();
		delete m_d3d10Grabber;
		m_d3d10Grabber = NULL;
	}
#endif

	delete m_timerFakeGrab;
	delete m_timerUpdateFPS;

	for (int i = 0; i < m_grabbers.size(); i++)
		if (m_grabbers[i]){
			DEBUG_LOW_LEVEL << "deleting " << m_grabbers[i]->name();
			delete m_grabbers[i];
			m_grabbers[i] = NULL;
		}

	m_grabbers.clear();

	if (m_blueLightClient)
	{
		delete m_blueLightClient;
		m_blueLightClient = nullptr;
	}

	m_dragPauseTracker.reset();
	for (int i = 0; i < m_ledWidgets.size(); i++)
	{
		delete m_ledWidgets[i];
	}

	m_ledWidgets.clear();

	delete m_grabberContext;
}

void GrabManager::advanceGrabEpoch(bool willGrab)
{
	const std::uint64_t epoch = m_frameEpochGate.advance(willGrab);
	if (epoch != 0) {
		QMetaObject::invokeMethod(this, [this, epoch]() {
			m_frameEpochGate.tryAccept(epoch);
		}, Qt::QueuedConnection);
	}
}

bool GrabManager::shouldGrab() const
{
	return m_isGrabbingStarted
		&& !m_isGrabbingSuspendedDueToDeviceError
		&& !m_isGrabbingPausedBySession;
}

bool GrabManager::updateGrabberRunningState()
{
	const bool hasPrimary = (m_grabber != NULL);
	const bool primaryRunning = hasPrimary && m_grabber->isGrabbingStarted();
#ifdef D3D10_GRAB_SUPPORT
	const bool hasD3d10 = (m_d3d10Grabber != NULL);
	const bool d3d10Running = hasD3d10 && m_d3d10Grabber->isGrabbingStarted();
#else
	const bool hasD3d10 = false;
	const bool d3d10Running = false;
#endif

	const GrabManagerPolicy::RunningStatePlan plan = GrabManagerPolicy::planRunningState(
		shouldGrab(), hasPrimary, primaryRunning, hasD3d10, d3d10Running);

	if (!plan.stopTimers) {
		if (plan.startFpsTimer && !m_timerUpdateFPS->isActive())
			m_timerUpdateFPS->start();
		if (plan.stopPrimary && m_grabber != NULL)
			m_grabber->stopGrabbing();
		if (plan.startPrimary && m_grabber != NULL)
			m_grabber->startGrabbing();
		return false;
	}

	bool wasRunning = m_timerUpdateFPS->isActive() || m_timerFakeGrab->isActive();
	clearColorsCurrent();
	m_timerUpdateFPS->stop();
	m_timerFakeGrab->stop();
	m_grabCountThisInterval = 0;
	m_grabCountLastInterval = 0;
	if (plan.stopPrimary && m_grabber != NULL) {
		wasRunning = true;
		m_grabber->stopGrabbing();
	}
#ifdef D3D10_GRAB_SUPPORT
	if (plan.stopD3d10 && m_d3d10Grabber != NULL) {
		wasRunning = true;
		m_d3d10Grabber->stopGrabbing();
	}
#endif
	if (wasRunning && m_grabber != NULL)
		emit ambilightTimeOfUpdatingColors(0);
	return wasRunning;
}

void GrabManager::start(bool isGrabEnabled)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isGrabEnabled;

	clearColorsNew();
	m_dragPauseTracker.reset();

	m_isGrabbingStarted = isGrabEnabled;
	m_isGrabbingSuspendedDueToDeviceError = false; // Don't restart after device recovery if the user stopped

	advanceGrabEpoch(shouldGrab());
	const bool stoppedRunning = updateGrabberRunningState();
	if (!isGrabEnabled && !stoppedRunning && m_grabber != NULL)
		emit ambilightTimeOfUpdatingColors(0);
}

void GrabManager::setSessionPaused(bool isPaused)
{
	if (m_isGrabbingPausedBySession == isPaused)
		return;

	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isPaused;
	m_isGrabbingPausedBySession = isPaused;
	if (isPaused) {
		for (int i = 0; i < m_ledWidgets.size(); i++)
			m_ledWidgets[i]->cancelResizeOrMove();
	}
	m_dragPauseTracker.reset();
	clearColorsNew();
	advanceGrabEpoch(shouldGrab());
	updateGrabberRunningState();
}

void GrabManager::ledDeviceCallSuccess(bool isSuccess) {
	if (!isSuccess) {
		if (!m_isGrabbingSuspendedDueToDeviceError && m_isGrabbingStarted) {
			DEBUG_LOW_LEVEL << Q_FUNC_INFO << "stopping grabbing while device is not available";
			m_isGrabbingSuspendedDueToDeviceError = true;
			clearColorsNew();
			advanceGrabEpoch(shouldGrab());
			updateGrabberRunningState();
		}
	} else if (m_isGrabbingSuspendedDueToDeviceError) {
		m_isGrabbingSuspendedDueToDeviceError = false;
		clearColorsNew();
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "device available again, resuming grabbing";
		advanceGrabEpoch(shouldGrab());
		updateGrabberRunningState();
	}
}

void GrabManager::ledDeviceOpenSuccess(bool isSuccess) {
	// Grabbing resumes on ledDeviceCallSuccess(true) once the post-open
	// replay succeeds, avoiding on/off flapping when open() succeeds but
	// writes keep failing.
	Q_UNUSED(isSuccess);
}

void GrabManager::onGrabberTypeChanged(const Grab::GrabberType grabberType)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << grabberType;
	QApplication::setOverrideCursor(Qt::WaitCursor);

	if (m_grabber != NULL && m_grabber->isGrabbingStarted()) {
		m_grabber->stopGrabbing();
	}

	clearColorsNew();
	m_grabber = queryGrabber(grabberType);
	advanceGrabEpoch(shouldGrab());
	updateGrabberRunningState();

	QApplication::restoreOverrideCursor();
}

void GrabManager::onGrabberStateChangeRequested(bool isStartRequested) {
#ifdef D3D10_GRAB_SUPPORT
	D3D10Grabber *grabber = qobject_cast<D3D10Grabber *>(sender());
	if (grabber == nullptr || grabber != m_d3d10Grabber) {
		qWarning() << Q_FUNC_INFO << "ignoring state change request from unknown or stale grabber";
		return;
	}

	const GrabManagerPolicy::D3d10HandoffAction action =
		GrabManagerPolicy::planD3d10Handoff(
			isStartRequested,
			shouldGrab(),
			Settings::isDx1011GrabberEnabled(),
			grabber != nullptr);

	switch (action) {
	case GrabManagerPolicy::D3d10HandoffAction::StartD3d10AndReconcile:
		grabber->setGrabInterval(Settings::getGrabSlowdown());
		grabber->startGrabbing();
		updateGrabberRunningState();
		break;
	case GrabManagerPolicy::D3d10HandoffAction::StopD3d10AndReconcile:
		if (grabber->isGrabbingStarted())
			grabber->stopGrabbing();
		updateGrabberRunningState();
		break;
	case GrabManagerPolicy::D3d10HandoffAction::Ignore:
		break;
	}
#else
	Q_UNUSED(isStartRequested)
#endif
}

void GrabManager::onGrabSlowdownChanged(int ms)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << ms;
	if (m_grabber)
		m_grabber->setGrabInterval(ms);
	else
		qWarning() << Q_FUNC_INFO << "trying to change grab slowdown while there is no grabber";
#ifdef D3D10_GRAB_SUPPORT
	if (m_d3d10Grabber)
		m_d3d10Grabber->setGrabInterval(ms);
#endif
}

void GrabManager::onGrabAvgColorsEnabledChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	m_avgColorsOnAllLeds = state;
}

void GrabManager::onGrabOverBrightenChanged(int value) {
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << value;
	m_overBrighten = value;
}

void GrabManager::syncBlueLightClient()
{
	const bool shouldUseClient = m_isApplyBlueLightReduction && !m_isApplyColorTemperature;

	if (shouldUseClient && m_blueLightClient == nullptr)
	{
		m_blueLightClient = BlueLightReduction::create();
		if (m_blueLightClient != nullptr)
		{
			m_blueLightCreateWarned = false;
		}
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
		else if (!m_blueLightCreateWarned)
		{
			m_blueLightCreateWarned = true;
			qWarning() << Q_FUNC_INFO << "could not create Blue Light Reduction client";
		}
#endif
	}
	else if (!shouldUseClient && m_blueLightClient != nullptr)
	{
		delete m_blueLightClient;
		m_blueLightClient = nullptr;
	}
}

void GrabManager::onGrabApplyBlueLightReductionChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	m_isApplyBlueLightReduction = state;
	if (!state)
		m_blueLightCreateWarned = false;
	syncBlueLightClient();
}

void GrabManager::onGrabApplyColorTemperatureChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	m_isApplyColorTemperature = state;
	syncBlueLightClient();
}

void GrabManager::onGrabColorTemperatureChanged(int value)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << value;
	m_colorTemperature = value;
}

void GrabManager::onGrabGammaChanged(double gamma)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << gamma;
	m_gamma = gamma;
}

void GrabManager::onSendDataOnlyIfColorsEnabledChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	m_isSendDataOnlyIfColorsChanged = state;
}

#ifdef D3D10_GRAB_SUPPORT
void GrabManager::onDx1011GrabberEnabledChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	reinitDx1011Grabber();
}

void GrabManager::onDx9GrabberEnabledChanged(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;
	reinitDx1011Grabber();
}
#endif

void GrabManager::setNumberOfLeds(int numberOfLeds)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << numberOfLeds;

	initColorLists(numberOfLeds);
	initLedWidgets(numberOfLeds);

	for (int i = 0; i < m_ledWidgets.size(); i++)
	{
		m_ledWidgets[i]->settingsProfileChanged();
		m_ledWidgets[i]->setVisible(m_isGrabWidgetsVisible);
	}
}

void GrabManager::reset()
{
	clearColorsCurrent();
}

void GrabManager::settingsProfileChanged(const QString &profileName)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;
	Q_UNUSED(profileName)

	m_isSendDataOnlyIfColorsChanged = Settings::isSendDataOnlyIfColorsChanges();
	m_avgColorsOnAllLeds = Settings::isGrabAvgColorsEnabled();
	m_overBrighten = Settings::getGrabOverBrighten();
	m_isApplyBlueLightReduction = Settings::isGrabApplyBlueLightReductionEnabled();
	m_isApplyColorTemperature = Settings::isGrabApplyColorTemperatureEnabled();
	m_colorTemperature = Settings::getGrabColorTemperature();
	m_gamma = Settings::getGrabGamma();
	syncBlueLightClient();

	setNumberOfLeds(Settings::getNumberOfLeds(Settings::getConnectedDevice()));
}

void GrabManager::setVisibleLedWidgets(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << state;

	m_isGrabWidgetsVisible = state;

	for (int i = 0; i < m_ledWidgets.size(); i++)
	{
		if (state)
		{
			m_ledWidgets[i]->show();
		} else {
			m_ledWidgets[i]->hide();
		}
	}

	if (!state)
		m_dragPauseTracker.reset();
}

void GrabManager::setColoredLedWidgets(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	// This slot is directly connected to radioButton toggled(bool) signal
	if (state)
	{
		for (int i = 0; i < m_ledWidgets.size(); i++)
			m_ledWidgets[i]->fillBackgroundColored();
	}
}

void GrabManager::setWhiteLedWidgets(bool state)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	// This slot is directly connected to radioButton toggled(bool) signal
	if (state)
	{
		for (int i = 0; i < m_ledWidgets.size(); i++)
			m_ledWidgets[i]->fillBackgroundWhite();
	}
}

void GrabManager::handleGrabbedColors()
{
	DEBUG_HIGH_LEVEL << Q_FUNC_INFO;

	if (!shouldGrab())
		return;

	if (m_grabber == NULL)
	{
		qCritical() << Q_FUNC_INFO << "m_grabber == NULL";
		return;
	}

	// Temporary switch off updating colors
	// if one of LED widgets resizing or moving
	if (m_dragPauseTracker.isPaused())
	{
		return;
	}

	// Work on a copy
	m_colorsProcessing = m_colorsNew;

	bool isColorsChanged = false;

	int avgR = 0, avgG = 0, avgB = 0;
	int countGrabEnabled = 0;

	if (m_isApplyColorTemperature)
	{
		PrismatikMath::applyColorTemperature(m_colorsProcessing, m_colorTemperature, m_gamma);
	}
	else if (m_isApplyBlueLightReduction && m_blueLightClient)
		m_blueLightClient->apply(m_colorsProcessing, SettingsScope::Profile::Grab::GammaDefault);

	if (m_avgColorsOnAllLeds)
	{
		for (int i = 0; i < m_ledWidgets.size(); i++)
		{
			if (m_ledWidgets[i]->isAreaEnabled())
			{
				avgR += qRed(m_colorsProcessing[i]);
				avgG += qGreen(m_colorsProcessing[i]);
				avgB += qBlue(m_colorsProcessing[i]);
				countGrabEnabled++;
			}
		}
		if (countGrabEnabled != 0)
		{
			avgR /= countGrabEnabled;
			avgG /= countGrabEnabled;
			avgB /= countGrabEnabled;
		}
		// Set one AVG color to all LEDs
		for (int ledIndex = 0; ledIndex < m_ledWidgets.size(); ledIndex++)
		{
			if (m_ledWidgets[ledIndex]->isAreaEnabled())
			{
				m_colorsProcessing[ledIndex] = qRgb(avgR, avgG, avgB);
			}
		}
	}

	for (int i = 0; i < m_ledWidgets.size(); i++)
	{
		QRgb newColor = m_colorsProcessing[i];
		if (m_overBrighten) {
			int dRed = qRed(newColor);
			int dGreen = qGreen(newColor);
			int dBlue = qBlue(newColor);
			int highest = qMax(dRed, qMax(dGreen, dBlue));
			double scaleFactor = qMin((100 + 5 * m_overBrighten) / 100.0, 255.0 / highest);
			newColor = qRgb(dRed * scaleFactor, dGreen * scaleFactor, dBlue * scaleFactor);
		}

		if (m_colorsCurrent[i] != newColor)
		{
			m_colorsCurrent[i] = newColor;
			isColorsChanged = true;
		}
	}

	if ((m_isSendDataOnlyIfColorsChanged == false) || isColorsChanged)
	{
		emit updateLedsColors(m_colorsCurrent);
	}

	m_grabCountThisInterval++;

	if (m_isSendDataOnlyIfColorsChanged == false)
	{
		m_timerFakeGrab->start();
	}
}

void GrabManager::timeoutFakeGrab()
{
	if (m_isSendDataOnlyIfColorsChanged == false && shouldGrab())
	{
		emit updateLedsColors(m_colorsCurrent);
	}
	else
	{
		m_timerFakeGrab->stop();
	}
}

void GrabManager::timeoutUpdateFPS()
{
	DEBUG_HIGH_LEVEL << Q_FUNC_INFO;
	emit ambilightTimeOfUpdatingColors((2.0 * FPS_UPDATE_INTERVAL.count()) / (m_grabCountLastInterval + m_grabCountThisInterval));

	m_grabCountLastInterval = m_grabCountThisInterval;
	m_grabCountThisInterval = 0;
}

void GrabManager::pauseWhileResizeOrMoving(int widgetId)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << widgetId;
	m_dragPauseTracker.onResizeOrMoveStarted(widgetId);
}

void GrabManager::resumeAfterResizeOrMoving(int widgetId)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << widgetId;
	m_dragPauseTracker.onResizeOrMoveCompleted(widgetId);
}

void GrabManager::updateScreenGeometry()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;
	m_lastScreenGeometry.clear();
	const QList<QScreen*> screenList = QGuiApplication::screens();
	for (QScreen* screen : screenList) {
		m_lastScreenGeometry.insert(screen, screen->geometry());
	}

	emit changeScreen();
	if (m_grabber == NULL)
	{
		qCritical() << Q_FUNC_INFO << "m_grabber == NULL";
		return;
	}
}

void GrabManager::setupScreenConnections()
{
	for (const QMetaObject::Connection &conn : m_screenConnections) {
		disconnect(conn);
	}
	m_screenConnections.clear();

	for (const QScreen* screen : QGuiApplication::screens()) {
		m_screenConnections.append(connect(screen, &QScreen::geometryChanged, this, [this](const QRect&) {
			this->scheduleScreenGeometryUpdate();
		}));
	}
}

void GrabManager::onScreenAdded(QScreen* screen)
{
	if (screen && !m_lastScreenGeometry.contains(screen)) {
		m_lastScreenGeometry.insert(screen, screen->geometry());
	}
	setupScreenConnections();
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	for (int i = 0; i < m_ledWidgets.size(); ++i) {
		if (QScreen *targetScreen = QGuiApplication::screenAt(m_ledWidgets[i]->geometry().center())) {
			m_ledWidgets[i]->setScreen(targetScreen);
			if (QWindow *wh = m_ledWidgets[i]->windowHandle()) {
				wh->setGeometry(m_ledWidgets[i]->geometry());
			}
		}
	}
#endif
	emit changeScreen();
}

void GrabManager::onScreenRemoved(QScreen* screen)
{
	m_lastScreenGeometry.remove(screen);
	setupScreenConnections();
	emit changeScreen();
}

void GrabManager::scheduleScreenGeometryUpdate()
{
	if (m_isScreenResizePending)
		return;

	m_isScreenResizePending = true;
	QTimer::singleShot(0, this, &GrabManager::applyScreenGeometryChanges);
}

void GrabManager::applyScreenGeometryChanges()
{
	m_isScreenResizePending = false;

	const QList<QScreen*> screens = QGuiApplication::screens();

	for (int i = 0; i < m_ledWidgets.size(); ++i) {
		const QPoint widgetCenter = m_ledWidgets[i]->geometry().center();
		QScreen *matchedScreen = nullptr;
		QRect lastScreenGeometry;

		for (QScreen *screen : screens) {
			const QRect prevGeom = m_lastScreenGeometry.value(screen);
			if (!prevGeom.isEmpty() && prevGeom.contains(widgetCenter)) {
				matchedScreen = screen;
				lastScreenGeometry = prevGeom;
				break;
			}
		}

		if (!matchedScreen)
			continue;

		const QRect screenGeometry = matchedScreen->geometry();
		if (screenGeometry.isEmpty() || screenGeometry == lastScreenGeometry)
			continue;

		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "screen resized from" << lastScreenGeometry << "to" << screenGeometry;

		const double scaleX = static_cast<double>(screenGeometry.width()) / lastScreenGeometry.width();
		const double scaleY = static_cast<double>(screenGeometry.height()) / lastScreenGeometry.height();

		const int width = qMax(1, static_cast<int>(PrismatikMath::round(scaleX * m_ledWidgets[i]->width())));
		const int height = qMax(1, static_cast<int>(PrismatikMath::round(scaleY * m_ledWidgets[i]->height())));
		const int x = screenGeometry.x() + static_cast<int>(PrismatikMath::round(scaleX * (m_ledWidgets[i]->x() - lastScreenGeometry.x())));
		const int y = screenGeometry.y() + static_cast<int>(PrismatikMath::round(scaleY * (m_ledWidgets[i]->y() - lastScreenGeometry.y())));

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
		m_ledWidgets[i]->setScreen(matchedScreen);
#endif
		m_ledWidgets[i]->move(x, y);
		m_ledWidgets[i]->resize(width, height);

		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "new values [" << i << "]" << "x =" << x << "y =" << y << "w =" << width << "h =" << height;
	}

	bool anyScreenGeometryChanged = false;
	for (QScreen *screen : screens) {
		const QRect geom = screen->geometry();
		if (m_lastScreenGeometry.value(screen) != geom)
			anyScreenGeometryChanged = true;
		m_lastScreenGeometry.insert(screen, geom);
	}
	if (anyScreenGeometryChanged)
		emit changeScreen();
}

void GrabManager::initGrabbers()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO;

	m_grabberContext->grabWidgets = &m_ledWidgets;
	m_grabberContext->grabResult = &m_colorsNew;

	for (int i = 0; i < Grab::GrabbersCount; i++)
		m_grabbers.append(NULL);

#ifdef WINAPI_GRAB_SUPPORT
	m_grabbers[Grab::GrabberTypeWinAPI] = initGrabber(new WinAPIGrabber(NULL, m_grabberContext));
#endif

#ifdef DDUPL_GRAB_SUPPORT
	DDuplGrabber* dDuplGrabber = new DDuplGrabber(NULL, m_grabberContext);
	m_grabbers[Grab::GrabberTypeDDupl] = initGrabber(dDuplGrabber);
	connect(this, &GrabManager::onSessionChange, dDuplGrabber, &DDuplGrabber::onSessionChange);
	connect(this, &GrabManager::changeScreen, dDuplGrabber, &DDuplGrabber::onDisplayChange);
#endif

#ifdef X11_GRAB_SUPPORT
	X11Grabber* x11Grabber = new X11Grabber(NULL, m_grabberContext);
	m_grabbers[Grab::GrabberTypeX11] = initGrabber(x11Grabber);
	connect(this, &GrabManager::changeScreen, x11Grabber, &X11Grabber::onDisplayChange);
#endif

#ifdef MAC_OS_CG_GRAB_SUPPORT
	m_grabbers[Grab::GrabberTypeMacCoreGraphics] = initGrabber(new MacOSCGGrabber(NULL, m_grabberContext));
#endif
#ifdef MAC_OS_AV_GRAB_SUPPORT
	MacOSAVGrabber* macOSAVGrabber = new MacOSAVGrabber(NULL, m_grabberContext);
	m_grabbers[Grab::GrabberTypeMacAVFoundation] = initGrabber(macOSAVGrabber);
	connect(this, &GrabManager::onSessionChange, macOSAVGrabber, &MacOSAVGrabber::onSessionChange);
	connect(this, &GrabManager::changeScreen, macOSAVGrabber, &MacOSAVGrabber::onDisplayChange);
#endif
#ifdef D3D10_GRAB_SUPPORT
	if (Settings::isDx1011GrabberEnabled()) {
		m_d3d10Grabber = static_cast<D3D10Grabber *>(initGrabber(new D3D10Grabber(NULL, m_grabberContext, &GetMainWindowHandle, Settings::isDx9GrabbingEnabled())));
		connect(m_d3d10Grabber, &D3D10Grabber::grabberStateChangeRequested, this, &GrabManager::onGrabberStateChangeRequested);
		connect(getLightpackApp(), &LightpackApplication::postInitialization, m_d3d10Grabber, &D3D10Grabber::init);
	} else {
		m_d3d10Grabber = NULL;
	}
#endif
}

GrabberBase *GrabManager::initGrabber(GrabberBase * grabber) {
	QMetaObject::invokeMethod(grabber, "setGrabInterval", Qt::QueuedConnection, Q_ARG(int, Settings::getGrabSlowdown()));
	bool isConnected = connect(grabber, &GrabberBase::frameGrabAttempted, this, &GrabManager::onFrameGrabAttempted, Qt::QueuedConnection);
	Q_ASSERT_X(isConnected, "connecting grabber to grabManager", "failed");
	Q_UNUSED(isConnected);

	return grabber;
}

#ifdef D3D10_GRAB_SUPPORT
void GrabManager::reinitDx1011Grabber() {
	QApplication::setOverrideCursor(Qt::WaitCursor);

	if (m_d3d10Grabber) {
		m_d3d10Grabber->disconnect(this);
		if (m_d3d10Grabber->isGrabbingStarted())
			m_d3d10Grabber->stopGrabbing();
		delete m_d3d10Grabber;
		m_d3d10Grabber = NULL;
	}

	if (Settings::isDx1011GrabberEnabled()) {
		m_d3d10Grabber = static_cast<D3D10Grabber *>(initGrabber(new D3D10Grabber(NULL, m_grabberContext, &GetMainWindowHandle, Settings::isDx9GrabbingEnabled())));
		connect(m_d3d10Grabber, &D3D10Grabber::grabberStateChangeRequested, this, &GrabManager::onGrabberStateChangeRequested);
		m_d3d10Grabber->setGrabInterval(Settings::getGrabSlowdown());
		m_d3d10Grabber->init();
	}

	advanceGrabEpoch(shouldGrab());
	updateGrabberRunningState();

	QApplication::restoreOverrideCursor();
}
#endif

GrabberBase *GrabManager::queryGrabber(Grab::GrabberType grabberType)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "grabberType:" << grabberType;
	GrabberBase *result;

	if (m_grabbers[grabberType] != NULL) {
		result = m_grabbers[grabberType];
	} else {
		qCritical() << Q_FUNC_INFO << "unsupported for the platform grabber type: " << grabberType << ", using QtGrabber";
		result = m_grabbers[Grab::GrabberTypeQt];
	}

	if (result != NULL)
		result->setGrabInterval(Settings::getGrabSlowdown());

	return result;
}

void GrabManager::onFrameGrabAttempted(GrabResult grabResult) {
	if (grabResult == GrabResultOk && m_frameEpochGate.isAcceptingFrames() && shouldGrab()) {
		handleGrabbedColors();
	}
}

void GrabManager::initColorLists(int numberOfLeds)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << numberOfLeds;

	m_colorsCurrent.clear();
	m_colorsNew.clear();

	for (int i = 0; i < numberOfLeds; i++)
	{
		m_colorsCurrent << 0;
		m_colorsNew		<< 0;
	}
}

void GrabManager::clearColorsNew()
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO;

	for (int i = 0; i < m_colorsNew.size(); i++)
	{
		m_colorsNew[i] = 0;
	}
}

void GrabManager::clearColorsCurrent()
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO;

	for (int i = 0; i < m_colorsCurrent.size(); i++)
	{
		m_colorsCurrent[i] = 0;
	}
}

void GrabManager::initLedWidgets(int numberOfLeds)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << numberOfLeds;
	if (numberOfLeds == 0) {
		qWarning() << Q_FUNC_INFO << "Grabbing 0 LEDs!";
	}

	const int widgetFlags = SyncSettings | AllowCoefConfig | AllowEnableConfig | AllowColorCycle | AllowMove | AllowResize;

	if (m_ledWidgets.size() == 0)
	{
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "First widget initialization";

		GrabWidget * ledWidget = new GrabWidget(m_ledWidgets.size(), widgetFlags, &m_ledWidgets, m_parentWidget);

		connect(ledWidget, &GrabWidget::resizeOrMoveStarted, this, &GrabManager::pauseWhileResizeOrMoving);
		connect(ledWidget, &GrabWidget::resizeOrMoveCompleted, this, &GrabManager::resumeAfterResizeOrMoving);

// TODO: Check out this line!
//			First LED widget using to determine grabbing-monitor in WinAPI version of Grab
//		connect(ledWidget, SIGNAL(resizeOrMoveCompleted(int)), this, &GrabManager::firstWidgetPositionChanged);

		m_ledWidgets << ledWidget;

//		firstWidgetPositionChanged();
	}

	int diff = numberOfLeds - m_ledWidgets.size();

	if (diff > 0)
	{
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Append" << diff << "grab widgets";

		for (int i = 0; i < diff; i++)
		{
			GrabWidget * ledWidget = new GrabWidget(m_ledWidgets.size(), widgetFlags, &m_ledWidgets, m_parentWidget);

			connect(ledWidget, &GrabWidget::resizeOrMoveStarted, this, &GrabManager::pauseWhileResizeOrMoving);
			connect(ledWidget, &GrabWidget::resizeOrMoveCompleted, this, &GrabManager::resumeAfterResizeOrMoving);

			m_ledWidgets << ledWidget;
		}
	} else {
		diff *= -1;
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Remove last" << diff << "grab widgets";

		while (diff --> 0)
		{
			GrabWidget *widget = m_ledWidgets.last();
			m_dragPauseTracker.onWidgetRemoved(widget->getId());
			widget->hide();
			widget->deleteLater();
			m_ledWidgets.removeLast();
		}
	}

	if (m_ledWidgets.size() != numberOfLeds)
		qCritical() << Q_FUNC_INFO << "Fail: m_ledWidgets.size()" << m_ledWidgets.size() << " != numberOfLeds" << numberOfLeds;
}
