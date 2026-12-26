#include "LedDeviceSerialTest.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QScopeGuard>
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
	if (failFirstOpenOnly.exchange(false)) {
		setSimulatedError(QSerialPort::PermissionError, QStringLiteral("simulated transient open fail"));
		return false;
	}
	if (!allowOpen.load())
		return false;
	return QIODevice::open(mode);
}

void FakeSerialPort::close()
{
	if (emitErrorOnClose.load())
		simulateError(QSerialPort::ResourceError);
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

void FakeSerialPort::setSimulatedError(QSerialPort::SerialPortError err, const QString &message)
{
	simulatedError.store(static_cast<int>(err));
	setErrorString(message);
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
		simulatedError.store(static_cast<int>(QSerialPort::WriteError));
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
	if (emitErrorOnWrite.load()) {
		const auto err = static_cast<QSerialPort::SerialPortError>(writeErrorToEmit.load());
		simulatedError.store(static_cast<int>(err));
		setErrorString(QStringLiteral("simulated async write error"));
		simulateError(err);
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
	return static_cast<int>(m_portStats.size());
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

QStringList TestableAdalightDevice::takeControlLineCalls()
{
	QMutexLocker locker(&m_portsMutex);
	QStringList out = m_controlLineCalls;
	m_controlLineCalls.clear();
	return out;
}

QSerialPort *TestableAdalightDevice::createSerialPort()
{
	auto stats = std::make_shared<FakePortStats>();
	auto *port = new FakeSerialPort(stats, this);
	port->allowOpen.store(nextAllowOpen.load());
	port->failFirstOpenOnly.store(nextFailFirstOpenOnly.exchange(false));
	port->autoDrain.store(nextAutoDrain.load());
	port->emitErrorOnWrite.store(nextEmitErrorOnWrite.load());
	port->writeErrorToEmit.store(nextWriteError.load());
	port->emitErrorOnClose.store(nextEmitErrorOnClose.load());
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

bool TestableAdalightDevice::setSerialBaudRate(QSerialPort *port, int baudRate)
{
	Q_UNUSED(baudRate);
	if (!nextAllowConfigure.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated baud error"));
		return false;
	}
	return true;
}

bool TestableAdalightDevice::setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits)
{
	Q_UNUSED(dataBits);
	if (!nextAllowDataBits.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated data bits error"));
		return false;
	}
	return true;
}

bool TestableAdalightDevice::setSerialDataTerminalReady(QSerialPort *port, bool set)
{
	{
		QMutexLocker locker(&m_portsMutex);
		m_controlLineCalls.append(QStringLiteral("DTR:%1").arg(set ? 1 : 0));
	}
	if (!nextAllowDtr.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated DTR error"));
		return false;
	}
	return true;
}

bool TestableAdalightDevice::setSerialRequestToSend(QSerialPort *port, bool set)
{
	{
		QMutexLocker locker(&m_portsMutex);
		m_controlLineCalls.append(QStringLiteral("RTS:%1").arg(set ? 1 : 0));
	}
	if (!nextAllowRts.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated RTS error"));
		return false;
	}
	return true;
}

QSerialPort::SerialPortError TestableAdalightDevice::serialPortError(const QSerialPort *port) const
{
	if (const auto *fake = qobject_cast<const FakeSerialPort *>(port))
		return static_cast<QSerialPort::SerialPortError>(fake->simulatedError.load());
	return LedDeviceAdalight::serialPortError(port);
}

void TestableAdalightDevice::clearSerialError(QSerialPort *port)
{
	clearErrorCount.fetch_add(1);
	if (auto *fake = qobject_cast<FakeSerialPort *>(port))
		fake->simulatedError.store(static_cast<int>(QSerialPort::NoError));
	LedDeviceAdalight::clearSerialError(port);
}

void TestableAdalightDevice::clearSerialOutput(QSerialPort *port)
{
	clearOutputCount.fetch_add(1);
	if (emitErrorOnClearOutput.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->simulateError(QSerialPort::ResourceError);
	}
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
		if (emitTimeoutErrorOnWaitFailure.load()) {
			fake->simulatedError.store(static_cast<int>(QSerialPort::TimeoutError));
			fake->simulateError(QSerialPort::TimeoutError);
		}
		return false;
	}
	const qint64 pending = fake->bytesToWrite();
	const qint64 chunk = drainChunkSize.load();
	fake->simulateDrain(chunk > 0 ? qMin(chunk, pending) : pending);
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

QStringList TestableArdulightDevice::takeControlLineCalls()
{
	QMutexLocker locker(&m_portsMutex);
	QStringList out = m_controlLineCalls;
	m_controlLineCalls.clear();
	return out;
}

QSerialPort *TestableArdulightDevice::createSerialPort()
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

bool TestableArdulightDevice::openSerialPort(QSerialPort *port)
{
	if (auto *fake = qobject_cast<FakeSerialPort *>(port))
		fake->allowOpen.store(nextAllowOpen.load());
	return LedDeviceArdulight::openSerialPort(port);
}

bool TestableArdulightDevice::setSerialBaudRate(QSerialPort *port, int baudRate)
{
	Q_UNUSED(baudRate);
	if (!nextAllowConfigure.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated baud error"));
		return false;
	}
	return true;
}

bool TestableArdulightDevice::setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits)
{
	Q_UNUSED(dataBits);
	if (!nextAllowDataBits.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated data bits error"));
		return false;
	}
	return true;
}

bool TestableArdulightDevice::setSerialDataTerminalReady(QSerialPort *port, bool set)
{
	{
		QMutexLocker locker(&m_portsMutex);
		m_controlLineCalls.append(QStringLiteral("DTR:%1").arg(set ? 1 : 0));
	}
	if (!nextAllowDtr.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated DTR error"));
		return false;
	}
	return true;
}

bool TestableArdulightDevice::setSerialRequestToSend(QSerialPort *port, bool set)
{
	{
		QMutexLocker locker(&m_portsMutex);
		m_controlLineCalls.append(QStringLiteral("RTS:%1").arg(set ? 1 : 0));
	}
	if (!nextAllowRts.load()) {
		if (auto *fake = qobject_cast<FakeSerialPort *>(port))
			fake->setSimulatedError(QSerialPort::UnsupportedOperationError, QStringLiteral("simulated RTS error"));
		return false;
	}
	return true;
}

QSerialPort::SerialPortError TestableArdulightDevice::serialPortError(const QSerialPort *port) const
{
	if (const auto *fake = qobject_cast<const FakeSerialPort *>(port))
		return static_cast<QSerialPort::SerialPortError>(fake->simulatedError.load());
	return LedDeviceArdulight::serialPortError(port);
}

void TestableArdulightDevice::clearSerialError(QSerialPort *port)
{
	clearErrorCount.fetch_add(1);
	if (auto *fake = qobject_cast<FakeSerialPort *>(port))
		fake->simulatedError.store(static_cast<int>(QSerialPort::NoError));
	LedDeviceArdulight::clearSerialError(port);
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
	QCOMPARE(ioSpy.count(), 0);
	QVERIFY(!port.isNull());
	port->simulateDrain(60);
	QCOMPARE(stats->pendingBytes.load(), qint64(78));
	QCOMPARE(ioSpy.count(), 1);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), true);

	// Past the original 600 ms deadline (total ~630 ms): partial drain kept watchdog reset.
	QTest::qWait(380);
	QCOMPARE(ioSpy.count(), 1);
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
	QCOMPARE(ioSpy.count(), 1);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), true);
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
	mgr.m_cmdTimeoutMs = 2500;

	QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
	QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

	mgr.init();
	QTRY_COMPARE_WITH_TIMEOUT(openSpy.count(), 1, 2000);
	QCOMPARE(openSpy.at(0).at(0).toBool(), true);
	QCOMPARE(dev->portCount(), 1);

	// Ensure replacement port 2 drains immediately once opened so scheduling jitter
	// between replay write and a queued drain call cannot trip the 500 ms watchdog.
	dev->nextAutoDrain.store(true);

	// Initial UpdateDeviceSettings replay has no saved frame yet, so it unblocks GrabManager once.
	QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
	QCOMPARE(ioSpy.at(0).at(0).toBool(), true);

	const std::shared_ptr<FakePortStats> stats1 = dev->portStatsAt(0);
	QVERIFY(stats1 != nullptr);
	QCOMPARE(stats1->pendingBytes.load(), qint64(0));

	const QList<QRgb> frame1(44, qRgb(10, 20, 30));
	const QList<QRgb> frame2(44, qRgb(90, 120, 150));

	QByteArray expectedFrame2Packet;
	{
		TestableAdalightDevice refDev(QStringLiteral("COM_REF"), 115200);
		refDev.nextAutoDrain.store(true);
		refDev.open();
		refDev.updateDeviceSettings();
		refDev.setColors(frame2);
		const std::shared_ptr<FakePortStats> refStats = refDev.portStatsAt(0);
		QVERIFY(refStats != nullptr && refStats->packetCount() >= 1);
		expectedFrame2Packet = refStats->packetsSnapshot().last();
	}

	// Subsequent frames stay buffered on stalled port 1 and must NOT emit premature ioDeviceSuccess(true).
	mgr.setColors(frame1);
	QTRY_COMPARE_WITH_TIMEOUT(stats1->packetCount(), 1, 2000);
	mgr.setColors(frame2);
	QCoreApplication::processEvents();
	QCOMPARE(stats1->pendingBytes.load(), qint64(138));
	QCOMPARE(stats1->packetCount(), 1);
	QCOMPARE(ioSpy.count(), 1);

	// Stall watchdog fires -> manager handles failure and recreates onto fresh port 2.
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 2 && ioSpy.at(1).at(0).toBool() == false, 2500);
	QTRY_VERIFY_WITH_TIMEOUT(openSpy.count() == 2 && dev->portCount() == 2, 3000);
	QCOMPARE(openSpy.at(1).at(0).toBool(), true);
	QCOMPARE(stats1->closeCount.load(), 1);
	QVERIFY(stats1->destroyed.load());

	const std::shared_ptr<FakePortStats> stats2 = dev->portStatsAt(1);
	QVERIFY(stats2 != nullptr);
	QVERIFY(stats2 != stats1);

	// Manager replays UpdateDeviceSettings and SetColors(frame2) onto the new port and drains.
	QTRY_VERIFY_WITH_TIMEOUT(stats2->packetCount() >= 1, 2000);
	QCOMPARE(stats2->pendingBytes.load(), qint64(0));
	QCOMPARE(stats2->packetsSnapshot().last(), expectedFrame2Packet);
	QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 3 && ioSpy.at(2).at(0).toBool() == true, 2000);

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
	mgr->m_cmdTimeoutMs = 2500;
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
	QTRY_COMPARE_WITH_TIMEOUT(stats->packetCount(), 1, 2000);
	QTRY_VERIFY_WITH_TIMEOUT([mgr]() {
		bool done = false;
		QMetaObject::invokeMethod(mgr, [mgr, &done]() { done = mgr->m_isLastCommandCompleted; }, Qt::BlockingQueuedConnection);
		return done;
	}(), 2000);
	QCOMPARE(stats->pendingBytes.load(), qint64(138));
	// SetColors is buffered asynchronously (not drained), so no second ioDeviceSuccess(true) yet.
	QCOMPARE(ioSpy.count(), 1);

	QVERIFY(QMetaObject::invokeMethod(mgr, "prepareForSleepSync", Qt::BlockingQueuedConnection,
		Q_ARG(bool, true), Q_ARG(int, 2500)));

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

void LedDeviceSerialTest::testConfigureDtrAndRtsBehavior()
{
	const auto runSuite = [](auto &dev) {
		QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);

		// 1. Success path asserts DTR=true FIRST, then RTS=true SECOND without clearing errors.
		dev.nextAllowOpen.store(true);
		dev.nextAllowConfigure.store(true);
		dev.nextAllowDataBits.store(true);
		dev.nextAllowDtr.store(true);
		dev.nextAllowRts.store(true);
		dev.clearErrorCount.store(0);
		dev.open();
		QCOMPARE(openSpy.count(), 1);
		QCOMPARE(openSpy.at(0).at(0).toBool(), true);
		QCOMPARE(dev.takeControlLineCalls(), QStringList({ QStringLiteral("DTR:1"), QStringLiteral("RTS:1") }));
		QCOMPARE(dev.clearErrorCount.load(), 0);
		dev.close();

		// 2. DTR fails, RTS succeeds -> non-fatal, clears error once, still asserts RTS.
		dev.nextAllowDtr.store(false);
		dev.nextAllowRts.store(true);
		dev.clearErrorCount.store(0);
		dev.open();
		QCOMPARE(openSpy.count(), 2);
		QCOMPARE(openSpy.at(1).at(0).toBool(), true);
		QCOMPARE(dev.takeControlLineCalls(), QStringList({ QStringLiteral("DTR:1"), QStringLiteral("RTS:1") }));
		QCOMPARE(dev.clearErrorCount.load(), 1);
		dev.close();

		// 3. DTR succeeds, RTS fails -> non-fatal, clears error once.
		dev.nextAllowDtr.store(true);
		dev.nextAllowRts.store(false);
		dev.clearErrorCount.store(0);
		dev.open();
		QCOMPARE(openSpy.count(), 3);
		QCOMPARE(openSpy.at(2).at(0).toBool(), true);
		QCOMPARE(dev.takeControlLineCalls(), QStringList({ QStringLiteral("DTR:1"), QStringLiteral("RTS:1") }));
		QCOMPARE(dev.clearErrorCount.load(), 1);
		dev.close();

		// 4. Both fail -> non-fatal, clears error twice.
		dev.nextAllowDtr.store(false);
		dev.nextAllowRts.store(false);
		dev.clearErrorCount.store(0);
		dev.open();
		QCOMPARE(openSpy.count(), 4);
		QCOMPARE(openSpy.at(3).at(0).toBool(), true);
		QCOMPARE(dev.takeControlLineCalls(), QStringList({ QStringLiteral("DTR:1"), QStringLiteral("RTS:1") }));
		QCOMPARE(dev.clearErrorCount.load(), 2);
		dev.close();

		// 5. Baud rate or data bits failure aborts before DTR/RTS and destroys port.
		dev.nextAllowDtr.store(true);
		dev.nextAllowRts.store(true);
		dev.nextAllowConfigure.store(false);
		dev.open();
		QCOMPARE(openSpy.count(), 5);
		QCOMPARE(openSpy.at(4).at(0).toBool(), false);
		QVERIFY(dev.takeControlLineCalls().isEmpty());
		QVERIFY(dev.currentPort() == nullptr);

		dev.nextAllowConfigure.store(true);
		dev.nextAllowDataBits.store(false);
		dev.open();
		QCOMPARE(openSpy.count(), 6);
		QCOMPARE(openSpy.at(5).at(0).toBool(), false);
		QVERIFY(dev.takeControlLineCalls().isEmpty());
		QVERIFY(dev.currentPort() == nullptr);

		// 6. openSerialPort() failure retries once and cleans up port cleanly.
		dev.nextAllowDataBits.store(true);
		dev.nextAllowOpen.store(false);
		dev.open();
		QCOMPARE(openSpy.count(), 7);
		QCOMPARE(openSpy.at(6).at(0).toBool(), false);
		QVERIFY(dev.takeControlLineCalls().isEmpty());
		QVERIFY(dev.currentPort() == nullptr);
	};

	{
		TestableAdalightDevice ada(QStringLiteral("COM50"), 115200);
		runSuite(ada);
	}
	{
		TestableArdulightDevice ardu(QStringLiteral("COM51"), 115200);
		runSuite(ardu);
	}
}

void LedDeviceSerialTest::testSustainedPostOpenSerialFailurePreservesBackoffAndPreventsFlapping()
{
	// Subtest A: immediate async UnknownError in writeData() returning maxSize.
	{
		auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
		dev->nextAutoDrain.store(true);
		SerialTestLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 2500;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		mgr.init();
		QTRY_COMPARE_WITH_TIMEOUT(openSpy.count(), 1, 2000);
		const QList<QRgb> frame(44, qRgb(20, 40, 60));
		mgr.setColors(frame);
		QTRY_VERIFY_WITH_TIMEOUT(
			mgr.m_asyncIoConfirmed
			&& mgr.m_isLastCommandCompleted
			&& dev->portStatsAt(0) != nullptr
			&& dev->portStatsAt(0)->packetCount() >= 1,
			2000);
		QCoreApplication::processEvents();
		QCOMPARE(mgr.m_failedCreationAttempts, 0);

		QList<bool> ioEvents;
		connect(&mgr, &LedDeviceManager::ioDeviceSuccess, &mgr, [&](bool ok) {
			ioEvents.append(ok);
			if (!ok && ioEvents.size() == 3) {
				// Flip flags before handleDeviceFailure() calls triggerRecreateLedDevice()
				// so the worker thread cannot snapshot stale flags on the 4th open.
				dev->nextEmitErrorOnWrite.store(false);
				dev->nextAutoDrain.store(true);
			}
		}, Qt::DirectConnection);

		QList<QPair<int, int>> observedBackoffs;
		connect(mgr.m_recreateTimer, &QTimer::timeout, &mgr, [&]() {
			observedBackoffs.append(qMakePair(mgr.m_failedCreationAttempts, mgr.m_recreateTimer->interval()));
		}, Qt::DirectConnection);

		// Arm sustained async write failures for reopened ports and fail port 1.
		dev->nextAutoDrain.store(false);
		dev->nextEmitErrorOnWrite.store(true);
		dev->nextWriteError.store(static_cast<int>(QSerialPort::UnknownError));
		QMetaObject::invokeMethod(dev, [dev]() {
			if (FakeSerialPort *p = dev->currentPort())
				p->simulateError(QSerialPort::UnknownError);
		}, Qt::QueuedConnection);

		// Ports 2 and 3 must fail post-open with NO ioDeviceSuccess(true) and escalating backoff.
		QTRY_VERIFY_WITH_TIMEOUT(
			observedBackoffs.size() >= 3
			&& mgr.m_asyncIoConfirmed
			&& mgr.m_failedCreationAttempts == 0,
			8000);
		const QList<QPair<int, int>> expectedBackoffs = { { 1, 200 }, { 2, 500 }, { 3, 1000 } };
		QCOMPARE(observedBackoffs, expectedBackoffs);
		QVERIFY(ioEvents.size() >= 4);
		for (int i = 0; i < 3; ++i)
			QCOMPARE(ioEvents.at(i), false);
		QVERIFY(ioEvents.indexOf(true) >= 3);
	}

	// Subtest B: sustained TX stall on reopen with Backlight::StatusOff and StatusOn.
	for (const bool testStatusOff : { true, false }) {
		auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
		dev->setStallTimeoutMs(150);
		dev->nextAutoDrain.store(true);
		SerialTestLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 2500;

		QSignalSpy openSpy(&mgr, &LedDeviceManager::openDeviceSuccess);
		mgr.init();
		QTRY_COMPARE_WITH_TIMEOUT(openSpy.count(), 1, 2000);
		const QList<QRgb> frame(44, qRgb(30, 50, 70));
		mgr.setColors(frame);
		QTRY_VERIFY_WITH_TIMEOUT(
			mgr.m_asyncIoConfirmed
			&& mgr.m_isLastCommandCompleted
			&& dev->portStatsAt(0) != nullptr
			&& dev->portStatsAt(0)->packetCount() >= 1,
			3000);
		if (testStatusOff) {
			mgr.switchOffLeds();
			QTRY_VERIFY_WITH_TIMEOUT(
				mgr.m_isLastCommandCompleted
				&& mgr.m_backlightStatus == Backlight::StatusOff
				&& dev->portStatsAt(0)->packetCount() >= 2,
				3000);
		}
		QCoreApplication::processEvents();

		QList<bool> ioEvents;
		connect(&mgr, &LedDeviceManager::ioDeviceSuccess, &mgr, [&](bool ok) {
			ioEvents.append(ok);
			if (!ok && ioEvents.size() == 2) {
				// Flip before triggerRecreateLedDevice() arms the next recreate timer.
				dev->nextAutoDrain.store(true);
			}
		}, Qt::DirectConnection);

		QList<QPair<int, int>> observedBackoffs;
		connect(mgr.m_recreateTimer, &QTimer::timeout, &mgr, [&]() {
			observedBackoffs.append(qMakePair(mgr.m_failedCreationAttempts, mgr.m_recreateTimer->interval()));
		}, Qt::DirectConnection);

		dev->nextAutoDrain.store(false);
		QMetaObject::invokeMethod(dev, [dev]() {
			if (FakeSerialPort *p = dev->currentPort())
				p->simulateError(QSerialPort::ResourceError);
		}, Qt::QueuedConnection);

		QTRY_VERIFY_WITH_TIMEOUT(
			observedBackoffs.size() >= 2
			&& mgr.m_asyncIoConfirmed
			&& mgr.m_failedCreationAttempts == 0,
			8000);
		const QList<QPair<int, int>> expectedBackoffs = { { 1, 200 }, { 2, 500 } };
		QCOMPARE(observedBackoffs, expectedBackoffs);
		QVERIFY(ioEvents.size() >= 3);
		QCOMPARE(ioEvents.at(0), false);
		QCOMPARE(ioEvents.at(1), false);
		QVERIFY(ioEvents.indexOf(true) >= 2);
	}
}

void LedDeviceSerialTest::testSwitchOffFlushTimeoutArmsStallWatchdogAndClearsTimeoutError()
{
	const QList<QRgb> frame1(44, qRgb(10, 20, 30));

	// 1. Idle-then-wedged port: switchOffLeds() clears sticky TimeoutError, stays open, and arms stall timer.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.setStallTimeoutMs(150);
		dev.drainOnWaitForBytesWritten.store(false);
		dev.emitTimeoutErrorOnWaitFailure.store(true);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);

		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr && stats != nullptr);

		dev.setColors(frame1);
		port->simulateDrain(138);
		QCOMPARE(stats->pendingBytes.load(), qint64(0));
		QCOMPARE(ioSpy.count(), 1);
		ioSpy.clear();

		dev.switchOffLeds();
		QCOMPARE(stats->packetCount(), 2);
		QCOMPARE(stats->pendingBytes.load(), qint64(138));
		QCOMPARE(dev.clearErrorCount.load(), 1);
		QCOMPARE(static_cast<QSerialPort::SerialPortError>(port->simulatedError.load()), QSerialPort::NoError);
		QCOMPARE(dev.currentPort(), port);
		QCOMPARE(dev.clearOutputCount.load(), 0);
		QCOMPARE(stats->closeCount.load(), 0);
		QCoreApplication::processEvents();
		QCOMPARE(ioSpy.count(), 0);

		// Armed m_writeStallTimer fires and recovers the wedged port.
		QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 2000);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
		QCOMPARE(dev.clearOutputCount.load(), 1);
		QCOMPARE(stats->closeCount.load(), 1);
		QVERIFY(stats->destroyed.load());
		QVERIFY(dev.currentPort() == nullptr);
	}

	// 2. Multi-chunk flush: 138-byte black packet drains in 3 chunks (50+50+38), stops stall timer, confirms TX once.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.setStallTimeoutMs(150);
		dev.open();
		dev.setColors(frame1);
		dev.close(); // save 44-LED count/header; next open has unconfirmed TX

		dev.drainOnWaitForBytesWritten.store(true);
		dev.drainChunkSize.store(50);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(1);
		QVERIFY(stats != nullptr);

		dev.switchOffLeds();
		QCOMPARE(stats->waitForBytesWrittenCalls.load(), 3);
		QCOMPARE(stats->pendingBytes.load(), qint64(0));
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), true);

		QTest::qWait(250);
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(stats->closeCount.load(), 0);
	}
}

void LedDeviceSerialTest::testSyncWriteFailureClosesPortAndTeardownErrorsDoNotLoop()
{
	const QList<QRgb> frame(44, qRgb(10, 20, 30));

	// Synchronous write failure closes and destroys port immediately.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		QSignalSpy ackSpy(&dev, &AbstractLedDevice::commandCompleted);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr && stats != nullptr);

		port->failNextWrite.store(true);
		dev.setColors(frame);
		QCOMPARE(ackSpy.count(), 1);
		QCOMPARE(ackSpy.at(0).at(0).toBool(), false);
		QCOMPARE(stats->closeCount.load(), 1);
		QVERIFY(stats->destroyed.load());
		QVERIFY(dev.currentPort() == nullptr);
		QCoreApplication::processEvents();
		QCOMPARE(ioSpy.count(), 0);
	}

	// Errors emitted synchronously from clearSerialOutput() and close() during failure teardown do not loop.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.emitErrorOnClearOutput.store(true);
		dev.nextEmitErrorOnClose.store(true);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr && stats != nullptr);

		port->simulateError(QSerialPort::ResourceError);
		QTRY_COMPARE_WITH_TIMEOUT(ioSpy.count(), 1, 1000);
		QCoreApplication::processEvents();
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
		QCOMPARE(stats->closeCount.load(), 1);
		QVERIFY(stats->destroyed.load());
	}
}

void LedDeviceSerialTest::testDestructorSkipsVirtualClearSerialOutput()
{
	class NoCloseDtorSerialDevice : public AbstractLedDeviceSerial
	{
	public:
		NoCloseDtorSerialDevice(std::shared_ptr<FakePortStats> stats, std::atomic<int> &clearCalls)
			: AbstractLedDeviceSerial(QStringLiteral("COM50"), 115200)
			, m_stats(std::move(stats))
			, m_clearCalls(clearCalls)
		{
		}

		QString name() const override { return QStringLiteral("noclosetest"); }
		int maxLedsCount() override { return 10; }
		void requestFirmwareVersion() override { ack(true); }

	protected:
		QSerialPort *createSerialPort() override { return new FakeSerialPort(m_stats, this); }
		bool setSerialBaudRate(QSerialPort *, int) override { return true; }
		bool setSerialDataBits(QSerialPort *, QSerialPort::DataBits) override { return true; }
		bool setSerialDataTerminalReady(QSerialPort *, bool) override { return true; }
		bool setSerialRequestToSend(QSerialPort *, bool) override { return true; }
		void clearSerialOutput(QSerialPort *) override { m_clearCalls.fetch_add(1); }

	private:
		std::shared_ptr<FakePortStats> m_stats;
		std::atomic<int> &m_clearCalls;
	};

	auto stats = std::make_shared<FakePortStats>();
	std::atomic<int> clearCalls{ 0 };
	{
		NoCloseDtorSerialDevice dev(stats, clearCalls);
		dev.open();
		QCOMPARE(stats->closeCount.load(), 0);
	}
	QCOMPARE(stats->closeCount.load(), 1);
	QVERIFY(stats->destroyed.load());
	QCOMPARE(clearCalls.load(), 0);
}

void LedDeviceSerialTest::testOverMaxLedsClampedAndZeroLedsHeaderSafe()
{
	// Adalight > 511 LEDs clamps both setColors() and switchOffLeds() to 511 while
	// keeping WB adjustments and per-LED enable masks active, and latches clamp logging.
	{
		static std::atomic<int> s_clampLogCount{ 0 };
		static QtMessageHandler s_prevHandler = nullptr;
		s_clampLogCount.store(0);
		s_prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
			if (type == QtCriticalMsg && msg.contains(QStringLiteral("colors.count() > maxLedsCount()"))) {
				s_clampLogCount.fetch_add(1);
				return;
			}
			if (s_prevHandler)
				s_prevHandler(type, ctx, msg);
		});
		const auto restoreHandler = qScopeGuard([]() {
			qInstallMessageHandler(s_prevHandler);
			s_prevHandler = nullptr;
		});

		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.nextAutoDrain.store(true);
		dev.open();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(stats != nullptr);

		dev.setDitheringEnabled(false, false);
		dev.setLuminosityThreshold(0, false);
		dev.setMinimumLuminosityThresholdEnabled(false, false);
		dev.setGamma(1.0, false);
		dev.setBrightness(100, false);

		QList<bool> enabled520(520, true);
		enabled520[0] = false;
		dev.updateLedEnabled(enabled520, false);

		WBAdjustment unity;
		unity.red = 1.0;
		unity.green = 1.0;
		unity.blue = 1.0;
		QList<WBAdjustment> wb520(520, unity);
		wb520[1].green = 0.0;
		wb520[1].blue = 0.0;
		dev.updateWBAdjustments(wb520, false);

		const QList<QRgb> tooMany(520, qRgb(200, 200, 200));
		dev.setColors(tooMany);
		QCOMPARE(stats->packetCount(), 1);
		const QByteArray pkt = stats->packetsSnapshot().at(0);
		QCOMPARE(pkt.size(), 6 + 511 * 3);
		QCOMPARE(static_cast<unsigned char>(pkt.at(3)), static_cast<unsigned char>((510 >> 8) & 0xff));
		QCOMPARE(static_cast<unsigned char>(pkt.at(4)), static_cast<unsigned char>(510 & 0xff));
		// LED 0 remains disabled (0, 0, 0).
		QCOMPARE(static_cast<unsigned char>(pkt.at(6)), static_cast<unsigned char>(0));
		QCOMPARE(static_cast<unsigned char>(pkt.at(7)), static_cast<unsigned char>(0));
		QCOMPARE(static_cast<unsigned char>(pkt.at(8)), static_cast<unsigned char>(0));
		// LED 1 preserves WB (R > 0, G == 0, B == 0).
		QVERIFY(static_cast<unsigned char>(pkt.at(9)) > 0);
		QCOMPARE(static_cast<unsigned char>(pkt.at(10)), static_cast<unsigned char>(0));
		QCOMPARE(static_cast<unsigned char>(pkt.at(11)), static_cast<unsigned char>(0));

		// Consecutive over-max writes and internal self-replays stay deduplicated to 1 log.
		dev.setColors(tooMany);
		dev.updateDeviceSettings();
		dev.setColors(tooMany);
		QCOMPARE(s_clampLogCount.load(), 1);

		// A valid frame resets the latch so a subsequent over-max write logs again.
		dev.setColors(QList<QRgb>(10, qRgb(1, 2, 3)));
		dev.setColors(tooMany);
		QCOMPARE(s_clampLogCount.load(), 2);

		// With dithering enabled, m_ledEnabled stays aligned at 511 so LED 0 remains (0, 0, 0).
		// (Re-apply after updateDeviceSettings() above reset masks from Settings.)
		dev.updateLedEnabled(enabled520, false);
		dev.setDitheringEnabled(true, false);
		dev.setColors(tooMany);
		const QByteArray ditheredPkt = stats->packetsSnapshot().last();
		QCOMPARE(ditheredPkt.size(), 6 + 511 * 3);
		QCOMPARE(static_cast<unsigned char>(ditheredPkt.at(6)), static_cast<unsigned char>(0));
		QCOMPARE(static_cast<unsigned char>(ditheredPkt.at(7)), static_cast<unsigned char>(0));
		QCOMPARE(static_cast<unsigned char>(ditheredPkt.at(8)), static_cast<unsigned char>(0));

		const int countBeforeOff = stats->packetCount();
		dev.switchOffLeds();
		QCOMPARE(stats->packetCount(), countBeforeOff + 1);
		QCOMPARE(stats->packetsSnapshot().last().size(), 6 + 511 * 3);

		// Zero and negative sizes leave Adalight header empty and emit no malformed header.
		dev.runResizeColorsBuffer(0);
		QVERIFY(dev.bufferHeader().isEmpty());
		dev.runResizeColorsBuffer(-5);
		QVERIFY(dev.bufferHeader().isEmpty());
		const int countBeforeZero = stats->packetCount();
		dev.setColors({});
		QCOMPARE(stats->packetCount(), countBeforeZero);
		dev.switchOffLeds();
		QCOMPARE(stats->packetCount(), countBeforeZero);
		QVERIFY(dev.bufferHeader().isEmpty());
		dev.close();
	}

	// Ardulight > 255 LEDs clamps both setColors() and switchOffLeds() to 255.
	{
		TestableArdulightDevice dev(QStringLiteral("COM51"), 115200);
		dev.open();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(stats != nullptr);

		const QList<QRgb> tooMany(260, qRgb(10, 20, 30));
		dev.setColors(tooMany);
		QCOMPARE(stats->packetCount(), 1);
		QCOMPARE(stats->packetsSnapshot().at(0).size(), 1 + 255 * 3);

		dev.switchOffLeds();
		QCOMPARE(stats->packetCount(), 2);
		QCOMPARE(stats->packetsSnapshot().at(1).size(), 1 + 255 * 3);
		dev.close();
	}
}

void LedDeviceSerialTest::testAsyncTxConfirmationEdgeCases()
{
	const QList<QRgb> frame(44, qRgb(10, 20, 30));

	// 1. Fatal write error with bytesToWrite() == 0 must not emit ioDeviceSuccess(true) ahead of false.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.nextAutoDrain.store(true);
		dev.nextEmitErrorOnWrite.store(true);
		dev.nextWriteError.store(static_cast<int>(QSerialPort::UnknownError));
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();

		dev.setColors(frame);
		QCoreApplication::processEvents();
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), false);
		QVERIFY(dev.currentPort() == nullptr);
	}

	// 2. openSerialPort() retry clears first-attempt error so subsequent TX confirms cleanly.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		dev.nextFailFirstOpenOnly.store(true);
		dev.nextAutoDrain.store(true);
		QSignalSpy openSpy(&dev, &AbstractLedDevice::openDeviceSuccess);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);

		dev.open();
		QCOMPARE(openSpy.count(), 1);
		QCOMPARE(openSpy.at(0).at(0).toBool(), true);
		QCOMPARE(dev.clearErrorCount.load(), 1);
		FakeSerialPort *port = dev.currentPort();
		QVERIFY(port != nullptr);
		QCOMPARE(static_cast<QSerialPort::SerialPortError>(port->simulatedError.load()), QSerialPort::NoError);

		dev.setColors(frame);
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), true);
		dev.close();
	}

	// 3. Standalone close() forced last-will write does not emit ioDeviceSuccess(true).
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr && stats != nullptr);

		dev.setColors(frame);
		dev.setColors(QList<QRgb>(44, qRgb(40, 50, 60))); // skipped while pending, arms m_lastWillTimer
		QCOMPARE(stats->packetCount(), 1);

		port->autoDrain.store(true);
		stats->pendingBytes.store(0);
		dev.close();
		QCOMPARE(stats->packetCount(), 2);
		QCOMPARE(stats->closeCount.load(), 1);
		QCOMPARE(ioSpy.count(), 0);
	}

	// 4. Ardulight 1-byte 0xFF header with empty m_colorsSaved does not confirm TX.
	{
		TestableArdulightDevice dev(QStringLiteral("COM51"), 115200);
		dev.nextAutoDrain.store(true);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();

		dev.updateDeviceSettings();
		QCOMPARE(ioSpy.count(), 0);

		dev.setColors(frame);
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), true);
		dev.close();
	}

	// 5. 0-LED saved colors on Adalight must not suppress outbound ioDeviceSuccess(true).
	{
		auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
		dev->nextAutoDrain.store(true);
		SerialTestLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 2500;
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

		mgr.setColors({});
		mgr.init();
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() >= 1 && ioSpy.last().at(0).toBool(), 2000);
	}

	// 6. Startup error -> StatusOff (!m_isColorsSaved) -> reconnect on Adalight emits true
	//    without resetting retry backoff until a non-empty frame drains.
	{
		auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
		dev->nextAllowOpen.store(false);
		dev->nextAutoDrain.store(true);
		SerialTestLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 2500;
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

		mgr.init();
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() == 1 && !ioSpy.at(0).at(0).toBool(), 2000);
		QCOMPARE(mgr.m_failedCreationAttempts, 1);

		mgr.switchOffLeds();
		dev->nextAllowOpen.store(true);

		QTRY_VERIFY_WITH_TIMEOUT(
			mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted
			&& ioSpy.count() >= 2
			&& ioSpy.last().at(0).toBool(),
			5000);
		QVERIFY(mgr.m_failedCreationAttempts >= 1);
	}

	// 7. Pre-first-TX setColors(nonEmpty) -> switchOffLeds() -> reopen on Adalight
	//    unblocks ioDeviceSuccess(true) without resetting backoff.
	{
		auto *dev = new TestableAdalightDevice(QStringLiteral("COM50"), 115200);
		dev->nextAllowOpen.store(false);
		dev->nextAutoDrain.store(true);
		SerialTestLedDeviceManager mgr(dev);
		mgr.m_cmdTimeoutMs = 2500;
		QSignalSpy ioSpy(&mgr, &LedDeviceManager::ioDeviceSuccess);

		mgr.init();
		QTRY_VERIFY_WITH_TIMEOUT(ioSpy.count() == 1 && !ioSpy.at(0).at(0).toBool(), 2000);
		QCOMPARE(mgr.m_failedCreationAttempts, 1);

		mgr.setColors(frame); // saved on manager while Closed; never dispatched to dev
		mgr.switchOffLeds();
		QCOMPARE(mgr.m_deviceHasNonEmptyColors.value(dev, false), false);
		dev->nextAllowOpen.store(true);

		QTRY_VERIFY_WITH_TIMEOUT(
			mgr.m_linkState == LedDeviceManager::LinkState::Ready
			&& mgr.m_isLastCommandCompleted
			&& ioSpy.count() >= 2
			&& ioSpy.last().at(0).toBool(),
			5000);
		QVERIFY(mgr.m_failedCreationAttempts >= 1);
	}

	// 8. Re-entrant closeSerialPort(true) -> writeLastWill(true) sync failure ->
	//    closeSerialPort(false) rolls back m_isClosing cleanly via QScopedValueRollback.
	{
		TestableAdalightDevice dev(QStringLiteral("COM50"), 115200);
		QSignalSpy ioSpy(&dev, &AbstractLedDevice::ioDeviceSuccess);
		dev.open();
		FakeSerialPort *port = dev.currentPort();
		const std::shared_ptr<FakePortStats> stats = dev.portStatsAt(0);
		QVERIFY(port != nullptr && stats != nullptr);

		dev.setColors(frame);
		dev.setColors(QList<QRgb>(44, qRgb(40, 50, 60))); // skipped while pending, arms m_lastWillTimer
		port->failNextWrite.store(true);
		dev.close();
		QCOMPARE(stats->closeCount.load(), 1);
		QVERIFY(stats->destroyed.load());
		QCOMPARE(ioSpy.count(), 0);

		dev.nextAutoDrain.store(true);
		dev.open();
		dev.setColors(frame);
		QCOMPARE(ioSpy.count(), 1);
		QCOMPARE(ioSpy.at(0).at(0).toBool(), true);
		dev.close();
	}
}
