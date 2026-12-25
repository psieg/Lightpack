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
		return static_cast<int>(writtenPackets.size());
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
	void setSimulatedError(QSerialPort::SerialPortError err, const QString &message);

	std::shared_ptr<FakePortStats> stats() const { return m_stats; }

	std::atomic<bool> allowOpen{ true };
	std::atomic<bool> failFirstOpenOnly{ false };
	std::atomic<bool> failNextWrite{ false };
	std::atomic<bool> autoDrain{ false };
	std::atomic<bool> emitErrorOnWrite{ false };
	std::atomic<int> writeErrorToEmit{ static_cast<int>(QSerialPort::UnknownError) };
	std::atomic<bool> emitErrorOnClose{ false };
	std::atomic<int> simulatedError{ static_cast<int>(QSerialPort::NoError) };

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
	void runResizeColorsBuffer(int buffSize) { resizeColorsBuffer(buffSize); }
	QByteArray bufferHeader() const { return m_writeBufferHeader; }
	int portCount();
	FakeSerialPort *currentPort();
	std::shared_ptr<FakePortStats> portStatsAt(int index);
	QStringList takeControlLineCalls();

	std::atomic<bool> nextAllowOpen{ true };
	std::atomic<bool> nextFailFirstOpenOnly{ false };
	std::atomic<bool> nextAllowConfigure{ true };
	std::atomic<bool> nextAllowDataBits{ true };
	std::atomic<bool> nextAllowDtr{ true };
	std::atomic<bool> nextAllowRts{ true };
	std::atomic<bool> nextAutoDrain{ false };
	std::atomic<bool> nextEmitErrorOnWrite{ false };
	std::atomic<int> nextWriteError{ static_cast<int>(QSerialPort::UnknownError) };
	std::atomic<bool> nextEmitErrorOnClose{ false };
	std::atomic<bool> drainOnWaitForBytesWritten{ false };
	std::atomic<bool> emitTimeoutErrorOnWaitFailure{ false };
	std::atomic<bool> emitErrorOnClearOutput{ false };
	std::atomic<qint64> drainChunkSize{ 0 };
	std::atomic<int> clearOutputCount{ 0 };
	std::atomic<int> clearErrorCount{ 0 };

protected:
	QSerialPort *createSerialPort() override;
	bool openSerialPort(QSerialPort *port) override;
	bool setSerialBaudRate(QSerialPort *port, int baudRate) override;
	bool setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits) override;
	bool setSerialDataTerminalReady(QSerialPort *port, bool set) override;
	bool setSerialRequestToSend(QSerialPort *port, bool set) override;
	QSerialPort::SerialPortError serialPortError(const QSerialPort *port) const override;
	void clearSerialError(QSerialPort *port) override;
	void clearSerialOutput(QSerialPort *port) override;
	bool waitForSerialBytesWritten(QSerialPort *port, int msecs) override;

private:
	QMutex m_portsMutex;
	QList<QPointer<FakeSerialPort>> m_createdPorts;
	QList<std::shared_ptr<FakePortStats>> m_portStats;
	QStringList m_controlLineCalls;
};

class TestableArdulightDevice : public LedDeviceArdulight
{
	Q_OBJECT
public:
	TestableArdulightDevice(const QString &portName, int baudRate, QObject *parent = nullptr);

	void setStallTimeoutMs(int timeoutMs) { setWriteStallTimeoutMs(timeoutMs); }
	FakeSerialPort *currentPort();
	std::shared_ptr<FakePortStats> portStatsAt(int index);
	QStringList takeControlLineCalls();

	std::atomic<bool> nextAllowOpen{ true };
	std::atomic<bool> nextAllowConfigure{ true };
	std::atomic<bool> nextAllowDataBits{ true };
	std::atomic<bool> nextAllowDtr{ true };
	std::atomic<bool> nextAllowRts{ true };
	std::atomic<bool> nextAutoDrain{ false };
	std::atomic<int> clearOutputCount{ 0 };
	std::atomic<int> clearErrorCount{ 0 };

protected:
	QSerialPort *createSerialPort() override;
	bool openSerialPort(QSerialPort *port) override;
	bool setSerialBaudRate(QSerialPort *port, int baudRate) override;
	bool setSerialDataBits(QSerialPort *port, QSerialPort::DataBits dataBits) override;
	bool setSerialDataTerminalReady(QSerialPort *port, bool set) override;
	bool setSerialRequestToSend(QSerialPort *port, bool set) override;
	QSerialPort::SerialPortError serialPortError(const QSerialPort *port) const override;
	void clearSerialError(QSerialPort *port) override;
	void clearSerialOutput(QSerialPort *port) override;

private:
	QMutex m_portsMutex;
	QList<QPointer<FakeSerialPort>> m_createdPorts;
	QList<std::shared_ptr<FakePortStats>> m_portStats;
	QStringList m_controlLineCalls;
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
	void testConfigureDtrAndRtsBehavior();
	void testSustainedPostOpenSerialFailurePreservesBackoffAndPreventsFlapping();
	void testSwitchOffFlushTimeoutArmsStallWatchdogAndClearsTimeoutError();
	void testSyncWriteFailureClosesPortAndTeardownErrorsDoNotLoop();
	void testDestructorSkipsVirtualClearSerialOutput();
	void testOverMaxLedsClampedAndZeroLedsHeaderSafe();
	void testAsyncTxConfirmationEdgeCases();

private:
	SupportedDevices::DeviceType m_prevConnectedDevice{ SupportedDevices::DefaultDeviceType };
	bool m_prevKeepLightsOnAfterSuspend{ false };
	bool m_prevBacklightEnabled{ true };
	QString m_prevAdalightColorSequence;
	QString m_prevArdulightColorSequence;
};
