/*
 * DDuplRecoveryTest.cpp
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

#include "DDuplRecoveryTest.hpp"
#include "../grab/include/DDuplRecoveryPolicy.hpp"

#include <QtTest>
#include <limits>

void DDuplRecoveryTest::testRetryBackoffPolicies()
{
	// Permanent Unavailable never retries
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(Unavailable, 0, 0), false);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(Unavailable, 1000000ULL, 0), false);

	// Immediate states retry immediately
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(Uninitialized, 100, 100), true);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(Ready, 100, 100), true);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(LostAccess, 100, 100), true);

	// Allocated uses screen/factory checks rather than backoff state retry
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(Allocated, 100000, 0), false);

	// Desktop access denied retries every 1000 ms
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(AccessDeniedDesktop, 1999, 1000), false);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(AccessDeniedDesktop, 2000, 1000), true);

	// Duplication access denied retries every 5000 ms
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(AccessDeniedDuplication, 5999, 1000), false);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(AccessDeniedDuplication, 6000, 1000), true);

	// Transient errors retry every 5000 ms, even past 32-bit GetTickCount wraparound (49.7 days)
	const std::uint64_t nearWrap = 0xFFFFFFFFULL - 2000ULL;
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(TransientError, nearWrap + 4999ULL, nearWrap), false);
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(TransientError, nearWrap + 5000ULL, nearWrap), true);

	// Guard against clock/counter ordering anomaly
	QCOMPARE(DDuplRecovery::shouldRetryAllocation(TransientError, 500, 1000), false);
}

void DDuplRecoveryTest::testAdapterRefreshAndAllocatedInvalidation()
{
	// Refreshing adapters while Allocated must drop to LostAccess so _reallocate() rebuilds DXGI/D3D11
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(Allocated), LostAccess);
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(Ready), Ready);
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(LostAccess), LostAccess);
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(TransientError), TransientError);
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(AccessDeniedDesktop), AccessDeniedDesktop);
	QCOMPARE(DDuplRecovery::stateAfterAdapterRefresh(Unavailable), Unavailable);

	// Unavailable never refreshes
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(Unavailable, true, false, true, 100000, 0), false);

	// Allocated refreshes immediately when dirty, factory stale, or adapters empty
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(Allocated, false, true, false, 1000, 0), false);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(Allocated, true, true, false, 1000, 0), true);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(Allocated, false, false, false, 1000, 0), true);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(Allocated, false, true, true, 1000, 0), true);

	// Backoff states must NOT thrash adapter refresh every 16ms frame while within backoff
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(TransientError, true, false, true, 5999, 1000), false);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(TransientError, true, false, true, 6000, 1000), true);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(AccessDeniedDesktop, true, false, true, 1999, 1000), false);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(AccessDeniedDesktop, true, false, true, 2000, 1000), true);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(AccessDeniedDuplication, true, false, true, 5999, 1000), false);
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(AccessDeniedDuplication, true, false, true, 6000, 1000), true);

	// Wake/display-change clears state to LostAccess, which refreshes immediately
	QCOMPARE(DDuplRecovery::shouldRefreshAdapters(LostAccess, true, true, false, 1016, 1000), true);
}

void DDuplRecoveryTest::testEnsureAdapterBackoffOrchestration()
{
	using DDuplRecovery::AdapterEnsureAction;

	// AccessDeniedDesktop + empty adapters: repeatedly polling every ~16ms must stay in DeferBackoff
	// without resetting lastFailureMs until the 1000ms window elapses.
	std::uint64_t lastFailureMs = 1000;
	for (std::uint64_t t : { 1000ULL, 1016ULL, 1500ULL, 1999ULL }) {
		const auto action = DDuplRecovery::planAdapterEnsure(
			AccessDeniedDesktop, true, false, true, t, lastFailureMs);
		QCOMPARE(action, AdapterEnsureAction::DeferBackoff);
	}
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDesktop, true, false, true, 2000ULL, lastFailureMs), AdapterEnsureAction::RefreshNow);

	// AccessDeniedDuplication + empty adapters: 5000ms window
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDuplication, true, false, true, 1016ULL, 1000ULL), AdapterEnsureAction::DeferBackoff);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDuplication, true, false, true, 5999ULL, 1000ULL), AdapterEnsureAction::DeferBackoff);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDuplication, true, false, true, 6000ULL, 1000ULL), AdapterEnsureAction::RefreshNow);

	// TransientError + empty adapters: 5000ms window
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		TransientError, true, false, true, 1016ULL, 1000ULL), AdapterEnsureAction::DeferBackoff);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		TransientError, true, false, true, 5999ULL, 1000ULL), AdapterEnsureAction::DeferBackoff);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		TransientError, true, false, true, 6000ULL, 1000ULL), AdapterEnsureAction::RefreshNow);

	// Backoff states with existing adapters inside backoff keep using existing adapters
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDesktop, true, true, false, 1500ULL, 1000ULL), AdapterEnsureAction::UseExisting);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		AccessDeniedDuplication, true, true, false, 2000ULL, 1000ULL), AdapterEnsureAction::UseExisting);

	// Allocated uses existing when clean & current, refreshes immediately when dirty or stale
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		Allocated, false, true, false, 1000ULL, 0ULL), AdapterEnsureAction::UseExisting);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		Allocated, true, true, false, 1000ULL, 0ULL), AdapterEnsureAction::RefreshNow);
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		Allocated, false, false, false, 1000ULL, 0ULL), AdapterEnsureAction::RefreshNow);

	// Unavailable never refreshes
	QCOMPARE(DDuplRecovery::planAdapterEnsure(
		Unavailable, true, false, true, 100000ULL, 0ULL), AdapterEnsureAction::DeferBackoff);
}

void DDuplRecoveryTest::testCooldownHelper()
{
	QCOMPARE(DDuplRecovery::shouldRetryCooldown(1000ULL, 0ULL, 5000ULL), true);
	QCOMPARE(DDuplRecovery::shouldRetryCooldown(5999ULL, 1000ULL, 5000ULL), false);
	QCOMPARE(DDuplRecovery::shouldRetryCooldown(6000ULL, 1000ULL, 5000ULL), true);
	QCOMPARE(DDuplRecovery::shouldRetryCooldown(500ULL, 1000ULL, 5000ULL), false);
}

void DDuplRecoveryTest::testPermanentVsTransientDuplicateOutputErrors()
{
	// E_NOTIMPL is permanent
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x80004001u)), true);

	// DXGI_ERROR_UNSUPPORTED, device removed, mode change, access denied must remain recoverable
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x887A0004u)), false); // DXGI_ERROR_UNSUPPORTED
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x887A0005u)), false); // DXGI_ERROR_DEVICE_REMOVED
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x887A0002u)), false); // DXGI_ERROR_NOT_FOUND
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x887A0027u)), false); // DXGI_ERROR_SESSION_DISCONNECTED
	QCOMPARE(DDuplRecovery::isPermanentDuplicateOutputError(static_cast<std::int32_t>(0x80070005u)), false); // E_ACCESSDENIED
}

void DDuplRecoveryTest::testSessionResetTriggers()
{
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::DisplayOn), true);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::Resuming), true);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::ResumingAutomatic), true);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::Unlocking), true);

	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::Locking), false);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::Sleeping), false);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::DisplayOff), false);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::DisplayDimmed), false);
	QCOMPARE(DDuplRecovery::shouldResetRecoveryBackoffOnSession(SystemSession::Status::Ending), false);
}

void DDuplRecoveryTest::testBlackBufferLayoutMatchesArgbPitch()
{
	// 1920x1080 at DownscaleMipLevel=3 -> 240x135 BGRA (4 bytes/pixel -> 960 bytes/row)
	const auto fullHd = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 3);
	QCOMPARE(fullHd.width, 240);
	QCOMPARE(fullHd.height, 135);
	QCOMPARE(fullHd.bytesPerRow, static_cast<std::size_t>(960));
	QCOMPARE(fullHd.totalBytes, static_cast<std::size_t>(135 * 960));

	// 4K 3840x2160 at DownscaleMipLevel=3 -> 480x270 BGRA
	const auto uhd = DDuplRecovery::calculateBlackBufferLayout(3840, 2160, 3);
	QCOMPARE(uhd.width, 480);
	QCOMPARE(uhd.height, 270);
	QCOMPARE(uhd.bytesPerRow, static_cast<std::size_t>(1920));
	QCOMPARE(uhd.totalBytes, static_cast<std::size_t>(270 * 1920));

	// No downscale (mip=0)
	const auto unscaled = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 0);
	QCOMPARE(unscaled.width, 1920);
	QCOMPARE(unscaled.height, 1080);
	QCOMPARE(unscaled.bytesPerRow, static_cast<std::size_t>(1920 * 4));
	QCOMPARE(unscaled.totalBytes, static_cast<std::size_t>(1080 * 1920 * 4));

	// Degenerate tiny screen clamps cleanly to >= 1x1x4
	const auto tiny = DDuplRecovery::calculateBlackBufferLayout(4, 4, 3);
	QCOMPARE(tiny.width, 1);
	QCOMPARE(tiny.height, 1);
	QCOMPARE(tiny.bytesPerRow, static_cast<std::size_t>(4));
	QCOMPARE(tiny.totalBytes, static_cast<std::size_t>(4));
}

void DDuplRecoveryTest::testBlackBufferLayoutEdgeCasesAndRotation()
{
	// Non-multiple-of-8 resolution: 1366 >> 3 = 170, 768 >> 3 = 96
	const auto laptop = DDuplRecovery::calculateBlackBufferLayout(1366, 768, 3);
	QCOMPARE(laptop.width, 170);
	QCOMPARE(laptop.height, 96);
	QCOMPARE(laptop.bytesPerRow, static_cast<std::size_t>(680));
	QCOMPARE(laptop.totalBytes, static_cast<std::size_t>(96 * 680));

	// Zero/negative dimensions clamp cleanly to 1x1x4
	const auto invalid = DDuplRecovery::calculateBlackBufferLayout(0, -100, 3);
	QCOMPARE(invalid.width, 1);
	QCOMPARE(invalid.height, 1);
	QCOMPARE(invalid.bytesPerRow, static_cast<std::size_t>(4));
	QCOMPARE(invalid.totalBytes, static_cast<std::size_t>(4));

	// Oversized mip shift does not invoke undefined shift behavior
	const auto highShift = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 31);
	QCOMPARE(highShift.width, 1);
	QCOMPARE(highShift.height, 1);
	QCOMPARE(highShift.bytesPerRow, static_cast<std::size_t>(4));
	QCOMPARE(highShift.totalBytes, static_cast<std::size_t>(4));

	// Odd rotation (90 / 270 deg) swaps buffer dimensions
	const auto portrait = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 3, 1);
	QCOMPARE(portrait.width, 135);
	QCOMPARE(portrait.height, 240);
	QCOMPARE(portrait.bytesPerRow, static_cast<std::size_t>(540));
	QCOMPARE(portrait.totalBytes, static_cast<std::size_t>(240 * 540));

	const auto inverted = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 3, 2);
	QCOMPARE(inverted.width, 240);
	QCOMPARE(inverted.height, 135);

	// DXGI_MODE_ROTATION_ROTATE90 maps to grabScreen.rotation = 3
	const auto rotate90 = DDuplRecovery::calculateBlackBufferLayout(1920, 1080, 3, 3);
	QCOMPARE(rotate90.width, 135);
	QCOMPARE(rotate90.height, 240);
	QCOMPARE(rotate90.bytesPerRow, static_cast<std::size_t>(540));
	QCOMPARE(rotate90.totalBytes, static_cast<std::size_t>(240 * 540));
}

void DDuplRecoveryTest::testDuplicateOutput1FallbackPolicy()
{
	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(static_cast<std::int32_t>(0x80004001u)), true); // E_NOTIMPL
	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(static_cast<std::int32_t>(0x80070057u)), true); // E_INVALIDARG
	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(static_cast<std::int32_t>(0x887A0004u)), true); // DXGI_ERROR_UNSUPPORTED

	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(static_cast<std::int32_t>(0x80070005u)), false); // E_ACCESSDENIED
	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(static_cast<std::int32_t>(0x887A0005u)), false); // DXGI_ERROR_DEVICE_REMOVED
	QCOMPARE(DDuplRecovery::shouldFallbackFromDuplicateOutput1(0), false); // S_OK
}

void DDuplRecoveryTest::testPostAllocErrorTransitions()
{
	const std::uint64_t nowMs = 12345ULL;

	// Hard post-allocation errors always back off to TransientError even after healthy frames.
	const auto hardAfterFrame = DDuplRecovery::transitionAfterGrabError(false, true, nowMs);
	QCOMPARE(hardAfterFrame.nextState, TransientError);
	QCOMPARE(hardAfterFrame.adaptersDirty, true);
	QCOMPARE(hardAfterFrame.nextLastRetryCheckMs, nowMs);

	const auto hardImmediate = DDuplRecovery::transitionAfterGrabError(false, false, nowMs);
	QCOMPARE(hardImmediate.nextState, TransientError);
	QCOMPARE(hardImmediate.adaptersDirty, true);
	QCOMPARE(hardImmediate.nextLastRetryCheckMs, nowMs);

	// Immediate ACCESS_LOST/INVALID_CALL with zero frames since alloc backs off to prevent 20-60 Hz storms.
	const auto accessLostImmediate = DDuplRecovery::transitionAfterGrabError(true, false, nowMs);
	QCOMPARE(accessLostImmediate.nextState, TransientError);
	QCOMPARE(accessLostImmediate.adaptersDirty, true);
	QCOMPARE(accessLostImmediate.nextLastRetryCheckMs, nowMs);

	// ACCESS_LOST/INVALID_CALL after at least one healthy frame recovers immediately via LostAccess.
	const auto accessLostAfterFrame = DDuplRecovery::transitionAfterGrabError(true, true, nowMs);
	QCOMPARE(accessLostAfterFrame.nextState, LostAccess);
	QCOMPARE(accessLostAfterFrame.adaptersDirty, true);
	QCOMPARE(accessLostAfterFrame.nextLastRetryCheckMs, static_cast<std::uint64_t>(0));
}

void DDuplRecoveryTest::testNullMonitorAndEmptyOutputRefreshPolicy()
{
	// Unrelated NULL-monitor output must not tear down healthy Allocated or AccessDenied* outputs when outputs match.
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, true, true, false, 10000ULL, 0ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDesktop, true, true, false, 5000ULL, 1000ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDuplication, true, true, false, 10000ULL, 1000ULL, 0ULL), false);
	// NULL-monitor with no matched outputs or states outside Allocated/AccessDenied* (e.g. LostAccess) refreshes on cooldown.
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, true, false, false, 10000ULL, 0ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, true, false, false, 12000ULL, 0ULL, 10000ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, true, false, false, 15000ULL, 0ULL, 10000ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(LostAccess, true, true, false, 10000ULL, 0ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, false, false, false, 10000ULL, 0ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Allocated, true, false, true, 10000ULL, 0ULL, 0ULL), false);

	// Backoff states suppress refresh before expiry and allow refresh once backoff expires.
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(TransientError, true, false, false, 5999ULL, 1000ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(TransientError, true, false, false, 6000ULL, 1000ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDesktop, true, false, false, 1999ULL, 1000ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDesktop, true, false, false, 2000ULL, 1000ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDuplication, true, false, false, 5999ULL, 1000ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(AccessDeniedDuplication, true, false, false, 6000ULL, 1000ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForNullMonitor(Unavailable, true, false, false, 100000ULL, 0ULL, 0ULL), false);

	// Empty-output refresh mirrors backoff gating and skips when matched or recursion-guarded.
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(Allocated, true, true, false, 10000ULL, 0ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(Allocated, false, false, false, 10000ULL, 0ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(Allocated, false, true, true, 10000ULL, 0ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(TransientError, false, true, false, 5999ULL, 1000ULL, 0ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(TransientError, false, true, false, 6000ULL, 1000ULL, 0ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(TransientError, false, true, false, 8000ULL, 1000ULL, 6000ULL), false);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(TransientError, false, true, false, 11000ULL, 1000ULL, 6000ULL), true);
	QCOMPARE(DDuplRecovery::shouldRefreshForEmptyOutputs(Unavailable, false, true, false, 100000ULL, 0ULL, 0ULL), false);
}

void DDuplRecoveryTest::testDisplayConfigCandidateRanking()
{
	using DDuplRecovery::DisplayConfigCandidate;
	using DDuplRecovery::scoreDisplayConfigCandidate;

	QVERIFY(scoreDisplayConfigCandidate({ false, true, true, true }) < 0);
	const int sdrOnly = scoreDisplayConfigCandidate({ true, false, false, true });
	const int hdrOtherAdapter = scoreDisplayConfigCandidate({ true, false, true, true });
	const int sdrMatchingAdapter = scoreDisplayConfigCandidate({ true, true, false, true });
	const int hdrMatchingNoWhite = scoreDisplayConfigCandidate({ true, true, true, false });
	const int hdrMatchingPerfect = scoreDisplayConfigCandidate({ true, true, true, true });

	QVERIFY(sdrOnly > 0);
	QVERIFY(hdrOtherAdapter > sdrOnly);
	QVERIFY(sdrMatchingAdapter > hdrOtherAdapter);
	QVERIFY(hdrMatchingNoWhite > sdrMatchingAdapter);
	QVERIFY(hdrMatchingPerfect > hdrMatchingNoWhite);
	QCOMPARE(hdrMatchingPerfect, 7);
}

void DDuplRecoveryTest::testBlackBufferLayoutOverflow()
{
	const int maxInt = (std::numeric_limits<int>::max)();
	const auto layout = DDuplRecovery::calculateBlackBufferLayout(maxInt, maxInt, 0);
	if constexpr (sizeof(std::size_t) == 4) {
		QCOMPARE(layout.totalBytes, static_cast<std::size_t>(0));
		QCOMPARE(layout.bytesPerRow, static_cast<std::size_t>(0));
	} else {
		const std::size_t expectedPitch = static_cast<std::size_t>(maxInt) * 4u;
		QCOMPARE(layout.bytesPerRow, expectedPitch);
		QCOMPARE(layout.totalBytes, static_cast<std::size_t>(maxInt) * expectedPitch);
	}
}
