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
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>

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
	static inline std::atomic<FakeXErrorHandler> currentHandler{ nullptr };
	static inline std::atomic<int> fallbackCalls{ 0 };
	static inline std::atomic<FakeDisplay *> lastFallbackDisplay{ nullptr };
	static inline std::atomic<unsigned char> lastFallbackErrorCode{ 0 };

	static inline std::atomic<int> customHandlerCalls{ 0 };
	static inline std::atomic<FakeDisplay *> lastCustomDisplay{ nullptr };
	static inline std::atomic<unsigned char> lastCustomErrorCode{ 0 };
	static inline std::atomic<bool> customHandlerInstallNestedGuard{ false };
	static inline std::atomic<FakeXErrorHandler> chainingNextHandler{ nullptr };
	static inline std::atomic<int> chainingHandlerCalls{ 0 };
	static inline std::atomic<FakeXErrorHandler> chainingNextHandler2{ nullptr };
	static inline std::atomic<int> chainingHandler2Calls{ 0 };

	static int defaultFallbackHandler(FakeDisplay *display, FakeXErrorEvent *event)
	{
		fallbackCalls.fetch_add(1);
		lastFallbackDisplay.store(display);
		lastFallbackErrorCode.store(event ? event->error_code : 0);
		return 0;
	}

	static int interveningCustomHandler(FakeDisplay *display, FakeXErrorEvent *event);

	static int chainingInterveningHandler(FakeDisplay *display, FakeXErrorEvent *event)
	{
		chainingHandlerCalls.fetch_add(1);
		FakeXErrorHandler next = chainingNextHandler.load();
		if (next) {
			return next(display, event);
		}
		return 0;
	}

	static int chainingInterveningHandler2(FakeDisplay *display, FakeXErrorEvent *event)
	{
		chainingHandler2Calls.fetch_add(1);
		FakeXErrorHandler next = chainingNextHandler2.load();
		if (next) {
			return next(display, event);
		}
		return 0;
	}

	static void reset()
	{
		currentHandler.store(&defaultFallbackHandler);
		fallbackCalls.store(0);
		lastFallbackDisplay.store(nullptr);
		lastFallbackErrorCode.store(0);
		customHandlerCalls.store(0);
		lastCustomDisplay.store(nullptr);
		lastCustomErrorCode.store(0);
		customHandlerInstallNestedGuard.store(false);
		chainingNextHandler.store(nullptr);
		chainingHandlerCalls.store(0);
		chainingNextHandler2.store(nullptr);
		chainingHandler2Calls.store(0);
	}

	static FakeXErrorHandler setHandler(FakeXErrorHandler handler)
	{
		return currentHandler.exchange(handler);
	}

	static void dispatchError(FakeDisplay *display, unsigned char errorCode, unsigned char requestCode = 0, unsigned char minorCode = 0)
	{
		FakeXErrorEvent ev;
		ev.error_code = errorCode;
		ev.request_code = requestCode;
		ev.minor_code = minorCode;
		FakeXErrorHandler handler = currentHandler.load();
		if (handler) {
			handler(display, &ev);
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

int FakeErrorHandlerEnv::interveningCustomHandler(FakeDisplay *display, FakeXErrorEvent *event)
{
	customHandlerCalls.fetch_add(1);
	lastCustomDisplay.store(display);
	lastCustomErrorCode.store(event ? event->error_code : 0);
	if (customHandlerInstallNestedGuard.load()) {
		// Verifies the guard mutex is NOT held when invoking fallback():
		// constructing another guard inside the callback must not deadlock.
		FakeDisplay callbackDisplay{ 99 };
		FakeScopedErrorHandler reentrantGuard(&callbackDisplay);
		Q_UNUSED(reentrantGuard);
	}
	return 0;
}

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

void X11GrabberRecoveryTest::testArgbImageLayoutValidation()
{
	// Valid 32bpp exact stride and padded 4-byte-aligned stride
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, 1920 * 4), true);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, 1920 * 4 + 64), true);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1, 1, 32, 4), true);

	// Invalid dimensions
	QCOMPARE(X11Recovery::isValidArgbImageLayout(0, 1080, 32, 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 0, 32, 1920 * 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(-1920, 1080, 32, 1920 * 4), false);

	// Non-32bpp formats must be rejected for BufferFormatArgb
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 16, 1920 * 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 24, 1920 * 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 8, 1920 * 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 0, 1920 * 4), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, -32, 1920 * 4), false);

	// Unaligned or non-positive bytes_per_line
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, 0), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, -7680), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, 1920 * 4 + 2), false);
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1, 1, 32, 3), false);

	// Scanline shorter than width * 4
	QCOMPARE(X11Recovery::isValidArgbImageLayout(1920, 1080, 32, 1920 * 4 - 4), false);

	// Overflow-safe check for width = INT_MAX (width * 4 exceeds INT_MAX)
	const int maxInt = (std::numeric_limits<int>::max)();
	QCOMPARE(X11Recovery::isValidArgbImageLayout(maxInt, 1, 32, maxInt - (maxInt % 4)), false);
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

	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 0 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 0 }), true);

	// Failure at timestamp 0 must still engage backoff (no zero-sentinel bug)
	reallocBackoff.recordFailure(std::uint64_t{ 0 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 500 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 0 }), false);
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 499 }), false);
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 500 }), true);

	// 2nd failure -> 1000ms
	reallocBackoff.recordFailure(std::uint64_t{ 500 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 1000 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 1499 }), false);
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 1500 }), true);

	// 3rd failure -> 2000ms
	reallocBackoff.recordFailure(std::uint64_t{ 1500 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 2000 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 3499 }), false);
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 3500 }), true);

	// 4th failure -> 4000ms
	reallocBackoff.recordFailure(std::uint64_t{ 3500 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 4000 });

	// 5th+ failure -> capped at 5000ms
	reallocBackoff.recordFailure(std::uint64_t{ 7500 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 5000 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 12499 }), false);
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 12500 }), true);

	// Clock moving backwards must not underflow
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 100 }), false);

	// Reset restores immediate retry
	reallocBackoff.reset();
	QCOMPARE(reallocBackoff.failureCount, std::uint32_t{ 0 });
	QCOMPARE(reallocBackoff.currentDelayMs(), std::uint64_t{ 0 });
	QCOMPARE(reallocBackoff.canAttempt(std::uint64_t{ 0 }), true);

	// Display open backoff: 1000 -> 2000 -> 4000 -> 5000 (capped)
	X11Recovery::RetryBackoff displayBackoff(
		X11Recovery::kDisplayOpenInitialBackoffMs,
		X11Recovery::kDisplayOpenMaxBackoffMs);
	displayBackoff.recordFailure(std::uint64_t{ 100 });
	QCOMPARE(displayBackoff.currentDelayMs(), std::uint64_t{ 1000 });
	displayBackoff.recordFailure(std::uint64_t{ 1100 });
	QCOMPARE(displayBackoff.currentDelayMs(), std::uint64_t{ 2000 });
	displayBackoff.recordFailure(std::uint64_t{ 3100 });
	QCOMPARE(displayBackoff.currentDelayMs(), std::uint64_t{ 4000 });
	displayBackoff.recordFailure(std::uint64_t{ 7100 });
	QCOMPARE(displayBackoff.currentDelayMs(), std::uint64_t{ 5000 });

	// Saturation & degenerate parameter guards
	X11Recovery::RetryBackoff saturated(std::uint64_t{ 500 }, std::uint64_t{ 5000 });
	saturated.failureCount = (std::numeric_limits<std::uint32_t>::max)();
	saturated.recordFailure(std::uint64_t{ 1000 });
	QCOMPARE(saturated.failureCount, (std::numeric_limits<std::uint32_t>::max)());
	QCOMPARE(saturated.currentDelayMs(), std::uint64_t{ 5000 });

	X11Recovery::RetryBackoff zeroInitial(std::uint64_t{ 0 }, std::uint64_t{ 5000 });
	zeroInitial.failureCount = (std::numeric_limits<std::uint32_t>::max)();
	QCOMPARE(zeroInitial.currentDelayMs(), std::uint64_t{ 0 });

	X11Recovery::RetryBackoff clampedInitial(std::uint64_t{ 10000 }, std::uint64_t{ 5000 });
	clampedInitial.recordFailure(std::uint64_t{ 10 });
	QCOMPARE(clampedInitial.currentDelayMs(), std::uint64_t{ 5000 });
}

void X11GrabberRecoveryTest::testGrabFailureBackoffAndEmptyReallocPolicy()
{
	// Single transient XShmGetImage BadMatch (e.g. XRandR resize race) retries on the very next tick
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(0), false);
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(1), false);
	// Persistent consecutive grab failures engage backoff to avoid 60 Hz SHM thrashing
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(2), true);
	QCOMPARE(X11Recovery::shouldApplyGrabFailureBackoff(10), true);

	X11Recovery::RetryBackoff backoff(std::uint64_t{ 500 }, std::uint64_t{ 5000 });
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(false, backoff, std::uint64_t{ 1000 }), false);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, std::uint64_t{ 1000 }), true);

	backoff.recordFailure(std::uint64_t{ 1000 });
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, std::uint64_t{ 1200 }), false);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(true, backoff, std::uint64_t{ 1500 }), true);
	QCOMPARE(X11Recovery::shouldAttemptReallocateWhenEmpty(false, backoff, std::uint64_t{ 1500 }), false);
}

void X11GrabberRecoveryTest::testScopedErrorHandlerGuard()
{
	FakeErrorHandlerEnv::reset();
	FakeDisplay dpyA{ 1 };
	FakeDisplay dpyB{ 2 };
	FakeDisplay dpyOther{ 3 };

	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// Single scope captures error for matching display and restores previous handler on exit
	{
		FakeScopedErrorHandler guard(&dpyA);
		QCOMPARE(guard.hadError(), false);

		FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadMatch*/ 8, 130, 4);
		QCOMPARE(guard.hadError(), true);
		QCOMPARE(guard.errorCode(), static_cast<unsigned char>(8));
		QCOMPARE(guard.requestCode(), static_cast<unsigned char>(130));
		QCOMPARE(guard.minorCode(), static_cast<unsigned char>(4));
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

		// First error is preserved if a second error arrives in the same scope
		FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadDrawable*/ 9, 130, 5);
		QCOMPARE(guard.errorCode(), static_cast<unsigned char>(8));
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

		// Errors on an unrelated display are forwarded to the previous handler
		FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadWindow*/ 3, 10, 0);
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
		QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay.load(), &dpyOther);
		QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(3));
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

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
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

			// Error for outer's display while inner is active routes to outer, not infinite recursion
			FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadMatch*/ 8, 130, 4);
			QCOMPARE(outer.hadError(), true);
			QCOMPARE(outer.errorCode(), static_cast<unsigned char>(8));
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

			// Error for completely unrelated display still reaches original fallback handler
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadAlloc*/ 11, 53, 0);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay.load(), &dpyOther);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(11));
		}
		QCOMPARE(outer.hadError(), true);
		QCOMPARE(outer.errorCode(), static_cast<unsigned char>(8));
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);
}

void X11GrabberRecoveryTest::testScopedErrorHandlerInterveningAndConcurrent()
{
	FakeDisplay dpyA{ 1 };
	FakeDisplay dpyB{ 2 };
	FakeDisplay dpyOther{ 3 };

	// 1. Intervening custom handler between outer and inner guards must be respected
	//    on unmatched displays, invoked WITHOUT holding the guard mutex (reentrant guard
	//    inside callback must not deadlock), and restored when inner exits.
	FakeErrorHandlerEnv::reset();
	FakeErrorHandlerEnv::customHandlerInstallNestedGuard.store(true);
	{
		FakeScopedErrorHandler outer(&dpyA);
		FakeXErrorHandler beforeCustom = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::interveningCustomHandler);
		{
			FakeScopedErrorHandler inner(&dpyB);

			// Unmatched display error must go to the intervening custom handler, NOT defaultFallbackHandler
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadValue*/ 2, 130, 1);
			QCOMPARE(FakeErrorHandlerEnv::customHandlerCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::lastCustomDisplay.load(), &dpyOther);
			QCOMPARE(FakeErrorHandlerEnv::lastCustomErrorCode.load(), static_cast<unsigned char>(2));
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

			// Matching outer display still routes to outer
			FakeErrorHandlerEnv::dispatchError(&dpyA, /*BadMatch*/ 8, 130, 4);
			QCOMPARE(outer.hadError(), true);
			QCOMPARE(outer.errorCode(), static_cast<unsigned char>(8));
			QCOMPARE(FakeErrorHandlerEnv::customHandlerCalls.load(), 1);
		}
		// Inner exit must restore the intervening custom handler
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::interveningCustomHandler);
		// External code uninstalls its custom handler before outer exits
		FakeErrorHandlerEnv::setHandler(beforeCustom);
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 2. Out-of-order destruction (G1 destroyed while G2 is still active) must keep
	//    the guard handler installed for G2 and restore defaultFallbackHandler only
	//    once G2 also exits.
	FakeErrorHandlerEnv::reset();
	{
		auto g1 = std::make_unique<FakeScopedErrorHandler>(&dpyA);
		auto g2 = std::make_unique<FakeScopedErrorHandler>(&dpyB);

		g1.reset(); // Destroy G1 first!
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() != &FakeErrorHandlerEnv::defaultFallbackHandler);

		// G2 must still intercept errors for dpyB
		FakeErrorHandlerEnv::dispatchError(&dpyB, /*BadMatch*/ 8, 130, 4);
		QCOMPARE(g2->hadError(), true);
		QCOMPARE(g2->errorCode(), static_cast<unsigned char>(8));
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 0);

		// Unmatched display must still forward to defaultFallbackHandler
		FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadWindow*/ 3, 10, 0);
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);

		g2.reset();
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 3. Concurrent guards on two threads must not block each other while active
	//    (proving the mutex is not held across guard lifetimes) and must cleanly
	//    restore defaultFallbackHandler after both threads finish.
	FakeErrorHandlerEnv::reset();
	std::atomic<bool> thread1Active{ false };
	std::atomic<bool> thread2Active{ false };
	std::atomic<bool> thread1Ok{ false };
	std::atomic<bool> thread2Ok{ false };

	std::thread t1([&]() {
		FakeDisplay t1Display{ 101 };
		FakeScopedErrorHandler guard(&t1Display);
		thread1Active.store(true);
		while (!thread2Active.load()) {
			std::this_thread::yield();
		}
		FakeErrorHandlerEnv::dispatchError(&t1Display, /*BadMatch*/ 8, 130, 4);
		thread1Ok.store(guard.hadError() && guard.errorCode() == static_cast<unsigned char>(8));
	});

	std::thread t2([&]() {
		FakeDisplay t2Display{ 102 };
		while (!thread1Active.load()) {
			std::this_thread::yield();
		}
		// If t1 held a mutex across guard lifetime, constructing guard here would deadlock!
		FakeScopedErrorHandler guard(&t2Display);
		thread2Active.store(true);
		FakeErrorHandlerEnv::dispatchError(&t2Display, /*BadAccess*/ 10, 130, 1);
		thread2Ok.store(guard.hadError() && guard.errorCode() == static_cast<unsigned char>(10));
	});

	t1.join();
	t2.join();

	QCOMPARE(thread1Ok.load(), true);
	QCOMPARE(thread2Ok.load(), true);
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 4. Chaining intervening custom handler (calls prev == &handleError) must NOT recurse
	//    infinitely; re-entry must skip the active fallback and chain through to defaultFallbackHandler.
	FakeErrorHandlerEnv::reset();
	{
		FakeScopedErrorHandler outer(&dpyA);
		FakeXErrorHandler prev = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::chainingInterveningHandler);
		FakeErrorHandlerEnv::chainingNextHandler.store(prev);
		{
			FakeScopedErrorHandler inner(&dpyB);
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadDrawable*/ 9, 130, 4);
			QCOMPARE(FakeErrorHandlerEnv::chainingHandlerCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay.load(), &dpyOther);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(9));
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::chainingInterveningHandler);
		FakeErrorHandlerEnv::setHandler(prev);
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 5. Out-of-order teardown with a concurrent 3rd guard outliving an inner guard that
	//    replaced an intervening handler must keep guard handling active until the 3rd guard exits.
	FakeErrorHandlerEnv::reset();
	FakeDisplay dpyC{ 3 };
	{
		FakeScopedErrorHandler outer(&dpyA);
		FakeXErrorHandler beforeCustom = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::interveningCustomHandler);
		auto inner = std::make_unique<FakeScopedErrorHandler>(&dpyB);
		auto concurrent = std::make_unique<FakeScopedErrorHandler>(&dpyC);

		inner.reset();
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() != &FakeErrorHandlerEnv::interveningCustomHandler);
		FakeErrorHandlerEnv::dispatchError(&dpyC, /*BadMatch*/ 8, 130, 4);
		QCOMPARE(concurrent->hadError(), true);
		QCOMPARE(concurrent->errorCode(), static_cast<unsigned char>(8));

		concurrent.reset();
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::interveningCustomHandler);
		FakeErrorHandlerEnv::setHandler(beforeCustom);
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 6. Two-level nested chaining intervening handlers (H2 -> handleError -> H1 -> handleError -> default)
	//    must unwind cleanly without H2 <-> H1 mutual recursion.
	FakeErrorHandlerEnv::reset();
	{
		FakeScopedErrorHandler outer(&dpyA);
		FakeXErrorHandler prev1 = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::chainingInterveningHandler);
		FakeErrorHandlerEnv::chainingNextHandler.store(prev1);
		{
			FakeScopedErrorHandler middle(&dpyB);
			FakeXErrorHandler prev2 = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::chainingInterveningHandler2);
			FakeErrorHandlerEnv::chainingNextHandler2.store(prev2);
			{
				FakeScopedErrorHandler inner(&dpyC);
				FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadWindow*/ 3, 130, 4);
				QCOMPARE(FakeErrorHandlerEnv::chainingHandler2Calls.load(), 1);
				QCOMPARE(FakeErrorHandlerEnv::chainingHandlerCalls.load(), 1);
				QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
				QCOMPARE(FakeErrorHandlerEnv::lastFallbackDisplay.load(), &dpyOther);
				QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(3));
			}
			QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::chainingInterveningHandler2);
			FakeErrorHandlerEnv::setHandler(prev2);
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::chainingInterveningHandler);
		FakeErrorHandlerEnv::setHandler(prev1);
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 7. A null intervening handler must not suppress forwarding to s_baseHandler,
	//    and an externally installed handler active when a guard exits must not be clobbered.
	FakeErrorHandlerEnv::reset();
	{
		FakeScopedErrorHandler outer(&dpyA);
		FakeXErrorHandler beforeNull = FakeErrorHandlerEnv::setHandler(nullptr);
		{
			FakeScopedErrorHandler inner(&dpyB);
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadDrawable*/ 9, 130, 1);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(9));
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == nullptr);
		FakeErrorHandlerEnv::setHandler(beforeNull);
	}
	QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);

	// 8. Preserving an external handler on ~G1 must NOT allow a subsequent G2 to overwrite
	//    s_baseHandler with H_ext: once H_ext uninstalls and restores extPrev (&handleError),
	//    errors must reach defaultFallbackHandler (not unregistered H_ext) and G3/~G3 must
	//    restore defaultFallbackHandler cleanly.
	FakeErrorHandlerEnv::reset();
	{
		FakeXErrorHandler extPrev = nullptr;
		{
			FakeScopedErrorHandler g1(&dpyA);
			extPrev = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::interveningCustomHandler);
		}
		// H_ext must remain installed after ~G1().
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::interveningCustomHandler);

		// A subsequent guard G2 entering while H_ext is still active must preserve both H_ext and s_baseHandler.
		{
			FakeScopedErrorHandler g2(&dpyB);
			FakeErrorHandlerEnv::dispatchError(&dpyB, /*BadMatch*/ 8, 130, 4);
			QCOMPARE(g2.hadError(), true);
			QCOMPARE(g2.errorCode(), static_cast<unsigned char>(8));
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::interveningCustomHandler);

		// External scope exits and restores extPrev (&handleError).
		FakeErrorHandlerEnv::setHandler(extPrev);

		// Subsequent errors must reach defaultFallbackHandler, NOT unregistered interveningCustomHandler.
		FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadWindow*/ 3, 10, 0);
		QCOMPARE(FakeErrorHandlerEnv::customHandlerCalls.load(), 0);
		QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
		QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(3));

		// G3 / ~G3 must restore defaultFallbackHandler cleanly and heal steady state.
		{
			FakeScopedErrorHandler g3(&dpyC);
			QCOMPARE(g3.hadError(), false);
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);
	}

	// 9. Same overlapping external scope where H_ext chains to extPrev (&handleError):
	//    while G2 is active, an unmatched error must chain H_ext -> handleError -> defaultFallbackHandler
	//    (not get dropped), and teardown must heal cleanly back to defaultFallbackHandler.
	FakeErrorHandlerEnv::reset();
	{
		FakeXErrorHandler extPrev = nullptr;
		{
			FakeScopedErrorHandler g1(&dpyA);
			extPrev = FakeErrorHandlerEnv::setHandler(&FakeErrorHandlerEnv::chainingInterveningHandler);
			FakeErrorHandlerEnv::chainingNextHandler.store(extPrev);
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::chainingInterveningHandler);
		{
			FakeScopedErrorHandler g2(&dpyB);
			FakeErrorHandlerEnv::dispatchError(&dpyOther, /*BadAccess*/ 10, 130, 1);
			QCOMPARE(FakeErrorHandlerEnv::chainingHandlerCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::fallbackCalls.load(), 1);
			QCOMPARE(FakeErrorHandlerEnv::lastFallbackErrorCode.load(), static_cast<unsigned char>(10));
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::chainingInterveningHandler);
		FakeErrorHandlerEnv::setHandler(extPrev);
		{
			FakeScopedErrorHandler g3(&dpyC);
			QCOMPARE(g3.hadError(), false);
		}
		QVERIFY(FakeErrorHandlerEnv::currentHandler.load() == &FakeErrorHandlerEnv::defaultFallbackHandler);
	}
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
		QList<GrabResult> emittedResults;

		TestableX11Grabber grabber(nullptr, &context);
		QCOMPARE(QString::fromLatin1(grabber.name()), QStringLiteral("X11Grabber"));

		// screensWithWidgets must fail gracefully without crashing when DISPLAY is unavailable
		QList<ScreenInfo> screens;
		QCOMPARE(grabber.screensWithWidgets(&screens, widgets), &screens);
		QVERIFY(screens.isEmpty());

		ScreenInfo fakeScreen;
		fakeScreen.handle = reinterpret_cast<void *>(static_cast<std::intptr_t>(0));
		fakeScreen.rect = QRect(0, 0, 1920, 1080);

		// Empty screen list and null display must safely suppress reallocation and reject direct calls
		QCOMPARE(grabber.isReallocationNeeded({}), false);
		QCOMPARE(grabber.isReallocationNeeded({ fakeScreen }), false);
		QCOMPARE(grabber.reallocate({}), false);
		QCOMPARE(grabber.reallocate({ fakeScreen }), false);
		QCOMPARE(grabber.grabScreens(), GrabResultError);

		// Repeated grab() ticks during backoff emit GrabResultError safely without crashing
		QObject::connect(&grabber, &GrabberBase::frameGrabAttempted, &grabber, [&emittedResults](GrabResult result) {
			emittedResults.append(result);
		});
		grabber.grab();
		grabber.grab();
		grabber.grab();
		QCOMPARE(emittedResults.size(), qsizetype{ 3 });
		for (GrabResult result : emittedResults) {
			QCOMPARE(result, GrabResultError);
		}

		// startGrabbing() and onDisplayChange() reset backoff, and stopGrabbing() halts cleanly
		grabber.setGrabInterval(50);
		grabber.startGrabbing();
		QCOMPARE(grabber.isGrabbingStarted(), true);
		grabber.grab();
		QCOMPARE(emittedResults.size(), qsizetype{ 4 });
		QCOMPARE(emittedResults.last(), GrabResultError);
		grabber.onDisplayChange();
		grabber.grab();
		QCOMPARE(emittedResults.size(), qsizetype{ 5 });
		QCOMPARE(emittedResults.last(), GrabResultError);
		grabber.stopGrabbing();
		QCOMPARE(grabber.isGrabbingStarted(), false);
	}
}
#endif
