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
 *	Prismatik and Lightpack files is distributed in the hope that it will be
 *	useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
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
