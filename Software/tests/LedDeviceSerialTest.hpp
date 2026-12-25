#pragma once

#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QtSerialPort/QSerialPort>
#include <atomic>
#include <memory>

#include "../src/LedDeviceAdalight.hpp"
#include "../src/LedDeviceArdulight.hpp"
#include "../src/LedDeviceManager.hpp"

struct FakePortStats
{
	std::atomic<qint64> pendingBytes{ 0 };
	std::atomic<int> closeCount{ 0 };
	std::atomic<int> waitForBytesWrittenCalls{ 0 };
	std::atomic<qint64> pendingBytesAtClose{ -1 };
	std::atomic<bool> destroyed{ false };
	QMutex packetsMutex;
	QList<QByteArray> writtenPackets;

	int packetCount()
	{
		QMutexLocker locker(&packetsMutex);
		return writtenPackets.size();
	}

	QList<QByteArray> packetsSnapshot()
	{
		QMutexLocker locker(&packetsMutex);
		return writtenPackets;
	}
};

class FakeSerialPort : public QSerialPort
{
	Q_OBJECT
public:
	explicit FakeSerialPort(std::shared_ptr<FakePortStats> stats, QObject *parent = nullptr);
	~FakeSerialPort() override;

	bool open(OpenMode mode) override;
	void close() override;
	qint64 bytesToWrite() const override;

	void simulateDrain(qint64 bytes);
	void simulateError(QSerialPort::SerialPortError err);

	std::shared_ptr<FakePortStats> stats() const { return m_stats; }

	std::atomic<bool> allowOpen{ true };
	std::atomic<bool> failNextWrite{ false };
	std::atomic<bool> autoDrain{ false };

protected:
	qint64 readData(char *data, qint64 maxSize) override;
	qint64 writeData(const char *data, qint64 maxSize) override;

private:
	std::shared_ptr<FakePortStats> m_stats;
};

class TestableAdalightDevice : public LedDeviceAdalight
{
	Q_OBJECT
public:
	TestableAdalightDevice(const QString &portName, int baudRate, QObject *parent = nullptr);

	void setStallTimeoutMs(int timeoutMs) { setWriteStallTimeoutMs(timeoutMs); }
	int portCount();
	FakeSerialPort *currentPort();
	std::shared_ptr<FakePortStats> portStatsAt(int index);

	std::atomic<bool> nextAllowOpen{ true };
	std::atomic<bool> nextAllowConfigure{ true };
	std::atomic<bool> nextAutoDrain{ false };
	std::atomic<bool> drainOnWaitForBytesWritten{ false };
	std::atomic<bool> emitTimeoutErrorOnWaitFailure{ false };
	std::atomic<int> clearOutputCount{ 0 };

protected:
	QSerialPort *createSerialPort() override;
	bool openSerialPort(QSerialPort *port) override;
	bool configureSerialPort(QSerialPort *port) override;
	void clearSerialOutput(QSerialPort *port) override;
	bool waitForSerialBytesWritten(QSerialPort *port, int msecs) override;

private:
	QMutex m_portsMutex;
	QList<QPointer<FakeSerialPort>> m_createdPorts;
	QList<std::shared_ptr<FakePortStats>> m_portStats;
};

class TestableArdulightDevice : public LedDeviceArdulight
{
	Q_OBJECT
public:
	TestableArdulightDevice(const QString &portName, int baudRate, QObject *parent = nullptr);

	void setStallTimeoutMs(int timeoutMs) { setWriteStallTimeoutMs(timeoutMs); }
	FakeSerialPort *currentPort();
	std::shared_ptr<FakePortStats> portStatsAt(int index);

	std::atomic<bool> nextAllowOpen{ true };
	std::atomic<bool> nextAllowConfigure{ true };
	std::atomic<int> clearOutputCount{ 0 };

protected:
	QSerialPort *createSerialPort() override;
	bool openSerialPort(QSerialPort *port) override;
	bool configureSerialPort(QSerialPort *port) override;
	void clearSerialOutput(QSerialPort *port) override;

private:
	QMutex m_portsMutex;
	QList<QPointer<FakeSerialPort>> m_createdPorts;
	QList<std::shared_ptr<FakePortStats>> m_portStats;
};

class SerialTestLedDeviceManager : public LedDeviceManager
{
	Q_OBJECT
public:
	explicit SerialTestLedDeviceManager(AbstractLedDevice *device, QObject *parent = nullptr)
		: LedDeviceManager(parent), m_device(device) {}

protected:
	AbstractLedDevice *createLedDevice(SupportedDevices::DeviceType type) override
	{
		Q_UNUSED(type);
		return m_device;
	}

private:
	AbstractLedDevice *m_device{ nullptr };
};

class LedDeviceSerialTest : public QObject
{
	Q_OBJECT
public:
	LedDeviceSerialTest() = default;

private Q_SLOTS:
	void initTestCase();
	void cleanupTestCase();
	void testConfigureFailureClosesPort();
	void testSerialErrorClosesPortAndDeduplicates();
	void testWriteStallWatchdogWithContinuousFrames();
	void testWriteStallWatchdogWithoutFurtherFrames();
	void testBytesWrittenProgressPreventsSpuriousWatchdog();
	void testArdulightFramingAndStallWatchdog();
	void testEndToEndManagerRecoveryAfterSerialStall();
	void testSwitchOffAndCloseFlushPendingSerialBytesBeforeClose();
	void testSwitchOffFlushTimeoutDoesNotPurgePort();
	void testEndToEndSleepSyncFlushesSerialBeforeClose();

private:
	SupportedDevices::DeviceType m_prevConnectedDevice{ SupportedDevices::DefaultDeviceType };
	bool m_prevKeepLightsOnAfterSuspend{ false };
	bool m_prevBacklightEnabled{ true };
	QString m_prevAdalightColorSequence;
	QString m_prevArdulightColorSequence;
};
