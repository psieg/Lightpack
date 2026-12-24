/*
 * MacOSAVRecoveryTest.cpp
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

#include "MacOSAVRecoveryTest.hpp"
#include "../grab/include/MacOSAVRecoveryPolicy.hpp"

#include <QtTest>
#include <limits>
#include <vector>

using MacOSAVRecovery::CaptureHealth;
using MacOSAVRecovery::DisplayId;
using MacOSAVRecovery::ExistingCaptureInfo;
using MacOSAVRecovery::ReconciliationPlan;
using MacOSAVRecovery::RecoveryTracker;
using MacOSAVRecovery::ScreenDescriptor;

void MacOSAVRecoveryTest::testBackoffProgressionAndBounds()
{
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(0), 0ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(1), 250ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(2), 500ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(3), 1000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(4), 2000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(5), 4000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(6), 5000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(7), 5000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs(100), 5000ULL);
	QCOMPARE(MacOSAVRecovery::computeBackoffDelayMs((std::numeric_limits<std::uint32_t>::max)()), 5000ULL);

	// Exact boundary checks
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(1249ULL, 1000ULL, 250ULL), false);
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(1250ULL, 1000ULL, 250ULL), true);

	// Backward clock anomaly is guarded safely
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(500ULL, 1000ULL, 250ULL), false);

	// Safe beyond 32-bit wraparound and near uint64_t max without overflow
	const std::uint64_t near32Wrap = 0xFFFFFFFFULL - 100ULL;
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(near32Wrap + 249ULL, near32Wrap, 250ULL), false);
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(near32Wrap + 250ULL, near32Wrap, 250ULL), true);

	const std::uint64_t near64Max = (std::numeric_limits<std::uint64_t>::max)() - 100ULL;
	QCOMPARE(MacOSAVRecovery::isBackoffElapsed(near64Max + 50ULL, near64Max, 5000ULL), false);
}

void MacOSAVRecoveryTest::testSessionResetTriggersAndFramerateScalingHelpers()
{
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::DisplayOn), true);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::Resuming), true);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::ResumingAutomatic), true);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::Unlocking), true);

	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::Sleeping), false);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::Locking), false);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::DisplayOff), false);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::DisplayDimmed), false);
	QCOMPARE(MacOSAVRecovery::shouldResetBackoffOnSession(SystemSession::Status::Ending), false);

	// Framerate computation: clamped to display refresh rate when positive and finite
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(16, 60.0), 60.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(50, 60.0), 20.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(2000, 60.0), 0.5);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(0, 60.0), 1.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(-10, 60.0), 1.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(20, 0.0), 50.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(20, -60.0), 50.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(20, std::numeric_limits<double>::quiet_NaN()), 50.0);
	QCOMPARE(MacOSAVRecovery::computeTargetFramerate(20, std::numeric_limits<double>::infinity()), 50.0);

	// Safe scaling ratio guards against 0, negative, NaN, and infinity
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(2.0), 2.0);
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(1.0), 1.0);
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(0.0), 1.0);
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(-2.0), 1.0);
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(std::numeric_limits<double>::quiet_NaN()), 1.0);
	QCOMPARE(MacOSAVRecovery::computeSafeScalingRatio(std::numeric_limits<double>::infinity()), 1.0);
}

void MacOSAVRecoveryTest::testDisplayIdChangeAtSameRectTriggersReallocation()
{
	RecoveryTracker tracker;

	const std::vector<ScreenDescriptor> previous = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 }
	};
	// External display wakes/replugs with a brand-new CGDirectDisplayID (7) at the exact same rect
	const std::vector<ScreenDescriptor> current = {
		{ 1u, 0, 0, 1440, 900 },
		{ 7u, 1440, 0, 1920, 1080 }
	};
	const std::vector<ExistingCaptureInfo> existing = {
		{ 1u, CaptureHealth::Running, 1000ULL },
		{ 2u, CaptureHealth::Running, 1000ULL }
	};

	QCOMPARE(MacOSAVRecovery::haveScreensChanged(previous, current), true);

	const ReconciliationPlan plan = tracker.planReconciliation(previous, current, existing, 2000ULL);
	QCOMPARE(plan.screenLayoutChanged, true);
	QCOMPARE(plan.needsReallocation(), true);
	QCOMPARE(plan.displaysToRemove, (std::vector<DisplayId>{ 2u }));
	QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
	QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 7u }));
	QVERIFY(plan.displaysToTeardownForBackoff.empty());
	QVERIFY(plan.displaysDeferredByBackoff.empty());
}

void MacOSAVRecoveryTest::testDisplayAddRemoveRectChangeAndDuplicates()
{
	RecoveryTracker tracker;

	// Initial empty -> single display
	const std::vector<ScreenDescriptor> oneScreen = { { 1u, 0, 0, 1440, 900 } };
	{
		const auto plan = tracker.planReconciliation({}, oneScreen, {}, 1000ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToRemove.empty());
	}

	// Add second display while display 1 stays healthy
	const std::vector<ScreenDescriptor> twoScreens = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 2560, 1440 }
	};
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 1000ULL } };
		const auto plan = tracker.planReconciliation(oneScreen, twoScreens, existing, 1500ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 2u }));
		QVERIFY(plan.displaysToRemove.empty());
	}

	// Remove second display (even if it had failure backoff state) and prune
	tracker.recordFailure(2u, 1600ULL);
	QCOMPARE(tracker.hasPendingRetry(2u), true);
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Running, 1000ULL },
			{ 2u, CaptureHealth::Running, 1500ULL }
		};
		const auto plan = tracker.planReconciliation(twoScreens, oneScreen, existing, 1700ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToRemove, (std::vector<DisplayId>{ 2u }));
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());

		tracker.forgetDisplay(2u);
		tracker.pruneAbsentDisplays(oneScreen);
		QCOMPARE(tracker.hasPendingRetry(2u), false);
		QCOMPARE(tracker.failureCount(2u), 0u);
	}

	// Resolution / rect change on display 1 forces recreation even while Running
	const std::vector<ScreenDescriptor> resizedOneScreen = { { 1u, 0, 0, 1680, 1050 } };
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 1000ULL } };
		const auto plan = tracker.planReconciliation(oneScreen, resizedOneScreen, existing, 2000ULL);
		QCOMPARE(plan.screenLayoutChanged, true);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysWithRectChange, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToKeep.empty());
	}

	// Rect change on a display currently in backoff overrides backoff immediately
	tracker.recordFailure(1u, 2000ULL);
	{
		const auto plan = tracker.planReconciliation(oneScreen, resizedOneScreen, {}, 2016ULL);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysDeferredByBackoff.empty());
	}
	tracker.resetAll();

	// Duplicate display IDs in desiredScreens are deduplicated cleanly
	const std::vector<ScreenDescriptor> duplicateScreens = {
		{ 1u, 0, 0, 1440, 900 },
		{ 1u, 0, 0, 1440, 900 }
	};
	{
		const auto plan = tracker.planReconciliation({}, duplicateScreens, {}, 3000ULL);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
	}

	// Empty desired screens tears down all active captures
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 1000ULL } };
		const auto plan = tracker.planReconciliation(oneScreen, {}, existing, 4000ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToRemove, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}
}

void MacOSAVRecoveryTest::testRuntimeErrorTeardownAndBackedOffRecovery()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = { { 1u, 0, 0, 1920, 1080 } };

	// Capture hits a runtime error (e.g., AVErrorScreenCaptureFailed or AVErrorDisplayWasDisabled)
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::NeedsRecovery, 1000ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 1016ULL);
		QCOMPARE(plan.screenLayoutChanged, false);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}

	// reallocate() tears down the errored capture and records failure #1 (250ms backoff)
	tracker.recordFailure(1u, 1016ULL);
	QCOMPARE(tracker.failureCount(1u), 1u);
	QCOMPARE(tracker.hasPendingRetry(1u), true);
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 250ULL);

	// 60 Hz ticks during backoff must NOT trigger reallocation
	for (std::uint64_t t : { 1032ULL, 1100ULL, 1200ULL, 1265ULL }) {
		const auto plan = tracker.planReconciliation(screens, screens, {}, t);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}

	// At T = 1016 + 250 = 1266, retry becomes due
	{
		const auto plan = tracker.planReconciliation(screens, screens, {}, 1266ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysDeferredByBackoff.empty());
	}

	// Creation fails again -> failure #2 (500ms backoff)
	tracker.recordFailure(1u, 1266ULL);
	QCOMPARE(tracker.failureCount(1u), 2u);
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 500ULL);

	QCOMPARE(tracker.planReconciliation(screens, screens, {}, 1765ULL).needsReallocation(), false);
	QCOMPARE(tracker.planReconciliation(screens, screens, {}, 1766ULL).needsReallocation(), true);

	// Escalate up to the 5000ms cap
	tracker.recordFailure(1u, 1766ULL); // #3 -> 1000ms
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 1000ULL);
	tracker.recordFailure(1u, 2766ULL); // #4 -> 2000ms
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 2000ULL);
	tracker.recordFailure(1u, 4766ULL); // #5 -> 4000ms
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 4000ULL);
	tracker.recordFailure(1u, 8766ULL); // #6 -> 5000ms cap
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 5000ULL);
	tracker.recordFailure(1u, 13766ULL); // #7 -> stays capped at 5000ms
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 5000ULL);
	QCOMPARE(tracker.planReconciliation(screens, screens, {}, 18765ULL).needsReallocation(), false);
	QCOMPARE(tracker.planReconciliation(screens, screens, {}, 18766ULL).needsReallocation(), true);
}

void MacOSAVRecoveryTest::testBackoffEscalatesUntilFrameReceived()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = { { 1u, 0, 0, 1920, 1080 } };

	// First failure -> 250ms backoff
	tracker.recordFailure(1u, 1000ULL);
	QCOMPARE(tracker.failureCount(1u), 1u);

	// Retry at T=1250: session creates & starts, so recordCaptureStarted() is called
	tracker.recordCaptureStarted(1u);
	QCOMPARE(tracker.hasPendingRetry(1u), false);
	// Failure count is preserved until an actual frame is delivered
	QCOMPARE(tracker.failureCount(1u), 1u);

	// Session immediately errors again at T=1270 before delivering any frame
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::NeedsRecovery, 1270ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 1280ULL);
		QCOMPARE(plan.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 1u }));
	}
	tracker.recordFailure(1u, 1280ULL);
	// Backoff escalates to 500ms instead of hot-looping at 250ms forever
	QCOMPARE(tracker.failureCount(1u), 2u);
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 500ULL);

	// Next retry succeeds AND delivers a frame -> resets failure count completely
	tracker.recordCaptureStarted(1u);
	tracker.recordFrameReceived(1u);
	QCOMPARE(tracker.failureCount(1u), 0u);
	QCOMPARE(tracker.hasPendingRetry(1u), false);

	// A future unrelated failure starts fresh at 250ms
	tracker.recordFailure(1u, 10000ULL);
	QCOMPARE(tracker.failureCount(1u), 1u);
	QCOMPARE(tracker.currentBackoffDelayMs(1u), 250ULL);
}

void MacOSAVRecoveryTest::testInterruptionGracePeriodTimeoutAndResume()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = { { 1u, 0, 0, 1920, 1080 } };

	// Session interrupted at T=1000 -> wait cleanly during 5000ms grace period
	for (std::uint64_t t : { 1000ULL, 1016ULL, 3000ULL, 5999ULL }) {
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Interrupted, 1000ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, t);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
		QVERIFY(plan.displaysToTeardownForBackoff.empty());
	}

	// Subcase A: AVCaptureSessionInterruptionEndedNotification succeeds and resumes to Running
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 2500ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2516ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
	}

	// Subcase B: Interruption ended, but startRunning failed -> transitions to NeedsRecovery
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::NeedsRecovery, 2500ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2516ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 1u }));
	}

	// Subcase C: InterruptionEnded never arrives -> after 5000ms grace period, recreate cleanly
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Interrupted, 1000ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 6000ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysDeferredByBackoff.empty());
	}
}

void MacOSAVRecoveryTest::testWakeDisplayChangeAndRestartResetBackoff()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 },
		{ 3u, 3360, 0, 1920, 1080 },
		{ 4u, 5280, 0, 1920, 1080 }
	};

	// Display 1: healthy Running (with prior failure count not yet cleared by a frame)
	tracker.recordFailure(1u, 1000ULL);
	tracker.recordCaptureStarted(1u);
	// Display 2: Missing in deep 5000ms backoff
	for (int i = 0; i < 6; ++i)
		tracker.recordFailure(2u, 1000ULL);
	QCOMPARE(tracker.currentBackoffDelayMs(2u), 5000ULL);

	const std::vector<ExistingCaptureInfo> existing = {
		{ 1u, CaptureHealth::Running, 1500ULL },
		// Display 2 is Missing
		{ 3u, CaptureHealth::Interrupted, 2000ULL },
		{ 4u, CaptureHealth::NeedsRecovery, 2000ULL }
	};

	// Before wake: Display 2 and 3 are deferred, Display 4 is scheduled for teardown+backoff
	{
		const auto beforeWake = tracker.planReconciliation(screens, screens, existing, 2100ULL);
		QCOMPARE(beforeWake.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(beforeWake.displaysDeferredByBackoff, (std::vector<DisplayId>{ 2u, 3u }));
		QCOMPARE(beforeWake.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 4u }));
		QVERIFY(beforeWake.displaysToCreateOrRecreate.empty());
	}

	// System wake / DisplayOn / Unlocking / changeScreen arrives
	tracker.onWakeOrDisplayChange(existing);
	QCOMPARE(tracker.failureCount(1u), 0u);
	QCOMPARE(tracker.failureCount(2u), 0u);
	QCOMPARE(tracker.hasPendingRetry(2u), false);

	// After wake: Display 1 stays untouched in Keep; Displays 2, 3, and 4 all recreate immediately!
	{
		const auto afterWake = tracker.planReconciliation(screens, screens, existing, 2116ULL);
		QCOMPARE(afterWake.needsReallocation(), true);
		QCOMPARE(afterWake.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(afterWake.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 2u, 3u, 4u }));
		QVERIFY(afterWake.displaysDeferredByBackoff.empty());
		QVERIFY(afterWake.displaysToTeardownForBackoff.empty());
	}

	// Once recreated/started, forceRecreate is cleared
	tracker.recordCaptureStarted(2u);
	tracker.recordCaptureStarted(3u);
	tracker.recordCaptureStarted(4u);

	// Verify resetAll() clears all tracked state (used by startGrabbing()/stopGrabbing())
	tracker.recordFailure(2u, 3000ULL);
	QCOMPARE(tracker.hasPendingRetry(2u), true);
	tracker.resetAll();
	QCOMPARE(tracker.hasPendingRetry(2u), false);
	QCOMPARE(tracker.failureCount(2u), 0u);
}

void MacOSAVRecoveryTest::testMultiMonitorIsolationDuringSingleDisplayFailure()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 }
	};

	// Step 1: Display 2 errors while Display 1 stays Running
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Running, 1000ULL },
			{ 2u, CaptureHealth::NeedsRecovery, 2000ULL }
		};
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2016ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 2u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}
	tracker.recordFailure(2u, 2016ULL);

	// Step 2: During Display 2's backoff window, Display 1 stays Running and no reallocation happens
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Running, 1000ULL }
		};
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2100ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 2u }));
	}

	// Step 3: Backoff elapses -> Display 2 is recreated while Display 1 stays untouched
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Running, 1000ULL }
		};
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2266ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 2u }));
	}
	tracker.recordCaptureStarted(2u);
	tracker.recordFrameReceived(2u);

	// Step 4: Both displays Running -> steady state
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Running, 1000ULL },
			{ 2u, CaptureHealth::Running, 2266ULL }
		};
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2300ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u, 2u }));
	}
}

void MacOSAVRecoveryTest::testDisplayReorderKeepsHealthyCapturesWithoutRecreation()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> previous = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 }
	};
	const std::vector<ScreenDescriptor> reordered = {
		{ 2u, 1440, 0, 1920, 1080 },
		{ 1u, 0, 0, 1440, 900 }
	};
	const std::vector<ExistingCaptureInfo> existing = {
		{ 1u, CaptureHealth::Running, 1000ULL },
		{ 2u, CaptureHealth::Running, 1000ULL }
	};

	const auto plan = tracker.planReconciliation(previous, reordered, existing, 2000ULL);
	QCOMPARE(plan.screenLayoutChanged, true);
	QCOMPARE(plan.needsReallocation(), true);
	QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 2u, 1u }));
	QVERIFY(plan.displaysToRemove.empty());
	QVERIFY(plan.displaysToTeardownForBackoff.empty());
	QVERIFY(plan.displaysToCreateOrRecreate.empty());
	QVERIFY(plan.displaysWithRectChange.empty());
	QVERIFY(plan.displaysDeferredByBackoff.empty());
}

void MacOSAVRecoveryTest::testRectChangeOverridesNeedsRecoveryAndInterrupted()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> previous = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 }
	};
	const std::vector<ScreenDescriptor> resized = {
		{ 1u, 0, 0, 1680, 1050 },
		{ 2u, 1680, 0, 2560, 1440 }
	};
	const std::vector<ExistingCaptureInfo> existing = {
		{ 1u, CaptureHealth::NeedsRecovery, 1000ULL },
		{ 2u, CaptureHealth::Interrupted, 1000ULL }
	};

	// Both displays have changed geometry -> recreate immediately rather than deferring/backing off
	const auto plan = tracker.planReconciliation(previous, resized, existing, 1016ULL);
	QCOMPARE(plan.screenLayoutChanged, true);
	QCOMPARE(plan.needsReallocation(), true);
	QCOMPARE(plan.displaysWithRectChange, (std::vector<DisplayId>{ 1u, 2u }));
	QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u, 2u }));
	QVERIFY(plan.displaysToTeardownForBackoff.empty());
	QVERIFY(plan.displaysDeferredByBackoff.empty());
	QVERIFY(plan.displaysToKeep.empty());
}

void MacOSAVRecoveryTest::testExistingCapturesWithMissingAndDuplicates()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = {
		{ 1u, 0, 0, 1920, 1080 },
		{ 2u, 1920, 0, 1920, 1080 }
	};

	// Display 1 explicitly reported as Missing (no backoff) -> created;
	// duplicate inactive display 9 -> removed only once; duplicate active display 2 -> kept once.
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Missing, 0ULL },
			{ 2u, CaptureHealth::Running, 1000ULL },
			{ 2u, CaptureHealth::Running, 1000ULL },
			{ 9u, CaptureHealth::Running, 1000ULL },
			{ 9u, CaptureHealth::NeedsRecovery, 1000ULL }
		};
		const auto plan = tracker.planReconciliation(screens, screens, existing, 2000ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToRemove, (std::vector<DisplayId>{ 9u }));
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 2u }));
		QVERIFY(plan.displaysDeferredByBackoff.empty());
	}

	// Display 1 reported as Missing while in active backoff -> deferred until backoff elapses
	tracker.recordFailure(1u, 2000ULL);
	{
		const std::vector<ExistingCaptureInfo> existing = {
			{ 1u, CaptureHealth::Missing, 0ULL },
			{ 2u, CaptureHealth::Running, 1000ULL }
		};
		const auto deferredPlan = tracker.planReconciliation(screens, screens, existing, 2100ULL);
		QCOMPARE(deferredPlan.needsReallocation(), false);
		QCOMPARE(deferredPlan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(deferredPlan.displaysToKeep, (std::vector<DisplayId>{ 2u }));

		const auto duePlan = tracker.planReconciliation(screens, screens, existing, 2250ULL);
		QCOMPARE(duePlan.needsReallocation(), true);
		QCOMPARE(duePlan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(duePlan.displaysToKeep, (std::vector<DisplayId>{ 2u }));
	}
}

void MacOSAVRecoveryTest::testStaggeredMultiMonitorBackoff()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = {
		{ 1u, 0, 0, 1440, 900 },
		{ 2u, 1440, 0, 1920, 1080 }
	};

	// Display 1 fails at T=1000 (250ms -> due at 1250); Display 2 fails at T=1100 (250ms -> due at 1350)
	tracker.recordFailure(1u, 1000ULL);
	tracker.recordFailure(2u, 1100ULL);

	// T=1200: both deferred
	{
		const auto plan = tracker.planReconciliation(screens, screens, {}, 1200ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 1u, 2u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}

	// T=1250: Display 1 due while Display 2 stays deferred
	{
		const auto plan = tracker.planReconciliation(screens, screens, {}, 1250ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 2u }));
	}
	tracker.recordCaptureStarted(1u);

	// T=1349: Display 1 running, Display 2 still 1ms shy of retry
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 1250ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 1349ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysDeferredByBackoff, (std::vector<DisplayId>{ 2u }));
	}

	// T=1350: Display 2 becomes due while Display 1 stays untouched
	{
		const std::vector<ExistingCaptureInfo> existing = { { 1u, CaptureHealth::Running, 1250ULL } };
		const auto plan = tracker.planReconciliation(screens, screens, existing, 1350ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QCOMPARE(plan.displaysToCreateOrRecreate, (std::vector<DisplayId>{ 2u }));
	}
}

void MacOSAVRecoveryTest::testWakeThenInterruptedSelfResumeClearsStaleForceRecreate()
{
	RecoveryTracker tracker;
	const std::vector<ScreenDescriptor> screens = { { 1u, 0, 0, 1920, 1080 } };

	// Display 1 is Interrupted when a wake/display-change notification arrives
	const std::vector<ExistingCaptureInfo> interrupted = { { 1u, CaptureHealth::Interrupted, 1000ULL } };
	tracker.onWakeOrDisplayChange(interrupted);

	// Before the next grab tick, AVCaptureSessionInterruptionEndedNotification resumes it to Running
	const std::vector<ExistingCaptureInfo> resumed = { { 1u, CaptureHealth::Running, 1050ULL } };
	{
		const auto plan = tracker.planReconciliation(screens, screens, resumed, 1066ULL);
		QCOMPARE(plan.needsReallocation(), false);
		QCOMPARE(plan.displaysToKeep, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}

	// Much later, Display 1 hits an unrelated runtime error: stale forceRecreate MUST have been
	// cleared so it routes through backed-off teardown rather than immediate forced recreation.
	const std::vector<ExistingCaptureInfo> laterError = { { 1u, CaptureHealth::NeedsRecovery, 5000ULL } };
	{
		const auto plan = tracker.planReconciliation(screens, screens, laterError, 5016ULL);
		QCOMPARE(plan.needsReallocation(), true);
		QCOMPARE(plan.displaysToTeardownForBackoff, (std::vector<DisplayId>{ 1u }));
		QVERIFY(plan.displaysToCreateOrRecreate.empty());
	}
}

void MacOSAVRecoveryTest::testAggregateGrabResultsMultiMonitor()
{
	using MacOSAVRecovery::GrabOutcome;

	// Empty screen list
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(0, 0, false, false, false), GrabOutcome::FrameNotReady);

	// Single monitor: fresh frame, static, interrupted/backoff, error
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 0, true, false, true), GrabOutcome::Ok);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 0, false, false, true), GrabOutcome::FrameNotReady);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 0, false, false, false), GrabOutcome::FrameNotReady);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 0, false, true, false), GrabOutcome::FrameNotReady);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 1, false, false, false), GrabOutcome::Error);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(1, 1, false, true, false), GrabOutcome::Error);

	// Multi-monitor: one display in backoff/interrupted + healthy sibling produces fresh frame -> Ok
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 0, true, false, true), GrabOutcome::Ok);
	// Multi-monitor: one display errors + healthy sibling produces fresh frame -> Ok
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 1, true, false, true), GrabOutcome::Ok);
	// Multi-monitor: both static with preserved buffers -> FrameNotReady (no busy spin)
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 0, false, false, true), GrabOutcome::FrameNotReady);
	// Multi-monitor: healthy sibling static (valid buffer) + other display just lost its buffer -> Ok once
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 0, false, true, true), GrabOutcome::Ok);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 1, false, true, true), GrabOutcome::Ok);
	// Multi-monitor: healthy sibling static + other display errored (already null) -> FrameNotReady
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 1, false, false, true), GrabOutcome::FrameNotReady);
	// Multi-monitor: all displays errored -> Error
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 2, false, false, false), GrabOutcome::Error);
}

void MacOSAVRecoveryTest::testDidReallocationClearAnyBuffer()
{
	using MacOSAVRecovery::DisplayId;
	using MacOSAVRecovery::GrabOutcome;

	// Nothing held before reallocate -> no buffer cleared.
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({}, {}), false);
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({}, { 1u }), false);

	// All previous buffers preserved (including reordered healthy displays) -> no buffer cleared.
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u }, { 1u }), false);
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u, 2u }, { 2u, 1u }), false);
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u }, { 1u, 2u }), false);

	// Multi-monitor: Display 2 errored or unplugged during reallocate() while Display 1 kept buffer.
	const bool cleared = MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u, 2u }, { 1u });
	QCOMPARE(cleared, true);
	// Seeding anyBufferCleared from cleared allows static healthy sibling (Display 1) to flush once.
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 0, false, cleared, true), GrabOutcome::Ok);

	// Subsequent reallocate while Display 2 already had no buffer -> false (no spurious flush).
	QCOMPARE(MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u }, { 1u }), false);

	// All displays lost buffers -> true (aggregate returns FrameNotReady when anyValidBuffer == false).
	const bool allCleared = MacOSAVRecovery::didReallocationClearAnyBuffer({ 1u, 2u }, {});
	QCOMPARE(allCleared, true);
	QCOMPARE(MacOSAVRecovery::aggregateGrabResults(2, 0, false, allCleared, false), GrabOutcome::FrameNotReady);
}
