/*
 * WindowsPowerThrottlingTest.cpp
 *
 *	Project: Prismatik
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

#include "WindowsPowerThrottlingTest.hpp"
#include "../src/WindowsPowerThrottling.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QtTest>

namespace {

using WindowsPowerThrottling::PowerThrottlingResult;
using WindowsPowerThrottling::PowerThrottlingState;
using WindowsPowerThrottling::disablePowerThrottling;
using WindowsPowerThrottling::kErrorInvalidParameter;
using WindowsPowerThrottling::kErrorSuccess;
using WindowsPowerThrottling::kExecutionSpeedFlag;
using WindowsPowerThrottling::kIgnoreTimerResolutionFlag;
using WindowsPowerThrottling::kPowerThrottlingInfoClassId;
using WindowsPowerThrottling::kPowerThrottlingVersion;
using WindowsPowerThrottling::logPowerThrottlingResult;

struct RecordedCall
{
	std::uint32_t infoClass = 0;
	PowerThrottlingState state;
	std::uint32_t stateSize = 0;
};

struct CapturedMessage
{
	QtMsgType type;
	QString text;
};

class ScopedMessageCapture
{
public:
	ScopedMessageCapture()
		: m_captureThread(QThread::currentThread())
	{
		QMutexLocker locker(&mutex());
		if (stack().isEmpty()) {
			baseHandler() = qInstallMessageHandler(&ScopedMessageCapture::handleMessage);
		}
		stack().append(this);
	}

	~ScopedMessageCapture()
	{
		QMutexLocker locker(&mutex());
		stack().removeOne(this);
		if (stack().isEmpty()) {
			qInstallMessageHandler(baseHandler());
			baseHandler() = nullptr;
		}
	}

	ScopedMessageCapture(const ScopedMessageCapture&) = delete;
	ScopedMessageCapture& operator=(const ScopedMessageCapture&) = delete;

	QList<CapturedMessage> messages() const
	{
		QMutexLocker locker(&mutex());
		return m_messages;
	}

private:
	static QMutex& mutex()
	{
		static QMutex s_mutex;
		return s_mutex;
	}

	static QList<ScopedMessageCapture*>& stack()
	{
		static QList<ScopedMessageCapture*> s_stack;
		return s_stack;
	}

	static QtMessageHandler& baseHandler()
	{
		static QtMessageHandler s_baseHandler = nullptr;
		return s_baseHandler;
	}

	static void handleMessage(QtMsgType type, const QMessageLogContext& context, const QString& msg)
	{
		QtMessageHandler forward = nullptr;
		{
			QMutexLocker locker(&mutex());
			const QThread* current = QThread::currentThread();
			for (qsizetype i = stack().size() - 1; i >= 0; --i) {
				if (stack()[i]->m_captureThread == current) {
					stack()[i]->m_messages.append({type, msg});
					return;
				}
			}
			forward = baseHandler();
		}
		if (forward != nullptr) {
			forward(type, context, msg);
		} else if (type == QtCriticalMsg || type == QtFatalMsg) {
			std::fprintf(stderr, "%s\n", qPrintable(msg));
		}
	}

	const QThread* m_captureThread = nullptr;
	QList<CapturedMessage> m_messages;
};

QList<CapturedMessage> captureLogs(const PowerThrottlingResult& result)
{
	ScopedMessageCapture capture;
	logPowerThrottlingResult(result);
	return capture.messages();
}

} // namespace

void WindowsPowerThrottlingTest::testDisabledAllOnInitialSuccess()
{
	QList<RecordedCall> calls;
	const PowerThrottlingResult result = disablePowerThrottling(
		[&calls](std::uint32_t infoClass,
			const PowerThrottlingState& state,
			std::uint32_t stateSize,
			std::uint32_t& outError) -> bool
		{
			calls.append({infoClass, state, stateSize});
			outError = kErrorSuccess;
			return true;
		});

	QCOMPARE(result.status, PowerThrottlingResult::Status::DisabledAll);
	QCOMPARE(result.error, kErrorSuccess);
	QCOMPARE(result.fallbackError, kErrorSuccess);

	QCOMPARE(calls.size(), qsizetype{1});
	QCOMPARE(calls[0].infoClass, kPowerThrottlingInfoClassId);
	QCOMPARE(calls[0].stateSize, static_cast<std::uint32_t>(sizeof(PowerThrottlingState)));
	QCOMPARE(calls[0].state.version, kPowerThrottlingVersion);
	QCOMPARE(calls[0].state.controlMask, kExecutionSpeedFlag | kIgnoreTimerResolutionFlag);
	QCOMPARE(calls[0].state.stateMask, std::uint32_t{0});

	const QList<CapturedMessage> logs = captureLogs(result);
	QCOMPARE(logs.size(), qsizetype{1});
	QCOMPARE(logs[0].type, QtDebugMsg);
}

void WindowsPowerThrottlingTest::testFallbackToExecutionSpeedOnly()
{
	QList<RecordedCall> calls;
	const PowerThrottlingResult result = disablePowerThrottling(
		[&calls](std::uint32_t infoClass,
			const PowerThrottlingState& state,
			std::uint32_t stateSize,
			std::uint32_t& outError) -> bool
		{
			calls.append({infoClass, state, stateSize});
			if (calls.size() == 1) {
				outError = kErrorInvalidParameter;
				return false;
			}
			outError = kErrorSuccess;
			return true;
		});

	QCOMPARE(result.status, PowerThrottlingResult::Status::DisabledExecutionSpeedOnly);
	QCOMPARE(result.error, kErrorInvalidParameter);
	QCOMPARE(result.fallbackError, kErrorSuccess);

	QCOMPARE(calls.size(), qsizetype{2});
	QCOMPARE(calls[0].infoClass, kPowerThrottlingInfoClassId);
	QCOMPARE(calls[0].state.version, kPowerThrottlingVersion);
	QCOMPARE(calls[0].state.controlMask, kExecutionSpeedFlag | kIgnoreTimerResolutionFlag);
	QCOMPARE(calls[0].state.stateMask, std::uint32_t{0});

	QCOMPARE(calls[1].infoClass, kPowerThrottlingInfoClassId);
	QCOMPARE(calls[1].stateSize, static_cast<std::uint32_t>(sizeof(PowerThrottlingState)));
	QCOMPARE(calls[1].state.version, kPowerThrottlingVersion);
	QCOMPARE(calls[1].state.controlMask, kExecutionSpeedFlag);
	QCOMPARE(calls[1].state.stateMask, std::uint32_t{0});

	const QList<CapturedMessage> logs = captureLogs(result);
	QCOMPARE(logs.size(), qsizetype{1});
	QCOMPARE(logs[0].type, QtDebugMsg);
	QVERIFY(logs[0].text.contains(QStringLiteral("87")));
}

void WindowsPowerThrottlingTest::testUnavailableWhenApiMissing()
{
	constexpr std::uint32_t kErrorProcNotFound = 127;
	const PowerThrottlingResult result = disablePowerThrottling(nullptr, kErrorProcNotFound);

	QCOMPARE(result.status, PowerThrottlingResult::Status::Unavailable);
	QCOMPARE(result.error, kErrorProcNotFound);
	QCOMPARE(result.fallbackError, kErrorSuccess);

	const QList<CapturedMessage> logs = captureLogs(result);
	QCOMPARE(logs.size(), qsizetype{1});
	QCOMPARE(logs[0].type, QtDebugMsg);
	QVERIFY(logs[0].text.contains(QStringLiteral("127")));
}

void WindowsPowerThrottlingTest::testUnsupportedWhenBothCallsReturnInvalidParameter()
{
	QList<RecordedCall> calls;
	const PowerThrottlingResult result = disablePowerThrottling(
		[&calls](std::uint32_t infoClass,
			const PowerThrottlingState& state,
			std::uint32_t stateSize,
			std::uint32_t& outError) -> bool
		{
			calls.append({infoClass, state, stateSize});
			outError = kErrorInvalidParameter;
			return false;
		});

	QCOMPARE(result.status, PowerThrottlingResult::Status::Unsupported);
	QCOMPARE(result.error, kErrorInvalidParameter);
	QCOMPARE(result.fallbackError, kErrorInvalidParameter);

	QCOMPARE(calls.size(), qsizetype{2});
	QCOMPARE(calls[0].state.controlMask, kExecutionSpeedFlag | kIgnoreTimerResolutionFlag);
	QCOMPARE(calls[1].state.controlMask, kExecutionSpeedFlag);

	const QList<CapturedMessage> logs = captureLogs(result);
	QCOMPARE(logs.size(), qsizetype{1});
	QCOMPARE(logs[0].type, QtDebugMsg);
	QVERIFY(logs[0].text.contains(QStringLiteral("87")));
}

void WindowsPowerThrottlingTest::testFailedOnUnexpectedErrors()
{
	constexpr std::uint32_t kErrorAccessDenied = 5;
	struct ErrorCase {
		std::uint32_t initialError;
		std::uint32_t fallbackError;
	};
	const ErrorCase cases[] = {
		{kErrorInvalidParameter, kErrorAccessDenied},
		{kErrorAccessDenied, kErrorAccessDenied},
		{kErrorAccessDenied, kErrorInvalidParameter},
	};

	for (const ErrorCase& testCase : cases) {
		QList<RecordedCall> calls;
		const PowerThrottlingResult result = disablePowerThrottling(
			[&calls, &testCase](std::uint32_t infoClass,
				const PowerThrottlingState& state,
				std::uint32_t stateSize,
				std::uint32_t& outError) -> bool
			{
				calls.append({infoClass, state, stateSize});
				outError = (calls.size() == 1) ? testCase.initialError : testCase.fallbackError;
				return false;
			});

		QCOMPARE(result.status, PowerThrottlingResult::Status::Failed);
		QCOMPARE(result.error, testCase.initialError);
		QCOMPARE(result.fallbackError, testCase.fallbackError);
		QCOMPARE(calls.size(), qsizetype{2});

		const QList<CapturedMessage> logs = captureLogs(result);
		QCOMPARE(logs.size(), qsizetype{1});
		QCOMPARE(logs[0].type, QtWarningMsg);
		QVERIFY(logs[0].text.contains(QString::number(testCase.initialError)));
		QVERIFY(logs[0].text.contains(QString::number(testCase.fallbackError)));
	}
}

#ifdef Q_OS_WIN
void WindowsPowerThrottlingTest::testNativeWindowsPowerThrottlingDisable()
{
	const PowerThrottlingResult disableRes = WindowsPowerThrottling::disableWindowsPowerThrottling();
	QVERIFY2(disableRes.status != PowerThrottlingResult::Status::Failed,
		qPrintable(QStringLiteral("disableWindowsPowerThrottling failed: error=%1 fallback=%2")
			.arg(disableRes.error).arg(disableRes.fallbackError)));
}
#endif

void WindowsPowerThrottlingTest::testStateLayoutAndConstants()
{
	QCOMPARE(sizeof(PowerThrottlingState), std::size_t{12});
	QCOMPARE(kPowerThrottlingInfoClassId, std::uint32_t{4});
	QCOMPARE(kPowerThrottlingVersion, std::uint32_t{1});
	QCOMPARE(kExecutionSpeedFlag, std::uint32_t{0x1});
	QCOMPARE(kIgnoreTimerResolutionFlag, std::uint32_t{0x4});
	QCOMPARE(kErrorSuccess, std::uint32_t{0});
	QCOMPARE(kErrorInvalidParameter, std::uint32_t{87});
}
