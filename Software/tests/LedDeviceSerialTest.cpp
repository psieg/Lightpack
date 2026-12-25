#include "LedDeviceSerialTest.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include "../src/Settings.hpp"
#include "../src/SystemSession.hpp"

using namespace SettingsScope;

FakeSerialPort::FakeSerialPort(std::shared_ptr<FakePortStats> stats, QObject *parent)
	: QSerialPort(parent)
	, m_stats(std::move(stats))
{
}

FakeSerialPort::~FakeSerialPort()
{
	// Bypass QSerialPort::close() on a fake port that never opened a native OS handle.
	if (isOpen())
		QIODevice::close();
	if (m_stats)
		m_stats->destroyed.store(true);
}

bool FakeSerialPort::open(OpenMode mode)
{
	if (!allowOpen.load())
		return false;
	return QIODevice::open(mode);
}

void FakeSerialPort::close()
{
	if (m_stats) {
		m_stats->pendingBytesAtClose.store(m_stats->pendingBytes.load());
		m_stats->closeCount.fetch_add(1);
		m_stats->pendingBytes.store(0);
	}
	if (isOpen())
		QIODevice::close();
}

qint64 FakeSerialPort::bytesToWrite() const
{
	return m_stats ? m_stats->pendingBytes.load() : 0;
}

void FakeSerialPort::simulateDrain(qint64 bytes)
{
	if (!m_stats || bytes <= 0)
		return;

	qint64 current = m_stats->pendingBytes.load();
	qint64 drained = 0;
	while (current > 0) {
		const qint64 step = qMin(bytes, current);
		if (m_stats->pendingBytes.compare_exchange_weak(current, current - step)) {
			drained = step;
			break;
		}
	}
	if (drained > 0)
		emit bytesWritten(drained);
}

void FakeSerialPort::simulateError(QSerialPort::SerialPortError err)
{
	emit errorOccurred(err);
}

qint64 FakeSerialPort::readData(char *data, qint64 maxSize)
{
	Q_UNUSED(data);
	Q_UNUSED(maxSize);
	return 0;
}

qint64 FakeSerialPort::writeData(const char *data, qint64 maxSize)
{
	if (failNextWrite.exchange(false)) {
		setErrorString(QStringLiteral("simulated write failure"));
		return -1;
	}

	if (m_stats && maxSize > 0) {
		{
			QMutexLocker locker(&m_stats->packetsMutex);
			m_stats->writtenPackets.append(QByteArray(data, static_cast<int>(maxSize)));
		}
		if (!autoDrain.load())
			m_stats->pendingBytes.fetch_add(maxSize);
	}
	return maxSize;
}

TestableAdalightDevice::TestableAdalightDevice(const QString &portName, int baudRate, QObject *parent)
	: LedDeviceAdalight(portName, baudRate, parent)
{
}

int TestableAdalightDevice::portCount()
{
	QMutexLocker locker(&m_portsMutex);
	return m_portStats.size();
}

FakeSerialPort *TestableAdalightDevice::currentPort()
{
	QMutexLocker locker(&m_portsMutex);
	if (m_createdPorts.isEmpty())
		return nullptr;
	return m_createdPorts.last().data();
}

std::shared_ptr<FakePortStats> TestableAdalightDevice::portStatsAt(int index)
{
	QMutexLocker locker(&m_portsMutex);
	return m_portStats.value(index);
}

QSerialPort *TestableAdalightDevice::createSerialPort()
{
	auto stats = std::make_shared<FakePortStats>();
	auto *port = new FakeSerialPort(stats, this);
	port->allowOpen.store(nextAllowOpen.load());
	port->autoDrain.store(nextAutoDrain.load());
	QMutexLocker locker(&m_portsMutex);
	m_createdPorts.append(port);
	m_portStats.append(std::move(stats));
	return port;
}

bool TestableAdalightDevice::openSerialPort(QSerialPort *port)
{
	if (auto *fake = qobject_cast<FakeSerialPort *>(port))
		fake->allowOpen.store(nextAllowOpen.load());
	return LedDeviceAdalight::openSerialPort(port);
}

bool TestableAdalightDevice::configureSerialPort(QSerialPort *port)
{
	Q_UNUSED(port);
	return nextAllowConfigure.load();
}

void TestableAdalightDevice::clearSerialOutput(QSerialPort *port)
{
	Q_UNUSED(port);
	clearOutputCount.fetch_add(1);
}

bool TestableAdalightDevice::waitForSerialBytesWritten(QSerialPort *port, int msecs)
{
	Q_UNUSED(msecs);
	auto *fake = qobject_cast<FakeSerialPort *>(port);
	if (fake == nullptr)
		return false;
	if (auto stats = fake->stats())
		stats->waitForBytesWrittenCalls.fetch_add(1);
	if (!drainOnWaitForBytesWritten.load()) {
		if (emitTimeoutErrorOnWaitFailure.load())
			fake->simulateError(QSerialPort::TimeoutError);
		return false;
	}
	fake->simulateDrain(fake->bytesToWrite());
	return true;
}

TestableArdulightDevice::TestableArdulightDevice(const QString &portName, int baudRate, QObject *parent)
	: LedDeviceArdulight(portName, baudRate, parent)
{
}

FakeSerialPort *TestableArdulightDevice::currentPort()
{
	QMutexLocker locker(&m_portsMutex);
	if (m_createdPorts.isEmpty())
		return nullptr;
	return m_createdPorts.last().data();
}

std::shared_ptr<FakePortStats> TestableArdulightDevice::portStatsAt(int index)
{
	QMutexLocker locker(&m_portsMutex);
	return m_portStats.value(index);
}

QSerialPort *TestableArdulightDevice::createSerialPort()
{
	auto stats = std::make_shared<FakePortStats>();
	auto *port = new FakeSerialPort(stats, this);
	port->allowOpen.store(nextAllowOpen.load());
	QMutexLocker locker(&m_portsMutex);
	m_createdPorts.append(port);
	m_portStats.append(std::move(stats));
	return port;
}

bool TestableArdulightDevice::openSerialPort(QSerialPort *port)
{
	if (auto *fake = qobject_cast<FakeSerialPort *>(port))
		fake->allowOpen.store(nextAllowOpen.load());
	return LedDeviceArdulight::openSerialPort(port);
}

bool TestableArdulightDevice::configureSerialPort(QSerialPort *port)
{
	Q_UNUSED(port);
	return nextAllowConfigure.load();
}

void TestableArdulightDevice::clearSerialOutput(QSerialPort *port)
{
	Q_UNUSED(port);
	clearOutputCount.fetch_add(1);
}

void LedDeviceSerialTest::initTestCase()
{
	qRegisterMetaType<QList<QRgb>>("QList<QRgb>");
	qRegisterMetaType<SystemSession::Status>("SystemSession::Status");
	static QTemporaryDir s_configDir;
	QVERIFY(s_configDir.isValid());
	Settings::Initialize(s_configDir.path(), false);

	m_prevConnectedDevice = Settings::getConnectedDevice();
	m_prevKeepLightsOnAfterSuspend = Settings::isKeepLightsOnAfterSuspend();
	m_prevBacklightEnabled = Settings::isBacklightEnabled();
	m_prevAdalightColorSequence = Settings::getColorSequence(SupportedDevices::DeviceTypeAdalight);
	m_prevArdulightColorSequence = Settings::getColorSequence(SupportedDevices::DeviceTypeArdulight);

	Settings::setConnectedDevice(SupportedDevices::DeviceTypeAdalight);
	Settings::setKeepLightsOnAfterSuspend(false);
	Settings::setIsBacklightEnabled(true);
	Settings::setColorSequence(SupportedDevices::DeviceTypeAdalight, QStringLiteral("RGB"));
	Settings::setColorSequence(SupportedDevices::DeviceTypeArdulight, QStringLiteral("RGB"));
}

void LedDeviceSerialTest::cleanupTestCase()
{
	Settings::setConnectedDevice(m_prevConnectedDevice);
	Settings::setKeepLightsOnAfterSuspend(m_prevKeepLightsOnAfterSuspend);
	Settings::setIsBacklightEnabled(m_prevBacklightEnabled);
	Settings::setColorSequence(SupportedDevices::DeviceTypeAdalight, m_prevAdalightColorSequence);
	Settings::setColorSequence(SupportedDevices::DeviceTypeArdulight, m_prevArdulightColorSequence);
}

void LedDeviceSerialTest::testConfigureFailureClosesPort()
{
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	dev.nextAllowOpen.store(true);
	dev.nextAllowConfigure.store(false);

	QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);
	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);

	dev.open();

	QCOMPARE(openSpy.count(), 1);
	QCOMPARE(openSpy.at(0).at(0).toBool(), false);
	QCOMPARE(ioSpy.count(), 0);
	QCOMPARE(dev.portCount(), 1);

	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(stats != nullptr);
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
}

void LedDeviceSerialTest::testSerialErrorClosesPortAndDeduplicates()
{
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);
	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
	QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);

	dev.open();
	QCOMPARE(openSpy.count(), 1);
	QCOMPARE(openSpy.at(0).at(0).toBool(), true);
	FakeSerialPort *port1 = dev.currentPort();
	const std::shared_ptr<FakePortStats> stats1 = dev.portStatsAt(0);
	QVERIFY(port1 != nullptr);

	const QList<QRgb> colors44(44, qRgb(10, 20, 30));
	dev.setColors(colors44);
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.at(0).at(0).toBool(), true);
	QCOMPARE(stats1->packetCount(), 1);
	QCOMPARE(stats1->pendingBytes.load(), qint64(138));
	ackSpy.clear();

	// NoError must be ignored.
	port1->simulateError(QSerialPort::NoError);
	QCoreApplication::processEvents();
	QCOMPARE(ioSpy.count(), 0);
	QCOMPARE(dev.currentPort(), port1);

	// Burst of queued fatal errors must close once and emit ioDeviceSuccess(false) once.
	port1->simulateError(QSerialPort::ResourceError);
	port1->simulateError(QSerialPort::WriteError);
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 1000);
	QCoreApplication::processEvents();

	QCOMPARE(ioSpy.count(), 1);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(ackSpy.count(), 0);
	QCOMPARE(dev.clearOutputCount.load(), 1);
	QCOMPARE(stats1->closeCount.load(), 1);
	QVERIFY(stats1->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
	QCOMPARE(stats1->packetCount(), 1);

	// Reopening creates a fresh QSerialPort; UnknownError (Windows driver failure mapping) also recovers.
	dev.open();
	QCOMPARE(openSpy.count(), 2);
	QCOMPARE(openSpy.at(1).at(0).toBool(), true);
	QCOMPARE(dev.portCount(), 2);
	FakeSerialPort *port2 = dev.currentPort();
	const std::shared_ptr<FakePortStats> stats2 = dev.portStatsAt(1);
	QVERIFY(port2 != nullptr);
	QVERIFY(stats2 != stats1);
	QCOMPARE(stats2->pendingBytes.load(), qint64(0));

	port2->simulateError(QSerialPort::UnknownError);
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 2, 1000);
	QCOMPARE(ioSpy.at(1).at(0).toBool(), false);
	QCOMPARE(dev.clearOutputCount.load(), 2);
	QCOMPARE(stats2->closeCount.load(), 1);
	QVERIFY(stats2->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
}

void LedDeviceSerialTest::testWriteStallWatchdogWithContinuousFrames()
{
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	dev.setStallTimeoutMs(250);
	dev.open();

	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
	QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);
	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(stats != nullptr);

	const QList<QRgb> colors44(44, qRgb(100, 150, 200));
	dev.setColors(colors44);
	QCOMPARE(ackSpy.count(), 1);
	QCOMPARE(ackSpy.at(0).at(0).toBool(), true);
	QCOMPARE(stats->packetCount(), 1);
	QCOMPARE(stats->packetsSnapshot().at(0).size(), 138);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));

	int skippedFrames = 0;
	QTimer frameTimer;
	frameTimer.setInterval(20);
	connect(&frameTimer, &QTimer::timeout, &dev, [&]() {
		if (dev.currentPort() == nullptr) {
			frameTimer.stop();
			return;
		}
		++skippedFrames;
		dev.setColors(colors44);
	});
	frameTimer.start();

	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
	frameTimer.stop();

	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QVERIFY(skippedFrames >= 1);
	QCOMPARE(ackSpy.count(), 1 + skippedFrames);
	for (int i = 0; i < ackSpy.count(); ++i)
		QCOMPARE(ackSpy.at(i).at(0).toBool(), true);
	QCOMPARE(dev.clearOutputCount.load(), 1);
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
	QCOMPARE(stats->packetCount(), 1);
}

void LedDeviceSerialTest::testWriteStallWatchdogWithoutFurtherFrames()
{
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	dev.setStallTimeoutMs(80);
	dev.open();

	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(stats != nullptr);

	const QList<QRgb> colors44(44, qRgb(20, 40, 60));
	dev.setColors(colors44);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));

	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(dev.clearOutputCount.load(), 1);
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
}

void LedDeviceSerialTest::testBytesWrittenProgressPreventsSpuriousWatchdog()
{
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	dev.setStallTimeoutMs(600);
	dev.open();

	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
	QPointer<FakeSerialPort> port = dev.currentPort();
	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(!port.isNull());
	QVERIFY(stats != nullptr);

	const QList<QRgb> frame1(44, qRgb(10, 20, 30));
	const QList<QRgb> frame2(44, qRgb(40, 50, 60));
	dev.setColors(frame1);
	QCOMPARE(stats->packetCount(), 1);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));

	// Skip frame 2 while frame 1 is still pending, then partially drain at ~250 ms.
	QTest::qWait(100);
	dev.setColors(frame2);
	QCOMPARE(stats->packetCount(), 1);

	QTest::qWait(150);
	QVERIFY(!port.isNull());
	port->simulateDrain(60);
	QCOMPARE(stats->pendingBytes.load(), qint64(78));

	// Past the original 600 ms deadline (total ~630 ms): partial drain kept watchdog reset.
	QTest::qWait(380);
	QCOMPARE(ioSpy.count(), 0);
	QVERIFY(!port.isNull());
	QVERIFY(dev.currentPort() == port.data());

	// Drain remaining bytes and let lastWillTimer deliver frame 2 cleanly.
	port->simulateDrain(78);
	QCOMPARE(stats->pendingBytes.load(), qint64(0));

	QTRY_COMPARE_WITH_TIMEOUT(stats->packetCount(), 2, 2000);
	QVERIFY(!port.isNull());
	port->simulateDrain(138);
	QCOMPARE(stats->pendingBytes.load(), qint64(0));

	QTest::qWait(650);
	QCOMPARE(ioSpy.count(), 0);
	QVERIFY(!port.isNull());
	QVERIFY(dev.currentPort() == port.data());
	QCOMPARE(stats->closeCount.load(), 0);
}

void LedDeviceSerialTest::testArdulightFramingAndStallWatchdog()
{
	TestableArdulightDevice dev(QStringLiteral("COM51"), 115200);
	dev.setStallTimeoutMs(80);
	dev.open();

	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(stats != nullptr);

	const QList<QRgb> colors3(3, qRgb(255, 255, 255));
	dev.setColors(colors3);
	QCOMPARE(stats->packetCount(), 1);

	const QByteArray pkt = stats->packetsSnapshot().at(0);
	QCOMPARE(pkt.size(), 1 + 3 * 3);
	QCOMPARE(static_cast<unsigned char>(pkt.at(0)), static_cast<unsigned char>(255));
	for (int i = 1; i < pkt.size(); ++i)
		QCOMPARE(static_cast<unsigned char>(pkt.at(i)), static_cast<unsigned char>(254));

	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
	QCOMPARE(dev.clearOutputCount.load(), 1);
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QVERIFY(dev.currentPort() == nullptr);
}

void LedDeviceSerialTest::testEndToEndManagerRecoveryAfterSerialStall()
{
	auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
	dev->setStallTimeoutMs(500);
	SerialTestLedDeviceManager mgr(dev);

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

	mgr.init();
	QTRY_COMPARE_WITH_TIMEOUT(openSpy.count(), 1, 2000);
	QCOMPARE(openSpy.at(0).at(0).toBool(), true);
	QCOMPARE(dev->portCount(), 1);

	// Ensure replacement port 2 drains immediately once opened so scheduling jitter
	// between replay write and a queued drain call cannot trip the 500 ms watchdog.
	dev->nextAutoDrain.store(true);

	// Wait for post-open UpdateDeviceSettings replay ack.
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), true);
	ioSpy.clear();

	const std::shared_ptr<FakePortStats> stats1 = dev->portStatsAt(0);
	QVERIFY(stats1 != nullptr);
	QCOMPARE(stats1->pendingBytes.load(), qint64(0));

	const QList<QRgb> frame1(44, qRgb(10, 20, 30));
	const QList<QRgb> frame2(44, qRgb(90, 120, 150));
	mgr.setColors(frame1);
	QTRY_VERIFY_WITH_TIMEOUT(stats1->packetCount() == 1 && ioSpy.count() >= 1, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), true);

	// Subsequent frame skips while port 1 stays stalled at 138 bytes.
	mgr.setColors(frame2);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 2, 2000);
	QCOMPARE(ioSpy.at(1).at(0).toBool(), true);
	QCOMPARE(stats1->packetCount(), 1);

	// Stall watchdog fires -> manager handles failure and recreates onto fresh port 2.
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 3 && ioSpy.at(2).at(0).toBool() == false, 2500);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 2 && dev->portCount() == 2, 3000);
	QCOMPARE(openSpy.at(1).at(0).toBool(), true);
	QCOMPARE(stats1->closeCount.load(), 1);
	QVERIFY(stats1->destroyed.load());

	const std::shared_ptr<FakePortStats> stats2 = dev->portStatsAt(1);
	QVERIFY(stats2 != nullptr);
	QVERIFY(stats2 != stats1);

	// Manager replays UpdateDeviceSettings and SetColors(frame2) onto the new port.
	QTRY_VERIFY_WITH_TIMEOUT(stats2->packetCount() >= 1, 2000);
	QCOMPARE(stats2->pendingBytes.load(), qint64(0));
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 4 && ioSpy.at(3).at(0).toBool() == true, 2000);

	QTest::qWait(600);
	QCOMPARE(dev->portCount(), 2);
	QCOMPARE(stats2->closeCount.load(), 0);
	QVERIFY(!stats2->destroyed.load());
}

void LedDeviceSerialTest::testSwitchOffAndCloseFlushPendingSerialBytesBeforeClose()
{
	const QList<QRgb> frame1(44, qRgb(10, 20, 30));
	const QList<QRgb> frame2(44, qRgb(40, 50, 60));
	QByteArray expectedBlackPacket;
	expectedBlackPacket.append('A');
	expectedBlackPacket.append('d');
	expectedBlackPacket.append('a');
	expectedBlackPacket.append(static_cast<char>((43 >> 8) & 0xff));
	expectedBlackPacket.append(static_cast<char>(43 & 0xff));
	expectedBlackPacket.append(static_cast<char>(((43 >> 8) & 0xff) ^ (43 & 0xff) ^ 0x55));
	expectedBlackPacket.append(QByteArray(44 * 3, '\0'));

	// 1. switchOffLeds() forces black frame and flushes pending async bytes before close()
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.drainOnWaitForBytesWritten.store(true);
		dev.open();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(stats != nullptr);

		dev.setColors(frame1);
		QCOMPARE(stats->packetCount(), 1);
		QCOMPARE(stats->pendingBytes.load(), qint64(138));
		dev.setColors(frame2); // skipped while busy, arms m_lastWillTimer
		QCOMPARE(stats->packetCount(), 1);

		dev.switchOffLeds();
		QCOMPARE(stats->packetCount(), 2);
		QCOMPARE(stats->packetsSnapshot().at(1), expectedBlackPacket);
		QVERIFY(stats->waitForBytesWrittenCalls.load() >= 1);
		QCOMPARE(stats->pendingBytes.load(), qint64(0));

		dev.close();
		QCOMPARE(stats->closeCount.load(), 1);
		QCOMPARE(stats->pendingBytesAtClose.load(), qint64(0));
		QVERIFY(stats->destroyed.load());
	}

	// 2. Graceful close() directly writes last-will frame and flushes before closing
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.drainOnWaitForBytesWritten.store(true);
		dev.open();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(stats != nullptr);

		dev.setColors(frame1);
		QCOMPARE(stats->packetCount(), 1);
		QCOMPARE(stats->pendingBytes.load(), qint64(138));
		dev.setColors(frame2); // skipped while busy, arms m_lastWillTimer
		QCOMPARE(stats->packetCount(), 1);

		dev.close();
		QCOMPARE(stats->packetCount(), 2);
		QVERIFY(stats->waitForBytesWrittenCalls.load() >= 1);
		QCOMPARE(stats->closeCount.load(), 1);
		QCOMPARE(stats->pendingBytesAtClose.load(), qint64(0));
		QVERIFY(stats->destroyed.load());
	}

	// 3. Error close does not wait/flush and purges output immediately
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.drainOnWaitForBytesWritten.store(true);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr);
		QVERIFY(stats != nullptr);

		dev.setColors(frame1);
		QCOMPARE(stats->pendingBytes.load(), qint64(138));

		port->simulateError(QSerialPort::ResourceError);
		QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 1000);

		QCOMPARE(stats->waitForBytesWrittenCalls.load(), 0);
		QCOMPARE(dev.clearOutputCount.load(), 1);
		QCOMPARE(stats->closeCount.load(), 1);
		QCOMPARE(stats->pendingBytesAtClose.load(), qint64(138));
		QVERIFY(stats->destroyed.load());
	}
}

void LedDeviceSerialTest::testSwitchOffFlushTimeoutDoesNotPurgePort()
{
	const QList<QRgb> frame1(44, qRgb(10, 20, 30));
	TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
	dev.drainOnWaitForBytesWritten.store(false);
	dev.emitTimeoutErrorOnWaitFailure.store(true);
	QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);

	dev.open();
	FakeSerialPort *port = dev.currentPort();
	const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
	QVERIFY(port != nullptr);
	QVERIFY(stats != nullptr);

	dev.setColors(frame1);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));

	dev.switchOffLeds();
	QCOMPARE(stats->packetCount(), 2);
	QCOMPARE(stats->pendingBytes.load(), qint64(276));
	QVERIFY(stats->waitForBytesWrittenCalls.load() >= 1);

	QCoreApplication::processEvents();
	QCOMPARE(ioSpy.count(), 0);
	QCOMPARE(dev.currentPort(), port);
	QCOMPARE(dev.clearOutputCount.load(), 0);
	QCOMPARE(stats->closeCount.load(), 0);
	QCOMPARE(stats->pendingBytes.load(), qint64(276));

	dev.drainOnWaitForBytesWritten.store(true);
	dev.close();
	QCOMPARE(stats->closeCount.load(), 1);
	QCOMPARE(stats->pendingBytesAtClose.load(), qint64(0));
	QVERIFY(stats->destroyed.load());
}

void LedDeviceSerialTest::testEndToEndSleepSyncFlushesSerialBeforeClose()
{
	auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
	dev->drainOnWaitForBytesWritten.store(true);
	auto *mgr = new SerialTestLedDeviceManager(dev);
	QThread mgrThread;
	dev->moveToThread(&mgrThread);
	mgr->moveToThread(&mgrThread);
	mgrThread.start();

	struct ThreadCleanup {
		SerialTestLedDeviceManager *mgr;
		QThread &mgrThread;
		~ThreadCleanup() {
			if (mgrThread.isRunning()) {
				QMetaObject::invokeMethod(mgr, [m = mgr]() { delete m; }, Qt::BlockingQueuedConnection);
				mgrThread.quit();
				mgrThread.wait(2000);
			}
		}
	} cleanup{ mgr, mgrThread };

	QSignalSpy openSpy(mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(mgr, &LedDeviceManager::ioDeviceSuccess);

	QVERIFY(QMetaObject::invokeMethod(mgr, "init", Qt::BlockingQueuedConnection));
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 1 && ioSpy.count() >= 1, 2000);
	QCOMPARE(dev->portCount(), 1);

	const std::shared_ptr<FakePortStats> stats = dev->portStatsAt(0);
	QVERIFY(stats != nullptr);

	const QList<QRgb> frame(44, qRgb(10, 20, 30));
	QVERIFY(QMetaObject::invokeMethod(mgr, "setColors", Qt::QueuedConnection, Q_ARG(QList<QRgb>, frame)));
	QTRY_COMPARE_WITH_TIMEOUT(stats->packetCount(), 1, 1000);
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 2, 1000);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));

	QVERIFY(QMetaObject::invokeMethod(mgr, "prepareForSleepSync", Qt::BlockingQueuedConnection,
		Q_ARG(bool, true), Q_ARG(int, 1000)));

	// Immediately upon return (no waiting): off frame flushed once and port closed/destroyed
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QCOMPARE(stats->pendingBytesAtClose.load(), qint64(0));
	QVERIFY(stats->waitForBytesWrittenCalls.load() >= 1);
	QCOMPARE(stats->packetCount(), 2);

	QByteArray expectedBlackPacket;
	expectedBlackPacket.append('A');
	expectedBlackPacket.append('d');
	expectedBlackPacket.append('a');
	expectedBlackPacket.append(static_cast<char>((43 >> 8) & 0xff));
	expectedBlackPacket.append(static_cast<char>(43 & 0xff));
	expectedBlackPacket.append(static_cast<char>(((43 >> 8) & 0xff) ^ (43 & 0xff) ^ 0x55));
	expectedBlackPacket.append(QByteArray(44 * 3, '\0'));
	QCOMPARE(stats->packetsSnapshot().at(1), expectedBlackPacket);

	// Following queued onSessionChange(Sleeping) must be a no-op
	QVERIFY(QMetaObject::invokeMethod(mgr, "onSessionChange", Qt::BlockingQueuedConnection,
		Q_ARG(SystemSession::Status, SystemSession::Status::Sleeping)));
	QCOMPARE(stats->closeCount.load(), 1);
	QCOMPARE(stats->packetCount(), 2);
}
