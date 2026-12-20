/*
 * WinNightLightParser.hpp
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

namespace Grab
{
namespace WinNightLight
{

inline constexpr std::uint16_t kMinColorTemperature = 1200;
inline constexpr std::uint16_t kMaxColorTemperature = 6500;
inline constexpr std::int64_t kManualTransitionDurationMs = 2000;
inline constexpr std::int64_t kAutoTransitionDurationMs = 120000;
inline constexpr std::int32_t kTriggerAuto = 0;
inline constexpr std::int32_t kTriggerManual = 1;
inline constexpr std::size_t kLegacyHeaderSize = 16;

struct State
{
	bool active = false;         // Field 0 (BT_INT32): present with value 0 when active; absent when off
	std::int32_t trigger = 0;    // Field 10 (BT_INT32): 0 = scheduled/auto, 1 = manual
	std::uint64_t changedOn = 0; // Field 20 (BT_UINT64): Windows FILETIME
	bool usable = true;          // Field 30 (BT_BOOL): default true
};

struct Settings
{
	bool enabled = false;                                  // Field 0 (BT_BOOL): schedule enabled
	bool onSunSchedule = true;                             // Field 10 (BT_BOOL): default true
	std::uint16_t colorTemperature = kMaxColorTemperature; // Field 40 (BT_INT16): clamped [1200, 6500]
	bool previewing = false;                               // Field 70 (BT_BOOL): true while dragging slider
};

std::uint16_t clampColorTemperature(std::int64_t kelvin);

// Parses a Windows CloudStore bluelightreductionstate REG_BINARY Data blob.
// When allowLegacyHeader is true, also accepts pre-1909 blobs that prefix the
// inner CompactBinary v1 payload with a 16-byte header.
bool parseStateBlob(
	const std::uint8_t *data,
	std::size_t size,
	State &out,
	bool allowLegacyHeader = true);

// Parses a Windows CloudStore bluelightreduction.settings REG_BINARY Data blob.
// When allowLegacyHeader is true, also accepts pre-1909 blobs that prefix the
// inner CompactBinary v1 payload with a 16-byte header.
bool parseSettingsBlob(
	const std::uint8_t *data,
	std::size_t size,
	Settings &out,
	bool allowLegacyHeader = true);

// Smooths Night Light color temperature transitions using a monotonic millisecond clock.
class TransitionSmoother
{
public:
	TransitionSmoother() = default;

	void reset(bool active, bool previewing, std::uint16_t colorTemperature, std::int64_t nowMs);
	void update(bool active, bool previewing, std::int32_t trigger, std::uint16_t colorTemperature, std::int64_t nowMs);

	std::uint16_t colorTemperature(std::int64_t nowMs) const;
	bool isEngaged(std::int64_t nowMs) const;

private:
	bool m_initialized = false;
	bool m_active = false;
	bool m_previewing = false;
	std::uint16_t m_startTemp = kMaxColorTemperature;
	std::uint16_t m_targetTemp = kMaxColorTemperature;
	std::int64_t m_startMs = 0;
	std::int64_t m_durationMs = 0;
};

} // namespace WinNightLight
} // namespace Grab
