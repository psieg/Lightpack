/*
 * WinAPIRecoveryPolicy.hpp
 *
 *	Project: Lightpack
 *
 *	Copyright (c) 2026 Lightpack team
 *
 *	Lightpack is free software: you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Lightpack is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace WinAPIRecovery
{

constexpr std::uint16_t kRequiredBitsPerPixel = 32;
constexpr std::uint16_t kRequiredBytesPerPixel = 4;
constexpr std::uint16_t kRequiredPlanes = 1;

// GetBitmapBits() takes and returns a signed 32-bit LONG byte count.
constexpr std::size_t kMaxGetBitmapBitsBytes =
	static_cast<std::size_t>((std::numeric_limits<std::int32_t>::max)());

constexpr std::uint64_t kBackoffStep1Ms = 250ULL;
constexpr std::uint64_t kBackoffStep2Ms = 500ULL;
constexpr std::uint64_t kBackoffStep3Ms = 1000ULL;
constexpr std::uint64_t kErrorLogThrottleMs = 10000ULL;

struct MonitorRect
{
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
	bool valid = false;
};

inline MonitorRect validateMonitorRect(
	std::int64_t left,
	std::int64_t top,
	std::int64_t right,
	std::int64_t bottom)
{
	MonitorRect result;
	constexpr std::int64_t kIntMin = (std::numeric_limits<int>::min)();
	constexpr std::int64_t kIntMax = (std::numeric_limits<int>::max)();
	if (left < kIntMin || left > kIntMax
		|| top < kIntMin || top > kIntMax
		|| right < kIntMin || right > kIntMax
		|| bottom < kIntMin || bottom > kIntMax)
		return result;

	const std::int64_t width = right - left;
	const std::int64_t height = bottom - top;
	if (width <= 0 || height <= 0 || width > kIntMax || height > kIntMax)
		return result;

	result.x = static_cast<int>(left);
	result.y = static_cast<int>(top);
	result.width = static_cast<int>(width);
	result.height = static_cast<int>(height);
	result.valid = true;
	return result;
}

struct BitmapMetadata
{
	int width = 0;
	int height = 0;
	int widthBytes = 0;
	std::uint16_t planes = 0;
	std::uint16_t bitsPixel = 0;
};

struct BitmapBufferLayout
{
	bool valid = false;
	std::size_t bytesPerRow = 0;
	std::size_t totalBytes = 0;
	std::uint16_t bytesPerPixel = 0;
};

inline BitmapBufferLayout validateBitmapBufferLayout(
	int expectedWidth,
	int expectedHeight,
	const BitmapMetadata &meta)
{
	BitmapBufferLayout layout;
	if (expectedWidth <= 0 || expectedHeight <= 0)
		return layout;
	if (meta.width != expectedWidth || meta.height != expectedHeight)
		return layout;
	if (meta.planes != kRequiredPlanes || meta.bitsPixel != kRequiredBitsPerPixel)
		return layout;
	if (meta.widthBytes <= 0 || (meta.widthBytes % kRequiredBytesPerPixel) != 0)
		return layout;

	const std::size_t width = static_cast<std::size_t>(meta.width);
	const std::size_t height = static_cast<std::size_t>(meta.height);
	const std::size_t widthBytes = static_cast<std::size_t>(meta.widthBytes);

	if (width > ((std::numeric_limits<std::size_t>::max)() / kRequiredBytesPerPixel))
		return layout;

	const std::size_t minRowBytes = width * kRequiredBytesPerPixel;
	if (widthBytes < minRowBytes)
		return layout;

	// Guard both size_t overflow and the signed 32-bit LONG limit of GetBitmapBits().
	if (height > (kMaxGetBitmapBitsBytes / widthBytes))
		return layout;

	const std::size_t totalBytes = height * widthBytes;
	if (totalBytes == 0 || totalBytes > kMaxGetBitmapBitsBytes)
		return layout;

	layout.valid = true;
	layout.bytesPerRow = widthBytes;
	layout.totalBytes = totalBytes;
	layout.bytesPerPixel = kRequiredBytesPerPixel;
	return layout;
}

inline bool isGetBitmapBitsComplete(std::int64_t copiedBytes, std::size_t expectedBytes)
{
	if (expectedBytes == 0 || expectedBytes > kMaxGetBitmapBitsBytes)
		return false;
	return copiedBytes > 0 && static_cast<std::size_t>(copiedBytes) == expectedBytes;
}

enum class AllocateError
{
	None,
	InvalidDimensions,
	CreateScreenDCFailed,
	CreateBitmapFailed,
	CreateMemDCFailed,
	SelectObjectFailed,
	GetObjectFailed,
	InvalidBitmapLayout,
	BufferAllocationFailed
};

inline const char * allocateErrorName(AllocateError err)
{
	switch (err) {
	case AllocateError::None: return "None";
	case AllocateError::InvalidDimensions: return "InvalidDimensions";
	case AllocateError::CreateScreenDCFailed: return "CreateScreenDCFailed";
	case AllocateError::CreateBitmapFailed: return "CreateBitmapFailed";
	case AllocateError::CreateMemDCFailed: return "CreateMemDCFailed";
	case AllocateError::SelectObjectFailed: return "SelectObjectFailed";
	case AllocateError::GetObjectFailed: return "GetObjectFailed";
	case AllocateError::InvalidBitmapLayout: return "InvalidBitmapLayout";
	case AllocateError::BufferAllocationFailed: return "BufferAllocationFailed";
	}
	return "Unknown";
}

// RAII owner for the Win32 GDI handles of a single captured monitor.
// Ensures the original bitmap is restored into hMemDC before deleting hBitmap,
// and that both HDCs are destroyed via DeleteDC() rather than DeleteObject().
template <typename HdcT, typename HbitmapT, typename HgdiobjT, typename Ops>
class GdiSurfaceOwner
{
public:
	GdiSurfaceOwner() = default;
	explicit GdiSurfaceOwner(Ops ops) : m_ops(std::move(ops)) {}
	~GdiSurfaceOwner() { release(); }

	GdiSurfaceOwner(const GdiSurfaceOwner &) = delete;
	GdiSurfaceOwner & operator=(const GdiSurfaceOwner &) = delete;

	GdiSurfaceOwner(GdiSurfaceOwner &&other) noexcept
		: m_screenDC(other.m_screenDC)
		, m_memDC(other.m_memDC)
		, m_bitmap(other.m_bitmap)
		, m_oldBitmap(other.m_oldBitmap)
		, m_ops(std::move(other.m_ops))
	{
		other.m_screenDC = HdcT{};
		other.m_memDC = HdcT{};
		other.m_bitmap = HbitmapT{};
		other.m_oldBitmap = HgdiobjT{};
	}

	GdiSurfaceOwner & operator=(GdiSurfaceOwner &&other) noexcept
	{
		if (this != &other) {
			release();
			m_screenDC = other.m_screenDC;
			m_memDC = other.m_memDC;
			m_bitmap = other.m_bitmap;
			m_oldBitmap = other.m_oldBitmap;
			m_ops = std::move(other.m_ops);
			other.m_screenDC = HdcT{};
			other.m_memDC = HdcT{};
			other.m_bitmap = HbitmapT{};
			other.m_oldBitmap = HgdiobjT{};
		}
		return *this;
	}

	AllocateError allocate(
		int width,
		int height,
		BitmapBufferLayout &outLayout,
		BitmapMetadata *outMeta = nullptr)
	{
		release();
		outLayout = BitmapBufferLayout{};
		if (outMeta)
			*outMeta = BitmapMetadata{};

		if (width <= 0 || height <= 0)
			return AllocateError::InvalidDimensions;

		m_screenDC = m_ops.createScreenDC();
		if (!m_screenDC)
			return AllocateError::CreateScreenDCFailed;

		m_bitmap = m_ops.createCompatibleBitmap(m_screenDC, width, height);
		if (!m_bitmap) {
			release();
			return AllocateError::CreateBitmapFailed;
		}

		m_memDC = m_ops.createCompatibleDC(m_screenDC);
		if (!m_memDC) {
			release();
			return AllocateError::CreateMemDCFailed;
		}

		HgdiobjT oldObj = m_ops.selectBitmap(m_memDC, m_bitmap);
		if (!m_ops.isValidSelectedObject(oldObj)) {
			release();
			return AllocateError::SelectObjectFailed;
		}
		m_oldBitmap = oldObj;

		BitmapMetadata meta{};
		if (!m_ops.queryBitmapMetadata(m_bitmap, meta)) {
			release();
			return AllocateError::GetObjectFailed;
		}
		if (outMeta)
			*outMeta = meta;

		outLayout = validateBitmapBufferLayout(width, height, meta);
		if (!outLayout.valid) {
			release();
			return AllocateError::InvalidBitmapLayout;
		}

		return AllocateError::None;
	}

	void release()
	{
		if (m_memDC && m_oldBitmap) {
			m_ops.restoreBitmap(m_memDC, m_oldBitmap);
			m_oldBitmap = HgdiobjT{};
		}
		if (m_bitmap) {
			m_ops.deleteBitmap(m_bitmap);
			m_bitmap = HbitmapT{};
		}
		if (m_memDC) {
			m_ops.deleteDC(m_memDC);
			m_memDC = HdcT{};
		}
		if (m_screenDC) {
			m_ops.deleteDC(m_screenDC);
			m_screenDC = HdcT{};
		}
	}

	bool isValid() const
	{
		return static_cast<bool>(m_screenDC)
			&& static_cast<bool>(m_memDC)
			&& static_cast<bool>(m_bitmap)
			&& static_cast<bool>(m_oldBitmap);
	}

	HdcT screenDC() const { return m_screenDC; }
	HdcT memDC() const { return m_memDC; }
	HbitmapT bitmap() const { return m_bitmap; }
	HgdiobjT oldBitmap() const { return m_oldBitmap; }
	const Ops & ops() const { return m_ops; }
	Ops & ops() { return m_ops; }

private:
	HdcT m_screenDC{};
	HdcT m_memDC{};
	HbitmapT m_bitmap{};
	HgdiobjT m_oldBitmap{};
	Ops m_ops{};
};

struct RecoveryTracker
{
	std::uint32_t consecutiveFailures = 0;
	std::uint32_t backoffLevel = 0;
	std::uint64_t lastFailureMs = 0;
	std::uint64_t lastErrorLogMs = 0;
	bool hasFailure = false;
	bool hasLoggedError = false;
	bool allowImmediateRetry = false;

	void reset()
	{
		consecutiveFailures = 0;
		backoffLevel = 0;
		lastFailureMs = 0;
		lastErrorLogMs = 0;
		hasFailure = false;
		hasLoggedError = false;
		allowImmediateRetry = false;
	}

	void recordSuccess()
	{
		reset();
	}

	void recordGrabFailure(std::uint64_t nowMs)
	{
		if (consecutiveFailures < (std::numeric_limits<std::uint32_t>::max)())
			++consecutiveFailures;

		if (consecutiveFailures == 1) {
			// First failure from a healthy state gets one immediate reallocation
			// attempt on the next tick so a stale display DC recovers in one frame.
			allowImmediateRetry = true;
			backoffLevel = 0;
		} else {
			allowImmediateRetry = false;
			if (backoffLevel < 3)
				++backoffLevel;
		}

		lastFailureMs = nowMs;
		hasFailure = true;
	}

	void recordReallocateFailure(std::uint64_t nowMs)
	{
		if (consecutiveFailures < (std::numeric_limits<std::uint32_t>::max)())
			++consecutiveFailures;

		allowImmediateRetry = false;
		if (backoffLevel < 3)
			++backoffLevel;

		lastFailureMs = nowMs;
		hasFailure = true;
	}

	std::uint64_t currentBackoffMs() const
	{
		if (!hasFailure || allowImmediateRetry || backoffLevel == 0)
			return 0;
		switch (backoffLevel) {
		case 1: return kBackoffStep1Ms;
		case 2: return kBackoffStep2Ms;
		default: return kBackoffStep3Ms;
		}
	}

	bool shouldRetryReallocate(std::uint64_t nowMs) const
	{
		if (!hasFailure)
			return true;
		const std::uint64_t delayMs = currentBackoffMs();
		if (delayMs == 0)
			return true;
		return nowMs >= lastFailureMs && (nowMs - lastFailureMs) >= delayMs;
	}

	bool shouldLogError(std::uint64_t nowMs)
	{
		if (!hasLoggedError) {
			hasLoggedError = true;
			lastErrorLogMs = nowMs;
			return true;
		}
		if (nowMs >= lastErrorLogMs && (nowMs - lastErrorLogMs) >= kErrorLogThrottleMs) {
			lastErrorLogMs = nowMs;
			return true;
		}
		return false;
	}
};

template <typename ScreenListA, typename ScreenListB>
inline bool screenListsMatch(const ScreenListA &a, const ScreenListB &b)
{
	if (static_cast<std::size_t>(a.size()) != static_cast<std::size_t>(b.size()))
		return false;

	using IndexA = decltype(a.size());
	using IndexB = decltype(b.size());
	const std::size_t count = static_cast<std::size_t>(a.size());
	for (std::size_t i = 0; i < count; ++i) {
		if (a[static_cast<IndexA>(i)].rect != b[static_cast<IndexB>(i)].rect
			|| a[static_cast<IndexA>(i)].handle != b[static_cast<IndexB>(i)].handle) {
			return false;
		}
	}
	return true;
}

template <typename RequestedList, typename AllocatedList>
inline bool isReallocationNeeded(
	const RequestedList &requestedScreens,
	const AllocatedList &allocatedScreens,
	const RequestedList &lastFailedScreens,
	const RecoveryTracker &recovery,
	std::uint64_t nowMs)
{
	if (allocatedScreens.empty()) {
		if (requestedScreens.empty())
			return false;
		if (!recovery.hasFailure)
			return true;
		if (!screenListsMatch(requestedScreens, lastFailedScreens))
			return true;
		return recovery.shouldRetryReallocate(nowMs);
	}

	if (static_cast<std::size_t>(requestedScreens.size()) != static_cast<std::size_t>(allocatedScreens.size()))
		return true;

	using ReqIndex = decltype(requestedScreens.size());
	using AllocIndex = decltype(allocatedScreens.size());
	const std::size_t count = static_cast<std::size_t>(requestedScreens.size());
	for (std::size_t i = 0; i < count; ++i) {
		const auto &req = requestedScreens[static_cast<ReqIndex>(i)];
		const auto &alloc = allocatedScreens[static_cast<AllocIndex>(i)].screenInfo;
		if (req.rect != alloc.rect || req.handle != alloc.handle)
			return true;
	}

	return false;
}

} // namespace WinAPIRecovery
