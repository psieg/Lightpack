/*
 * WinAPIRecoveryTest.cpp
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

#include "WinAPIRecoveryTest.hpp"
#include "../grab/include/GrabberBase.hpp"
#include "../grab/include/WinAPIRecoveryPolicy.hpp"

#include <QtTest>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{

constexpr std::uintptr_t kMockGdiErrorSentinel = static_cast<std::uintptr_t>(-1);

struct MockGdiTracker
{
	enum class FailAt
	{
		None,
		CreateScreenDC,
		CreateBitmap,
		CreateMemDC,
		SelectObjectNull,
		SelectObjectGdiError,
		GetObject,
		InvalidBitmapMeta
	};

	FailAt failAt = FailAt::None;
	int nextHandleId = 100;
	std::set<std::uintptr_t> liveScreenDCs;
	std::set<std::uintptr_t> liveMemDCs;
	std::set<std::uintptr_t> liveBitmaps;
	std::map<std::uintptr_t, std::uintptr_t> stockBitmapForMemDC;
	std::map<std::uintptr_t, std::uintptr_t> selectedBitmapInMemDC;
	std::vector<std::string> log;
	bool protocolViolation = false;
	std::string violationDetail;
	int requestedWidth = 0;
	int requestedHeight = 0;

	void recordViolation(const std::string &msg)
	{
		protocolViolation = true;
		if (violationDetail.empty())
			violationDetail = msg;
	}

	std::size_t totalLiveHandles() const
	{
		return liveScreenDCs.size() + liveMemDCs.size() + liveBitmaps.size();
	}
};

struct MockGdiOps
{
	MockGdiTracker *tracker = nullptr;

	std::uintptr_t createScreenDC() const
	{
		tracker->log.push_back("CreateDC");
		if (tracker->failAt == MockGdiTracker::FailAt::CreateScreenDC)
			return 0;
		const std::uintptr_t h = static_cast<std::uintptr_t>(++tracker->nextHandleId);
		tracker->liveScreenDCs.insert(h);
		return h;
	}

	std::uintptr_t createCompatibleBitmap(std::uintptr_t screenDC, int width, int height) const
	{
		tracker->log.push_back("CreateCompatibleBitmap");
		if (tracker->liveScreenDCs.find(screenDC) == tracker->liveScreenDCs.end())
			tracker->recordViolation("CreateCompatibleBitmap called with non-screen DC");
		tracker->requestedWidth = width;
		tracker->requestedHeight = height;
		if (tracker->failAt == MockGdiTracker::FailAt::CreateBitmap)
			return 0;
		const std::uintptr_t h = static_cast<std::uintptr_t>(++tracker->nextHandleId);
		tracker->liveBitmaps.insert(h);
		return h;
	}

	std::uintptr_t createCompatibleDC(std::uintptr_t screenDC) const
	{
		tracker->log.push_back("CreateCompatibleDC");
		if (tracker->liveScreenDCs.find(screenDC) == tracker->liveScreenDCs.end())
			tracker->recordViolation("CreateCompatibleDC called with invalid screen DC");
		if (tracker->failAt == MockGdiTracker::FailAt::CreateMemDC)
			return 0;
		const std::uintptr_t dc = static_cast<std::uintptr_t>(++tracker->nextHandleId);
		const std::uintptr_t stockBmp = static_cast<std::uintptr_t>(++tracker->nextHandleId);
		tracker->liveMemDCs.insert(dc);
		tracker->stockBitmapForMemDC[dc] = stockBmp;
		tracker->selectedBitmapInMemDC[dc] = stockBmp;
		return dc;
	}

	std::uintptr_t selectBitmap(std::uintptr_t memDC, std::uintptr_t bitmap) const
	{
		tracker->log.push_back("SelectObject(new)");
		if (tracker->liveMemDCs.find(memDC) == tracker->liveMemDCs.end())
			tracker->recordViolation("SelectObject(new) called with invalid memDC");
		if (tracker->liveBitmaps.find(bitmap) == tracker->liveBitmaps.end())
			tracker->recordViolation("SelectObject(new) called with invalid bitmap");
		if (tracker->failAt == MockGdiTracker::FailAt::SelectObjectNull)
			return 0;
		if (tracker->failAt == MockGdiTracker::FailAt::SelectObjectGdiError)
			return kMockGdiErrorSentinel;
		const std::uintptr_t prev = tracker->selectedBitmapInMemDC[memDC];
		tracker->selectedBitmapInMemDC[memDC] = bitmap;
		return prev;
	}

	bool isValidSelectedObject(std::uintptr_t obj) const
	{
		return obj != 0 && obj != kMockGdiErrorSentinel;
	}

	void restoreBitmap(std::uintptr_t memDC, std::uintptr_t oldBitmap) const
	{
		tracker->log.push_back("SelectObject(old)");
		if (tracker->liveMemDCs.find(memDC) == tracker->liveMemDCs.end())
			tracker->recordViolation("SelectObject(old) called on deleted/invalid memDC");
		if (tracker->stockBitmapForMemDC[memDC] != oldBitmap)
			tracker->recordViolation("SelectObject(old) did not restore the original stock bitmap");
		tracker->selectedBitmapInMemDC[memDC] = oldBitmap;
	}

	bool queryBitmapMetadata(std::uintptr_t bitmap, WinAPIRecovery::BitmapMetadata &outMeta) const
	{
		tracker->log.push_back("GetObject");
		if (tracker->liveBitmaps.find(bitmap) == tracker->liveBitmaps.end())
			tracker->recordViolation("GetObject called with invalid bitmap");
		if (tracker->failAt == MockGdiTracker::FailAt::GetObject)
			return false;
		outMeta.width = tracker->requestedWidth;
		outMeta.height = tracker->requestedHeight;
		outMeta.planes = 1;
		if (tracker->failAt == MockGdiTracker::FailAt::InvalidBitmapMeta) {
			// Simulate 1-bpp monochrome fallback bitmap during locked desktop / display sleep
			outMeta.bitsPixel = 1;
			outMeta.widthBytes = (tracker->requestedWidth + 7) / 8;
		} else {
			outMeta.bitsPixel = 32;
			outMeta.widthBytes = tracker->requestedWidth * 4;
		}
		return true;
	}

	void deleteBitmap(std::uintptr_t bitmap) const
	{
		tracker->log.push_back("DeleteObject(bitmap)");
		if (tracker->liveScreenDCs.find(bitmap) != tracker->liveScreenDCs.end()
			|| tracker->liveMemDCs.find(bitmap) != tracker->liveMemDCs.end()) {
			tracker->recordViolation("DeleteObject called on an HDC!");
		}
		for (const auto &entry : tracker->selectedBitmapInMemDC) {
			if (entry.second == bitmap)
				tracker->recordViolation("DeleteObject(bitmap) called while still selected into memDC!");
		}
		if (tracker->liveBitmaps.erase(bitmap) != 1)
			tracker->recordViolation("DeleteObject(bitmap) double-deleted or unknown handle");
	}

	void deleteDC(std::uintptr_t dc) const
	{
		if (tracker->liveBitmaps.find(dc) != tracker->liveBitmaps.end())
			tracker->recordViolation("DeleteDC called on a bitmap!");
		if (tracker->liveMemDCs.erase(dc) == 1) {
			tracker->log.push_back("DeleteDC(memDC)");
			if (tracker->selectedBitmapInMemDC[dc] != tracker->stockBitmapForMemDC[dc])
				tracker->recordViolation("DeleteDC(memDC) called while custom bitmap was still selected");
			tracker->selectedBitmapInMemDC.erase(dc);
			tracker->stockBitmapForMemDC.erase(dc);
			return;
		}
		if (tracker->liveScreenDCs.erase(dc) == 1) {
			tracker->log.push_back("DeleteDC(screenDC)");
			return;
		}
		tracker->recordViolation("DeleteDC double-deleted or unknown HDC");
	}
};

using MockSurface = WinAPIRecovery::GdiSurfaceOwner<
	std::uintptr_t,
	std::uintptr_t,
	std::uintptr_t,
	MockGdiOps>;

ScreenInfo makeScreen(int x, int y, int w, int h, std::uintptr_t handleValue)
{
	ScreenInfo info;
	info.rect = QRect(x, y, w, h);
	info.handle = reinterpret_cast<void *>(handleValue);
	return info;
}

GrabbedScreen makeGrabbedScreen(const ScreenInfo &info)
{
	GrabbedScreen gs;
	gs.screenInfo = info;
	return gs;
}

} // anonymous namespace

void WinAPIRecoveryTest::testMonitorRectValidation()
{
	// Standard primary display
	const auto primary = WinAPIRecovery::validateMonitorRect(0, 0, 1920, 1080);
	QCOMPARE(primary.valid, true);
	QCOMPARE(primary.x, 0);
	QCOMPARE(primary.y, 0);
	QCOMPARE(primary.width, 1920);
	QCOMPARE(primary.height, 1080);

	// Secondary monitors with negative virtual desktop coordinates
	const auto leftMon = WinAPIRecovery::validateMonitorRect(-1920, 0, 0, 1080);
	QCOMPARE(leftMon.valid, true);
	QCOMPARE(leftMon.x, -1920);
	QCOMPARE(leftMon.y, 0);
	QCOMPARE(leftMon.width, 1920);
	QCOMPARE(leftMon.height, 1080);

	const auto topMon = WinAPIRecovery::validateMonitorRect(0, -1440, 2560, 0);
	QCOMPARE(topMon.valid, true);
	QCOMPARE(topMon.x, 0);
	QCOMPARE(topMon.y, -1440);
	QCOMPARE(topMon.width, 2560);
	QCOMPARE(topMon.height, 1440);

	// Degenerate / zero / inverted rects (e.g., failed GetMonitorInfo leaving zeroed struct)
	QCOMPARE(WinAPIRecovery::validateMonitorRect(0, 0, 0, 0).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(0, 0, 0, 1080).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(0, 0, 1920, 0).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(1920, 0, 0, 1080).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(0, 1080, 1920, 0).valid, false);

	// Overflow in width/height or out-of-range coordinates (including extreme int64 bounds without UB)
	QCOMPARE(WinAPIRecovery::validateMonitorRect(-2000000000LL, 0, 2000000000LL, 1080).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(0, -2000000000LL, 1920, 2000000000LL).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(3000000000LL, 0, 3000001920LL, 1080).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(
		-1, 0, (std::numeric_limits<std::int64_t>::max)(), 1080).valid, false);
	QCOMPARE(WinAPIRecovery::validateMonitorRect(
		0, -1, 1920, (std::numeric_limits<std::int64_t>::min)()).valid, false);
}

void WinAPIRecoveryTest::testBitmapBufferLayoutValidation()
{
	WinAPIRecovery::BitmapMetadata meta;
	meta.width = 1920;
	meta.height = 1080;
	meta.widthBytes = 1920 * 4;
	meta.planes = 1;
	meta.bitsPixel = 32;

	const auto fullHd = WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, meta);
	QCOMPARE(fullHd.valid, true);
	QCOMPARE(fullHd.bytesPerRow, static_cast<std::size_t>(1920 * 4));
	QCOMPARE(fullHd.totalBytes, static_cast<std::size_t>(1920 * 1080 * 4));
	QCOMPARE(fullHd.bytesPerPixel, static_cast<std::uint16_t>(4));

	// 8K screen (7680x4320x4 = 132,710,400 bytes, well within signed 32-bit LONG limit)
	WinAPIRecovery::BitmapMetadata uhd8k = meta;
	uhd8k.width = 7680;
	uhd8k.height = 4320;
	uhd8k.widthBytes = 7680 * 4;
	const auto layout8k = WinAPIRecovery::validateBitmapBufferLayout(7680, 4320, uhd8k);
	QCOMPARE(layout8k.valid, true);
	QCOMPARE(layout8k.totalBytes, static_cast<std::size_t>(7680ULL * 4320ULL * 4ULL));

	// Padded 4-byte-aligned stride (bmWidthBytes > width * 4) is accepted cleanly
	WinAPIRecovery::BitmapMetadata padded = meta;
	padded.width = 1366;
	padded.height = 768;
	padded.widthBytes = 1368 * 4;
	const auto paddedLayout = WinAPIRecovery::validateBitmapBufferLayout(1366, 768, padded);
	QCOMPARE(paddedLayout.valid, true);
	QCOMPARE(paddedLayout.bytesPerRow, static_cast<std::size_t>(1368 * 4));
	QCOMPARE(paddedLayout.totalBytes, static_cast<std::size_t>(768 * 1368 * 4));

	// Invalid expected dimensions
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(0, 1080, meta).valid, false);
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, -1, meta).valid, false);

	// Mismatched bitmap dimensions
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1079, meta).valid, false);
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1919, 1080, meta).valid, false);

	// Unsupported bit depths (including 1-bpp monochrome fallback and 33-bpp where 33/8 == 4)
	for (std::uint16_t bpp : { std::uint16_t(0), std::uint16_t(1), std::uint16_t(8), std::uint16_t(16), std::uint16_t(24), std::uint16_t(33) }) {
		WinAPIRecovery::BitmapMetadata badBpp = meta;
		badBpp.bitsPixel = bpp;
		QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badBpp).valid, false);
	}

	// Unsupported plane counts
	for (std::uint16_t planes : { std::uint16_t(0), std::uint16_t(2), std::uint16_t(4) }) {
		WinAPIRecovery::BitmapMetadata badPlanes = meta;
		badPlanes.planes = planes;
		QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badPlanes).valid, false);
	}

	// Invalid, negative, unaligned, or under-sized bmWidthBytes
	WinAPIRecovery::BitmapMetadata badStride = meta;
	badStride.widthBytes = 0;
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badStride).valid, false);
	badStride.widthBytes = -7680;
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badStride).valid, false);
	badStride.widthBytes = 1920 * 4 - 4;
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badStride).valid, false);
	badStride.widthBytes = 1920 * 4 + 2; // Not 4-byte aligned for calculateAvgColor(pitch / 4)
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(1920, 1080, badStride).valid, false);

	// Exceeding signed 32-bit LONG limit (2 GiB) for GetBitmapBits() must be rejected
	WinAPIRecovery::BitmapMetadata tooLarge;
	tooLarge.width = 32768;
	tooLarge.height = 16384;
	tooLarge.widthBytes = 32768 * 4;
	tooLarge.planes = 1;
	tooLarge.bitsPixel = 32;
	QCOMPARE(WinAPIRecovery::validateBitmapBufferLayout(32768, 16384, tooLarge).valid, false);

	// Exact largest multiple of 4 that fits inside INT32_MAX: 32768 * 16383 * 4 = 2,147,352,576 <= INT32_MAX
	WinAPIRecovery::BitmapMetadata justFits = tooLarge;
	justFits.height = 16383;
	const auto fitLayout = WinAPIRecovery::validateBitmapBufferLayout(32768, 16383, justFits);
	QCOMPARE(fitLayout.valid, true);
	QCOMPARE(fitLayout.totalBytes, static_cast<std::size_t>(32768ULL * 16383ULL * 4ULL));
}

void WinAPIRecoveryTest::testGetBitmapBitsCompletionCheck()
{
	const std::size_t expected = 1920ULL * 1080ULL * 4ULL;
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(static_cast<std::int64_t>(expected), expected), true);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(0, expected), false);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(-1, expected), false);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(static_cast<std::int64_t>(expected - 4), expected), false);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(static_cast<std::int64_t>(expected + 4), expected), false);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(0, 0), false);
	QCOMPARE(WinAPIRecovery::isGetBitmapBitsComplete(
		static_cast<std::int64_t>(WinAPIRecovery::kMaxGetBitmapBitsBytes) + 1,
		WinAPIRecovery::kMaxGetBitmapBitsBytes + 1), false);
}

void WinAPIRecoveryTest::testGdiSurfaceLifecycleAndCleanupOrder()
{
	MockGdiTracker tracker;
	{
		MockSurface surface(MockGdiOps{&tracker});
		WinAPIRecovery::BitmapBufferLayout layout;
		WinAPIRecovery::BitmapMetadata meta;

		QCOMPARE(surface.allocate(1920, 1080, layout, &meta), WinAPIRecovery::AllocateError::None);
		QCOMPARE(surface.isValid(), true);
		QCOMPARE(layout.valid, true);
		QCOMPARE(layout.bytesPerRow, static_cast<std::size_t>(1920 * 4));
		QCOMPARE(layout.totalBytes, static_cast<std::size_t>(1920 * 1080 * 4));
		QCOMPARE(meta.bitsPixel, static_cast<std::uint16_t>(32));
		QCOMPARE(tracker.totalLiveHandles(), static_cast<std::size_t>(3));

		tracker.log.clear();
		surface.release();

		QCOMPARE(surface.isValid(), false);
		QCOMPARE(tracker.totalLiveHandles(), static_cast<std::size_t>(0));
		QVERIFY2(!tracker.protocolViolation, tracker.violationDetail.c_str());

		// Verify strict GDI teardown order: restore stock bitmap -> DeleteObject(bitmap) -> DeleteDC(memDC) -> DeleteDC(screenDC)
		const std::vector<std::string> expectedTeardown = {
			"SelectObject(old)",
			"DeleteObject(bitmap)",
			"DeleteDC(memDC)",
			"DeleteDC(screenDC)"
		};
		QCOMPARE(tracker.log, expectedTeardown);

		// Calling release() repeatedly is a safe idempotent no-op
		tracker.log.clear();
		surface.release();
		QVERIFY(tracker.log.empty());
		QVERIFY2(!tracker.protocolViolation, tracker.violationDetail.c_str());
	}

	// Repeated reallocations must never accumulate GDI handles
	MockGdiTracker loopTracker;
	{
		MockSurface surface(MockGdiOps{&loopTracker});
		WinAPIRecovery::BitmapBufferLayout layout;
		for (int iter = 0; iter < 100; ++iter) {
			QCOMPARE(surface.allocate(1920, 1080, layout), WinAPIRecovery::AllocateError::None);
			QCOMPARE(loopTracker.totalLiveHandles(), static_cast<std::size_t>(3));
		}
	}
	QCOMPARE(loopTracker.totalLiveHandles(), static_cast<std::size_t>(0));
	QVERIFY2(!loopTracker.protocolViolation, loopTracker.violationDetail.c_str());

	// Move construction and move assignment transfer ownership cleanly without double-free
	MockGdiTracker moveTracker;
	{
		MockSurface s1(MockGdiOps{&moveTracker});
		WinAPIRecovery::BitmapBufferLayout layout;
		QCOMPARE(s1.allocate(800, 600, layout), WinAPIRecovery::AllocateError::None);

		MockSurface s2(std::move(s1));
		QCOMPARE(s1.isValid(), false);
		QCOMPARE(s2.isValid(), true);
		QCOMPARE(moveTracker.totalLiveHandles(), static_cast<std::size_t>(3));

		MockSurface s3(MockGdiOps{&moveTracker});
		QCOMPARE(s3.allocate(640, 480, layout), WinAPIRecovery::AllocateError::None);
		QCOMPARE(moveTracker.totalLiveHandles(), static_cast<std::size_t>(6));

		s3 = std::move(s2);
		QCOMPARE(s2.isValid(), false);
		QCOMPARE(s3.isValid(), true);
		QCOMPARE(moveTracker.totalLiveHandles(), static_cast<std::size_t>(3));
	}
	QCOMPARE(moveTracker.totalLiveHandles(), static_cast<std::size_t>(0));
	QVERIFY2(!moveTracker.protocolViolation, moveTracker.violationDetail.c_str());
}

void WinAPIRecoveryTest::testGdiSurfacePartialFailureCleanup()
{
	struct Case {
		MockGdiTracker::FailAt failAt;
		int width;
		int height;
		WinAPIRecovery::AllocateError expectedErr;
		bool expectRestoreOldBitmap;
	};

	const Case cases[] = {
		{ MockGdiTracker::FailAt::None, 0, 1080, WinAPIRecovery::AllocateError::InvalidDimensions, false },
		{ MockGdiTracker::FailAt::None, 1920, 0, WinAPIRecovery::AllocateError::InvalidDimensions, false },
		{ MockGdiTracker::FailAt::None, -100, 1080, WinAPIRecovery::AllocateError::InvalidDimensions, false },
		{ MockGdiTracker::FailAt::CreateScreenDC, 1920, 1080, WinAPIRecovery::AllocateError::CreateScreenDCFailed, false },
		{ MockGdiTracker::FailAt::CreateBitmap, 1920, 1080, WinAPIRecovery::AllocateError::CreateBitmapFailed, false },
		{ MockGdiTracker::FailAt::CreateMemDC, 1920, 1080, WinAPIRecovery::AllocateError::CreateMemDCFailed, false },
		{ MockGdiTracker::FailAt::SelectObjectNull, 1920, 1080, WinAPIRecovery::AllocateError::SelectObjectFailed, false },
		{ MockGdiTracker::FailAt::SelectObjectGdiError, 1920, 1080, WinAPIRecovery::AllocateError::SelectObjectFailed, false },
		{ MockGdiTracker::FailAt::GetObject, 1920, 1080, WinAPIRecovery::AllocateError::GetObjectFailed, true },
		{ MockGdiTracker::FailAt::InvalidBitmapMeta, 1920, 1080, WinAPIRecovery::AllocateError::InvalidBitmapLayout, true }
	};

	for (const Case &c : cases) {
		MockGdiTracker tracker;
		tracker.failAt = c.failAt;

		MockSurface surface(MockGdiOps{&tracker});
		WinAPIRecovery::BitmapBufferLayout layout;
		const WinAPIRecovery::AllocateError err = surface.allocate(c.width, c.height, layout);

		QCOMPARE(err, c.expectedErr);
		QCOMPARE(layout.valid, false);
		QCOMPARE(surface.isValid(), false);
		QCOMPARE(tracker.totalLiveHandles(), static_cast<std::size_t>(0));
		QVERIFY2(!tracker.protocolViolation, tracker.violationDetail.c_str());

		bool sawRestore = false;
		for (const std::string &entry : tracker.log) {
			if (entry == "SelectObject(old)")
				sawRestore = true;
		}
		QCOMPARE(sawRestore, c.expectRestoreOldBitmap);
	}

	// Multi-monitor partial failure: monitor 0 succeeds, monitor 1 fails -> freeing both leaks 0 handles
	MockGdiTracker multiTracker;
	{
		std::vector<MockSurface> allocated;
		WinAPIRecovery::BitmapBufferLayout layout;

		MockSurface mon0(MockGdiOps{&multiTracker});
		QCOMPARE(mon0.allocate(1920, 1080, layout), WinAPIRecovery::AllocateError::None);
		allocated.push_back(std::move(mon0));
		QCOMPARE(multiTracker.totalLiveHandles(), static_cast<std::size_t>(3));

		multiTracker.failAt = MockGdiTracker::FailAt::SelectObjectGdiError;
		MockSurface mon1(MockGdiOps{&multiTracker});
		QCOMPARE(mon1.allocate(2560, 1440, layout), WinAPIRecovery::AllocateError::SelectObjectFailed);

		// Caller rolls back previously allocated monitors on any failure
		allocated.clear();
		QCOMPARE(multiTracker.totalLiveHandles(), static_cast<std::size_t>(0));
		QVERIFY2(!multiTracker.protocolViolation, multiTracker.violationDetail.c_str());
	}
}

void WinAPIRecoveryTest::testRecoveryTrackerBackoffAndThrottling()
{
	WinAPIRecovery::RecoveryTracker tracker;
	QCOMPARE(tracker.hasFailure, false);
	QCOMPARE(tracker.currentBackoffMs(), 0ULL);
	QCOMPARE(tracker.shouldRetryReallocate(0), true);

	// First grab failure after healthy capture allows one immediate next-tick retry (0 ms)
	tracker.recordGrabFailure(1000);
	QCOMPARE(tracker.hasFailure, true);
	QCOMPARE(tracker.consecutiveFailures, 1u);
	QCOMPARE(tracker.currentBackoffMs(), 0ULL);
	QCOMPARE(tracker.shouldRetryReallocate(1016), true);

	// Second consecutive failure (e.g., locked desktop / UAC) enters stepped backoff: 250 -> 500 -> 1000 (capped)
	tracker.recordGrabFailure(1016);
	QCOMPARE(tracker.consecutiveFailures, 2u);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep1Ms);
	QCOMPARE(tracker.shouldRetryReallocate(1032), false);
	QCOMPARE(tracker.shouldRetryReallocate(1265), false);
	QCOMPARE(tracker.shouldRetryReallocate(1266), true);

	tracker.recordGrabFailure(1266);
	QCOMPARE(tracker.consecutiveFailures, 3u);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep2Ms);
	QCOMPARE(tracker.shouldRetryReallocate(1765), false);
	QCOMPARE(tracker.shouldRetryReallocate(1766), true);

	tracker.recordGrabFailure(1766);
	QCOMPARE(tracker.consecutiveFailures, 4u);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep3Ms);
	QCOMPARE(tracker.shouldRetryReallocate(2765), false);
	QCOMPARE(tracker.shouldRetryReallocate(2766), true);

	// Stays capped at kBackoffStep3Ms
	tracker.recordGrabFailure(2766);
	QCOMPARE(tracker.consecutiveFailures, 5u);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep3Ms);

	// Guard against non-monotonic clock anomaly (nowMs < lastFailureMs)
	QCOMPARE(tracker.shouldRetryReallocate(500), false);

	// Recovery resets all failure state
	tracker.recordSuccess();
	QCOMPARE(tracker.hasFailure, false);
	QCOMPARE(tracker.consecutiveFailures, 0u);
	QCOMPARE(tracker.currentBackoffMs(), 0ULL);
	QCOMPARE(tracker.shouldRetryReallocate(2800), true);

	// Reallocate failure from healthy state backs off immediately (250 -> 500 -> 1000)
	tracker.recordReallocateFailure(5000);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep1Ms);
	QCOMPARE(tracker.shouldRetryReallocate(5249), false);
	QCOMPARE(tracker.shouldRetryReallocate(5250), true);
	tracker.recordReallocateFailure(5250);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep2Ms);
	tracker.recordReallocateFailure(5750);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep3Ms);

	// First grab failure followed by reallocate failure on the immediate retry backs off at step 1
	tracker.reset();
	tracker.recordGrabFailure(2000);
	QCOMPARE(tracker.currentBackoffMs(), 0ULL);
	tracker.recordReallocateFailure(2016);
	QCOMPARE(tracker.currentBackoffMs(), WinAPIRecovery::kBackoffStep1Ms);

	// Log throttling: logs immediately even at timestamp 0, throttles for kErrorLogThrottleMs, resets on success
	tracker.reset();
	QCOMPARE(tracker.shouldLogError(0), true);
	QCOMPARE(tracker.shouldLogError(16), false);
	QCOMPARE(tracker.shouldLogError(WinAPIRecovery::kErrorLogThrottleMs - 1), false);
	QCOMPARE(tracker.shouldLogError(WinAPIRecovery::kErrorLogThrottleMs), true);
	QCOMPARE(tracker.shouldLogError(WinAPIRecovery::kErrorLogThrottleMs + 16), false);

	tracker.recordSuccess();
	QCOMPARE(tracker.shouldLogError(WinAPIRecovery::kErrorLogThrottleMs + 32), true);
}

void WinAPIRecoveryTest::testReallocationDecisionLogic()
{
	const ScreenInfo mon0 = makeScreen(0, 0, 1920, 1080, 0x1001);
	const ScreenInfo mon0NewHandle = makeScreen(0, 0, 1920, 1080, 0x2002);
	const ScreenInfo mon0Resized = makeScreen(0, 0, 2560, 1440, 0x1001);
	const ScreenInfo mon1 = makeScreen(-1920, 0, 1920, 1080, 0x1002);

	const QList<ScreenInfo> emptyRequested;
	const QList<GrabbedScreen> emptyAllocated;
	QList<ScreenInfo> lastFailed;
	WinAPIRecovery::RecoveryTracker recovery;

	// Initial empty state with requested screen needs allocation immediately
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, emptyAllocated, lastFailed, recovery, 1000), true);
	// Empty requested + empty allocated does not attempt empty reallocation
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		emptyRequested, emptyAllocated, lastFailed, recovery, 1000), false);

	// Steady state with matching rect and HMONITOR handle does not reallocate
	const QList<GrabbedScreen> allocatedSingle = { makeGrabbedScreen(mon0) };
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, allocatedSingle, lastFailed, recovery, 1016), false);

	// Geometry change, HMONITOR handle change at same rect, or monitor count change all trigger reallocation
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0Resized }, allocatedSingle, lastFailed, recovery, 1032), true);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0NewHandle }, allocatedSingle, lastFailed, recovery, 1032), true);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0, mon1 }, allocatedSingle, lastFailed, recovery, 1032), true);

	// Grab failure clears allocated screens -> immediate 1-shot retry on next tick
	lastFailed = { mon0 };
	recovery.recordGrabFailure(2000);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, emptyAllocated, lastFailed, recovery, 2016), true);

	// Second consecutive failure on same screen defers reallocation during backoff window
	recovery.recordGrabFailure(2016);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, emptyAllocated, lastFailed, recovery, 2032), false);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, emptyAllocated, lastFailed, recovery, 2265), false);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0 }, emptyAllocated, lastFailed, recovery, 2266), true);

	// Screen topology or handle change while inside backoff triggers immediate reallocation
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0Resized }, emptyAllocated, lastFailed, recovery, 2032), true);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0NewHandle }, emptyAllocated, lastFailed, recovery, 2032), true);
	QCOMPARE(WinAPIRecovery::isReallocationNeeded(
		QList<ScreenInfo>{ mon0, mon1 }, emptyAllocated, lastFailed, recovery, 2032), true);
}
