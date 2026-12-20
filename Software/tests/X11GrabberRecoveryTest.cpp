/*
 * X11GrabberRecoveryTest.cpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "X11GrabberRecoveryTest.hpp"
#include "../grab/include/X11RecoveryPolicy.hpp"

#include <QtTest>
#include <cstdint>
#include <limits>

#ifdef X11_GRAB_SUPPORT
#include <QScopeGuard>
#include "../grab/include/GrabberContext.hpp"
#include "../grab/include/X11Grabber.hpp"
#endif

namespace
{

struct FakeDisplay
{
	int id = 0;
};

struct FakeXErrorEvent
{
	unsigned char error_code = 0;
	unsigned char request_code = 0;
	unsigned char minor_code = 0;
};

using FakeXErrorHandler = int (*)(FakeDisplay *, FakeXErrorEvent *);

struct FakeErrorHandlerEnv
{
	static inline FakeXErrorHandler currentHandler = nullptr;
	static inline int fallbackCalls = 0;
	static inline FakeDisplay *lastFallbackDisplay = nullptr;
	static inline unsigned char lastFallbackErrorCode = 0;

	static int defaultFallbackHandler(FakeDisplay *display, FakeXErrorEvent *event)
	{
		++fallbackCalls;
		lastFallbackDisplay = display;
		lastFallbackErrorCode = event ? event->error_code : 0;
		return 0;
	}

	static void reset()
	{
		currentHandler = &defaultFallbackHandler;
		fallbackCalls = 0;
		lastFallbackDisplay = nullptr;
		lastFallbackErrorCode = 0;
	}

	static FakeXErrorHandler setHandler(FakeXErrorHandler handler)
	{
		FakeXErrorHandler prev = currentHandler;
		currentHandler = handler;
		return prev;
	}

	static void dispatchError(FakeDisplay *display, unsigned char errorCode, unsigned char requestCode = 0, unsigned char minorCode = 0)
	{
		FakeXErrorEvent ev;
		ev.error_code = errorCode;
		ev.request_code = requestCode;
		ev.minor_code = minorCode;
		if (currentHandler) {
			currentHandler(display, &ev);
		}
	}
};

struct FakeErrorHandlerTraits
{
	using DisplayType = FakeDisplay;
	using EventType = FakeXErrorEvent;
	using HandlerType = FakeXErrorHandler;

	static HandlerType setHandler(HandlerType handler)
	{
		return FakeErrorHandlerEnv::setHandler(handler);
	}
};

using FakeScopedErrorHandler = X11Recovery::ScopedErrorHandlerGuard<FakeErrorHandlerTraits>;

#ifdef X11_GRAB_SUPPORT
class TestableX11Grabber : public X11Grabber
{
public:
	using X11Grabber::X11Grabber;
	using X11Grabber::grabScreens;
	using X11Grabber::reallocate;
	using X11Grabber::screensWithWidgets;
	using X11Grabber::isReallocationNeeded;
};
#endif

} // namespace

void X11GrabberRecoveryTest::testShmImageSizeValidationAndOverflow()
{
	std::size_t size = 12345;

	// Standard desktop sizes
	QCOMPARE(X11Recovery::computeShmImageSize(1920 * 4, 1080, size), true);
	QCOMPARE(size, static_cast<std::size_t>(1920 * 4 * 1080));

	QCOMPARE(X11Recovery::computeShmImageSize(3840 * 4, 2160, size), true);
	QCOMPARE(size, static_cast<std::size_t>(3840ULL * 4ULL * 2160ULL));

	// Padded scanline and tiny 1x1 image
	QCOMPARE(X11Recovery::computeShmImageSize(7744, 1080, size), true);
	QCOMPARE(size, static_cast<std::size_t>(7744ULL * 1080ULL));
	QCOMPARE(X11Recovery::computeShmImageSize(4, 1, size), true);
	QCOMPARE(size, static_cast<std::size_t>(4));

	// Non-positive dimensions or stride must fail and zero outSize
	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(0, 1080, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(-7680, 1080, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(7680, 0, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(7680, -1080, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(-1, -1, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	// Simulated 32-bit size_t overflow boundary (0xFFFFFFFF)
	constexpr std::size_t kMax32 = 0xFFFFFFFFu;
	size = 99;
	QCOMPARE(X11Recovery::computeShmImageSize(65536, 65536, size, kMax32), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	// Exact fit on 32-bit boundary: 65535 * 65537 == 2^32 - 1
	QCOMPARE(X11Recovery::computeShmImageSize(65535, 65537, size, kMax32), true);
	QCOMPARE(size, kMax32);

	// Stride alone exceeding maxBytes
	QCOMPARE(X11Recovery::computeShmImageSize(static_cast<std::int64_t>(kMax32) + 1, 1, size, kMax32), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	// Zero maxBytes
	QCOMPARE(X11Recovery::computeShmImageSize(4, 1, size, 0), false);
	QCOMPARE(size, static_cast<std::size_t>(0));

	// 64-bit multiplication overflow
	const std::int64_t maxInt64 = (std::numeric_limits<std::int64_t>::max)();
	QCOMPARE(X11Recovery::computeShmImageSize(maxInt64, 3, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));
	QCOMPARE(X11Recovery::computeShmImageSize(static_cast<std::int64_t>(1) << 33, static_cast<std::int64_t>(1) << 32, size), false);
	QCOMPARE(size, static_cast<std::size_t>(0));
}

void X11GrabberRecoveryTest::testScreenDimensionAndIndexValidation()
{
	QCOMPARE(X11Recovery::isValidScreenDimensions(1920, 1080), true);
	QCOMPARE(X11Recovery::isValidScreenDimensions(1, 1), true);
	QCOMPARE(X11Recovery::isValidScreenDimensions(0, 1080), false);
	QCOMPARE(X11Recovery::isValidScreenDimensions(1920, 0), false);
	QCOMPARE(X11Recovery::isValidScreenDimensions(-1920, 1080), false);
	QCOMPARE(X11Recovery::isValidScreenDimensions(1920, -1080), false);

	QCOMPARE(X11Recovery::isValidScreenIndex(0, 1), true);
	QCOMPARE(X11Recovery::isValidScreenIndex(0, 2), true);
	QCOMPARE(X11Recovery::isValidScreenIndex(1, 2), true);
	QCOMPARE(X11Recovery::isValidScreenIndex(2, 2), false);
	QCOMPARE(X11Recovery::isValidScreenIndex(-1, 2), false);
	QCOMPARE(X11Recovery::isValidScreenIndex(0, 0), false);
	QCOMPARE(X11Recovery::isValidScreenIndex(0, -1), false);
}

void X11GrabberRecoveryTest::testShmIdAndShmAtSentinelValidation()
{
	// shmget returns -1 on error; any non-negative ID (including 0) is valid
	QCOMPARE(X11Recovery::isValidShmId(0), true);
	QCOMPARE(X11Recovery::isValidShmId(42), true);
	QCOMPARE(X11Recovery::isValidShmId((std::numeric_limits<int>::max)()), true);
	QCOMPARE(X11Recovery::isValidShmId(-1), false);
	QCOMPARE(X11Recovery::isValidShmId(-100), false);
	QCOMPARE(X11Recovery::isValidShmId((std::numeric_limits<int>::min)()), false);

	// shmat returns (void*)-1 on error; never treat (void*)-1 or nullptr as valid
	const void *const shmAtErrorVoid = reinterpret_cast<const void *>(static_cast<std::uintptr_t>(-1));
	const char *const shmAtErrorChar = reinterpret_cast<const char *>(static_cast<std::uintptr_t>(-1));
	QCOMPARE(X11Recovery::isValidShmAddr(shmAtErrorVoid), false);
	QCOMPARE(X11Recovery::isValidShmAddr(shmAtErrorChar), false);
	QCOMPARE(X11Recovery::isValidShmAddr(nullptr), false);

	char validBuf[16] = {};
	QCOMPARE(X11Recovery::isValidShmAddr(validBuf), true);
}

void X11GrabberRecoveryTest::testXShmOperationResultChecks()
{
	// Both XShmAttach and XShmGetImage require non-zero return status AND no X protocol error
	QCOMPARE(X11Recovery::isXShmAttachSucceeded(1, false), true);
	QCOMPARE(X11Recovery::isXShmAttachSucceeded(0, false), false);
	QCOMPARE(X11Recovery::isXShmAttachSucceeded(1, true), false);
	QCOMPARE(X11Recovery::isXShmAttachSucceeded(0, true), false);

	QCOMPARE(X11Recovery::isXShmGetImageSucceeded(1, false), true);
	QCOMPARE(X11Recovery::isXShmGetImageSucceeded(0, false), false);
	QCOMPARE(X11Recovery::isXShmGetImageSucceeded(1, true), false);
	QCOMPARE(X11Recovery::isXShmGetImageSucceeded(0, true), false);
}

void X11GrabberRecoveryTest::testRetryBackoffPolicy()
{
	// Reallocate backoff: 500 -> 1000 -> 2000 -> 4000 -> 5000 (capped)
	X11Recovery::RetryBackoff reallocBackoff(
		X11Recovery::kReallocateInitialBackoffMs,
		X11Recovery::kReallocateMaxBackoffMs);

	QCOMPARE(reallocBackoff.currentDelayMs(), 0ULL);
	QCOMPARE(reallocBackoff.canAttempt(0ULL), true);

	// Failure at timestamp 0 must still engage backoff (no zero-sentinel bug)
	reallocBackoff.recordFailure(0ULL);
	QCOMPARE(reallocBackoff.currentDelayMs(), 500ULL);
	QCOMPARE(reallocBackoff.canAttempt(0ULL), false);
	QCOMPARE(reallocBackoff.canAttempt(499ULL), false);
	QCOMPARE(reallocBackoff.canAttempt(500ULL), true);

	// 2nd failure -> 1000ms
	reallocBackoff.recordFailure(500ULL);
	QCOMPARE(reallocBackoff.currentDelayMs(), 1000ULL);
	QCOMPARE(reallocBackoff.canAttempt(1499ULL), false);
	QCOMPARE(reallocBackoff.canAttempt(1500ULL), true);

	// 3rd failure -> 2000ms
	reallocBackoff.recordFailure(1500ULL);
	QCOMPARE(reallocBackoff.currentDelayMs(), 2000ULL);
	QCOMPARE(reallocBackoff.canAttempt(3499ULL), false);
	QCOMPARE(reallocBackoff.canAttempt(3500ULL), true);

	// 4th failure -> 4000ms
	reallocBackoff.recordFailure(3500ULL);
	QCOMPARE(reallocBackoff.currentDelayMs(), 4000ULL);

	// 5th+ failure -> capped at 5000ms
	reallocBackoff.recordFailure(7500ULL);
	QCOMPARE(reallocBackoff.currentDelayMs(), 5000ULL);
	QCOMPARE(reallocBackoff.canAttempt(12499ULL), false);
	QCOMPARE(reallocBackoff.canAttempt(12500ULL), true);

	// Clock moving backwards must not underflow
	QCOMPARE(reallocBackoff.canAttempt(100ULL), false);

	// Reset restores immediate retry
	reallocBackoff.reset();
	QCOMPARE(reallocBackoff.failureCount, 0u);
	QCOMPARE(reallocBackoff.currentDelayMs(), 0ULL);
	QCOMPARE(reallocBackoff.canAttempt(0ULL), true);

	// Display open backoff: 1000 -> 2000 -> 4000 -> 5000 (capped)
	X11Recovery::RetryBackoff displayBackoff(
		X11Recovery::kDisplayOpenInitialBackoffMs,
		X11Recovery::kDisplayOpenMaxBackoffMs);
	displayBackoff.recordFailure(100ULL);
	QCOMPARE(displayBackoff.currentDelayMs(), 1000ULL);
	displayBackoff.recordFailure(1100ULL);
	QCOMPARE(displayBackoff.currentDelayMs(), 2000ULL);
	displayBackoff.recordFailure(3100ULL);
	QCOMPARE(displayBackoff.currentDelayMs(), 4000ULL);
	displayBackoff.recordFailure(7100ULL);
	QCOMPARE(displayBackoff.currentDelayMs(), 5000ULL);

	// Saturation & degenerate parameter guards
	X11Recovery::RetryBackoff saturated(500ULL, 5000ULL);
	saturated.failureCount = (std::numeric_limits<std::uint32_t>::max)();
	saturated.recordFailure(1000ULL);
	QCOMPARE(saturated.failureCount, (std::numeric_limits<std::uint32_t>::max)());
	QCOMPARE(saturated.currentDelayMs(), 5000ULL);

	X11Recovery::RetryBackoff zeroInitial(0ULL, 5000ULL);
	zeroInitial.failureCount = (std::numeric_limits<std::uint32_t>::max)();
	QCOMPARE(zeroInitial.currentDelayMs(), 0ULL);

	X11Recovery::RetryBackoff clampedInitial(10000ULL, 5000ULL);
	clampedInitial.recordFailure(10ULL);
	QCOMPARE(clampedInitial.currentDelayMs(), 5000ULL);
}

void X11GrabberRecoveryTest::testGrabFailureBackoffAndEmptyReallocPolicy()
{
	// Single transient XShmGetImage BadMatch (e.g. XRandR resize race) retries on the very next tick
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(0), false);
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(1), false);
	// Persistent consecutive grab failures engage backoff to avoid 60 Hz SHM thrashing
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(2), true);
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(10), true);

	X11Recovery::RetryBackoff backoff(500ULL, 5000ULL);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(false, backoff, 1000ULL), false);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, 1000ULL), true);

	backoff.recordFailure(1000ULL);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, 1200ULL), false);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, 1500ULL), true);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(false, backoff, 1500ULL), false);
}

void X11GrabberRecoveryTest::testScopedErrorHandlerGuard()
{
	FakeErrorHandlerEnv::reset();
	FakeDisplay dpyA{ 1 };
	FakeDisplay dpyB{ 2 };
	FakeDisplay dpyOther{ 3 };

	QVERIFY(FakeErrorHandlerEnv::currentHandler == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// Single scope captures error for matching display and restores previous handler on exit
	{
		FakeScopedErrorHandler guard(&dpyA);
		QCOMPARE(guard.hadError(), false);

		FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadMatch*/ 8, 130, 4);
		QCOMPARE(guard.hadError(), true);
		QCOMPARE(guard.errorCode(), static_cast<unsigned char>(8));
		QCOMPARE(guard.requestCode(), static_cast<unsigned char>(130));
		QCOMPARE(guard.minorCode(), static_cast<unsigned char>(4));
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 0);

		// First error is preserved if a second error arrives in the same scope
		FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadDrawable*/ 9, 130, 5);
		QCOMPARE(guard.errorCode(), static_cast<unsigned char>(8));
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 0);

		// Errors on an unrelated display are forwarded to the previous handler
		FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadWindow*/ 3, 10, 0);
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 1);
		QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay, &dpyOther);
		QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode, static_cast<unsigned char>(3));
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// Nested scopes for distinct displays route cleanly without infinite recursion
	FakeErrorHandlerEnv::reset();
	{
		FakeScopedErrorHandler outer(&dpyA);
		{
			FakeScopedErrorHandler inner(&dpyB);

			FakeErrorHandlerEnv::dispatchError(&dpyB, /*BadAccess*/ 10, 130, 1);
			QCOMPARE(inner.hadError(), true);
			QCOMPARE(inner.errorCode(), static_cast<unsigned char>(10));
			QCOMPARE(outer.hadError(), false);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 0);

			// Error for outer's display while inner is active routes to outer, not infinite recursion
			FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadMatch*/ 8, 130, 4);
			QCOMPARE(outer.hadError(), true);
			QCOMPARE(outer.errorCode(), static_cast<unsigned char>(8));
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 0);

			// Error for completely unrelated display still reaches original fallback handler
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadAlloc*/ 11, 53, 0);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls, 1);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay, &dpyOther);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode, static_cast<unsigned char>(11));
		}
		QCOMPARE(outer.hadError(), true);
		QCOMPARE(outer.errorCode(), static_cast<unsigned char>(8));
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler == &FakeErrorHandlerEnv::defaultFallbackHandler);
}

#ifdef X11_GRAB_SUPPORT
void X11GrabberRecoveryTest::testRealX11GrabberWithoutDisplay()
{
	const bool hadDisplay = qEnvironmentVariableIsSet("DISPLAY");
	const QByteArray savedDisplay = qgetenv("DISPLAY");
	auto restoreDisplay = qScopeGuard([hadDisplay, savedDisplay]() {
		if (hadDisplay) {
			qputenv("DISPLAY", savedDisplay);
		} else {
			qunsetenv("DISPLAY");
		}
	});

	for (const bool useEmptyString : { false, true }) {
		if (useEmptyString) {
			qputenv("DISPLAY", QByteArray());
		} else {
			qunsetenv("DISPLAY");
		}

		QList<GrabWidget *> widgets;
		QList<QRgb> grabResult;
		GrabberContext context;
		context.grabWidgets = &widgets;
		context.grabResult = &grabResult;

		TestableX11Grabber grabber(nullptr, &context);
		QCOMPARE(QString::fromLatin1(grabber.name()), QStringLiteral("X11Grabber"));

		// screensWithWidgets must fail gracefully without crashing when DISPLAY is unavailable
		QList<ScreenInfo> screens;
		QCOMPARE(grabber.screensWithWidgets(&screens, widgets), &screens);
		QVERIFY(screens.isEmpty());

		ScreenInfo fakeScreen;
		fakeScreen.handle = reinterpret_cast<void *>(static_cast<std::intptr_t>(0));
		fakeScreen.rect = QRect(0, 0, 1920, 1080);

		// Null display must safely suppress reallocation and reject direct reallocate/grabScreens
		QCOMPARE(grabber.isReallocationNeeded({ fakeScreen }), false);
		QCOMPARE(grabber.reallocate({}), false);
		QCOMPARE(grabber.reallocate({ fakeScreen }), false);
		QCOMPARE(grabber.grabScreens(), GrabResultError);

		// Repeated grab() ticks during backoff emit GrabResultError safely without crashing
		QList<GrabResult> emittedResults;
		QObject::connect(&grabber, &GrabberBase::frameGrabAttempted, &grabber, [&emittedResults](GrabResult result) {
			emittedResults.append(result);
		});
		grabber.grab();
		grabber.grab();
		grabber.grab();
		QCOMPARE(emittedResults.size(), 3);
		for (GrabResult result : emittedResults) {
			QCOMPARE(result, GrabResultError);
		}

		// startGrabbing() resets backoff and stopGrabbing() halts cleanly before destruction
		grabber.setGrabInterval(50);
		grabber.startGrabbing();
		QCOMPARE(grabber.isGrabbingStarted(), true);
		grabber.grab();
		QCOMPARE(emittedResults.size(), 4);
		QCOMPARE(emittedResults.last(), GrabResultError);
		grabber.stopGrabbing();
		QCOMPARE(grabber.isGrabbingStarted(), false);
	}
}
#endif
