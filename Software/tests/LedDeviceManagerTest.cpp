#include "LedDeviceManagerTest.hpp"

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPair>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QTimer>

#include <cstdio>
#include <memory>

#ifdef Q_OS_WIN
#if !defined NOMINMAX
#define NOMINMAX
#endif
#if !defined WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifdef Q_OS_LINUX
#include <QRegularExpression>
#include <QtSerialPort/QSerialPort>
#include <algorithm>
#include <fcntl.h>
#include <stdlib.h>
#endif

#include "../src/Settings.hpp"
#include "../src/SystemSession.hpp"
#include "../src/GrabWidget.hpp"
#include "../src/LightpackPluginInterface.hpp"
#include "../src/LedDeviceLightpack.hpp"
#include "../src/LedDeviceAdalight.hpp"
#include "../src/LedDeviceArdulight.hpp"
#include "../src/LedDeviceVirtual.hpp"
#include "../math/include/PrismatikMath.hpp"

using namespace SettingsScope;

MockLedDevice::MockLedDevice(QObject *parent)
	: AbstractLedDevice(parent)
{
}

void MockLedDevice::recordEvent(const QString &event)
{
	QMutexLocker locker(&m_mutex);
	m_events.append(event);
}

QStringList MockLedDevice::takeEvents()
{
	QMutexLocker locker(&m_mutex);
	QStringList out = m_events;
	m_events.clear();
	return out;
}

QStringList MockLedDevice::eventsSnapshot()
{
	QMutexLocker locker(&m_mutex);
	return m_events;
}

QList<QThread*> MockLedDevice::closeThreadsSnapshot()
{
	QMutexLocker locker(&m_mutex);
	return m_closeThreads;
}

QList<QThread*> MockLedDevice::openThreadsSnapshot()
{
	QMutexLocker locker(&m_mutex);
	return m_openThreads;
}

QList<QList<QRgb>> MockLedDevice::colorsHistorySnapshot()
{
	QMutexLocker locker(&m_mutex);
	return m_colorsHistory;
}

void MockLedDevice::emitOutOfBandError()
{
	QMetaObject::invokeMethod(this, [this]() {
		emit ioDeviceSuccess(false);
	}, Qt::QueuedConnection);
}

bool MockLedDevice::runNestedAckBatch(bool firstOk, bool secondOk)
{
	AckBatch outer(this);
	{
		AckBatch inner(this);
		ack(firstOk);
	}
	ack(secondOk);
	return true;
}

void MockLedDevice::open()
{
	{
		QMutexLocker locker(&m_mutex);
		m_openThreads.append(QThread::currentThread());
		m_events.append(QStringLiteral("open"));
	}

	if (holdOpen.load()) {
		openEnteredSem.release();
		openReleaseSem.acquire();
	}

	if (dropFirstOpenEmit.exchange(false))
		return; // Intentionally violate open() contract to test self-healing

	bool ok = nextOpenResult.load();
	if (failFirstOpenOnly.exchange(false))
		ok = false;

	emit openDeviceSuccess(ok);
}

void MockLedDevice::close()
{
	QMutexLocker locker(&m_mutex);
	m_closeThreads.append(QThread::currentThread());
	m_events.append(QStringLiteral("close"));
}

void MockLedDevice::setColors(const QList<QRgb> &colors)
{
	{
		QMutexLocker locker(&m_mutex);
		m_colorsHistory.append(colors);
		m_events.append(QStringLiteral("setColors"));
	}

	if (holdSetColors.load()) {
		setColorsEnteredSem.release();
		setColorsReleaseSem.acquire();
	}

	m_colorsSaved = colors;
	bool ok = nextSetColorsResult.load();
	if (failFirstSetColorsOnly.exchange(false))
		ok = false;
	ack(ok);
}

void MockLedDevice::switchOffLeds()
{
	recordEvent(QStringLiteral("offLeds"));
	if (holdOffLeds.load()) {
		offLedsEnteredSem.release();
		offLedsReleaseSem.acquire();
	}
	ack(nextOffLedsResult.load());
}

void MockLedDevice::setRefreshDelay(int)
{
	recordEvent(QStringLiteral("setRefreshDelay"));
	ack(true);
}

void MockLedDevice::setSmoothSlowdown(int)
{
	recordEvent(QStringLiteral("setSmoothSlowdown"));
	ack(true);
}

void MockLedDevice::setColorSequence(const QString &, bool)
{
	recordEvent(QStringLiteral("setColorSequence"));
	ack(true);
}

void MockLedDevice::requestFirmwareVersion()
{
	recordEvent(QStringLiteral("requestFirmwareVersion"));
	emit firmwareVersion(QStringLiteral("mock-1.0"));
	ack(true);
}

void MockLedDevice::setColorDepth(int)
{
	recordEvent(QStringLiteral("setColorDepth"));
	ack(true);
}

void MockLedDevice::updateDeviceSettings(bool updateColors)
{
	recordEvent(QStringLiteral("updateDeviceSettings"));
	AckBatch batch(this);
	if (callBaseUpdateSettings.load())
		AbstractLedDevice::updateDeviceSettings(updateColors);
	ack(nextUpdateSettingsResult.load());
}

void LedDeviceManagerTest::initTestCase()
{
	qRegisterMetaType<QList<QRgb>>("QList<QRgb>");
	qRegisterMetaType<SystemSession::Status>("SystemSession::Status");
	static QTemporaryDir s_configDir;
	QVERIFY(s_configDir.isValid());
	Settings::Initialize(s_configDir.path(), false);

	// Snapshot existing settings so this test suite does not pollute others
	m_prevConnectedDevice = Settings::getConnectedDevice();
	m_prevKeepLightsOnAfterSuspend = Settings::isKeepLightsOnAfterSuspend();
	m_prevBacklightEnabled = Settings::isBacklightEnabled();
	m_prevPingEverySecond = Settings::isPingDeviceEverySecond();

	Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
	Settings::setKeepLightsOnAfterSuspend(false);
	Settings::setIsBacklightEnabled(true);
	Settings::setPingDeviceEverySecond(true);
}

void LedDeviceManagerTest::cleanupTestCase()
{
	Settings::setConnectedDevice(m_prevConnectedDevice);
	Settings::setKeepLightsOnAfterSuspend(m_prevKeepLightsOnAfterSuspend);
	Settings::setIsBacklightEnabled(m_prevBacklightEnabled);
	Settings::setPingDeviceEverySecond(m_prevPingEverySecond);
}

void LedDeviceManagerTest::testAckBatchAndUpdateColorsFalse()
{
	MockLedDevice dev;
	QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);

	// Nested AckBatch emits exactly 1 ack (ANDing results)
	dev.runNestedAckBatch(true, true);
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.takeFirst().at(0).toBool(), true);

	dev.runNestedAckBatch(true, false);
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.takeFirst().at(0).toBool(), false);

	dev.runNestedAckBatch(false, true);
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.takeFirst().at(0).toBool(), false);

	// Section 1.6: every setter with updateColors == false must ack(true) once
	dev.setGamma(2.0, false);
	dev.setBrightness(80, false);
	dev.setBrightnessCap(90, false);
	dev.setDitheringEnabled(true, false);
	dev.setLedMilliAmps(60, false);
	dev.setPowerSupplyAmps(2.0, false);
	dev.setLuminosityThreshold(5, false);
	dev.setMinimumLuminosityThresholdEnabled(true, false);
	dev.updateWBAdjustments(QList<WBAdjustment>(), false);
	dev.updateLedEnabled(QList<bool>(), false);

	QCOMPARE(ackSpy.count(), 10);
	for (int i = 0; i < 10; ++i)
		QCOMPARE(ackSpy.at(i).at(0).toBool(), true);
	ackSpy.clear();

	// Composite updateDeviceSettings() emits exactly 1 ack
	dev.updateDeviceSettings();
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.takeFirst().at(0).toBool(), true);
}

void LedDeviceManagerTest::testCommandFailureTriggersRecoveryAndReplay()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);

	mgr.init();
	QTRY_COMPARE(openSpy.count(), 1);
	QTRY_VERIFY(ioSpy.count() >= 1 && ioSpy.last().at(0).toBool() == true);

	const QList<QRgb> red = { qRgb(255, 0, 0) };
	const QList<QRgb> blue = { qRgb(0, 0, 255) };

	mgr.setColors(red);
	QTRY_COMPARE(ioSpy.count(), 2);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);

	// Now fail setColors via commandCompleted(false) ONLY (no ioDeviceSuccess from device)
	ioSpy.clear();
	openSpy.clear();
	dev->takeEvents();
	dev->nextSetColorsResult.store(false);

	mgr.setColors(blue);

	// Must emit ioDeviceSuccess(false) once, enter Closed, and arm recreate timer
	QTRY_COMPARE(ioSpy.count(), 1);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
	QVERIFY(mgr.m_recreateTimer->isActive());

	// Allow writes to succeed again before recreate fires
	dev->nextSetColorsResult.store(true);

	// Wait for recreate -> open -> UpdateDeviceSettings -> SetColors(blue) replay
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && ioSpy.count() >= 3, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(ioSpy.at(1).at(0).toBool(), true);
	QCOMPARE(ioSpy.at(2).at(0).toBool(), true);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Ready);

	// Verify close() ran on m_ledDeviceThread, never on the manager thread
	const QList<QThread*> closeThreads = dev->closeThreadsSnapshot();
	QVERIFY(!closeThreads.isEmpty());
	for (QThread *t : closeThreads) {
		QCOMPARE(t, mgr.m_ledDeviceThread);
		QVERIFY(t != QThread::currentThread());
	}

	// Verify replay order after reopen: close -> open -> updateDeviceSettings -> setColors(blue)
	const QStringList events = dev->eventsSnapshot();
	const int closeIdx = events.indexOf(QStringLiteral("close"));
	const int openIdx = events.indexOf(QStringLiteral("open"), closeIdx + 1);
	const int settingsIdx = events.indexOf(QStringLiteral("updateDeviceSettings"), openIdx + 1);
	const int colorsIdx = events.lastIndexOf(QStringLiteral("setColors"));
	QVERIFY(closeIdx >= 0 && openIdx > closeIdx && settingsIdx > openIdx && colorsIdx > settingsIdx);
	QCOMPARE(dev->colorsHistorySnapshot().last(), blue);
}

void LedDeviceManagerTest::testCommandTimeoutSingleEmitAndLateAckIgnored()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);

	mgr.init();
	QTRY_COMPARE(openSpy.count(), 1);
	QTRY_COMPARE(ioSpy.count(), 1);
	ioSpy.clear();
	openSpy.clear();

	// Arm short command timeout only after init()'s UpdateDeviceSettings completes
	mgr.m_cmdTimeoutTimer->setInterval(60);

	// Hold setColors on device thread until command timeout fires
	dev->holdSetColors.store(true);
	dev->failFirstSetColorsOnly.store(true); // timed-out command's late ack will be false, replay succeeds

	const QList<QRgb> green = { qRgb(0, 255, 0) };
	mgr.setColors(green);

	QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 1000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

	// Restore generous timeout before replay so transient CI stalls cannot flake recovery
	mgr.m_cmdTimeoutTimer->setInterval(5000);

	// Allow future setColors to succeed without blocking, then release the timed-out one
	dev->holdSetColors.store(false);
	dev->setColorsReleaseSem.release();

	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready && ioSpy.count() >= 3, 2000);

	// Exactly one failure emitted from the timeout (not 2 from timeout, and not another from late ack)
	int falseCount = 0;
	for (const auto &sig : ioSpy) {
		if (!sig.at(0).toBool())
			++falseCount;
	}
	QCOMPARE(falseCount, 1);
}

void LedDeviceManagerTest::testBackoffResetsOnlyOnFrameCommand()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	// Simulate review item #3: open() AND UpdateDeviceSettings BOTH succeed,
	// while the replayed SetColors keeps failing (e.g. Lightpack colors.count() > maxLedsCount()).
	dev->callBaseUpdateSettings.store(false);
	dev->nextOpenResult.store(true);
	dev->nextUpdateSettingsResult.store(true);
	dev->nextSetColorsResult.store(false);

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

	const QList<QRgb> frame = { qRgb(100, 150, 200) };
	mgr.setColors(frame); // saved while Closed so replay queues UpdateDeviceSettings -> SetColors
	mgr.init();

	// Record each recreate timer expiration directly so runner pauses cannot skip a polling window
	QList<QPair<int, int>> observedBackoffs;
	connect(mgr.m_recreateTimer, &QTimer::timeout, this, [&]() {
		observedBackoffs.append(qMakePair(mgr.m_failedCreationAttempts, mgr.m_recreateTimer->interval()));
		if (observedBackoffs.size() == 3)
			dev->nextSetColorsResult.store(true);
	}, Qt::DirectConnection);

	// Wait for attempts 1 (200ms), 2 (500ms), 3 (1000ms) to fail and attempt 4 to succeed and reset backoff
	QTRY_VERIFY_WITH_TIMEOUT(
		observedBackoffs.size() >= 3
		&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
		&& mgr.m_failedCreationAttempts == 0,
		6000);
	QCOMPARE(observedBackoffs.size(), 3);
	QCOMPARE(observedBackoffs.at(0), qMakePair(1, 200));
	QCOMPARE(observedBackoffs.at(1), qMakePair(2, 500));
	QCOMPARE(observedBackoffs.at(2), qMakePair(3, 1000));
	QVERIFY(ioSpy.last().at(0).toBool());
}

void LedDeviceManagerTest::testSwitchOffOnQueueRaceAndPersistence()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	mgr.init();
	QTRY_VERIFY(ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

	// Part A (§1.3): hold an in-flight setColors, then rapid switchOff -> switchOn
	dev->takeEvents();
	dev->holdSetColors.store(true);
	const QList<QRgb> white = { qRgb(255, 255, 255) };
	mgr.setColors(white);
	QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));

	mgr.switchOffLeds();
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
	QVERIFY(mgr.m_cmdQueue.contains(LedDeviceCommands::OffLeds));

	mgr.switchOnLeds();
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOn);
	QVERIFY(!mgr.m_cmdQueue.contains(LedDeviceCommands::OffLeds));
	QVERIFY(mgr.m_cmdQueue.contains(LedDeviceCommands::SetColors));

	dev->holdSetColors.store(false);
	dev->setColorsReleaseSem.release();

	QTRY_VERIFY_WITH_TIMEOUT(mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 1000);
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOn);
	QVERIFY(!dev->eventsSnapshot().contains(QStringLiteral("offLeds")));

	// Part B (R5): switchOffLeds while device is in Closed/recovering state must replay OffLeds on reopen
	dev->takeEvents();
	dev->nextSetColorsResult.store(false);
	mgr.setColors(white);
	QTRY_COMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

	mgr.switchOffLeds();
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

	dev->nextSetColorsResult.store(true);
	QTRY_VERIFY_WITH_TIMEOUT(
		mgr.m_linkState == LedDeviceManager::LinkState::Ready &&
		dev->eventsSnapshot().contains(QStringLiteral("offLeds")),
		2000);

	const QStringList events = dev->eventsSnapshot();
	const int settingsIdx = events.lastIndexOf(QStringLiteral("updateDeviceSettings"));
	const int offIdx = events.lastIndexOf(QStringLiteral("offLeds"));
	QVERIFY(settingsIdx >= 0 && offIdx > settingsIdx);
}

void LedDeviceManagerTest::testSleepCancelsRecoveryClosesOnDeviceThreadAndResumes()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);

	mgr.init();
	QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1);

	const QList<QRgb> color = { qRgb(10, 20, 30) };
	mgr.setColors(color);
	QTRY_COMPARE(ioSpy.count(), 2);

	// Fail a command so m_recreateTimer is armed
	dev->nextSetColorsResult.store(false);
	mgr.setColors(color);
	QTRY_VERIFY(mgr.m_recreateTimer->isActive());

	// Enter Sleeping: must cancel recreate timer, send offLeds then close on device thread
	dev->takeEvents();
	dev->nextSetColorsResult.store(true);
	mgr.onSessionChange(SystemSession::Status::Sleeping);

	QVERIFY(mgr.m_isSleeping);
	QVERIFY(!mgr.m_recreateTimer->isActive());
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

	QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
	const QStringList sleepEvents = dev->eventsSnapshot();
	const int offIdx = sleepEvents.indexOf(QStringLiteral("offLeds"));
	const int closeIdx = sleepEvents.indexOf(QStringLiteral("close"));
	QVERIFY(offIdx >= 0 && closeIdx > offIdx);
	for (QThread *t : dev->closeThreadsSnapshot()) {
		QCOMPARE(t, mgr.m_ledDeviceThread);
	}

	// Frames arriving during sleep must NOT schedule recovery
	mgr.setColors(color);
	QTest::qWait(50);
	QVERIFY(!mgr.m_recreateTimer->isActive());

	// Resume twice (e.g. ResumingAutomatic + Resuming): must be idempotent (only 1 open!)
	openSpy.clear();
	dev->takeEvents();
	mgr.onSessionChange(SystemSession::Status::ResumingAutomatic);
	mgr.onSessionChange(SystemSession::Status::Resuming);

	QVERIFY(!mgr.m_isSleeping);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);
	QTest::qWait(100);
	QCOMPARE(openSpy.count(), 1);
	QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("open")), 1);

	// Sleep again, then wake via DisplayOn fallback (missed Resuming event)
	mgr.onSessionChange(SystemSession::Status::Sleeping);
	QVERIFY(mgr.m_isSleeping);
	QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().last() == QStringLiteral("close"), 1000);

	openSpy.clear();
	mgr.onSessionChange(SystemSession::Status::DisplayOn);
	QVERIFY(!mgr.m_isSleeping);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);
}

void LedDeviceManagerTest::testManualRecreateAndSwitchOnClearSleep()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	mgr.init();
	QTRY_VERIFY(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

	// Enter Sleeping and verify timer-driven recreate stays blocked while sleeping
	mgr.onSessionChange(SystemSession::Status::Sleeping);
	QVERIFY(mgr.m_isSleeping);
	openSpy.clear();
	mgr.onRecreateTimerTimeout();
	QTest::qWait(50);
	QVERIFY(mgr.m_isSleeping);
	QCOMPARE(openSpy.count(), 0);

	// Manual public recreateLedDevice() MUST clear m_isSleeping and recover
	mgr.recreateLedDevice();
	QVERIFY(!mgr.m_isSleeping);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);

	// Sleep again, then verify user switchOnLeds() also wakes and recovers
	mgr.onSessionChange(SystemSession::Status::Sleeping);
	QVERIFY(mgr.m_isSleeping);
	openSpy.clear();
	mgr.switchOnLeds();
	QVERIFY(!mgr.m_isSleeping);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);
}

void LedDeviceManagerTest::testUnattendedResumeAutomaticKeepsLedsOff()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	mgr.init();
	QTRY_VERIFY(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

	const QList<QRgb> warm = { qRgb(255, 180, 80) };
	mgr.setColors(warm);
	QTRY_VERIFY(mgr.m_isLastCommandCompleted);

	// Simulate LightpackApplication::onSessionChange(Sleeping) + LedDeviceManager::onSessionChange(Sleeping)
	mgr.switchOffLeds();
	mgr.onSessionChange(SystemSession::Status::Sleeping);
	QVERIFY(mgr.m_isSleeping);
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
	QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);

	// Unattended wake: ResumingAutomatic ONLY (app does NOT call switchOnLeds)
	openSpy.clear();
	dev->takeEvents();
	dev->callBaseUpdateSettings.store(false);
	mgr.onSessionChange(SystemSession::Status::ResumingAutomatic);

	// Device reopens, but backlight stays StatusOff and replays OffLeds (not SetColors)
	QTRY_VERIFY_WITH_TIMEOUT(
		openSpy.count() == 1 &&
		mgr.m_linkState == LedDeviceManager::LinkState::Ready &&
		dev->eventsSnapshot().contains(QStringLiteral("offLeds")),
		1500);
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
	QVERIFY(!dev->eventsSnapshot().contains(QStringLiteral("setColors")));

	// Later interactive resume: app calls switchOnLeds() + Resuming arrives
	dev->takeEvents();
	mgr.switchOnLeds();
	mgr.onSessionChange(SystemSession::Status::Resuming);
	QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("setColors")), 1000);
	QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOn);
	QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("open")), 0); // no redundant reopen
}

void LedDeviceManagerTest::testOverlappingOpensAndOutOfBandErrors()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

	// Hold open #1 on device thread, and make open #1 fail while open #2 succeeds
	dev->holdOpen.store(true);
	dev->failFirstOpenOnly.store(true);
	dev->nextOpenResult.store(true);

	mgr.init();
	QVERIFY(dev->openEnteredSem.tryAcquire(1, 1000));
	QCOMPARE(mgr.m_pendingOpens.value(dev), 1);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Opening);

	// Out-of-band error while Opening must be ignored
	dev->emitOutOfBandError();
	QTest::qWait(50);
	QCOMPARE(ioSpy.count(), 0);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Opening);

	// Trigger overlapping reopen while open #1 is still running
	mgr.recreateLedDevice();
	QCOMPARE(mgr.m_pendingOpens.value(dev), 2);

	// Release open #1 (fails) and let open #2 proceed (succeeds)
	dev->holdOpen.store(false);
	dev->openReleaseSem.release();

	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);
	QCOMPARE(mgr.m_pendingOpens.value(dev), 0);
	for (const auto &sig : ioSpy)
		QCOMPARE(sig.at(0).toBool(), true);

	QTRY_VERIFY(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted);

	// Now that link is Ready, out-of-band error MUST trigger recovery
	ioSpy.clear();
	openSpy.clear();
	dev->emitOutOfBandError();

	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && ioSpy.at(0).at(0).toBool() == false, 1000);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 2000);
}

void LedDeviceManagerTest::testDeviceSwitchABAStaleOpenIgnored()
{
	MockLedDevice *devA = new MockLedDevice();
	MockLedDevice *devB = new MockLedDevice();
	QHash<SupportedDevices::DeviceType, AbstractLedDevice *> map;
	map.insert(SupportedDevices::DeviceTypeVirtual, devA);
	map.insert(SupportedDevices::DeviceTypeLightpack, devB);

	TestableLedDeviceManager mgr(map);
	mgr.m_cmdTimeoutMs = 5000;
	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

	// Start opening A and hold open #1 (which will fail)
	Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
	devA->holdOpen.store(true);
	devA->failFirstOpenOnly.store(true);
	devA->nextOpenResult.store(true);
	devB->nextOpenResult.store(true);

	mgr.init();
	QVERIFY(devA->openEnteredSem.tryAcquire(1, 1000));
	QCOMPARE(mgr.m_pendingOpens.value(devA), 1);

	// Switch A -> B -> A while A's first open is still running on m_ledDeviceThread
	Settings::setConnectedDevice(SupportedDevices::DeviceTypeLightpack);
	mgr.recreateLedDevice();
	QCOMPARE(mgr.m_pendingOpens.value(devA), 1);
	QCOMPARE(mgr.m_pendingOpens.value(devB), 1);

	Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
	mgr.recreateLedDevice();
	QCOMPARE(mgr.m_pendingOpens.value(devA), 2);
	QCOMPARE(mgr.m_pendingOpens.value(devB), 1);

	// Release A's first (failing) open; B's open and A's second (succeeding) open run in FIFO order
	devA->holdOpen.store(false);
	devA->openReleaseSem.release();

	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 1500);
	QCOMPARE(mgr.m_pendingOpens.value(devA), 0);
	QCOMPARE(mgr.m_pendingOpens.value(devB), 0);
	for (const auto &sig : ioSpy)
		QCOMPARE(sig.at(0).toBool(), true);
}

void LedDeviceManagerTest::testPendingOpensSelfHealsAfterConsecutiveTimeouts()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;
	mgr.m_openTimeoutMs = 50;

	// First open drops openDeviceSuccess (leaking m_pendingOpens = 1); subsequent opens work normally.
	dev->dropFirstOpenEmit.store(true);
	dev->nextOpenResult.store(true);

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);

	mgr.init();

	// After 3 consecutive open timeouts, m_pendingOpens resets and the next retry recovers cleanly.
	QTRY_VERIFY_WITH_TIMEOUT(
		openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready,
		6000);
	QCOMPARE(mgr.m_pendingOpens.value(dev), 0);
	QCOMPARE(mgr.m_consecutiveOpenTimeouts, 0);
}

void LedDeviceManagerTest::testFirmwareVersionRequestedWhileOpeningIsReplayed()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;

	QSignalSpy fwSpy(&mgr, &LedDeviceManager::firmwareVersion);

	dev->holdOpen.store(true);
	mgr.init();
	QVERIFY(dev->openEnteredSem.tryAcquire(1, 1000));
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Opening);

	mgr.requestFirmwareVersion();
	QVERIFY(mgr.m_firmwareVersionRequested);

	dev->holdOpen.store(false);
	dev->openReleaseSem.release();

	QTRY_COMPARE_WITH_TIMEOUT(fwSpy.count(), 1, 1500);
	QCOMPARE(fwSpy.at(0).at(0).toString(), QStringLiteral("mock-1.0"));
	QTRY_VERIFY(!mgr.m_firmwareVersionRequested);
}

void LedDeviceManagerTest::testOpenTimeoutRetriesCleanly()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager mgr(dev);
	mgr.m_cmdTimeoutMs = 5000;
	mgr.m_openTimeoutMs = 60;

	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);

	dev->holdOpen.store(true);
	mgr.init();
	QVERIFY(dev->openEnteredSem.tryAcquire(1, 1000));

	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 1000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
	QVERIFY(mgr.m_recreateTimer->isActive());

	// Restore generous open timeout before open #2 so transient CI stalls cannot flake recovery
	mgr.m_openTimeoutTimer->setInterval(3000);

	// Release slow open #1 (returns true AFTER timeout while Closed -> ignored)
	// Then recreate timer fires open #2 -> transitions cleanly to Ready
	dev->holdOpen.store(false);
	dev->openReleaseSem.release();

	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 2000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 2 && ioSpy.last().at(0).toBool() == true, 1500);
}

void LedDeviceManagerTest::testSwitchOffLedsSyncFlushesWithInFlightSetColors()
{
	MockLedDevice *dev = new MockLedDevice();
	TestableLedDeviceManager *mgr = new TestableLedDeviceManager(dev);
	mgr->m_cmdTimeoutMs = 5000;
	QThread mgrThread;
	dev->moveToThread(&mgrThread);
	mgr->moveToThread(&mgrThread);
	mgrThread.start();

	struct ThreadCleanupGuard {
		MockLedDevice *dev;
		TestableLedDeviceManager *&mgr;
		QThread &mgrThread;
		~ThreadCleanupGuard() {
			dev->holdOpen.store(false);
			dev->holdSetColors.store(false);
			dev->holdOffLeds.store(false);
			dev->openReleaseSem.release(4);
			dev->setColorsReleaseSem.release(4);
			dev->offLedsReleaseSem.release(4);
			if (mgr) {
				QMetaObject::invokeMethod(mgr, [this]() {
					delete mgr;
					mgr = nullptr;
				}, Qt::BlockingQueuedConnection);
			}
			mgrThread.quit();
			mgrThread.wait(2000);
		}
	} cleanup{ dev, mgr, mgrThread };

	QSignalSpy openSpy(mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(mgr, &LedDeviceManager::ioDeviceSuccess);

	QVERIFY(QMetaObject::invokeMethod(mgr, "init", Qt::BlockingQueuedConnection));
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && ioSpy.count() >= 1, 2000);

	LedDeviceManager::LinkState linkState = LedDeviceManager::LinkState::Closed;
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &linkState]() {
		linkState = mgr->m_linkState;
	}, Qt::BlockingQueuedConnection));
	QCOMPARE(linkState, LedDeviceManager::LinkState::Ready);

	// 1. Hold a SetColors command in flight, enqueue a second SetColors, and hold OffLeds briefly
	dev->takeEvents();
	dev->holdSetColors.store(true);
	dev->holdOffLeds.store(true);

	const QList<QRgb> white = { qRgb(255, 255, 255) };
	const QList<QRgb> red = { qRgb(255, 0, 0) };
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, white)));
	QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));

	// Second SetColors stays queued while first is in flight and must be dropped by switchOffLedsSync
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, red)));
	bool redQueued = false;
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &redQueued]() {
		redQueued = mgr->m_cmdQueue.contains(LedDeviceCommands::SetColors);
	}, Qt::BlockingQueuedConnection));
	QVERIFY(redQueued);

	std::atomic<bool> offLedsEntered{ false };
	struct ReleaserThreadGuard {
		QThread *thread{ nullptr };
		MockLedDevice *dev{ nullptr };
		bool join(unsigned long timeoutMs = 2000) {
			if (!thread)
				return true;
			const bool finished = thread->wait(timeoutMs);
			if (finished) {
				delete thread;
				thread = nullptr;
			}
			return finished;
		}
		~ReleaserThreadGuard() {
			if (thread) {
				thread->requestInterruption();
				dev->holdSetColors.store(false);
				dev->holdOffLeds.store(false);
				dev->setColorsReleaseSem.release(4);
				dev->offLedsEnteredSem.release(1);
				dev->offLedsReleaseSem.release(4);
				thread->wait(2000);
				delete thread;
				thread = nullptr;
			}
		}
	} releaserGuard{ nullptr, dev };

	releaserGuard.thread = QThread::create([mgr, dev, &offLedsEntered]() {
		// Wait deterministically until switchOffLedsSync() has run enqueueSwitchOffLeds()
		// and entered its local QEventLoop on mgrThread.
		bool syncWaiting = false;
		QElapsedTimer syncWaitTimer;
		syncWaitTimer.start();
		while (!syncWaiting && !QThread::currentThread()->isInterruptionRequested() && syncWaitTimer.elapsed() < 2000) {
			QMetaObject::invokeMethod(mgr, [mgr, &syncWaiting]() {
				syncWaiting = (mgr->m_backlightStatus == Backlight::StatusOff
					&& mgr->m_cmdQueue.contains(LedDeviceCommands::OffLeds));
			}, Qt::BlockingQueuedConnection);
			if (!syncWaiting)
				QThread::msleep(1);
		}
		if (!syncWaiting || QThread::currentThread()->isInterruptionRequested())
			return;

		dev->holdSetColors.store(false);
		dev->setColorsReleaseSem.release();
		offLedsEntered.store(dev->offLedsEnteredSem.tryAcquire(1, 2000));
		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release();
	});
	QVERIFY(releaserGuard.thread != nullptr);
	releaserGuard.thread->start();

	QVERIFY(QMetaObject::invokeMethod(mgr, "switchOffLedsSync", Qt::BlockingQueuedConnection, Q_ARG(int, 2000)));
	QVERIFY(releaserGuard.join(2000));
	QVERIFY(offLedsEntered.load());

	// Immediately upon return (no waiting), OffLeds must have already completed on the device
	const QStringList events = dev->eventsSnapshot();
	QCOMPARE(events.count(QStringLiteral("setColors")), 1);
	QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
	QVERIFY(events.lastIndexOf(QStringLiteral("offLeds")) > events.lastIndexOf(QStringLiteral("setColors")));
	QCOMPARE(dev->colorsHistorySnapshot().last(), white);

	Backlight::Status status = Backlight::StatusOn;
	bool lastCmdDone = false;
	bool queueEmpty = false;
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &status, &lastCmdDone, &queueEmpty]() {
		status = mgr->m_backlightStatus;
		lastCmdDone = mgr->m_isLastCommandCompleted;
		queueEmpty = mgr->m_cmdQueue.isEmpty();
	}, Qt::BlockingQueuedConnection));
	QCOMPARE(status, Backlight::StatusOff);
	QVERIFY(lastCmdDone);
	QVERIFY(queueEmpty);

	// 2. Also verify idle Ready state flushes OffLeds synchronously
	dev->takeEvents();
	QVERIFY(QMetaObject::invokeMethod(mgr, "switchOffLedsSync", Qt::BlockingQueuedConnection, Q_ARG(int, 1000)));
	QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("offLeds")), 1);
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &status, &lastCmdDone]() {
		status = mgr->m_backlightStatus;
		lastCmdDone = mgr->m_isLastCommandCompleted;
	}, Qt::BlockingQueuedConnection));
	QCOMPARE(status, Backlight::StatusOff);
	QVERIFY(lastCmdDone);
}

void LedDeviceManagerTest::testSwitchOffLedsSyncBoundedTimeoutWhenStalled()
{
	// 1. Stalled OffLeds must return within bounded timeoutMs even when m_cmdTimeoutMs is larger
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		dev->holdOffLeds.store(true);

		QElapsedTimer elapsed;
		elapsed.start();
		mgr.switchOffLedsSync(120);
		const qint64 waitMs = elapsed.elapsed();

		QVERIFY2(waitMs >= 80 && waitMs < 1500, qPrintable(QStringLiteral("Unexpected waitMs=%1").arg(waitMs)));
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
		QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("offLeds")), 1);

		// Unblock device thread before mgr destruction
		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release();
		QTRY_VERIFY(mgr.m_isLastCommandCompleted);
	}

	// 2. Stalled SetColors that trips m_cmdTimeoutTimer wakes switchOffLedsSync immediately via resetCommandState()
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdSetColors.store(false);
			dev->setColorsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		mgr.m_cmdTimeoutTimer->setInterval(80);
		dev->holdSetColors.store(true);
		const QList<QRgb> blue = { qRgb(0, 0, 255) };
		mgr.setColors(blue);
		QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));

		QElapsedTimer elapsed;
		elapsed.start();
		mgr.switchOffLedsSync(2000);
		const qint64 waitMs = elapsed.elapsed();

		QVERIFY2(waitMs < 1000, qPrintable(QStringLiteral("Did not wake early on resetCommandState; waitMs=%1").arg(waitMs)));
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

		dev->holdSetColors.store(false);
		dev->setColorsReleaseSem.release();
	}

	// 3. Closed device returns immediately without waiting
	{
		MockLedDevice dev;
		TestableLedDeviceManager mgr(&dev);
		QElapsedTimer elapsed;
		elapsed.start();
		mgr.switchOffLedsSync(1000);
		QVERIFY(elapsed.elapsed() < 100);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
	}
}

void LedDeviceManagerTest::testPrepareForSleepSyncFlushesOffAndCloseBeforeReturn()
{
	MockLedDevice *dev = new MockLedDevice();
	auto *mgr = new TestableLedDeviceManager(dev);
	mgr->m_cmdTimeoutMs = 5000;
	QThread mgrThread;
	dev->moveToThread(&mgrThread);
	mgr->moveToThread(&mgrThread);
	mgrThread.start();

	struct Cleanup {
		MockLedDevice *dev;
		TestableLedDeviceManager *mgr;
		QThread &mgrThread;
		~Cleanup() {
			dev->holdSetColors.store(false);
			dev->holdOffLeds.store(false);
			dev->setColorsReleaseSem.release(8);
			dev->offLedsReleaseSem.release(8);
			if (mgrThread.isRunning()) {
				QMetaObject::invokeMethod(mgr, [m = mgr]() { delete m; }, Qt::BlockingQueuedConnection);
				mgrThread.quit();
				mgrThread.wait(2000);
			}
		}
	} cleanup{ dev, mgr, mgrThread };

	struct ReleaserThreadGuard {
		QThread *thread{ nullptr };
		MockLedDevice *dev{ nullptr };
		bool join(unsigned long timeoutMs = 2000) {
			if (!thread)
				return true;
			const bool finished = thread->wait(timeoutMs);
			if (finished) {
				delete thread;
				thread = nullptr;
			}
			return finished;
		}
		~ReleaserThreadGuard() {
			if (thread) {
				thread->requestInterruption();
				dev->holdSetColors.store(false);
				dev->holdOffLeds.store(false);
				dev->setColorsReleaseSem.release(4);
				dev->offLedsEnteredSem.release(1);
				dev->offLedsReleaseSem.release(4);
				thread->wait(2000);
				delete thread;
				thread = nullptr;
			}
		}
	};

	QSignalSpy openSpy(mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(mgr, &LedDeviceManager::ioDeviceSuccess);
	QVERIFY(QMetaObject::invokeMethod(mgr, "init", Qt::BlockingQueuedConnection));
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && ioSpy.count() >= 1, 2000);

	const QList<QRgb> white = { qRgb(255, 255, 255) };
	const QList<QRgb> red = { qRgb(255, 0, 0) };

	// Case 1: switchOff == true with in-flight SetColors, queued SetColors, and held OffLeds
	dev->takeEvents();
	dev->holdSetColors.store(true);
	dev->holdOffLeds.store(true);
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, white)));
	QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, red)));
	bool redQueued = false;
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &redQueued]() {
		redQueued = mgr->m_cmdQueue.contains(LedDeviceCommands::SetColors);
	}, Qt::BlockingQueuedConnection));
	QVERIFY(redQueued);

	std::atomic<bool> offLedsEntered{ false };
	{
		ReleaserThreadGuard releaser{ nullptr, dev };
		releaser.thread = QThread::create([mgr, dev, &offLedsEntered]() {
			bool syncWaiting = false;
			QElapsedTimer timer;
			timer.start();
			while (!syncWaiting && !QThread::currentThread()->isInterruptionRequested() && timer.elapsed() < 1000) {
				QMetaObject::invokeMethod(mgr, [mgr, &syncWaiting]() {
					syncWaiting = (mgr->m_isPreparingForSleep
						&& mgr->m_backlightStatus == Backlight::StatusOff
						&& mgr->m_cmdQueue.contains(LedDeviceCommands::OffLeds));
				}, Qt::BlockingQueuedConnection);
				if (!syncWaiting)
					QThread::msleep(1);
			}
			if (!syncWaiting || QThread::currentThread()->isInterruptionRequested())
				return;
			dev->holdSetColors.store(false);
			dev->setColorsReleaseSem.release();
			offLedsEntered.store(dev->offLedsEnteredSem.tryAcquire(1, 1000));
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release();
		});
		QVERIFY(releaser.thread != nullptr);
		releaser.thread->start();

		QVERIFY(QMetaObject::invokeMethod(mgr, "prepareForSleepSync", Qt::BlockingQueuedConnection,
			Q_ARG(bool, true), Q_ARG(int, 1000)));
		QVERIFY(releaser.join(2000));
	}
	QVERIFY(offLedsEntered.load());

	const QStringList events1 = dev->eventsSnapshot();
	QCOMPARE(events1.count(QStringLiteral("setColors")), 1);
	QCOMPARE(events1.count(QStringLiteral("offLeds")), 1);
	QCOMPARE(events1.count(QStringLiteral("close")), 1);
	const int setIdx1 = events1.indexOf(QStringLiteral("setColors"));
	const int offIdx1 = events1.indexOf(QStringLiteral("offLeds"));
	const int closeIdx1 = events1.indexOf(QStringLiteral("close"));
	QVERIFY(setIdx1 >= 0 && offIdx1 > setIdx1 && closeIdx1 > offIdx1);
	for (QThread *t : dev->closeThreadsSnapshot())
		QCOMPARE(t, mgr->m_ledDeviceThread);

	bool isSleeping = false;
	LedDeviceManager::LinkState linkState = LedDeviceManager::LinkState::Ready;
	Backlight::Status status = Backlight::StatusOn;
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &isSleeping, &linkState, &status]() {
		isSleeping = mgr->m_isSleeping;
		linkState = mgr->m_linkState;
		status = mgr->m_backlightStatus;
	}, Qt::BlockingQueuedConnection));
	QVERIFY(isSleeping);
	QCOMPARE(linkState, LedDeviceManager::LinkState::Closed);
	QCOMPARE(status, Backlight::StatusOff);

	// Subsequent queued onSessionChange(Sleeping) must be a no-op
	QVERIFY(QMetaObject::invokeMethod(mgr, "onSessionChange", Qt::BlockingQueuedConnection,
		Q_ARG(SystemSession::Status, SystemSession::Status::Sleeping)));
	QCOMPARE(dev->eventsSnapshot(), events1);

	// Case 2: wake, switch on, send color, then prepareForSleepSync(false, 1000) keeps StatusOn and closes
	openSpy.clear();
	QVERIFY(QMetaObject::invokeMethod(mgr, "switchOnLeds", Qt::QueuedConnection));
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1, 2000);
	QTRY_VERIFY_WITH_TIMEOUT([&]() {
		bool readyIdle = false;
		QMetaObject::invokeMethod(mgr, [mgr, &readyIdle]() {
			readyIdle = (mgr->m_linkState == LedDeviceManager::LinkState::Ready
				&& mgr->m_isLastCommandCompleted);
		}, Qt::BlockingQueuedConnection);
		return readyIdle;
	}(), 2000);
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, white)));
	QTRY_VERIFY_WITH_TIMEOUT([&]() {
		bool idle = false;
		QMetaObject::invokeMethod(mgr, [mgr, &idle]() { idle = mgr->m_isLastCommandCompleted; }, Qt::BlockingQueuedConnection);
		return idle;
	}(), 2000);

	dev->takeEvents();
	QVERIFY(QMetaObject::invokeMethod(mgr, "prepareForSleepSync", Qt::BlockingQueuedConnection,
		Q_ARG(bool, false), Q_ARG(int, 1000)));
	const QStringList events2 = dev->eventsSnapshot();
	QCOMPARE(events2.count(QStringLiteral("offLeds")), 0);
	QCOMPARE(events2.count(QStringLiteral("close")), 1);
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &isSleeping, &linkState, &status]() {
		isSleeping = mgr->m_isSleeping;
		linkState = mgr->m_linkState;
		status = mgr->m_backlightStatus;
	}, Qt::BlockingQueuedConnection));
	QVERIFY(isSleeping);
	QCOMPARE(linkState, LedDeviceManager::LinkState::Closed);
	QCOMPARE(status, Backlight::StatusOn);

	// Case 3: wake, hold SetColors, queue switchOffLeds(), then prepareForSleepSync(false, 1000) flushes pending OffLeds + close
	openSpy.clear();
	QVERIFY(QMetaObject::invokeMethod(mgr, "onSessionChange", Qt::QueuedConnection,
		Q_ARG(SystemSession::Status, SystemSession::Status::Resuming)));
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1, 2000);
	QTRY_VERIFY_WITH_TIMEOUT([&]() {
		bool readyIdle = false;
		QMetaObject::invokeMethod(mgr, [mgr, &readyIdle]() {
			readyIdle = (mgr->m_linkState == LedDeviceManager::LinkState::Ready
				&& mgr->m_isLastCommandCompleted);
		}, Qt::BlockingQueuedConnection);
		return readyIdle;
	}(), 2000);

	dev->takeEvents();
	dev->holdSetColors.store(true);
	dev->holdOffLeds.store(true);
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, white)));
	QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));
	QVERIFY(QMetaObject::invokeMethod(mgr, "switchOffLeds", Qt::BlockingQueuedConnection));

	offLedsEntered.store(false);
	{
		ReleaserThreadGuard releaser{ nullptr, dev };
		releaser.thread = QThread::create([mgr, dev, &offLedsEntered]() {
			bool syncWaiting = false;
			QElapsedTimer timer;
			timer.start();
			while (!syncWaiting && !QThread::currentThread()->isInterruptionRequested() && timer.elapsed() < 1000) {
				QMetaObject::invokeMethod(mgr, [mgr, &syncWaiting]() {
					syncWaiting = (mgr->m_isPreparingForSleep
						&& mgr->m_backlightStatus == Backlight::StatusOff
						&& mgr->m_cmdQueue.contains(LedDeviceCommands::OffLeds));
				}, Qt::BlockingQueuedConnection);
				if (!syncWaiting)
					QThread::msleep(1);
			}
			if (!syncWaiting || QThread::currentThread()->isInterruptionRequested())
				return;
			dev->holdSetColors.store(false);
			dev->setColorsReleaseSem.release();
			offLedsEntered.store(dev->offLedsEnteredSem.tryAcquire(1, 1000));
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release();
		});
		QVERIFY(releaser.thread != nullptr);
		releaser.thread->start();

		QVERIFY(QMetaObject::invokeMethod(mgr, "prepareForSleepSync", Qt::BlockingQueuedConnection,
			Q_ARG(bool, false), Q_ARG(int, 1000)));
		QVERIFY(releaser.join(2000));
	}
	QVERIFY(offLedsEntered.load());

	const QStringList events3 = dev->eventsSnapshot();
	QCOMPARE(events3.count(QStringLiteral("setColors")), 1);
	QCOMPARE(events3.count(QStringLiteral("offLeds")), 1);
	QCOMPARE(events3.count(QStringLiteral("close")), 1);
	const int setIdx3 = events3.indexOf(QStringLiteral("setColors"));
	const int offIdx3 = events3.indexOf(QStringLiteral("offLeds"));
	const int closeIdx3 = events3.indexOf(QStringLiteral("close"));
	QVERIFY(setIdx3 >= 0 && offIdx3 > setIdx3 && closeIdx3 > offIdx3);
	QVERIFY(QMetaObject::invokeMethod(mgr, [mgr, &isSleeping, &linkState, &status]() {
		isSleeping = mgr->m_isSleeping;
		linkState = mgr->m_linkState;
		status = mgr->m_backlightStatus;
	}, Qt::BlockingQueuedConnection));
	QVERIFY(isSleeping);
	QCOMPARE(linkState, LedDeviceManager::LinkState::Closed);
	QCOMPARE(status, Backlight::StatusOff);
}

void LedDeviceManagerTest::testPrepareForSleepSyncBoundedTimeoutWhenStalled()
{
	// 1. Stalled OffLeds must return within bounded timeoutMs and must not deadlock on close()
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		dev->holdOffLeds.store(true);
		QElapsedTimer elapsed;
		elapsed.start();
		mgr.prepareForSleepSync(true, 120);
		const qint64 waitMs = elapsed.elapsed();

		QVERIFY2(waitMs >= 80 && waitMs < 1500, qPrintable(QStringLiteral("Unexpected waitMs=%1").arg(waitMs)));
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
	}

	// 2. Stalled SetColors tripping m_cmdTimeoutTimer wakes early, queues best-effort OffLeds + close, and cancels recreate timer
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		mgr.m_cmdTimeoutTimer->setInterval(80);
		dev->takeEvents();
		dev->holdSetColors.store(true);
		const QList<QRgb> blue = { qRgb(0, 0, 255) };
		mgr.setColors(blue);
		QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));

		QElapsedTimer elapsed;
		elapsed.start();
		mgr.prepareForSleepSync(true, 200);
		const qint64 waitMs = elapsed.elapsed();

		QVERIFY2(waitMs < 1000, qPrintable(QStringLiteral("Did not bound wait on stalled SetColors; waitMs=%1").arg(waitMs)));
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
		QVERIFY(!mgr.m_recreateTimer->isActive());

		dev->holdSetColors.store(false);
		dev->setColorsReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
	}

	// 3. Direct switchOffLeds() + onSessionChange(Sleeping) must not emit duplicate OffLeds while OffLeds is in flight
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		dev->takeEvents();
		dev->holdOffLeds.store(true);
		mgr.switchOffLeds();
		QVERIFY(dev->offLedsEnteredSem.tryAcquire(1, 1000));
		mgr.onSessionChange(SystemSession::Status::Sleeping);

		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
	}

	// 4. Fallback onSessionChange(Sleeping) preserves pending queued OffLeds even when KeepLightsOnAfterSuspend is true
	{
		struct RestoreSuspendSetting {
			bool prev;
			~RestoreSuspendSetting() { Settings::setKeepLightsOnAfterSuspend(prev); }
		} restore{ Settings::isKeepLightsOnAfterSuspend() };
		Settings::setKeepLightsOnAfterSuspend(true);

		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		dev->takeEvents();
		dev->holdSetColors.store(true);
		const QList<QRgb> green = { qRgb(0, 255, 0) };
		mgr.setColors(green);
		QVERIFY(dev->setColorsEnteredSem.tryAcquire(1, 1000));
		mgr.switchOffLeds();
		QVERIFY(mgr.m_cmdQueue.contains(LedDeviceCommands::OffLeds));

		mgr.onSessionChange(SystemSession::Status::Sleeping);
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		dev->holdSetColors.store(false);
		dev->setColorsReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
	}
}

void LedDeviceManagerTest::testPrepareForShutdownSyncFlushesOffClosesAndRecoversOnCancel()
{
	// 1. prepareForShutdownSync(true) flushes OffLeds + closes on device thread, and EndingCancelled reopens cleanly
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		const QList<QRgb> white = { qRgb(255, 255, 255) };
		mgr.setColors(white);
		QTRY_VERIFY(mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		mgr.prepareForShutdownSync(true, 1000);

		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QCOMPARE(events.count(QStringLiteral("close")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);
		QVERIFY(!mgr.m_recreateTimer->isActive());

		// Cancelled OS shutdown reopens cleanly
		openSpy.clear();
		mgr.onSessionChange(SystemSession::Status::EndingCancelled);
		QVERIFY(!mgr.m_isShuttingDown);
		QTRY_VERIFY(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);

		// Turning LEDs back on restores colors
		dev->takeEvents();
		mgr.switchOnLeds();
		QTRY_VERIFY(mgr.m_isLastCommandCompleted && mgr.m_backlightStatus == Backlight::StatusOn);
		QVERIFY(dev->eventsSnapshot().contains(QStringLiteral("setColors")));
	}

	// 2. prepareForShutdownSync(false) closes without OffLeds; switchOnLeds() recovers from m_isShuttingDown
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		mgr.prepareForShutdownSync(false, 1000);

		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 0);
		QCOMPARE(events.count(QStringLiteral("close")), 1);
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOn);

		openSpy.clear();
		mgr.switchOnLeds();
		QVERIFY(!mgr.m_isShuttingDown);
		QTRY_VERIFY(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);
	}

	// 3. Stalled OffLeds during prepareForShutdownSync returns within bounded timeout and does not arm m_recreateTimer
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		mgr.m_cmdTimeoutTimer->setInterval(60);
		dev->holdOffLeds.store(true);

		QElapsedTimer elapsed;
		elapsed.start();
		mgr.prepareForShutdownSync(true, 150);
		const qint64 waitMs = elapsed.elapsed();

		QVERIFY2(waitMs < 1500, qPrintable(QStringLiteral("Unexpected waitMs=%1").arg(waitMs)));
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QVERIFY(!mgr.m_recreateTimer->isActive());

		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		QVERIFY(!mgr.m_recreateTimer->isActive());
	}

	// 4. prepareForShutdownSync(..., /*isFinalQuit=*/true) latches m_isFinalQuit so late queued wake/recreate cannot reopen
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		openSpy.clear();
		mgr.prepareForShutdownSync(true, 1000, true);
		QVERIFY(mgr.m_isFinalQuit);
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

		// Late queued session/recreate/switchOn events must all be ignored
		mgr.onSessionChange(SystemSession::Status::EndingCancelled);
		mgr.onSessionChange(SystemSession::Status::Resuming);
		mgr.onSessionChange(SystemSession::Status::Unlocking);
		mgr.switchOnLeds();
		mgr.recreateLedDevice();
		QCoreApplication::processEvents();

		QCOMPARE(openSpy.count(), 0);
		QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("open")), 0);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
	}
}

void LedDeviceManagerTest::testPrepareForSleepAndShutdownEdgeCases()
{
	// 1. Opening-state pending OffLeds: switchOffLeds() while Opening + prepareForSleepSync(false) still emits ledDeviceOffLeds before close
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOpen.store(false);
			dev->openReleaseSem.release(4);
		});
		mgr.m_openTimeoutMs = 5000;

		dev->holdOpen.store(true);
		mgr.init();
		QVERIFY(dev->openEnteredSem.tryAcquire(1, 1000));
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Opening);

		mgr.switchOffLeds();
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		dev->takeEvents();
		mgr.prepareForSleepSync(false, 120);
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

		dev->holdOpen.store(false);
		dev->openReleaseSem.release();
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
	}

	// 2. Non-SetColors command queued behind in-flight OffLeds must not suppress trailing fallback OffLeds on timeout
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		dev->holdOffLeds.store(true);
		mgr.switchOffLeds();
		QVERIFY(dev->offLedsEnteredSem.tryAcquire(1, 1000));
		QCOMPARE(mgr.m_inFlightCmd, std::optional<LedDeviceCommands::Cmd>(LedDeviceCommands::OffLeds));

		// Queue a non-SetColors command behind the stalled OffLeds
		mgr.setRefreshDelay(50);
		QVERIFY(mgr.m_cmdQueue.contains(LedDeviceCommands::SetRefreshDelay));

		// prepareForSleepSync times out while initial OffLeds is still held, so trailing OffLeds was never dispatched
		mgr.prepareForSleepSync(true, 100);
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);

		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release(4);
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 2);
		QVERIFY(events.lastIndexOf(QStringLiteral("close")) > events.lastIndexOf(QStringLiteral("offLeds")));
	}

	// 3. Re-entrant recreateLedDevice / switchOnLeds / onSessionChange(Resuming) queued during nested QEventLoop are ignored
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		dev->holdOffLeds.store(true);

		// Post conflicting slots that will execute inside switchOffLedsSync's nested QEventLoop
		bool nestedSlotsRan = false;
		QMetaObject::invokeMethod(&mgr, [&mgr, &nestedSlotsRan]() {
			nestedSlotsRan = true;
			QVERIFY(mgr.m_isPreparingForSleep);
			mgr.recreateLedDevice();
			mgr.switchOnLeds();
			mgr.onSessionChange(SystemSession::Status::Resuming);
		}, Qt::QueuedConnection);

		mgr.prepareForSleepSync(true, 120);
		QVERIFY(nestedSlotsRan);
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		dev->holdOffLeds.store(false);
		dev->offLedsReleaseSem.release(4);
		QTRY_VERIFY_WITH_TIMEOUT(dev->eventsSnapshot().contains(QStringLiteral("close")), 1000);
		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("open")), 0);
		QCOMPARE(events.count(QStringLiteral("close")), 1);
	}

	// 4. Queued non-OffLeds commands and re-entrant switchOffLeds/switchOffLedsSync during nested QEventLoop
	//    must not enqueue post-OffLeds commands or enter a second nested loop
	{
		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		const auto unblockDev = qScopeGuard([dev]() {
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release(4);
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		dev->takeEvents();
		dev->holdOffLeds.store(true);

		bool nestedSlotsRan = false;
		QMetaObject::invokeMethod(&mgr, [&mgr, dev, &nestedSlotsRan]() {
			nestedSlotsRan = true;
			QVERIFY(mgr.m_isPreparingForSleep);
			mgr.setRefreshDelay(50);
			mgr.switchOffLeds();
			mgr.switchOffLedsSync(500);
			QVERIFY(!mgr.m_cmdQueue.contains(LedDeviceCommands::SetRefreshDelay));
			QVERIFY(!mgr.m_cmdQueue.contains(LedDeviceCommands::OffLeds));
			// Release held OffLeds so prepareForSleepSync finishes cleanly without timing out
			dev->holdOffLeds.store(false);
			dev->offLedsReleaseSem.release();
		}, Qt::QueuedConnection);

		mgr.prepareForSleepSync(true, 1000);
		QVERIFY(nestedSlotsRan);
		QVERIFY(mgr.m_isSleeping);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCOMPARE(mgr.m_savedRefreshDelay, 50);

		const QStringList events = dev->eventsSnapshot();
		QCOMPARE(events.count(QStringLiteral("offLeds")), 1);
		QCOMPARE(events.count(QStringLiteral("setRefreshDelay")), 0);
		QCOMPARE(events.count(QStringLiteral("close")), 1);
		QVERIFY(events.indexOf(QStringLiteral("close")) > events.indexOf(QStringLiteral("offLeds")));
	}

	// 5. ResumingAutomatic with m_isSleeping && m_isShuttingDown must not clear m_isShuttingDown or reopen;
	//    onSessionChange(Sleeping) while m_isShuttingDown must still honor !KeepLightsOnAfterSuspend
	{
		const bool prevKeepSuspend = Settings::isKeepLightsOnAfterSuspend();
		const auto restoreSetting = qScopeGuard([prevKeepSuspend]() {
			Settings::setKeepLightsOnAfterSuspend(prevKeepSuspend);
		});
		Settings::setKeepLightsOnAfterSuspend(false);

		MockLedDevice *dev = new MockLedDevice();
		TestableLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		mgr.init();
		QTRY_VERIFY(openSpy.count() == 1 && ioSpy.count() >= 1
			&& mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted);

		// Enter shutdown first (keeping StatusOn), then Sleeping via onSessionChange -> StatusOff + both flags set
		mgr.prepareForShutdownSync(false, 1000);
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOn);

		mgr.onSessionChange(SystemSession::Status::Sleeping);
		QVERIFY(mgr.m_isSleeping);
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_backlightStatus, Backlight::StatusOff);

		// Unattended wake clears m_isSleeping only and must NOT reopen while m_isShuttingDown
		dev->takeEvents();
		openSpy.clear();
		mgr.onSessionChange(SystemSession::Status::ResumingAutomatic);
		QVERIFY(!mgr.m_isSleeping);
		QVERIFY(mgr.m_isShuttingDown);
		QCOMPARE(mgr.m_linkState, LedDeviceManager::LinkState::Closed);
		QCoreApplication::processEvents();
		QCOMPARE(openSpy.count(), 0);
		QCOMPARE(dev->eventsSnapshot().count(QStringLiteral("open")), 0);

		// Cancelled shutdown now reopens cleanly
		mgr.onSessionChange(SystemSession::Status::EndingCancelled);
		QVERIFY(!mgr.m_isShuttingDown);
		QTRY_VERIFY(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready);
	}
}

void LedDeviceManagerTest::testRealDevicesSingleAckAndCleanDestructor()
{
	// 1. LedDeviceLightpack: close() must not block ping timer signals; updateDeviceSettings() emits 1 ack
	{
		LedDeviceLightpack lp;
		lp.close();
		const QList<QTimer*> timers = lp.findChildren<QTimer*>();
		QVERIFY(!timers.isEmpty());
		for (QTimer *t : timers) {
			QVERIFY(!t->signalsBlocked());
			QVERIFY(!t->isActive());
		}

		QSignalSpy lpAckSpy(&lp, &AbstractLedDevice::commandCompleted);
		lp.updateDeviceSettings();
		QCOMPARE(lpAckSpy.count(), 1);
	}

	// 2. LedDeviceAdalight & LedDeviceArdulight: updateDeviceSettings() emits 1 ack, switchOffLeds() on closed emits 1 ack(false), close() emits 0 acks
	{
		LedDeviceAdalight ada(QStringLiteral("COM_NONEXISTENT_TEST"), 115200);
		QSignalSpy adaAckSpy(&ada, &AbstractLedDevice::commandCompleted);
		ada.updateDeviceSettings();
		QCOMPARE(adaAckSpy.count(), 1);
		adaAckSpy.clear();
		ada.switchOffLeds();
		QCOMPARE(adaAckSpy.count(), 1);
		QCOMPARE(adaAckSpy.at(0).at(0).toBool(), false);
		adaAckSpy.clear();
		ada.close();
		QCOMPARE(adaAckSpy.count(), 0);
	}
	{
		LedDeviceArdulight ardu(QStringLiteral("COM_NONEXISTENT_TEST"), 115200);
		QSignalSpy arduAckSpy(&ardu, &AbstractLedDevice::commandCompleted);
		ardu.updateDeviceSettings();
		QCOMPARE(arduAckSpy.count(), 1);
		arduAckSpy.clear();
		ardu.switchOffLeds();
		QCOMPARE(arduAckSpy.count(), 1);
		QCOMPARE(arduAckSpy.at(0).at(0).toBool(), false);
		arduAckSpy.clear();
		ardu.close();
		QCOMPARE(arduAckSpy.count(), 0);
	}

	// 3. LedDeviceVirtual: updateDeviceSettings() emits 1 commandCompleted(true)
	{
		LedDeviceVirtual virt;
		QSignalSpy ackSpy(&virt, &AbstractLedDevice::commandCompleted);
		virt.updateDeviceSettings();
		QCOMPARE(ackSpy.count(), 1);
		QCOMPARE(ackSpy.at(0).at(0).toBool(), true);
	}

	// 4. LedDeviceManager destructor when init() was never called must succeed cleanly
	{
		LedDeviceManager uninitializedMgr;
		Q_UNUSED(uninitializedMgr);
	}

	// 5. LedDeviceManager destructor after active init() must close device on device thread and exit cleanly
	{
		MockLedDevice *dev = new MockLedDevice();
		QThread *deviceThread = nullptr;
		{
			TestableLedDeviceManager mgr(dev);
			QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
			mgr.init();
			deviceThread = mgr.m_ledDeviceThread;
			QTRY_COMPARE(openSpy.count(), 1);
			QVERIFY(deviceThread->isRunning());
		}
		// Destructor finished without hanging or warning
		QVERIFY(deviceThread != nullptr);
	}
}

namespace {

class ScopedWarningCapture
{
public:
	ScopedWarningCapture()
	{
		QMutexLocker locker(&s_mutex);
		if (s_captureStack.isEmpty())
			s_prevHandler = qInstallMessageHandler(&ScopedWarningCapture::handler);
		s_captureStack.append(&m_warnings);
	}

	~ScopedWarningCapture()
	{
		QMutexLocker locker(&s_mutex);
		s_captureStack.removeOne(&m_warnings);
		if (s_captureStack.isEmpty()) {
			qInstallMessageHandler(s_prevHandler);
			s_prevHandler = nullptr;
		}
	}

	ScopedWarningCapture(const ScopedWarningCapture &) = delete;
	ScopedWarningCapture &operator=(const ScopedWarningCapture &) = delete;

	QStringList takeWarnings()
	{
		QMutexLocker locker(&s_mutex);
		QStringList out = m_warnings;
		m_warnings.clear();
		return out;
	}

private:
	static void handler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
	{
		QtMessageHandler prev = nullptr;
		{
			QMutexLocker locker(&s_mutex);
			if (type == QtWarningMsg && !s_captureStack.isEmpty()) {
				s_captureStack.last()->append(msg);
				return;
			}
			prev = s_prevHandler;
		}
		if (prev) {
			prev(type, ctx, msg);
		} else if (type == QtCriticalMsg || type == QtFatalMsg) {
			const QByteArray formatted = qFormatLogMessage(type, ctx, msg).toLocal8Bit();
			std::fwrite(formatted.constData(), 1, static_cast<std::size_t>(formatted.size()), stderr);
			std::fputc('\n', stderr);
		}
	}

	QStringList m_warnings;
	static inline QMutex s_mutex;
	static inline QList<QStringList *> s_captureStack;
	static inline QtMessageHandler s_prevHandler = nullptr;
};

#ifdef Q_OS_LINUX
struct ScopedPty
{
	ScopedPty() = default;
	~ScopedPty()
	{
		if (masterFd >= 0)
			::close(masterFd);
	}

	ScopedPty(const ScopedPty &) = delete;
	ScopedPty &operator=(const ScopedPty &) = delete;
	ScopedPty(ScopedPty &&) = delete;
	ScopedPty &operator=(ScopedPty &&) = delete;

	bool create()
	{
		if (masterFd >= 0) {
			::close(masterFd);
			masterFd = -1;
		}
		slavePath.clear();

		const int fd = ::posix_openpt(O_RDWR | O_NOCTTY);
		if (fd < 0)
			return false;
		char nameBuf[256] = {};
		if (::grantpt(fd) != 0 || ::unlockpt(fd) != 0 || ::ptsname_r(fd, nameBuf, sizeof(nameBuf)) != 0) {
			::close(fd);
			return false;
		}
		const int flags = ::fcntl(fd, F_GETFL, 0);
		if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
			::close(fd);
			return false;
		}
		const QString path = QString::fromLocal8Bit(nameBuf);
		if (path.isEmpty()) {
			::close(fd);
			return false;
		}
		masterFd = fd;
		slavePath = path;
		return true;
	}

	int masterFd = -1;
	QString slavePath;
};
#endif

class TestableColorModDevice : public LedDeviceVirtual
{
public:
	explicit TestableColorModDevice(QObject *parent = nullptr) : LedDeviceVirtual(parent) {}

	void runApplyColorModifications(const QList<QRgb> &inColors, QList<StructRgb> &outColors, bool rawColors = false)
	{
		applyColorModifications(inColors, outColors, rawColors);
	}

	void runApplyDithering(QList<StructRgb> &colors, int colorDepth)
	{
		applyDithering(colors, colorDepth);
	}

	using LedDeviceVirtual::updateLedEnabled;

	void updateLedEnabled(const QList<bool> &enabled, bool updateColors = true) override
	{
		{
			QMutexLocker locker(&m_ledEnabledMutex);
			m_ledEnabledSnapshot = enabled;
		}
		LedDeviceVirtual::updateLedEnabled(enabled, updateColors);
	}

	QList<bool> ledEnabled() const
	{
		QMutexLocker locker(&m_ledEnabledMutex);
		return m_ledEnabledSnapshot;
	}

	void resetBypassLedEnabledForTest(bool bypass)
	{
		m_bypassLedEnabled = bypass;
	}

private:
	mutable QMutex m_ledEnabledMutex;
	QList<bool> m_ledEnabledSnapshot;
};
} // namespace

void LedDeviceManagerTest::testDisabledLedsExcludedFromColorModifications()
{
	// 1. Minimum luminosity + dithering: disabled LEDs stay (0,0,0), enabled dark LED is lifted
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(20, false);
		dev.setMinimumLuminosityThresholdEnabled(true, false);
		dev.setDitheringEnabled(true, false);
		dev.setBrightness(100, false);
		dev.setGamma(2.0, false);
		dev.updateLedEnabled({ true, false, true, false }, false);

		QSignalSpy colorsSpy(&dev, &AbstractLedDevice::colorsUpdated);
		const QList<QRgb> input = {
			qRgb(0, 0, 255),
			qRgb(0, 0, 0),
			qRgb(0, 0, 0),
			qRgb(100, 150, 200) // non-black input on disabled LED must still be forced to 0
		};
		dev.setColors(input);
		QCOMPARE(colorsSpy.count(), 1);

		const QList<QRgb> out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(out.count(), 4);
		QCOMPARE(out[1], qRgb(0, 0, 0));
		QCOMPARE(out[3], qRgb(0, 0, 0));
		QVERIFY(out[2] != qRgb(0, 0, 0));
		QVERIFY(qBlue(out[2]) > qRed(out[2]));
	}

	// 2. Disabled LEDs do not dilute avgColor
	{
		TestableColorModDevice twoLedDev;
		twoLedDev.setLuminosityThreshold(20, false);
		twoLedDev.setMinimumLuminosityThresholdEnabled(true, false);
		twoLedDev.setDitheringEnabled(false, false);
		twoLedDev.setBrightness(100, false);
		twoLedDev.setGamma(2.0, false);
		twoLedDev.updateLedEnabled({ true, true }, false);

		QSignalSpy twoSpy(&twoLedDev, &AbstractLedDevice::colorsUpdated);
		twoLedDev.setColors({ qRgb(0, 0, 255), qRgb(0, 0, 0) });
		QCOMPARE(twoSpy.count(), 1);
		const QList<QRgb> twoOut = twoSpy.takeFirst().at(0).value<QList<QRgb>>();

		TestableColorModDevice sixLedDev;
		sixLedDev.setLuminosityThreshold(20, false);
		sixLedDev.setMinimumLuminosityThresholdEnabled(true, false);
		sixLedDev.setDitheringEnabled(false, false);
		sixLedDev.setBrightness(100, false);
		sixLedDev.setGamma(2.0, false);
		sixLedDev.updateLedEnabled({ true, true, false, false, false, false }, false);

		QSignalSpy sixSpy(&sixLedDev, &AbstractLedDevice::colorsUpdated);
		sixLedDev.setColors({
			qRgb(0, 0, 255),
			qRgb(0, 0, 0),
			qRgb(0, 255, 0),
			qRgb(0, 255, 0),
			qRgb(0, 0, 0),
			qRgb(0, 0, 0)
		});
		QCOMPARE(sixSpy.count(), 1);
		const QList<QRgb> sixOut = sixSpy.takeFirst().at(0).value<QList<QRgb>>();

		QCOMPARE(sixOut[0], twoOut[0]);
		QCOMPARE(sixOut[1], twoOut[1]);
		for (int i = 2; i < 6; ++i)
			QCOMPARE(sixOut[i], qRgb(0, 0, 0));
	}

	// 3. rawColors == true still forces disabled LEDs to (0,0,0)
	{
		TestableColorModDevice dev;
		dev.updateLedEnabled({ true, false, true }, false);
		const QList<QRgb> in = { qRgb(10, 20, 30), qRgb(200, 150, 100), qRgb(40, 50, 60) };
		QList<StructRgb> out(3);
		dev.runApplyColorModifications(in, out, true);

		QVERIFY(out[0].r > 0 && out[0].g > 0 && out[0].b > 0);
		QCOMPARE(out[1].r, 0u);
		QCOMPARE(out[1].g, 0u);
		QCOMPARE(out[1].b, 0u);
		QVERIFY(out[2].r > 0 && out[2].g > 0 && out[2].b > 0);
	}

	// 3b. WB adjustments, brightness cap, and power supply limiting skip disabled LEDs
	{
		TestableColorModDevice twoDev;
		twoDev.setLuminosityThreshold(0, false);
		twoDev.setMinimumLuminosityThresholdEnabled(false, false);
		twoDev.setDitheringEnabled(false, false);
		twoDev.setBrightness(100, false);
		twoDev.setBrightnessCap(50, false);
		twoDev.setGamma(1.0, false);
		twoDev.setLedMilliAmps(60, false);
		twoDev.setPowerSupplyAmps(0.05, false);
		const WBAdjustment wb{ 1.5, 1.5, 1.5 };
		twoDev.updateWBAdjustments({ wb, wb }, false);
		twoDev.updateLedEnabled({ true, true }, false);
		QList<StructRgb> twoOut(2);
		twoDev.runApplyColorModifications({ qRgb(200, 100, 50), qRgb(50, 100, 200) }, twoOut, false);

		TestableColorModDevice dev;
		dev.setLuminosityThreshold(0, false);
		dev.setMinimumLuminosityThresholdEnabled(false, false);
		dev.setDitheringEnabled(false, false);
		dev.setBrightness(100, false);
		dev.setBrightnessCap(50, false);
		dev.setGamma(1.0, false);
		dev.setLedMilliAmps(60, false);
		dev.setPowerSupplyAmps(0.05, false);
		dev.updateWBAdjustments({ wb, wb, wb }, false);
		dev.updateLedEnabled({ true, false, true }, false);

		const QList<QRgb> in = { qRgb(200, 100, 50), qRgb(255, 255, 255), qRgb(50, 100, 200) };
		QList<StructRgb> out(3);
		dev.runApplyColorModifications(in, out, false);

		QVERIFY(out[0].r > 0);
		QCOMPARE(out[0].r, twoOut[0].r);
		QCOMPARE(out[0].g, twoOut[0].g);
		QCOMPARE(out[0].b, twoOut[0].b);
		QCOMPARE(out[1].r, 0u);
		QCOMPARE(out[1].g, 0u);
		QCOMPARE(out[1].b, 0u);
		QCOMPARE(out[2].r, twoOut[1].r);
		QCOMPARE(out[2].g, twoOut[1].g);
		QCOMPARE(out[2].b, twoOut[1].b);
	}

	// 4. All LEDs disabled falls back to black safely with minimum luminosity enabled
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(25, false);
		dev.setMinimumLuminosityThresholdEnabled(true, false);
		dev.setDitheringEnabled(true, false);
		dev.updateLedEnabled({ false, false, false }, false);

		QSignalSpy spy(&dev, &AbstractLedDevice::colorsUpdated);
		dev.setColors({ qRgb(0, 0, 0), qRgb(50, 60, 70), qRgb(0, 0, 0) });
		QCOMPARE(spy.count(), 1);
		const QList<QRgb> out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(out, QList<QRgb>({ qRgb(0, 0, 0), qRgb(0, 0, 0), qRgb(0, 0, 0) }));
	}

	// 5. Empty, cleared, or mismatched m_ledEnabled preserves existing behavior
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(20, false);
		dev.setMinimumLuminosityThresholdEnabled(true, false);
		dev.setDitheringEnabled(false, false);

		QSignalSpy spy(&dev, &AbstractLedDevice::colorsUpdated);
		dev.setColors({ qRgb(0, 0, 0), qRgb(0, 0, 255) });
		QCOMPARE(spy.count(), 1);
		QList<QRgb> out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(out[0] != qRgb(0, 0, 0));

		// Clearing cached disabled flags via updateLedEnabled({}, false) restores behavior (e.g. wizard reset)
		dev.updateLedEnabled({ false, true }, false);
		dev.updateLedEnabled(QList<bool>(), false);
		dev.setColors({ qRgb(0, 0, 0), qRgb(0, 0, 255) });
		QCOMPARE(spy.count(), 1);
		out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(out[0] != qRgb(0, 0, 0));

		// Mismatched count (3 flags for 2 LEDs) also preserves existing behavior
		dev.updateLedEnabled({ false, false, false }, false);
		dev.setColors({ qRgb(0, 0, 0), qRgb(0, 0, 255) });
		QCOMPARE(spy.count(), 1);
		out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(out[0] != qRgb(0, 0, 0));
	}

	// 6. Dead-zone (m_isMinimumLuminosityEnabled = false): disabled LEDs stay (0,0,0) even above threshold
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(20, false);
		dev.setMinimumLuminosityThresholdEnabled(false, false);
		dev.setDitheringEnabled(true, false);
		dev.setBrightness(100, false);
		dev.setGamma(2.0, false);
		dev.updateLedEnabled({ true, false, true, false }, false);

		QSignalSpy colorsSpy(&dev, &AbstractLedDevice::colorsUpdated);
		dev.setColors({
			qRgb(0, 0, 255),     // enabled, above threshold -> stays lit
			qRgb(200, 200, 200), // disabled, above threshold -> forced to (0,0,0)
			qRgb(5, 5, 5),       // enabled, below threshold -> dead-zoned to (0,0,0)
			qRgb(0, 0, 0)        // disabled, black -> stays (0,0,0)
		});
		QCOMPARE(colorsSpy.count(), 1);

		const QList<QRgb> out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(out.count(), 4);
		QVERIFY(qBlue(out[0]) > 0);
		QCOMPARE(out[1], qRgb(0, 0, 0));
		QCOMPARE(out[2], qRgb(0, 0, 0));
		QCOMPARE(out[3], qRgb(0, 0, 0));
	}
}

void LedDeviceManagerTest::testDisabledLedsSkippedInDithering()
{
	// Reference: only the 2 enabled LEDs
	TestableColorModDevice refDev;
	refDev.setDitheringEnabled(true, false);
	refDev.updateLedEnabled({ true, true }, false);
	QList<StructRgb> refColors(2);
	refColors[0].r = refColors[0].g = refColors[0].b = 100;
	refColors[1].r = refColors[1].g = refColors[1].b = 128;
	refDev.runApplyDithering(refColors, 8);

	// Test: enabled LEDs interspersed with disabled LEDs (indices 0, 2, 4 disabled)
	// With physical-index dithering, carry would have landed on disabled index 2.
	TestableColorModDevice dev;
	dev.setDitheringEnabled(true, false);
	dev.updateLedEnabled({ false, true, false, true, false }, false);
	QList<StructRgb> colors(5);
	colors[0].r = colors[0].g = colors[0].b = 100;
	colors[1].r = colors[1].g = colors[1].b = 100;
	colors[2].r = colors[2].g = colors[2].b = 0;
	colors[3].r = colors[3].g = colors[3].b = 128;
	colors[4].r = colors[4].g = colors[4].b = 128;
	dev.runApplyDithering(colors, 8);

	for (int idx : { 0, 2, 4 }) {
		QCOMPARE(colors[idx].r, 0u);
		QCOMPARE(colors[idx].g, 0u);
		QCOMPARE(colors[idx].b, 0u);
	}
	QCOMPARE(colors[1].r, refColors[0].r);
	QCOMPARE(colors[1].g, refColors[0].g);
	QCOMPARE(colors[1].b, refColors[0].b);
	QCOMPARE(colors[3].r, refColors[1].r);
	QCOMPARE(colors[3].g, refColors[1].g);
	QCOMPARE(colors[3].b, refColors[1].b);
	QCOMPARE(colors[1].r + colors[3].r, 14u);
}

void LedDeviceManagerTest::testLedEnabledSettingsAndManagerUpdate()
{
	const QString prevProfile = Settings::getCurrentProfileName();
	const SupportedDevices::DeviceType prevConnectedDevice = Settings::getConnectedDevice();
	const int prevNumLeds = Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual);
	const int prevThreshold = Settings::getLuminosityThreshold();
	const bool prevMinLum = Settings::isMinimumLuminosityEnabled();
	const bool prevDithering = Settings::isDeviceDitheringEnabled();
	const bool prevBacklightEnabled = Settings::isBacklightEnabled();
	QList<bool> prevEnabled;
	for (int i = 0; i < 4; ++i)
		prevEnabled.append(Settings::isLedEnabled(i));

	const QString profileB = QStringLiteral("LedEnabledTestProfileB");
	const QString profileC = QStringLiteral("LedEnabledTestProfileC");
	QFile::remove(Settings::getProfilesPath() + profileB + QStringLiteral(".ini"));
	QFile::remove(Settings::getProfilesPath() + profileC + QStringLiteral(".ini"));

	const auto restoreSettings = qScopeGuard([&]() {
		Settings::loadOrCreateProfile(prevProfile);
		QFile::remove(Settings::getProfilesPath() + profileB + QStringLiteral(".ini"));
		QFile::remove(Settings::getProfilesPath() + profileC + QStringLiteral(".ini"));
		for (int i = 0; i < prevEnabled.size(); ++i)
			Settings::setLedEnabled(i, prevEnabled[i]);
		Settings::setIsBacklightEnabled(prevBacklightEnabled);
		Settings::setDeviceDitheringEnabled(prevDithering);
		Settings::setMinimumLuminosityEnabled(prevMinLum);
		Settings::setLuminosityThreshold(prevThreshold);
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, prevNumLeds);
		Settings::setConnectedDevice(prevConnectedDevice);
	});

	Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
	Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, 4);
	Settings::setLuminosityThreshold(20);
	Settings::setMinimumLuminosityEnabled(true);
	Settings::setDeviceDitheringEnabled(true);
	Settings::setLedEnabled(0, true);
	Settings::setLedEnabled(1, false);
	Settings::setLedEnabled(2, true);
	Settings::setLedEnabled(3, false);

	QCOMPARE(Settings::getLedEnabled(), QList<bool>({ true, false, true, false }));

	TestableColorModDevice *virt = new TestableColorModDevice();
	TestableLedDeviceManager mgr(QHash<SupportedDevices::DeviceType, AbstractLedDevice *>{
		{ SupportedDevices::DeviceTypeVirtual, virt }
	});
	mgr.m_cmdTimeoutMs = 5000;

	connect(Settings::settingsSingleton(), &Settings::ledEnabledChanged,
			&mgr, &LedDeviceManager::updateLedEnabled, Qt::QueuedConnection);
	connect(Settings::settingsSingleton(), &Settings::currentProfileInited,
			&mgr, &LedDeviceManager::updateLedEnabled, Qt::QueuedConnection);

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
	QSignalSpy colorsSpy(&mgr, &LedDeviceManager::setColors_VirtualDeviceCallback);

	mgr.init();
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ true, false, true, false }));

	colorsSpy.clear();
	ioSpy.clear();
	const QList<QRgb> frame = {
		qRgb(0, 0, 255),
		qRgb(0, 0, 0),
		qRgb(0, 0, 0),
		qRgb(0, 0, 0)
	};
	mgr.setColors(frame);
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);

	QList<QRgb> out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
	QCOMPARE(out[1], qRgb(0, 0, 0));
	QVERIFY(out[2] != qRgb(0, 0, 0));
	QCOMPARE(out[3], qRgb(0, 0, 0));

	// Toggling LED 1 enabled via Settings triggers live update through LedDeviceManager
	ioSpy.clear();
	Settings::setLedEnabled(1, true);
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && ioSpy.last().at(0).toBool() == true
							 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);

	out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
	QVERIFY(out[1] != qRgb(0, 0, 0));
	QCOMPARE(out[3], qRgb(0, 0, 0));

	// When backlight is OFF, updateLedEnabled must ack without turning LEDs back on
	ioSpy.clear();
	mgr.switchOffLeds();
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	colorsSpy.clear();
	ioSpy.clear();

	Settings::setLedEnabled(1, false);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ true, false, true, false }));
	QTest::qWait(50);
	QCOMPARE(colorsSpy.count(), 0);

	// Prepare secondary profiles while backlight is OFF, then test loadOrCreateProfile & resetDefaults in StatusOff
	ioSpy.clear();
	Settings::loadOrCreateProfile(profileB);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);

	ioSpy.clear();
	Settings::setLedEnabled(0, false);
	Settings::setLedEnabled(1, true);
	Settings::setLedEnabled(2, false);
	Settings::setLedEnabled(3, true);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ false, true, false, true }));
	QTest::qWait(50);
	QCOMPARE(colorsSpy.count(), 0);

	ioSpy.clear();
	Settings::loadOrCreateProfile(prevProfile);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ true, false, true, false }));
	QTest::qWait(50);
	QCOMPARE(colorsSpy.count(), 0);

	ioSpy.clear();
	Settings::loadOrCreateProfile(profileC);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);

	ioSpy.clear();
	Settings::setLedEnabled(0, false);
	Settings::setLedEnabled(2, false);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ false, false, false, false }));
	QTest::qWait(50);
	QCOMPARE(colorsSpy.count(), 0);

	ioSpy.clear();
	Settings::resetDefaults();
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(ioSpy.last().at(0).toBool(), true);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ true, true, true, true }));
	QTest::qWait(50);
	QCOMPARE(colorsSpy.count(), 0);

	// Turn backlight ON and verify loadOrCreateProfile & resetDefaults refresh colors live
	ioSpy.clear();
	mgr.switchOnLeds();
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	colorsSpy.clear();
	ioSpy.clear();

	Settings::loadOrCreateProfile(profileB);
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && ioSpy.last().at(0).toBool() == true
							 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ false, true, false, true }));
	out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
	QCOMPARE(out[0], qRgb(0, 0, 0));
	QVERIFY(out[1] != qRgb(0, 0, 0));
	QCOMPARE(out[2], qRgb(0, 0, 0));
	QVERIFY(out[3] != qRgb(0, 0, 0));

	ioSpy.clear();
	Settings::resetDefaults();
	QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && ioSpy.last().at(0).toBool() == true
							 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
	QCOMPARE(virt->ledEnabled(), QList<bool>({ true, true, true, true }));
	out = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
	QVERIFY(qBlue(out[0]) > 0);
}

void LedDeviceManagerTest::testSerialDevicesOpenDtrBehavior()
{
	auto verifyNonexistentPort = [](AbstractLedDevice &dev) {
		ScopedWarningCapture capture;
		QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);
		QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);

		dev.open();

		QCOMPARE(openSpy.count(), 1);
		QCOMPARE(openSpy.at(0).at(0).toBool(), false);
		QCOMPARE(ackSpy.count(), 0);

		const QStringList warnings = capture.takeWarnings();
		QVERIFY(!warnings.isEmpty());
		for (const QString &w : warnings) {
			QVERIFY(!w.contains(QStringLiteral("DTR")));
			QVERIFY(!w.contains(QStringLiteral("RTS")));
		}
	};

	{
		LedDeviceAdalight ada(QStringLiteral("COM_NONEXISTENT_TEST"), 115200);
		verifyNonexistentPort(ada);
	}
	{
		LedDeviceArdulight ardu(QStringLiteral("COM_NONEXISTENT_TEST"), 115200);
		verifyNonexistentPort(ardu);
	}

#ifdef Q_OS_LINUX
	auto verifyVirtualPortDtrWarningNonFatal = [](AbstractLedDevice &dev, const auto &getSerialPort, const QString &portName, int masterFd, const QByteArray &expectedHeader, int expectedPacketSize) {
		ScopedWarningCapture capture;
		QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);

		// QSerialPort::portName() strips a leading "/dev/" prefix on Unix.
		const QString expectedPortName = portName.startsWith(QStringLiteral("/dev/"))
			? portName.mid(5)
			: portName;

		const QRegularExpression errorWithDetailsRe(QStringLiteral("Error -?\\d+ \\S+"));
		const auto hasExpectedLineWarning = [&expectedPortName, &errorWithDetailsRe](const QStringList &warnings, const QString &lineName) {
			return std::any_of(warnings.cbegin(), warnings.cend(), [&expectedPortName, &errorWithDetailsRe, &lineName](const QString &w) {
				return w.contains(expectedPortName)
					&& w.contains(lineName)
					&& errorWithDetailsRe.match(w).hasMatch();
			});
		};

		// First open: PTY does not support modem control lines, so setDataTerminalReady(true)
		// and setRequestToSend(true) return false and log warnings, but open() must still succeed
		// and clear the error.
		dev.open();
		QCoreApplication::processEvents();
		QCOMPARE(openSpy.count(), 1);
		QCOMPARE(openSpy.at(0).at(0).toBool(), true);
		QCOMPARE(ioSpy.count(), 0);
		QVERIFY(getSerialPort() != nullptr);
		QVERIFY(getSerialPort()->isOpen());
		QCOMPARE(getSerialPort()->error(), QSerialPort::NoError);

		const QStringList firstWarnings = capture.takeWarnings();
		QVERIFY2(hasExpectedLineWarning(firstWarnings, QStringLiteral("DTR")), qPrintable(firstWarnings.join(QStringLiteral("\n"))));
		QVERIFY2(hasExpectedLineWarning(firstWarnings, QStringLiteral("RTS")), qPrintable(firstWarnings.join(QStringLiteral("\n"))));

		// Second open (re-open path): must also succeed, attempt DTR/RTS setup cleanly, and clear the error.
		dev.open();
		QCoreApplication::processEvents();
		QCOMPARE(openSpy.count(), 2);
		QCOMPARE(openSpy.at(1).at(0).toBool(), true);
		QCOMPARE(ioSpy.count(), 0);
		QVERIFY(getSerialPort() != nullptr);
		QVERIFY(getSerialPort()->isOpen());
		QCOMPARE(getSerialPort()->error(), QSerialPort::NoError);
		const QStringList secondWarnings = capture.takeWarnings();
		QVERIFY2(hasExpectedLineWarning(secondWarnings, QStringLiteral("DTR")), qPrintable(secondWarnings.join(QStringLiteral("\n"))));
		QVERIFY2(hasExpectedLineWarning(secondWarnings, QStringLiteral("RTS")), qPrintable(secondWarnings.join(QStringLiteral("\n"))));

		// Writing LED colors must still succeed after non-fatal DTR/RTS failure.
		dev.setColors({ qRgb(10, 20, 30) });
		QCOMPARE(ackSpy.count(), 1);
		QCOMPARE(ackSpy.at(0).at(0).toBool(), true);
		QCOMPARE(getSerialPort()->error(), QSerialPort::NoError);

		QByteArray received;
		QTRY_VERIFY_WITH_TIMEOUT([&]() {
			char buf[64];
			const ssize_t n = ::read(masterFd, buf, sizeof(buf));
			if (n > 0)
				received.append(buf, static_cast<int>(n));
			return received.size() >= expectedPacketSize;
		}(), 2000);
		QCOMPARE(received.size(), expectedPacketSize);
		QVERIFY(received.startsWith(expectedHeader));
		QVERIFY(getSerialPort() != nullptr && getSerialPort()->isOpen());
		QCoreApplication::processEvents();
		for (int i = 0; i < ioSpy.count(); ++i)
			QCOMPARE(ioSpy.at(i).at(0).toBool(), true);
		const QStringList writeWarnings = capture.takeWarnings();
		QVERIFY2(writeWarnings.isEmpty(), qPrintable(writeWarnings.join(QStringLiteral("\n"))));

		ackSpy.clear();
		dev.close();
		QCoreApplication::processEvents();
		QCOMPARE(ackSpy.count(), 0);
		const QStringList closeWarnings = capture.takeWarnings();
		QVERIFY2(closeWarnings.isEmpty(), qPrintable(closeWarnings.join(QStringLiteral("\n"))));
	};

	{
		ScopedPty pty;
		if (!pty.create())
			QSKIP("POSIX PTY creation unavailable in this environment");
		LedDeviceAdalight ada(pty.slavePath, 115200);
		verifyVirtualPortDtrWarningNonFatal(ada, [&ada]() { return ada.m_serialDevice; }, pty.slavePath, pty.masterFd, QByteArrayLiteral("Ada"), 9);
	}
	{
		ScopedPty pty;
		if (!pty.create())
			QSKIP("POSIX PTY creation unavailable in this environment");
		LedDeviceArdulight ardu(pty.slavePath, 115200);
		verifyVirtualPortDtrWarningNonFatal(ardu, [&ardu]() { return ardu.m_serialDevice; }, pty.slavePath, pty.masterFd, QByteArray(1, static_cast<char>(0xff)), 4);
	}
#endif
}

void LedDeviceManagerTest::testConcurrentSettingsReadWriteAndSync()
{
	QThread *const ownerThread = QCoreApplication::instance()->thread();
	QVERIFY(Settings::isProfileLoaded());
	QCOMPARE(Settings::currentProfileThread(), ownerThread);
	QCOMPARE(Settings::currentProfileThread(), Settings::settingsSingleton()->thread());

	const QString prevProfile = Settings::getCurrentProfileName();
	const QString profileA = QStringLiteral("ConcurrentProfileA");
	const QString profileB = QStringLiteral("ConcurrentProfileB");
	const QString profileAPath = Settings::getProfilesPath() + profileA + QStringLiteral(".ini");
	const QString profileBPath = Settings::getProfilesPath() + profileB + QStringLiteral(".ini");
	const int prevNumLeds = Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual);
	const bool prevPingEverySecond = Settings::isPingDeviceEverySecond();
	QList<bool> prevEnabled;
	for (int i = 0; i < 4; ++i)
		prevEnabled.append(Settings::isLedEnabled(i));

	const auto restoreSettings = qScopeGuard([&]() {
		if (!prevProfile.isEmpty())
			Settings::loadOrCreateProfile(prevProfile);
		QFile::remove(profileAPath);
		QFile::remove(profileBPath);
		for (int i = 0; i < prevEnabled.size(); ++i)
			Settings::setLedEnabled(i, prevEnabled[i]);
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, prevNumLeds);
		Settings::setPingDeviceEverySecond(prevPingEverySecond);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	});

	Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, 4);
	for (int i = 0; i < 4; ++i)
		Settings::setLedEnabled(i, true);
	Settings::setPingDeviceEverySecond(true);
	QCoreApplication::processEvents();

	// Phase 1: concurrent reader thread + main-thread writes and UpdateRequest syncs.
	std::atomic<bool> readerStop{ false };
	std::atomic<bool> readerOk{ true };
	std::unique_ptr<QThread> reader(QThread::create([&readerStop, &readerOk]() {
		for (int i = 0; i < 200 && !readerStop.load(std::memory_order_relaxed); ++i) {
			const int count = Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual);
			const QList<bool> enabled = Settings::getLedEnabled();
			const bool ping = Settings::isPingDeviceEverySecond();
			Q_UNUSED(ping);
			if (count != 4 || enabled.size() != 4) {
				readerOk.store(false);
				return;
			}
		}
	}));
	QVERIFY(reader != nullptr);
	const auto joinReader = qScopeGuard([&]() {
		readerStop.store(true, std::memory_order_relaxed);
		if (reader && reader->isRunning())
			reader->wait();
	});
	reader->start();

	bool finalPing = true;
	QList<bool> finalEnabled = { true, true, true, true };
	for (int i = 0; i < 100; ++i) {
		const bool val = (i % 2) == 0;
		const int idx = i % 4;
		Settings::setLedEnabled(idx, val);
		finalEnabled[idx] = val;
		Settings::setPingDeviceEverySecond(val);
		finalPing = val;
		QCoreApplication::processEvents();
	}

	const bool readerJoined = reader->wait(30000);
	if (!readerJoined) {
		readerStop.store(true, std::memory_order_relaxed);
		reader->wait();
	}
	QVERIFY(readerJoined);
	QVERIFY(readerOk.load());
	QCOMPARE(Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual), 4);
	QCOMPARE(Settings::getLedEnabled(), finalEnabled);
	QCOMPARE(Settings::isPingDeviceEverySecond(), finalPing);

	// Phase 2: concurrent cross-thread profile create/switch/delete + main-thread writes and event pumping.
	std::atomic<bool> mutatorStop{ false };
	std::atomic<bool> mutatorOk{ true };
	std::atomic<bool> mutatorDone{ false };
	std::unique_ptr<QThread> mutator(QThread::create([&mutatorStop, &mutatorOk, &mutatorDone, ownerThread, profileA, profileB]() {
		const auto markDone = qScopeGuard([&mutatorDone]() {
			mutatorDone.store(true);
		});
		for (int i = 0; i < 30 && !mutatorStop.load(std::memory_order_relaxed); ++i) {
			Settings::loadOrCreateProfile(profileA);
			if (Settings::currentProfileThread() != ownerThread) {
				mutatorOk.store(false);
				return;
			}
			Settings::loadOrCreateProfile(profileB);
			if (Settings::currentProfileThread() != ownerThread) {
				mutatorOk.store(false);
				return;
			}
			Settings::removeCurrentProfile();
		}
	}));
	QVERIFY(mutator != nullptr);
	const auto joinMutator = qScopeGuard([&]() {
		mutatorStop.store(true, std::memory_order_relaxed);
		if (mutator && mutator->isRunning())
			mutator->wait();
	});
	mutator->start();

	constexpr qint64 kPhase2TimeoutMs = 60000;
	QElapsedTimer phase2Timer;
	phase2Timer.start();
	for (int i = 0; (i < 100 || !mutatorDone.load()) && phase2Timer.elapsed() < kPhase2TimeoutMs; ++i) {
		const bool val = (i % 2) == 0;
		Settings::setLedEnabled(i % 4, val);
		Settings::setPingDeviceEverySecond(val);
		const QString activeProfile = Settings::getCurrentProfileName();
		Q_UNUSED(activeProfile);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		if (!mutatorDone.load())
			QThread::msleep(10);
	}

	const bool mutatorTimedOut = !mutatorDone.load();
	if (mutatorTimedOut)
		mutatorStop.store(true, std::memory_order_relaxed);
	const bool mutatorJoined = mutator->wait(30000);
	if (!mutatorJoined) {
		mutatorStop.store(true, std::memory_order_relaxed);
		mutator->wait();
	}
	QVERIFY2(!mutatorTimedOut, "Phase 2 mutator timed out");
	QVERIFY(mutatorJoined);
	QVERIFY(mutatorOk.load());

	QCoreApplication::processEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QVERIFY(!Settings::findAllProfiles().contains(profileB));
	QVERIFY(!QFileInfo::exists(profileBPath));

	std::unique_ptr<QThread> loader(QThread::create([profileA]() {
		Settings::loadOrCreateProfile(profileA);
	}));
	QVERIFY(loader != nullptr);
	const auto joinLoader = qScopeGuard([&]() {
		if (loader && loader->isRunning())
			loader->wait();
	});
	loader->start();
	const bool loaderJoined = loader->wait(30000);
	if (!loaderJoined)
		loader->wait();
	QVERIFY(loaderJoined);
	QCOMPARE(Settings::currentProfileThread(), ownerThread);
	QCoreApplication::processEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QFile::remove(profileAPath);
}

void LedDeviceManagerTest::testSettingsLoadOrCreateProfileConcurrentIntegrity()
{
	const QString prevProfile = Settings::getCurrentProfileName();
	const QString profileA = QStringLiteral("IntegrityProfA");
	const QString profileB = QStringLiteral("IntegrityProfB");
	const QString pathA = Settings::getProfilesPath() + profileA + QStringLiteral(".ini");
	const QString pathB = Settings::getProfilesPath() + profileB + QStringLiteral(".ini");

	const auto cleanup = qScopeGuard([&]() {
		if (!prevProfile.isEmpty())
			Settings::loadOrCreateProfile(prevProfile);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QFile::remove(pathA);
		QFile::remove(pathB);
	});

	std::atomic<bool> sawEmptyProfileInited{ false };
	const QMetaObject::Connection initedConn = connect(
		Settings::settingsSingleton(), &Settings::currentProfileInited,
		this, [&sawEmptyProfileInited](const QString &name) {
			if (name.isEmpty())
				sawEmptyProfileInited.store(true, std::memory_order_relaxed);
		}, Qt::DirectConnection);
	const auto disconnectConn = qScopeGuard([initedConn]() {
		QObject::disconnect(initedConn);
	});

	std::atomic<bool> stopRequested{ false };
	std::atomic<bool> workerDone{ false };
	std::unique_ptr<QThread> worker(QThread::create([&]() {
		const auto markDone = qScopeGuard([&]() { workerDone.store(true); });
		for (int i = 0; i < 20 && !stopRequested.load(std::memory_order_relaxed); ++i) {
			Settings::loadOrCreateProfile(profileA);
			const QPoint p = Settings::getDefaultPosition(0);
			Q_UNUSED(p);
			Settings::loadOrCreateProfile(profileB);
			Settings::removeCurrentProfile();
		}
	}));
	QVERIFY(worker != nullptr);
	const auto joinWorker = qScopeGuard([&]() {
		stopRequested.store(true, std::memory_order_relaxed);
		if (worker && worker->isRunning())
			worker->wait();
	});
	worker->start();

	QElapsedTimer deadline;
	deadline.start();
	while (!workerDone.load() && deadline.elapsed() < 30000) {
		Settings::loadOrCreateProfile(profileA);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QThread::msleep(5);
	}
	const bool workerTimedOut = !workerDone.load();
	stopRequested.store(true, std::memory_order_relaxed);
	QVERIFY(worker->wait(30000));
	QVERIFY2(!workerTimedOut, "Worker timed out before completing iterations");
	QVERIFY(!sawEmptyProfileInited.load(std::memory_order_relaxed));

	// ProfileLast must stay consistent with whichever profile (if any) won the race
	const QString activeName = Settings::getCurrentProfileName();
	const QString lastProfile = Settings::getLastProfileName();
	if (!activeName.isEmpty())
		QCOMPARE(lastProfile, activeName);
	else
		QCOMPARE(lastProfile, SettingsScope::Main::ProfileNameDefault);
}

void LedDeviceManagerTest::testSettingsRenameCurrentProfileFailureAndSuccess()
{
	const QString prevProfile = Settings::getCurrentProfileName();
	const QString srcName = QStringLiteral("RenameSrcProf");
	const QString collisionName = QStringLiteral("RenameCollisionProf");
	const QString symlinkName = QStringLiteral("RenameSymlinkProf");
	const QString destName = QStringLiteral("RenameDestProf");
	const QString caseOnlyName = QStringLiteral("renamedestprof");
	const QString missingDestName = QStringLiteral("RenameAfterRemoveProf");
	const QString srcPath = Settings::getProfilesPath() + srcName + QStringLiteral(".ini");
	const QString collisionPath = Settings::getProfilesPath() + collisionName + QStringLiteral(".ini");
	const QString symlinkPath = Settings::getProfilesPath() + symlinkName + QStringLiteral(".ini");
	const QString destPath = Settings::getProfilesPath() + destName + QStringLiteral(".ini");
	const QString caseOnlyPath = Settings::getProfilesPath() + caseOnlyName + QStringLiteral(".ini");
	const QString missingDestPath = Settings::getProfilesPath() + missingDestName + QStringLiteral(".ini");

	const auto removeSymlinkPath = [&symlinkPath]() {
#ifdef Q_OS_WIN
		const QString nativeLink = QDir::toNativeSeparators(symlinkPath);
		DeleteFileW(reinterpret_cast<LPCWSTR>(nativeLink.utf16()));
#else
		::unlink(QFile::encodeName(symlinkPath).constData());
#endif
		QFile::remove(symlinkPath);
	};

	const auto cleanup = qScopeGuard([&]() {
		if (!prevProfile.isEmpty())
			Settings::loadOrCreateProfile(prevProfile);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QFile::remove(srcPath);
		QFile::remove(collisionPath);
		removeSymlinkPath();
		QFile::remove(destPath);
		QFile::remove(caseOnlyPath);
		QFile::remove(missingDestPath);
	});

	QFile::remove(srcPath);
	QFile::remove(collisionPath);
	removeSymlinkPath();
	QFile::remove(destPath);
	QFile::remove(caseOnlyPath);
	QFile::remove(missingDestPath);

	Settings::loadOrCreateProfile(collisionName);
	Settings::setGrabSlowdown(33);
	Settings::loadOrCreateProfile(srcName);
	Settings::setGrabSlowdown(77);
	QCOMPARE(Settings::getCurrentProfileName(), srcName);

	QSignalSpy renameSpy(Settings::settingsSingleton(), &Settings::currentProfileNameChanged);

	// 1. Renaming onto an existing profile must fail without clobbering active profile or target
	QCOMPARE(Settings::renameCurrentProfile(collisionName), false);
	QCOMPARE(renameSpy.count(), 0);
	QCOMPARE(Settings::getCurrentProfileName(), srcName);
	QCOMPARE(Settings::getLastProfileName(), srcName);
	QCOMPARE(Settings::getGrabSlowdown(), 77);
	QVERIFY(QFileInfo::exists(srcPath));
	QVERIFY(QFileInfo::exists(collisionPath));

	// 2. Invalid/traversal target must fail cleanly
	QCOMPARE(Settings::renameCurrentProfile(QStringLiteral("../RenameEscape")), false);
	QCOMPARE(renameSpy.count(), 0);
	QCOMPARE(Settings::getCurrentProfileName(), srcName);

	// 3. Dangling symlink target isolates isPathReparseOrSymlink() (QFileInfo::exists() is false for dangling links)
	const QString danglingTarget = Settings::getProfilesPath() + QStringLiteral("NonExistentSymlinkTarget.ini");
	QFile::remove(danglingTarget);
	bool symlinkCreated = false;
#ifdef Q_OS_WIN
	{
		const QString nativeLink = QDir::toNativeSeparators(symlinkPath);
		const QString nativeTarget = QDir::toNativeSeparators(danglingTarget);
#ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
		constexpr DWORD kSymlinkFlags = 0x2;
#else
		constexpr DWORD kSymlinkFlags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
#endif
		symlinkCreated = CreateSymbolicLinkW(
			reinterpret_cast<LPCWSTR>(nativeLink.utf16()),
			reinterpret_cast<LPCWSTR>(nativeTarget.utf16()),
			kSymlinkFlags) != FALSE;
	}
#else
	symlinkCreated = (::symlink(
		QFile::encodeName(danglingTarget).constData(),
		QFile::encodeName(symlinkPath).constData()) == 0);
#endif
	if (symlinkCreated) {
		QVERIFY(!QFileInfo::exists(danglingTarget));
#ifdef Q_OS_WIN
		const DWORD attrs = GetFileAttributesW(
			reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(symlinkPath).utf16()));
		QVERIFY(attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
#else
		QVERIFY(!QFileInfo::exists(symlinkPath));
#endif
		QCOMPARE(Settings::isPathReparseOrSymlink(symlinkPath), true);
		QCOMPARE(Settings::isValidProfileName(symlinkName), false);
		QCOMPARE(Settings::renameCurrentProfile(symlinkName), false);
		QCOMPARE(renameSpy.count(), 0);
		QCOMPARE(Settings::getCurrentProfileName(), srcName);
		QCOMPARE(Settings::getLastProfileName(), srcName);
		Settings::loadOrCreateProfile(symlinkName);
		QCOMPARE(Settings::getCurrentProfileName(), srcName);
		removeSymlinkPath();
	}

	// 4. Valid non-colliding rename succeeds, moves the file, preserves values, and emits signal
	QCOMPARE(Settings::renameCurrentProfile(destName), true);
	QCOMPARE(renameSpy.count(), 1);
	QCOMPARE(renameSpy.takeFirst().at(0).toString(), destName);
	QCOMPARE(Settings::getCurrentProfileName(), destName);
	QCOMPARE(Settings::getLastProfileName(), destName);
	QCOMPARE(Settings::getGrabSlowdown(), 77);
	QVERIFY(!QFileInfo::exists(srcPath));
	QVERIFY(QFileInfo::exists(destPath));
	QCOMPARE(Settings::isPathReparseOrSymlink(destPath), false);

	// 5. Case-only rename: must succeed on case-sensitive filesystems, and either succeed or leave profile intact on case-insensitive ones
	const bool isCaseSensitiveFs = !QFileInfo::exists(caseOnlyPath);
	QString activeName = destName;
	QString activePath = destPath;
	const bool caseRenamed = Settings::renameCurrentProfile(caseOnlyName);
	if (isCaseSensitiveFs)
		QCOMPARE(caseRenamed, true);
	if (caseRenamed) {
		QCOMPARE(renameSpy.count(), 1);
		QCOMPARE(renameSpy.takeFirst().at(0).toString(), caseOnlyName);
		activeName = caseOnlyName;
		activePath = caseOnlyPath;
	} else {
		QCOMPARE(renameSpy.count(), 0);
	}
	QCOMPARE(Settings::getCurrentProfileName(), activeName);
	QCOMPARE(Settings::getLastProfileName(), activeName);
	QCOMPARE(Settings::getGrabSlowdown(), 77);
	QVERIFY(QFileInfo::exists(activePath));

	// 6. Underlying QFile::rename() failure (source INI removed externally) must return false and keep profile intact
	QVERIFY(QFile::remove(activePath));
	QCOMPARE(Settings::renameCurrentProfile(missingDestName), false);
	QCOMPARE(renameSpy.count(), 0);
	QCOMPARE(Settings::getCurrentProfileName(), activeName);
	QCOMPARE(Settings::getLastProfileName(), activeName);
	QVERIFY(!QFileInfo::exists(missingDestPath));

	// Verify colliding profile was completely untouched
	Settings::loadOrCreateProfile(collisionName);
	QCOMPARE(Settings::getGrabSlowdown(), 33);
}

void LedDeviceManagerTest::testSettingsCrossThreadMigrateProfileCoordinates()
{
	const QString prevProfile = Settings::getCurrentProfileName();
	const QString legacyName = QStringLiteral("CrossThreadLegacyProf");
	const QString legacyPath = Settings::getProfilesPath() + legacyName + QStringLiteral(".ini");
	const QString backupPath = legacyPath + QStringLiteral(".qt5bak");

	const auto cleanup = qScopeGuard([&]() {
		if (!prevProfile.isEmpty())
			Settings::loadOrCreateProfile(prevProfile);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QFile::remove(legacyPath);
		QFile::remove(backupPath);
	});

	QFile::remove(legacyPath);
	QFile::remove(backupPath);

	// Capture screen geometry/DPR and expected default position on the GUI thread before spawning worker
	QPoint expectedOrigin(0, 0);
	qreal expectedDpr = 1.0;
	if (QScreen *primary = QGuiApplication::primaryScreen()) {
		expectedOrigin = primary->geometry().topLeft();
		expectedDpr = primary->devicePixelRatio();
	}
	Q_UNUSED(expectedDpr);
	const QPoint expectedDefaultPos = Settings::getDefaultPosition(0);
	const QPoint physicalPos = expectedOrigin + QPoint(100, 200);
	const QSize physicalSize(150, 150);

	{
		QSettings raw(legacyPath, QSettings::IniFormat);
		raw.setValue(QStringLiteral("LED_1/Position"), physicalPos);
		raw.setValue(QStringLiteral("LED_1/Size"), physicalSize);
		raw.sync();
	}

	QPoint workerDefaultPos;
	std::unique_ptr<QThread> worker(QThread::create([legacyName, &workerDefaultPos]() {
		workerDefaultPos = Settings::getDefaultPosition(0);
		Settings::loadOrCreateProfile(legacyName);
	}));
	QVERIFY(worker != nullptr);
	const auto joinWorker = qScopeGuard([&]() {
		if (worker && worker->isRunning())
			worker->wait();
	});
	worker->start();
	QVERIFY(worker->wait(30000));

	QCOMPARE(workerDefaultPos, expectedDefaultPos);
	QCOMPARE(Settings::getCurrentProfileName(), legacyName);
	QCOMPARE(Settings::currentProfileThread(), QCoreApplication::instance()->thread());
	QVERIFY(Settings::getLedSize(0).width() >= 1);
	QVERIFY(Settings::getLedSize(0).height() >= 1);

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	{
		QSettings verify(legacyPath, QSettings::IniFormat);
		QCOMPARE(verify.value(QStringLiteral("CoordinateFormat")).toString(), QStringLiteral("Logical"));
	}
#if !defined(Q_OS_MACOS)
	const QPoint expectedLogicalPos = expectedOrigin
		+ QPoint(qRound(100.0 / expectedDpr), qRound(200.0 / expectedDpr));
	const QSize expectedLogicalSize(
		qMax(1, qRound(physicalSize.width() / expectedDpr)),
		qMax(1, qRound(physicalSize.height() / expectedDpr)));
	QCOMPARE(Settings::getLedPosition(0), expectedLogicalPos);
	QCOMPARE(Settings::getLedSize(0), expectedLogicalSize);
	QVERIFY(QFileInfo::exists(backupPath));
	{
		QSettings backup(backupPath, QSettings::IniFormat);
		QCOMPARE(backup.value(QStringLiteral("LED_1/Position")).toPoint(), physicalPos);
		QCOMPARE(backup.value(QStringLiteral("LED_1/Size")).toSize(), physicalSize);
	}
#endif
#endif
}

void LedDeviceManagerTest::testSettingsWindowsReparseTagClassification()
{
	// Allow-listed non-redirecting cloud/storage filter tags
	for (quint32 i = 0; i < 16; ++i) {
		const quint32 cloudTag = 0x9000001Au | (i << 12);
		QVERIFY2(Settings::isSafeWindowsReparseTag(cloudTag),
			qPrintable(QStringLiteral("Expected cloud tag 0x%1 to be allowed").arg(cloudTag, 8, 16, QLatin1Char('0'))));
	}
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x80000021u), true); // IO_REPARSE_TAG_ONEDRIVE
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x80000017u), true); // IO_REPARSE_TAG_WOF
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x80000013u), true); // IO_REPARSE_TAG_DEDUP

	// Redirecting / special / unknown tags must fail closed
	QCOMPARE(Settings::isSafeWindowsReparseTag(0xA000000Cu), false); // IO_REPARSE_TAG_SYMLINK
	QCOMPARE(Settings::isSafeWindowsReparseTag(0xA0000003u), false); // IO_REPARSE_TAG_MOUNT_POINT
	QCOMPARE(Settings::isSafeWindowsReparseTag(0xA000001Du), false); // IO_REPARSE_TAG_LX_SYMLINK
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x8000001Bu), false); // IO_REPARSE_TAG_APPEXECLINK
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x80000023u), false); // IO_REPARSE_TAG_AF_UNIX
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x80000014u), false); // IO_REPARSE_TAG_NFS
	QCOMPARE(Settings::isSafeWindowsReparseTag(0xA000001Au), false); // name-surrogate bit set on cloud base
	QCOMPARE(Settings::isSafeWindowsReparseTag(0x9001001Au), false); // out-of-mask bit set
	QCOMPARE(Settings::isSafeWindowsReparseTag(0u), false);
	QCOMPARE(Settings::isSafeWindowsReparseTag(0xFFFFFFFFu), false);
}

void LedDeviceManagerTest::testColorPipelineMathDitheringAndBypassLedEnabled()
{
	// 1. setBypassLedEnabled(true) allows API/Plugin to illuminate disabled LEDs without desync
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(0, false);
		dev.setMinimumLuminosityThresholdEnabled(false, false);
		dev.setDitheringEnabled(true, false);
		dev.setBrightness(100, false);
		dev.setGamma(1.0, false);
		dev.updateLedEnabled({ true, false, true, false }, false);

		QSignalSpy spy(&dev, &AbstractLedDevice::colorsUpdated);
		const QList<QRgb> input = {
			qRgb(200, 0, 0),
			qRgb(0, 200, 0),
			qRgb(0, 0, 200),
			qRgb(200, 200, 0)
		};

		// Normal mode: LEDs 1 & 3 are masked off
		dev.setColors(input);
		QCOMPARE(spy.count(), 1);
		QList<QRgb> out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(qRed(out[0]) > 150);
		QCOMPARE(out[1], qRgb(0, 0, 0));
		QVERIFY(qBlue(out[2]) > 150);
		QCOMPARE(out[3], qRgb(0, 0, 0));

		// Bypass active (API/Plugin lock): disabled LEDs illuminate
		dev.setBypassLedEnabled(true);
		dev.setColors(input);
		QCOMPARE(spy.count(), 1);
		out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(qRed(out[0]) > 150);
		QVERIFY(qGreen(out[1]) > 150);
		QVERIFY(qBlue(out[2]) > 150);
		QVERIFY(qRed(out[3]) > 150 && qGreen(out[3]) > 150);

		// Bypass cleared: disabled LEDs return to black
		dev.setBypassLedEnabled(false);
		dev.setColors(input);
		QCOMPARE(spy.count(), 1);
		out = spy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(out[1], qRgb(0, 0, 0));
		QCOMPARE(out[3], qRgb(0, 0, 0));
	}

	// 2. applyDithering() must never wrap saturated 8-bit channels (255 -> 256 -> 0) and must clamp colorDepth
	{
		TestableColorModDevice dev;
		dev.setDitheringEnabled(true, false);

		QList<StructRgb> saturated(4);
		saturated[0].r = 4095; saturated[0].g = 4095; saturated[0].b = 4095;
		saturated[1].r = 4090; saturated[1].g = 4094; saturated[1].b = 4095;
		saturated[2].r = 4095; saturated[2].g = 4093; saturated[2].b = 4092;
		saturated[3].r = 5000; saturated[3].g = 4095; saturated[3].b = 4094; // WB > 1.0 overshoot
		dev.runApplyDithering(saturated, 8);
		for (int i = 0; i < saturated.size(); ++i) {
			QVERIFY2(saturated[i].r <= 255u && saturated[i].g <= 255u && saturated[i].b <= 255u,
				qPrintable(QStringLiteral("Channel overflow at index %1: (%2,%3,%4)")
					.arg(i).arg(saturated[i].r).arg(saturated[i].g).arg(saturated[i].b)));
		}
		QCOMPARE(saturated[0].r, 255u);
		QCOMPARE(saturated[3].r, 255u);

		// Invalid colorDepth values must not trigger shift UB or divide-by-zero
		for (int badDepth : { -5, 0, 31, 64 }) {
			QList<StructRgb> sample(2);
			sample[0].r = 2000; sample[0].g = 4095; sample[0].b = 100;
			sample[1].r = 4095; sample[1].g = 2000; sample[1].b = 4095;
			dev.runApplyDithering(sample, badDepth);
			const unsigned int expectedMax = (1u << qBound(1, badDepth, 30)) - 1u;
			for (const StructRgb &c : sample) {
				QVERIFY(c.r <= expectedMax);
				QVERIFY(c.g <= expectedMax);
				QVERIFY(c.b <= expectedMax);
			}
		}
	}

	// 3. Minimum luminosity fadingCoeff smoothly cross-fades for 0 < dl < 5 and handles |da| > 127 without char wrap
	{
		TestableColorModDevice dev;
		dev.setMinimumLuminosityThresholdEnabled(true, false);
		dev.setDitheringEnabled(false, false);
		dev.setBrightness(100, false);
		dev.setGamma(1.0, false);

		// Find an RGB with L just below threshold (1 <= dl <= 4) paired with an opponent bright color
		const QRgb brightRed = qRgb(255, 0, 0);
		const QRgb dimGreen = qRgb(0, 55, 0);
		StructRgb dimGreen12;
		dimGreen12.g = qRound(55 * (4095.0 / 255.0));
		const StructLab dimGreenLab = PrismatikMath::toLab(dimGreen12);
		const int threshold = static_cast<int>(dimGreenLab.l) + 2; // dl == 2 (strictly inside 0 < dl < 5)
		dev.setLuminosityThreshold(threshold, false);

		QList<StructRgb> out(2);
		dev.runApplyColorModifications({ brightRed, dimGreen }, out, false);
		const StructLab outLab = PrismatikMath::toLab(out[1]);

		// Previously dl == 2 yielded fadingCoeff == 0 (zero cross-fade) and char da could wrap!
		// With smooth cross-fade toward brightRed (positive a), dimGreen's negative a must move positively.
		QVERIFY2(outLab.a > dimGreenLab.a,
			qPrintable(QStringLiteral("Expected Lab.a to shift positively toward red avg: before=%1 after=%2 (dl=2)")
				.arg(static_cast<int>(dimGreenLab.a)).arg(static_cast<int>(outLab.a))));

		// Extreme opponent colors (pure red vs dim pure green) at dl >= 5 must shift toward avg without signed char wrap
		dev.setLuminosityThreshold(static_cast<int>(dimGreenLab.l) + 10, false);
		QList<StructRgb> outFull(2);
		dev.runApplyColorModifications({ brightRed, dimGreen }, outFull, false);
		const StructLab outFullLab = PrismatikMath::toLab(outFull[1]);
		QVERIFY2(outFullLab.a >= outLab.a,
			qPrintable(QStringLiteral("Expected full fade (dl=10) a=%1 >= partial fade (dl=2) a=%2")
				.arg(static_cast<int>(outFullLab.a)).arg(static_cast<int>(outLab.a))));
	}

	// 4. Brightness cap with black enabled LEDs must not divide by zero, and trailing outColors beyond count
	//    must not pollute avgColor when !hasLedEnabled; hasLedEnabled must align on count = min(in, out).
	{
		TestableColorModDevice dev;
		dev.setLuminosityThreshold(0, false);
		dev.setMinimumLuminosityThresholdEnabled(false, false);
		dev.setBrightness(100, false);
		dev.setBrightnessCap(50, false);
		dev.setGamma(1.0, false);

		QList<StructRgb> outCap(2);
		dev.runApplyColorModifications({ qRgb(0, 0, 0), qRgb(255, 255, 255) }, outCap, false);
		QCOMPARE(outCap[0].r, 0u);
		QCOMPARE(outCap[0].g, 0u);
		QCOMPARE(outCap[0].b, 0u);
		QVERIFY(outCap[1].r > 0u && outCap[1].r < 4095u);

		// Stale trailing outColors beyond inColors.count() must not affect avgColor
		dev.setBrightnessCap(100, false);
		dev.setLuminosityThreshold(25, false);
		dev.setMinimumLuminosityThresholdEnabled(true, false);

		QList<StructRgb> refOut(2);
		dev.runApplyColorModifications({ qRgb(0, 0, 255), qRgb(0, 0, 0) }, refOut, false);

		QList<StructRgb> oversizedOut(4);
		oversizedOut[2].r = 4095; oversizedOut[2].g = 0; oversizedOut[2].b = 0;
		oversizedOut[3].r = 4095; oversizedOut[3].g = 0; oversizedOut[3].b = 0;
		dev.runApplyColorModifications({ qRgb(0, 0, 255), qRgb(0, 0, 0) }, oversizedOut, false);
		QCOMPARE(oversizedOut[0].r, refOut[0].r);
		QCOMPARE(oversizedOut[0].g, refOut[0].g);
		QCOMPARE(oversizedOut[0].b, refOut[0].b);
		QCOMPARE(oversizedOut[1].r, refOut[1].r);
		QCOMPARE(oversizedOut[1].g, refOut[1].g);
		QCOMPARE(oversizedOut[1].b, refOut[1].b);

		// When inColors.count() > outColors.count(), hasLedEnabled checks count == outColors.count()
		dev.updateLedEnabled({ true, false }, false);
		QList<StructRgb> clampedOut(2);
		dev.runApplyColorModifications({ qRgb(100, 100, 100), qRgb(200, 200, 200), qRgb(50, 50, 50) }, clampedOut, false);
		QVERIFY(clampedOut[0].r > 0u);
		QCOMPARE(clampedOut[1].r, 0u);
		QCOMPARE(clampedOut[1].g, 0u);
		QCOMPARE(clampedOut[1].b, 0u);
	}
}

void LedDeviceManagerTest::testStatusOffSuppressesColorRewriteAndGrabWidgetSync()
{
	const SupportedDevices::DeviceType prevDevice = Settings::getConnectedDevice();
	const int prevVirtualLeds = Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual);
	const bool prevEnabled0 = Settings::isLedEnabled(0);
	const bool prevEnabled1 = Settings::isLedEnabled(1);
	const double prevR0 = Settings::getLedCoefRed(0);
	const double prevG0 = Settings::getLedCoefGreen(0);
	const double prevB0 = Settings::getLedCoefBlue(0);

	const auto restoreSettings = qScopeGuard([&]() {
		Settings::setConnectedDevice(prevDevice);
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, prevVirtualLeds);
		Settings::setLedEnabled(0, prevEnabled0);
		Settings::setLedEnabled(1, prevEnabled1);
		Settings::setLedCoefRed(0, prevR0);
		Settings::setLedCoefGreen(0, prevG0);
		Settings::setLedCoefBlue(0, prevB0);
	});

	// 1. GrabWidget::settingsProfileChanged() must NOT emit Settings::ledEnabledChanged or ledCoef*Changed
	{
		Settings::setLedEnabled(0, true);
		Settings::setLedCoefRed(0, 1.0);
		Settings::setLedCoefGreen(0, 1.0);
		Settings::setLedCoefBlue(0, 1.0);

		GrabWidget widget(0, SyncSettings | AllowCoefConfig | AllowEnableConfig);
		QCOMPARE(widget.isAreaEnabled(), true);

		Settings::setLedEnabled(0, false);
		Settings::setLedCoefRed(0, 0.5);
		Settings::setLedCoefGreen(0, 0.6);
		Settings::setLedCoefBlue(0, 0.7);

		QSignalSpy enabledSpy(Settings::settingsSingleton(), &Settings::ledEnabledChanged);
		QSignalSpy redSpy(Settings::settingsSingleton(), &Settings::ledCoefRedChanged);
		QSignalSpy greenSpy(Settings::settingsSingleton(), &Settings::ledCoefGreenChanged);
		QSignalSpy blueSpy(Settings::settingsSingleton(), &Settings::ledCoefBlueChanged);

		widget.settingsProfileChanged();
		QCOMPARE(widget.isAreaEnabled(), false);
		QVERIFY(qAbs(widget.getCoefRed() - 0.5) < 0.02);
		QVERIFY(qAbs(widget.getCoefGreen() - 0.6) < 0.02);
		QVERIFY(qAbs(widget.getCoefBlue() - 0.7) < 0.02);
		QCOMPARE(enabledSpy.count(), 0);
		QCOMPARE(redSpy.count(), 0);
		QCOMPARE(greenSpy.count(), 0);
		QCOMPARE(blueSpy.count(), 0);
	}

	// 2. LedDeviceManager in StatusOff must not turn LEDs back on for updateWBAdjustments,
	//    updateDeviceSettings, or setColorSequence; and setBypassLedEnabled must work end-to-end.
	{
		Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, 2);
		Settings::setLedEnabled(0, true);
		Settings::setLedEnabled(1, false);

		TestableColorModDevice *virt = new TestableColorModDevice();
		TestableLedDeviceManager mgr(QHash<SupportedDevices::DeviceType, AbstractLedDevice *>{
			{ SupportedDevices::DeviceTypeVirtual, virt }
		});
		mgr.m_cmdTimeoutMs = 5000;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);
		QSignalSpy colorsSpy(&mgr, &LedDeviceManager::setColors_VirtualDeviceCallback);

		mgr.init();
		QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);

		// Verify setBypassLedEnabled(true) through LedDeviceManager lets disabled LED 1 illuminate,
		// and setBypassLedEnabled(false) re-enables disabled-LED masking.
		colorsSpy.clear();
		mgr.setBypassLedEnabled(true);
		mgr.setColors({ qRgb(200, 0, 0), qRgb(0, 200, 0) });
		QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
		QList<QRgb> apiOut = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
		QVERIFY(qGreen(apiOut[1]) > 100);

		// Verify replayDeviceState() puts SetBypassLedEnabled ahead of UpdateDeviceSettings on reconnect
		// so UpdateDeviceSettings(true) does not transiently flash disabled LED 1 black.
		colorsSpy.clear();
		ioSpy.clear();
		openSpy.clear();
		QStringList replayCmdOrder;
		QMetaObject::Connection bypassConn = connect(&mgr, &LedDeviceManager::ledDeviceSetBypassLedEnabled,
			&mgr, [&replayCmdOrder](bool) { replayCmdOrder.append(QStringLiteral("SetBypassLedEnabled")); });
		QMetaObject::Connection settingsConn = connect(&mgr, &LedDeviceManager::ledDeviceUpdateDeviceSettings,
			&mgr, [&replayCmdOrder](bool) { replayCmdOrder.append(QStringLiteral("UpdateDeviceSettings")); });
		auto disconnectReplaySpies = qScopeGuard([&]() {
			disconnect(bypassConn);
			disconnect(settingsConn);
		});
		QVERIFY(QMetaObject::invokeMethod(virt, [virt]() {
			virt->resetBypassLedEnabledForTest(false);
		}, Qt::BlockingQueuedConnection));
		mgr.m_deviceBypassLedEnabled[virt] = false; // simulate fresh/reopened device with bypass=false
		mgr.recreateLedDevice();
		QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && mgr.m_linkState == LedDeviceManager::LinkState::Ready, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty() && colorsSpy.count() >= 1, 3000);
		const int bypassIdx = replayCmdOrder.indexOf(QStringLiteral("SetBypassLedEnabled"));
		const int settingsIdx = replayCmdOrder.indexOf(QStringLiteral("UpdateDeviceSettings"));
		QVERIFY2(bypassIdx >= 0 && settingsIdx > bypassIdx,
			qPrintable(QStringLiteral("Expected SetBypassLedEnabled before UpdateDeviceSettings, got: %1").arg(replayCmdOrder.join(','))));
		for (int i = 0; i < colorsSpy.count(); ++i) {
			const QList<QRgb> frame = colorsSpy.at(i).at(0).value<QList<QRgb>>();
			QVERIFY2(frame.size() == 2 && qGreen(frame[1]) > 100,
				qPrintable(QStringLiteral("Reconnect frame %1 unexpectedly masked disabled LED 1 while bypass active").arg(i)));
		}

		// Verify cmdQueueAppend orders SetBypassLedEnabled ahead of queued UpdateDeviceSettings and SetColors
		mgr.m_isLastCommandCompleted = false;
		mgr.m_cmdQueue.clear();
		mgr.cmdQueueAppend(LedDeviceCommands::UpdateDeviceSettings);
		mgr.cmdQueueAppend(LedDeviceCommands::SetColors);
		mgr.cmdQueueAppend(LedDeviceCommands::SetBypassLedEnabled);
		QCOMPARE(mgr.m_cmdQueue.indexOf(LedDeviceCommands::SetBypassLedEnabled), 0);
		QCOMPARE(mgr.m_cmdQueue.indexOf(LedDeviceCommands::UpdateDeviceSettings), 1);
		QCOMPARE(mgr.m_cmdQueue.indexOf(LedDeviceCommands::SetColors), 2);
		mgr.m_cmdQueue.clear();
		mgr.m_isLastCommandCompleted = true;

		// Turning bypass back off must mask disabled LED 1 again
		colorsSpy.clear();
		mgr.setBypassLedEnabled(false);
		mgr.setColors({ qRgb(200, 0, 0), qRgb(0, 200, 0) });
		QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
		QList<QRgb> grabOut = colorsSpy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(grabOut[1], qRgb(0, 0, 0));

		// Switch OFF -> updateWBAdjustments / updateDeviceSettings / setColorSequence must ack WITHOUT emitting colorsUpdated
		ioSpy.clear();
		colorsSpy.clear();
		mgr.switchOffLeds();
		QTRY_COMPARE_WITH_TIMEOUT(colorsSpy.count(), 1, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
		colorsSpy.clear();
		ioSpy.clear();

		mgr.updateWBAdjustments();
		mgr.updateDeviceSettings();
		mgr.setColorSequence(QStringLiteral("GRB"));
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 3 && mgr.m_isLastCommandCompleted && mgr.m_cmdQueue.isEmpty(), 3000);
		QTest::qWait(50);
		QCOMPARE(colorsSpy.count(), 0);
	}

	// 3. LedDeviceLightpack::switchOffLeds() must not pad empty m_colorsSaved to maxLedsCount(),
	//    and AbstractLedDeviceSerial::setColorSequence(..., false) must ack(true) without writing colors.
	{
		class ProbeLightpackDevice : public LedDeviceLightpack
		{
		public:
			int savedColorsCount() const { return static_cast<int>(m_colorsSaved.count()); }
		};
		ProbeLightpackDevice lp;
		QCOMPARE(lp.savedColorsCount(), 0);
		lp.switchOffLeds();
		QCOMPARE(lp.savedColorsCount(), 0);

		LedDeviceAdalight ada(QStringLiteral("NONEXISTENT_COM_PORT_TEST"), 115200);
		QSignalSpy adaSpy(&ada, &AbstractLedDevice::commandCompleted);
		ada.setColorSequence(QStringLiteral("GRB"), false);
		QCOMPARE(adaSpy.count(), 1);
		QCOMPARE(adaSpy.takeFirst().at(0).toBool(), true);
	}

	// 4. Settings::getNumberOfLeds()/setNumberOfLeds() clamping, NaN coef rejection,
	//    and LightpackPluginInterface LED count parity, negative index guard, & thread safety
	{
		Settings::setConnectedDevice(SupportedDevices::DeviceTypeVirtual);
		Settings::setValueMain(QStringLiteral("Virtual/NumberOfLeds"), -5);
		QCOMPARE(Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual), 0);
		QCOMPARE(Settings::getLedEnabled().size(), 0);
		QCOMPARE(Settings::getLedCoefs().size(), 0);

		// LightpackPluginInterface must agree with GetCountLeds() == 0 when configured to 0
		{
			LightpackPluginInterface zeroIface;
			QCOMPARE(zeroIface.GetCountLeds(), 0);
			QCOMPARE(zeroIface.GetColors().size(), 0);
		}

		Settings::setValueMain(QStringLiteral("Virtual/NumberOfLeds"), 999999);
		QCOMPARE(Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual), static_cast<int>(MaximumNumberOfLeds::AbsoluteMaximum));
		QCOMPARE(Settings::getLedEnabled().size(), static_cast<int>(MaximumNumberOfLeds::AbsoluteMaximum));

		// setNumberOfLeds() itself must clamp negative and oversized values and normalize raw config on disk
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, -10);
		QCOMPARE(Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual), 0);
		QCOMPARE(Settings::valueMain(QStringLiteral("Virtual/NumberOfLeds")).toInt(), 0);
		Settings::setValueMain(QStringLiteral("Virtual/NumberOfLeds"), 999999);
		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, 999999);
		QCOMPARE(Settings::getNumberOfLeds(SupportedDevices::DeviceTypeVirtual), static_cast<int>(MaximumNumberOfLeds::AbsoluteMaximum));
		QCOMPARE(Settings::valueMain(QStringLiteral("Virtual/NumberOfLeds")).toInt(), static_cast<int>(MaximumNumberOfLeds::AbsoluteMaximum));

		Settings::setNumberOfLeds(SupportedDevices::DeviceTypeVirtual, 4);
		// NaN coef in profile must fall back to CoefDefault in both getLedCoefs() and getLedCoefRed()
		Settings::setValue(QStringLiteral("LED_1/CoefRed"), QStringLiteral("nan"));
		const QList<WBAdjustment> coefsWithNan = Settings::getLedCoefs();
		QCOMPARE(coefsWithNan.size(), 4);
		QCOMPARE(coefsWithNan[0].red, SettingsScope::Profile::Led::CoefDefault);
		QCOMPARE(Settings::getLedCoefRed(0), SettingsScope::Profile::Led::CoefDefault);

		LightpackPluginInterface pluginIface;
		const QString apiKey = QStringLiteral("APILockTest");
		QVERIFY(pluginIface.Lock(apiKey));
		QSignalSpy ledsSpy(&pluginIface, &LightpackPluginInterface::updateLedsColors);
		QVERIFY(!pluginIface.SetColor(apiKey, -1, 255, 0, 0));
		QVERIFY(!pluginIface.SetColor(apiKey, 4, 255, 0, 0));
		QVERIFY(pluginIface.SetColor(apiKey, 3, 10, 20, 30));
		QCOMPARE(ledsSpy.count(), 1);
		const QList<QRgb> sent = ledsSpy.takeFirst().at(0).value<QList<QRgb>>();
		QCOMPARE(sent.size(), 4);
		QCOMPARE(sent[3], qRgb(10, 20, 30));

		// Concurrent GetColors() vs setNumberOfLeds()/updateColorsCache() must be race-free
		std::atomic<bool> stopReader{ false };
		std::unique_ptr<QThread> reader(QThread::create([&pluginIface, &stopReader]() {
			while (!stopReader.load(std::memory_order_acquire)) {
				const QList<QRgb> snap = pluginIface.GetColors();
				Q_UNUSED(snap);
			}
		}));
		auto joinReader = qScopeGuard([&]() {
			stopReader.store(true, std::memory_order_release);
			if (reader && reader->isRunning())
				reader->wait(5000);
		});
		reader->start();
		for (int iter = 0; iter < 50; ++iter) {
			pluginIface.setNumberOfLeds((iter % 8) + 1);
			pluginIface.updateColorsCache(QList<QRgb>((iter % 8) + 1, qRgb(iter, 0, 0)));
		}
		stopReader.store(true, std::memory_order_release);
		QVERIFY(reader->wait(3000));
		QVERIFY(pluginIface.UnLock(apiKey));
	}
}
