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
#include <QScopeGuard>
#include <QThread>
#include <QtTest>

namespace {

using WindowsPowerThrottling::ActiveState;
using WindowsPowerThrottling::PowerThrottlingController;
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
using WindowsPowerThrottling::restorePowerThrottling;
using WindowsPowerThrottling::shouldDisablePowerThrottling;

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

void WindowsPowerThrottlingTest::testRestorePowerThrottlingSuccess()
{
	QList<RecordedCall> calls;
	const PowerThrottlingResult result = restorePowerThrottling(
		[&calls](std::uint32_t infoClass,
			const PowerThrottlingState& state,
			std::uint32_t stateSize,
			std::uint32_t& outError) -> bool
		{
			calls.append({infoClass, state, stateSize});
			outError = kErrorSuccess;
			return true;
		});

	QCOMPARE(result.operation, PowerThrottlingResult::Operation::Restore);
	QCOMPARE(result.status, PowerThrottlingResult::Status::Restored);
	QCOMPARE(result.error, kErrorSuccess);
	QCOMPARE(result.fallbackError, kErrorSuccess);

	QCOMPARE(calls.size(), qsizetype{1});
	QCOMPARE(calls[0].infoClass, kPowerThrottlingInfoClassId);
	QCOMPARE(calls[0].stateSize, static_cast<std::uint32_t>(sizeof(PowerThrottlingState)));
	QCOMPARE(calls[0].state.version, kPowerThrottlingVersion);
	QCOMPARE(calls[0].state.controlMask, std::uint32_t{0});
	QCOMPARE(calls[0].state.stateMask, std::uint32_t{0});

	const QList<CapturedMessage> logs = captureLogs(result);
	QCOMPARE(logs.size(), qsizetype{1});
	QCOMPARE(logs[0].type, QtDebugMsg);
	QVERIFY(logs[0].text.contains(QStringLiteral("Restored")));
}

void WindowsPowerThrottlingTest::testRestorePowerThrottlingErrors()
{
	// Unavailable
	{
		constexpr std::uint32_t kErrorProcNotFound = 127;
		const PowerThrottlingResult result = restorePowerThrottling(nullptr, kErrorProcNotFound);
		QCOMPARE(result.operation, PowerThrottlingResult::Operation::Restore);
		QCOMPARE(result.status, PowerThrottlingResult::Status::Unavailable);
		QCOMPARE(result.error, kErrorProcNotFound);

		const QList<CapturedMessage> logs = captureLogs(result);
		QCOMPARE(logs.size(), qsizetype{1});
		QCOMPARE(logs[0].type, QtDebugMsg);
		QVERIFY(logs[0].text.contains(QStringLiteral("127")));
		QVERIFY(logs[0].text.contains(QStringLiteral("restore")));
	}

	// Unsupported (ERROR_INVALID_PARAMETER)
	{
		const PowerThrottlingResult result = restorePowerThrottling(
			[](std::uint32_t, const PowerThrottlingState&, std::uint32_t, std::uint32_t& outError) -> bool {
				outError = kErrorInvalidParameter;
				return false;
			});
		QCOMPARE(result.operation, PowerThrottlingResult::Operation::Restore);
		QCOMPARE(result.status, PowerThrottlingResult::Status::Unsupported);
		QCOMPARE(result.error, kErrorInvalidParameter);

		const QList<CapturedMessage> logs = captureLogs(result);
		QCOMPARE(logs.size(), qsizetype{1});
		QCOMPARE(logs[0].type, QtDebugMsg);
		QVERIFY(logs[0].text.contains(QStringLiteral("87")));
		QVERIFY(logs[0].text.contains(QStringLiteral("restore")));
		QVERIFY(!logs[0].text.contains(QStringLiteral("fallback")));
	}

	// Failed (unexpected error)
	{
		constexpr std::uint32_t kErrorAccessDenied = 5;
		const PowerThrottlingResult result = restorePowerThrottling(
			[](std::uint32_t, const PowerThrottlingState&, std::uint32_t, std::uint32_t& outError) -> bool {
				outError = kErrorAccessDenied;
				return false;
			});
		QCOMPARE(result.operation, PowerThrottlingResult::Operation::Restore);
		QCOMPARE(result.status, PowerThrottlingResult::Status::Failed);
		QCOMPARE(result.error, kErrorAccessDenied);

		const QList<CapturedMessage> logs = captureLogs(result);
		QCOMPARE(logs.size(), qsizetype{1});
		QCOMPARE(logs[0].type, QtWarningMsg);
		QVERIFY(logs[0].text.contains(QStringLiteral("5")));
		QVERIFY(logs[0].text.contains(QStringLiteral("restore")));
		QVERIFY(!logs[0].text.contains(QStringLiteral("fallback")));
	}
}

void WindowsPowerThrottlingTest::testPowerThrottlingPolicyAndController()
{
	// Policy matrix
	ActiveState active;
	QVERIFY(!shouldDisablePowerThrottling(active));

	active.isBacklightEnabled = true;
	active.isAmbilightMode = true;
	QVERIFY(shouldDisablePowerThrottling(active));

	active.isFinalQuit = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isFinalQuit = false;

	active.isPreparingForShutdown = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isPreparingForShutdown = false;

	active.isSessionEnding = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isSessionEnding = false;

	active.isSessionSuspending = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isSessionSuspending = false;

	active.shouldHoldLightsOff = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.shouldHoldLightsOff = false;

	active.isApiPersistLocked = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isApiPersistLocked = false;

	// Paused grabbing disables opt-out in Ambilight mode, but not when API/Plugin locked or in non-Ambilight mode
	active.shouldPauseGrabbing = true;
	QVERIFY(!shouldDisablePowerThrottling(active));
	active.isApiOrPluginLocked = true;
	QVERIFY(shouldDisablePowerThrottling(active));
	active.isApiOrPluginLocked = false;
	active.isAmbilightMode = false;
	QVERIFY(shouldDisablePowerThrottling(active));

	// Controller idempotency and state updates
	{
		QList<bool> applied;
		PowerThrottlingController controller([&applied](bool disable) {
			applied.append(disable);
			PowerThrottlingResult r;
			r.operation = disable ? PowerThrottlingResult::Operation::Disable : PowerThrottlingResult::Operation::Restore;
			r.status = disable ? PowerThrottlingResult::Status::DisabledAll : PowerThrottlingResult::Status::Restored;
			return r;
		});
		ScopedMessageCapture capture;

		QVERIFY(!controller.isDisabled());
		QVERIFY(!controller.setActive(false).has_value());
		QCOMPARE(applied.size(), qsizetype{0});

		const auto res1 = controller.setActive(true);
		QVERIFY(res1.has_value());
		QCOMPARE(res1->status, PowerThrottlingResult::Status::DisabledAll);
		QVERIFY(controller.isDisabled());

		// Duplicate true is a no-op
		QVERIFY(!controller.setActive(true).has_value());
		QCOMPARE(applied.size(), qsizetype{1});

		const auto res2 = controller.setActive(false);
		QVERIFY(res2.has_value());
		QCOMPARE(res2->status, PowerThrottlingResult::Status::Restored);
		QVERIFY(!controller.isDisabled());
		QCOMPARE(applied, (QList<bool>{true, false}));
	}

	// Failure does not flip tracked state, allowing retry; identical failures are deduplicated
	{
		int callCount = 0;
		PowerThrottlingController controller([&callCount](bool disable) {
			++callCount;
			PowerThrottlingResult r;
			r.operation = disable ? PowerThrottlingResult::Operation::Disable : PowerThrottlingResult::Operation::Restore;
			if (callCount <= 2) {
				r.status = PowerThrottlingResult::Status::Failed;
				r.error = std::uint32_t{5};
			} else if (callCount == 3) {
				r.status = PowerThrottlingResult::Status::Failed;
				r.error = std::uint32_t{6};
			} else {
				r.status = PowerThrottlingResult::Status::DisabledExecutionSpeedOnly;
				r.error = kErrorSuccess;
			}
			return r;
		});
		ScopedMessageCapture capture;

		const auto first = controller.setActive(true);
		QVERIFY(first.has_value());
		QCOMPARE(first->status, PowerThrottlingResult::Status::Failed);
		QVERIFY(!controller.isDisabled());
		QVERIFY(!controller.isPermanentlyUnsupported());
		QCOMPARE(capture.messages().size(), qsizetype{1});

		// Identical failure logs no duplicate warning
		const auto second = controller.setActive(true);
		QVERIFY(second.has_value());
		QCOMPARE(second->status, PowerThrottlingResult::Status::Failed);
		QCOMPARE(capture.messages().size(), qsizetype{1});

		// Different error code logs a new warning
		const auto third = controller.setActive(true);
		QVERIFY(third.has_value());
		QCOMPARE(third->status, PowerThrottlingResult::Status::Failed);
		QCOMPARE(capture.messages().size(), qsizetype{2});

		// Success updates state and logs normally
		const auto fourth = controller.setActive(true);
		QVERIFY(fourth.has_value());
		QCOMPARE(fourth->status, PowerThrottlingResult::Status::DisabledExecutionSpeedOnly);
		QVERIFY(controller.isDisabled());
		QCOMPARE(capture.messages().size(), qsizetype{3});
		QCOMPARE(callCount, 4);
	}

	// Unsupported latches permanently
	{
		int callCount = 0;
		PowerThrottlingController controller([&callCount](bool disable) {
			++callCount;
			PowerThrottlingResult r;
			r.operation = disable ? PowerThrottlingResult::Operation::Disable : PowerThrottlingResult::Operation::Restore;
			r.status = PowerThrottlingResult::Status::Unsupported;
			r.error = kErrorInvalidParameter;
			return r;
		});
		ScopedMessageCapture capture;

		const auto first = controller.setActive(true);
		QVERIFY(first.has_value());
		QVERIFY(controller.isPermanentlyUnsupported());
		QVERIFY(!controller.isDisabled());

		QVERIFY(!controller.setActive(true).has_value());
		QVERIFY(!controller.setActive(false).has_value());
		QCOMPARE(callCount, 1);
	}
}

#ifdef Q_OS_WIN
void WindowsPowerThrottlingTest::testNativeWindowsPowerThrottlingDisableAndRestore()
{
	const auto restoreGuard = qScopeGuard([]() {
		WindowsPowerThrottling::restoreWindowsPowerThrottling();
	});

	const PowerThrottlingResult disableRes = WindowsPowerThrottling::disableWindowsPowerThrottling();
	QVERIFY2(disableRes.status != PowerThrottlingResult::Status::Failed,
		qPrintable(QStringLiteral("disableWindowsPowerThrottling failed: error=%1 fallback=%2")
			.arg(disableRes.error).arg(disableRes.fallbackError)));

	const bool disabledOk = (disableRes.status == PowerThrottlingResult::Status::DisabledAll
		|| disableRes.status == PowerThrottlingResult::Status::DisabledExecutionSpeedOnly);
	const PowerThrottlingResult restoreRes = WindowsPowerThrottling::restoreWindowsPowerThrottling();
	QVERIFY2(restoreRes.status != PowerThrottlingResult::Status::Failed,
		qPrintable(QStringLiteral("restoreWindowsPowerThrottling failed: error=%1").arg(restoreRes.error)));
	if (disabledOk)
		QCOMPARE(restoreRes.status, PowerThrottlingResult::Status::Restored);

	const PowerThrottlingResult toggleOn = WindowsPowerThrottling::setWindowsPowerThrottlingDisabled(true);
	QVERIFY(toggleOn.status != PowerThrottlingResult::Status::Failed);
	const PowerThrottlingResult toggleOff = WindowsPowerThrottling::setWindowsPowerThrottlingDisabled(false);
	QVERIFY(toggleOff.status != PowerThrottlingResult::Status::Failed);
	if (toggleOn.status == PowerThrottlingResult::Status::DisabledAll
		|| toggleOn.status == PowerThrottlingResult::Status::DisabledExecutionSpeedOnly) {
		QCOMPARE(toggleOff.status, PowerThrottlingResult::Status::Restored);
	}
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
