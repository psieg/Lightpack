#include "LightpackCommandLineParserTest.hpp"
#include "LightpackCommandLineParser.hpp"
#include "WizardWaitHelper.hpp"
#include "qtlocalpeer.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QLocalSocket>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>
#include <QtTest>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <vector>
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
#include <sys/stat.h>
#include <unistd.h>
#endif

LightpackCommandLineParserTest::LightpackCommandLineParserTest(QObject *parent)
	: QObject(parent)
{
}

void LightpackCommandLineParserTest::initTestCase() {}
void LightpackCommandLineParserTest::init() {}
void LightpackCommandLineParserTest::cleanup() {}

void LightpackCommandLineParserTest::testCase_parseVersion()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--version";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetVersion());

	const QStringList arguments2 = QStringList() << "app.binary" << "-v";
	QVERIFY(parser.parse(arguments2));
	QVERIFY(parser.isSetVersion());
}

void LightpackCommandLineParserTest::testCase_parseHelp()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--help";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetHelp());

	const QStringList arguments2 = QStringList() << "app.binary" << "-h";
	QVERIFY(parser.parse(arguments2));
	QVERIFY(parser.isSetHelp());
}

void LightpackCommandLineParserTest::testCase_parseWizard()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--wizard";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetWizard());
}

void LightpackCommandLineParserTest::testCase_parseWizardWithConfigDir()
{
	const QString customDir = QStringLiteral("/tmp/prismatik custom config");
	const QStringList wizardArgs = WizardWaitHelper::buildWizardLaunchArguments(customDir);
	QCOMPARE(wizardArgs, (QStringList() << QStringLiteral("--wizard") << QStringLiteral("--config-dir") << customDir));

	LightpackCommandLineParser parser;
	QVERIFY(parser.parse(QStringList() << QStringLiteral("app.binary") << wizardArgs));
	QVERIFY(parser.isSetWizard());
	QVERIFY(parser.isSetConfigDir());
	QCOMPARE(parser.configDir(), customDir);

	QCOMPARE(WizardWaitHelper::buildWizardLaunchArguments(),
		(QStringList() << QStringLiteral("--wizard")));
}

void LightpackCommandLineParserTest::testCase_parseBacklightOff()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--off";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOff());
}

void LightpackCommandLineParserTest::testCase_parseBacklightOn()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--on";

	QVERIFY(parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOn());
}

void LightpackCommandLineParserTest::testCase_parseBacklightOnAndOff()
{
	LightpackCommandLineParser parser;
	const QStringList arguments = QStringList() << "app.binary" << "--on" << "--off";

	QVERIFY(!parser.parse(arguments));
	QVERIFY(parser.isSetBacklightOn());
	QVERIFY(parser.isSetBacklightOff());
}

void LightpackCommandLineParserTest::testCase_parseDebuglevel()
{
	const QString levelNames[] = {
		QString("high"), QString("mid"), QString("low"), QString("zero")
	};
	const Debug::DebugLevels levelValues[] = {
		Debug::HighLevel, Debug::MidLevel, Debug::LowLevel, Debug::ZeroLevel
	};

	QCOMPARE(sizeof(levelNames)/sizeof(levelNames[0]), sizeof(levelValues)/sizeof(levelValues[0]));
	for (size_t i = 0; i < sizeof(levelNames)/sizeof(levelNames[0]); ++i)
	{
		LightpackCommandLineParser parser;
		QStringList arguments = QStringList() << "app.binary" << QString("--debug=") + levelNames[i];
		QVERIFY(parser.parse(arguments));
		QVERIFY(parser.isSetDebuglevel());
		QCOMPARE(parser.debugLevel(), levelValues[i]);
	}

	for (size_t i = 0; i < sizeof(levelNames)/sizeof(levelNames[0]); ++i)
	{
		LightpackCommandLineParser parser;
		QStringList arguments = QStringList() << "app.binary" << QString("--debug-") + levelNames[i];
		QVERIFY(parser.parse(arguments));
		QVERIFY(parser.isSetDebuglevel());
		QCOMPARE(parser.debugLevel(), levelValues[i]);
	}
}

namespace {

struct MockWaitResult {
	bool exited = false;
	int pollCount = 0;
	int sleepCount = 0;
	std::int64_t elapsedMs = 0;
	bool allSleepIntervalsMatched = true;
};

MockWaitResult runMockWait(
	int pollsBeforeExit,
	std::int64_t timeoutMs = WizardWaitHelper::kDefaultQuitTimeoutMs,
	std::int64_t pollIntervalMs = WizardWaitHelper::kDefaultPollIntervalMs)
{
	MockWaitResult result;
	result.exited = WizardWaitHelper::waitForInstanceQuit(
		[&result, pollsBeforeExit]() {
			++result.pollCount;
			return pollsBeforeExit < 0 || result.pollCount <= pollsBeforeExit;
		},
		[&result]() {
			return result.elapsedMs;
		},
		[&result, pollIntervalMs](std::int64_t ms) {
			if (ms != pollIntervalMs)
				result.allSleepIntervalsMatched = false;
			++result.sleepCount;
			result.elapsedMs += ms;
		},
		timeoutMs,
		pollIntervalMs);
	return result;
}

} // namespace

void LightpackCommandLineParserTest::testCase_wizardWaitImmediateExit()
{
	const MockWaitResult result = runMockWait(0);

	QVERIFY(result.exited);
	QCOMPARE(result.pollCount, 1);
	QCOMPARE(result.sleepCount, 0);
	QCOMPARE(result.elapsedMs, static_cast<std::int64_t>(0));
}

void LightpackCommandLineParserTest::testCase_wizardWaitExitAfterPolls()
{
	const MockWaitResult result = runMockWait(3);

	QVERIFY(result.exited);
	QVERIFY(result.allSleepIntervalsMatched);
	QCOMPARE(result.pollCount, 4);
	QCOMPARE(result.sleepCount, 3);
	QCOMPARE(result.elapsedMs, 3 * WizardWaitHelper::kDefaultPollIntervalMs);

	// Exiting during the final sleep interval at exact timeout boundary must still succeed
	const MockWaitResult boundaryResult = runMockWait(3, 600, 200);

	QVERIFY(boundaryResult.exited);
	QVERIFY(boundaryResult.allSleepIntervalsMatched);
	QCOMPARE(boundaryResult.pollCount, 4);
	QCOMPARE(boundaryResult.sleepCount, 3);
	QCOMPARE(boundaryResult.elapsedMs, static_cast<std::int64_t>(600));
}

void LightpackCommandLineParserTest::testCase_wizardWaitTimeout()
{
	constexpr int kExpectedSleeps = static_cast<int>(
		WizardWaitHelper::kDefaultQuitTimeoutMs / WizardWaitHelper::kDefaultPollIntervalMs);
	const MockWaitResult result = runMockWait(-1);

	QVERIFY(!result.exited);
	QVERIFY(result.allSleepIntervalsMatched);
	QCOMPARE(result.sleepCount, kExpectedSleeps);
	QCOMPARE(result.pollCount, kExpectedSleeps + 1);
	QCOMPARE(result.elapsedMs, WizardWaitHelper::kDefaultQuitTimeoutMs);

	// Zero timeout expires immediately without sleeping
	const MockWaitResult zeroTimeoutResult = runMockWait(-1, 0, WizardWaitHelper::kDefaultPollIntervalMs);

	QVERIFY(!zeroTimeoutResult.exited);
	QCOMPARE(zeroTimeoutResult.pollCount, 1);
	QCOMPARE(zeroTimeoutResult.sleepCount, 0);
	QCOMPARE(zeroTimeoutResult.elapsedMs, static_cast<std::int64_t>(0));
}

void LightpackCommandLineParserTest::testCase_wizardWaitEdgeCases()
{
	// Zero and negative pollIntervalMs are clamped to 1 ms and never pass <= 0
	for (const std::int64_t badPoll : { static_cast<std::int64_t>(0), static_cast<std::int64_t>(-10) }) {
		std::int64_t elapsed = 0;
		std::vector<std::int64_t> sleeps;
		const bool exited = WizardWaitHelper::waitForInstanceQuit(
			[]() { return true; },
			[&elapsed]() { return elapsed; },
			[&elapsed, &sleeps](std::int64_t ms) {
				sleeps.push_back(ms);
				elapsed += ms;
			},
			5,
			badPoll);
		QVERIFY(!exited);
		QCOMPARE(elapsed, static_cast<std::int64_t>(5));
		QCOMPARE(sleeps.size(), std::size_t{5});
		for (const std::int64_t s : sleeps) {
			QCOMPARE(s, static_cast<std::int64_t>(1));
		}
	}

	// Non-divisible timeout clamps final sleep to exact remaining time (zero oversleep)
	{
		std::int64_t elapsed = 0;
		std::vector<std::int64_t> sleeps;
		const bool exited = WizardWaitHelper::waitForInstanceQuit(
			[]() { return true; },
			[&elapsed]() { return elapsed; },
			[&elapsed, &sleeps](std::int64_t ms) {
				sleeps.push_back(ms);
				elapsed += ms;
			},
			500,
			200);
		QVERIFY(!exited);
		QCOMPARE(elapsed, static_cast<std::int64_t>(500));
		const std::vector<std::int64_t> expected{200, 200, 100};
		QCOMPARE(sleeps, expected);
	}

	// LLP64-safe clampSleepMs bounds check
	QCOMPARE(WizardWaitHelper::clampSleepMs(-5), 0UL);
	QCOMPARE(WizardWaitHelper::clampSleepMs(0), 0UL);
	QCOMPARE(WizardWaitHelper::clampSleepMs(200), 200UL);
	constexpr std::uint64_t kMaxInt64 = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
	constexpr std::uint64_t kMaxULong = static_cast<std::uint64_t>((std::numeric_limits<unsigned long>::max)());
	const unsigned long expectedMax = static_cast<unsigned long>((kMaxInt64 < kMaxULong) ? kMaxInt64 : kMaxULong);
	QCOMPARE(WizardWaitHelper::clampSleepMs((std::numeric_limits<std::int64_t>::max)()), expectedMax);

	// Negative elapsed values are clamped to 0 (prevents signed overflow in timeoutMs - elapsed)
	{
		std::int64_t elapsed = -100;
		std::vector<std::int64_t> sleeps;
		const bool exited = WizardWaitHelper::waitForInstanceQuit(
			[]() { return true; },
			[&elapsed]() { return elapsed; },
			[&elapsed, &sleeps](std::int64_t ms) {
				sleeps.push_back(ms);
				elapsed = 100;
			},
			100,
			200);
		QVERIFY(!exited);
		const std::vector<std::int64_t> expected{100};
		QCOMPARE(sleeps, expected);
	}
}

void LightpackCommandLineParserTest::testCase_wizardWaitRealClockAndSleep()
{
	QElapsedTimer timer;
	timer.start();
	const bool timedOut = WizardWaitHelper::waitForInstanceQuit(
		[]() { return true; },
		[&timer]() { return timer.elapsed(); },
		[](std::int64_t ms) {
			QThread::msleep(WizardWaitHelper::clampSleepMs(ms));
		},
		60,
		25);
	const std::int64_t elapsed = timer.elapsed();
	QVERIFY(!timedOut);
	QVERIFY2(elapsed >= 50, qPrintable(QStringLiteral("Expected elapsed >= 50 ms, got %1").arg(elapsed)));
	QVERIFY2(elapsed < 1000, qPrintable(QStringLiteral("Expected elapsed < 1000 ms, got %1").arg(elapsed)));

	std::atomic<bool> stillRunning{true};
	struct ThreadJoiner {
		std::unique_ptr<QThread> thread;
		~ThreadJoiner()
		{
			if (thread)
				thread->wait();
		}
	} joiner;
	joiner.thread.reset(QThread::create([&stillRunning]() {
		QThread::msleep(30);
		stillRunning.store(false, std::memory_order_release);
	}));
	joiner.thread->start();

	timer.restart();
	const bool quitOk = WizardWaitHelper::waitForInstanceQuit(
		[&stillRunning]() { return stillRunning.load(std::memory_order_acquire); },
		[&timer]() { return timer.elapsed(); },
		[](std::int64_t ms) {
			QThread::msleep(WizardWaitHelper::clampSleepMs(ms));
		},
		1000,
		10);
	QVERIFY(quitOk);
	QVERIFY2(timer.elapsed() < 1000, qPrintable(QStringLiteral("Expected exit < 1000 ms, got %1").arg(timer.elapsed())));
}

void LightpackCommandLineParserTest::testCase_qtLocalPeerTeardownAndHandoff()
{
	const QString appId = QStringLiteral("PrismatikTest-%1")
		.arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
	auto peer1 = std::make_unique<QtLocalPeer>(nullptr, appId);
	const QString lockPath = peer1->lockFilePath();
	struct LockFileCleaner {
		QString path;
		~LockFileCleaner()
		{
			if (!path.isEmpty())
				QFile::remove(path);
		}
	} lockCleaner{lockPath};

	QVERIFY(!peer1->isClient());

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
	const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
	const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (!runtimeDir.isEmpty() || !cacheDir.isEmpty()) {
		const QString lockDir = QFileInfo(lockPath).absolutePath();
		struct stat dirSt;
		QCOMPARE(::lstat(QFile::encodeName(lockDir).constData(), &dirSt), 0);
		QVERIFY(!S_ISLNK(dirSt.st_mode));
		QVERIFY(S_ISDIR(dirSt.st_mode));
		QCOMPARE(dirSt.st_uid, ::getuid());
		QCOMPARE(static_cast<unsigned int>(dirSt.st_mode & 0077), 0U);

		struct stat fileSt;
		QCOMPARE(::lstat(QFile::encodeName(lockPath).constData(), &fileSt), 0);
		QVERIFY(!S_ISLNK(fileSt.st_mode));
		QCOMPARE(fileSt.st_uid, ::getuid());
		QCOMPARE(static_cast<unsigned int>(fileSt.st_mode & 0077), 0U);

		QVERIFY(peer1->serverAddress().startsWith(QLatin1Char('/')));
		QCOMPARE(QFileInfo(peer1->serverAddress()).absolutePath(), lockDir);
		QVERIFY2(lockDir != QDir(QDir::tempPath()).absolutePath()
				|| (!runtimeDir.isEmpty() && QDir(runtimeDir).absolutePath() == lockDir),
			qPrintable(QStringLiteral("Expected private non-temp lock dir, got %1").arg(lockDir)));
	}
#endif

	// Subtest A: real cross-process client sends "quitForWizard", polls during peer1
	// teardown (~QtLocalPeer closes QLocalServer before unlocking lockFile), takes over
	// ownership, and accepts "ping" from peer3 on its live socket.
	{
		QtLocalPeer peer3(nullptr, appId);
		QSignalSpy spy1(peer1.get(), &QtLocalPeer::messageReceived);

		QProcess child;
		struct ProcessGuard {
			QProcess &proc;
			~ProcessGuard()
			{
				if (proc.state() != QProcess::NotRunning) {
					proc.kill();
					proc.waitForFinished(2000);
				}
			}
		} procGuard{child};

		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("PRISMATIK_TEST_QTLOCALPEER_HELPER"), QStringLiteral("send_and_takeover"));
		env.insert(QStringLiteral("PRISMATIK_TEST_QTLOCALPEER_APPID"), appId);
		child.setProcessEnvironment(env);
		child.start(QCoreApplication::applicationFilePath(), QStringList());
		QVERIFY(child.waitForStarted(5000));

		QElapsedTimer pumpTimer;
		pumpTimer.start();
		while (spy1.count() < 1 && child.state() != QProcess::NotRunning && pumpTimer.elapsed() < 5000) {
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
			QThread::msleep(5);
		}
		QVERIFY2(spy1.count() == 1,
			qPrintable(QStringLiteral("Expected quitForWizard, spy=%1 exitCode=%2 stdout=%3 stderr=%4")
				.arg(spy1.count())
				.arg(child.exitCode())
				.arg(QString::fromUtf8(child.readAllStandardOutput()),
					QString::fromUtf8(child.readAllStandardError()))));
		QCOMPARE(spy1.at(0).at(0).toString(), QStringLiteral("quitForWizard"));

		// Give child a moment to enter its polling loop, then destroy peer1
		QThread::msleep(20);
		peer1.reset();

		QByteArray childStdout;
		QElapsedTimer readyTimer;
		readyTimer.start();
		while (!childStdout.contains("READY") && readyTimer.elapsed() < 5000) {
			if (child.waitForReadyRead(100))
				childStdout.append(child.readAllStandardOutput());
			else if (child.state() == QProcess::NotRunning) {
				childStdout.append(child.readAllStandardOutput());
				break;
			}
		}
		QVERIFY2(childStdout.contains("READY"),
			qPrintable(QStringLiteral("Child did not report READY: exitCode=%1 stdout=%2 stderr=%3")
				.arg(child.exitCode())
				.arg(QString::fromUtf8(childStdout),
					QString::fromUtf8(child.readAllStandardError()))));

		QVERIFY(peer3.isClient());
		QVERIFY(peer3.sendMessage(QStringLiteral("ping"), 3000));

		QVERIFY(child.waitForFinished(5000));
		QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
			qPrintable(QStringLiteral("Child failed: status=%1 code=%2 stdout=%3 stderr=%4")
				.arg(static_cast<int>(child.exitStatus()))
				.arg(child.exitCode())
				.arg(QString::fromUtf8(childStdout + child.readAllStandardOutput()),
					QString::fromUtf8(child.readAllStandardError()))));
	}

	// Subtest B: after child exits, parent cleanly re-acquires via peer3 and a client
	// disconnecting before ACK causes receiveConnection() to drop the message without emitting.
	struct ScopedWarningCapture {
		const QThread *captureThread;
		QStringList messages;

		ScopedWarningCapture()
			: captureThread(QThread::currentThread())
		{
			QMutexLocker locker(&mutex());
			if (stack().isEmpty())
				baseHandler() = qInstallMessageHandler(&ScopedWarningCapture::handleMessage);
			stack().append(this);
		}
		~ScopedWarningCapture()
		{
			QMutexLocker locker(&mutex());
			stack().removeOne(this);
			if (stack().isEmpty()) {
				qInstallMessageHandler(baseHandler());
			}
		}
		bool contains(const QString &needle) const
		{
			QMutexLocker locker(&mutex());
			for (const QString &msg : messages) {
				if (msg.contains(needle))
					return true;
			}
			return false;
		}
	private:
		static QMutex &mutex() { static QMutex s_mutex; return s_mutex; }
		static QList<ScopedWarningCapture *> &stack() { static QList<ScopedWarningCapture *> s_stack; return s_stack; }
		static QtMessageHandler &baseHandler() { static QtMessageHandler s_base = nullptr; return s_base; }
		static void handleMessage(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
		{
			QtMessageHandler forward = nullptr;
			{
				QMutexLocker locker(&mutex());
				const QThread *current = QThread::currentThread();
				for (qsizetype i = stack().size() - 1; i >= 0; --i) {
					if (stack()[i]->captureThread == current) {
						stack()[i]->messages.append(msg);
						return;
					}
				}
				forward = baseHandler();
			}
			if (forward)
				forward(type, ctx, msg);
			else if (type == QtCriticalMsg || type == QtFatalMsg)
				std::fprintf(stderr, "%s\n", qPrintable(msg));
		}
	} warningCapture;

	class TestableLocalPeer : public QtLocalPeer
	{
	public:
		using QtLocalPeer::QtLocalPeer;
		void disconnectAutoReceive()
		{
			QObject::disconnect(server, &QLocalServer::newConnection, this, &TestableLocalPeer::receiveConnection);
		}
		QLocalServer *localServer() const { return server; }
		void invokeHandleConnection(QLocalSocket *socket) { handleConnection(socket); }
	};

	TestableLocalPeer serverPeer(nullptr, appId);
	QVERIFY(!serverPeer.isClient());
	serverPeer.disconnectAutoReceive();
	QSignalSpy spy(&serverPeer, &QtLocalPeer::messageReceived);

	qint64 written = 0;
	bool writeErrored = false;
	QLocalSocket client;
	QObject::connect(&client, &QIODevice::bytesWritten, &client, [&written](qint64 bytes) {
		written += bytes;
	});
	QObject::connect(&client, &QLocalSocket::errorOccurred, &client, [&writeErrored](QLocalSocket::LocalSocketError) {
		writeErrored = true;
	});
	client.connectToServer(serverPeer.serverAddress());
	QVERIFY(client.waitForConnected(2000));

	if (!serverPeer.localServer()->hasPendingConnections())
		QVERIFY(serverPeer.localServer()->waitForNewConnection(2000));
	std::unique_ptr<QLocalSocket> serverSocket(serverPeer.localServer()->nextPendingConnection());
	QVERIFY(serverSocket != nullptr);

	const QByteArray payload = QByteArrayLiteral("staleQuit");
	QByteArray frame;
	{
		QDataStream ds(&frame, QIODevice::WriteOnly);
		ds.writeBytes(payload.constData(), static_cast<uint>(payload.size()));
	}
	QCOMPARE(client.write(frame), frame.size());
	while (!writeErrored && (client.bytesToWrite() > 0 || written < frame.size())) {
		QVERIFY(client.waitForBytesWritten(2000));
	}
	QVERIFY(!writeErrored);
	QCOMPARE(written, frame.size());

	QTRY_VERIFY_WITH_TIMEOUT(serverSocket->bytesAvailable() >= frame.size(), 2000);

	client.disconnectFromServer();
	if (client.state() != QLocalSocket::UnconnectedState)
		client.waitForDisconnected(1000);
	client.close();

	serverPeer.invokeHandleConnection(serverSocket.release());

	QVERIFY(warningCapture.contains(QStringLiteral("QtLocalPeer: Peer disconnected before ACK; dropping message")));
	QCOMPARE(spy.count(), 0);
}
