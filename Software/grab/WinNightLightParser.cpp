/*
 * WinNightLightParser.cpp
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

#include "WinNightLightParser.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Grab
{
namespace WinNightLight
{

namespace
{

constexpr std::uint8_t kCbMagic[4] = { 0x43, 0x42, 0x01, 0x00 }; // "CB", CompactBinary v1
constexpr int kMaxNestingDepth = 32;

// Bond CompactBinary v1 data types
constexpr std::uint8_t kBtStop = 0;
constexpr std::uint8_t kBtBool = 2;
constexpr std::uint8_t kBtUInt8 = 3;
constexpr std::uint8_t kBtUInt16 = 4;
constexpr std::uint8_t kBtUInt32 = 5;
constexpr std::uint8_t kBtUInt64 = 6;
constexpr std::uint8_t kBtFloat = 7;
constexpr std::uint8_t kBtDouble = 8;
constexpr std::uint8_t kBtString = 9;
constexpr std::uint8_t kBtStruct = 10;
constexpr std::uint8_t kBtList = 11;
constexpr std::uint8_t kBtSet = 12;
constexpr std::uint8_t kBtMap = 13;
constexpr std::uint8_t kBtInt8 = 14;
constexpr std::uint8_t kBtInt16 = 15;
constexpr std::uint8_t kBtInt32 = 16;
constexpr std::uint8_t kBtInt64 = 17;
constexpr std::uint8_t kBtWString = 18;

bool hasCbMagic(const std::uint8_t *data, std::size_t size)
{
	return size >= sizeof(kCbMagic) && std::memcmp(data, kCbMagic, sizeof(kCbMagic)) == 0;
}

bool readByte(const std::uint8_t *data, std::size_t size, std::size_t &pos, std::uint8_t &out)
{
	if (pos >= size)
		return false;
	out = data[pos++];
	return true;
}

bool readVarint(const std::uint8_t *data, std::size_t size, std::size_t &pos, std::uint64_t &out)
{
	out = 0;
	unsigned int shift = 0;
	while (pos < size)
	{
		const std::uint8_t byte = data[pos++];
		if (shift >= 64 || (shift == 63 && byte > 1u))
			return false;
		out |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
		if ((byte & 0x80u) == 0)
			return true;
		shift += 7;
	}
	return false;
}

std::int64_t zigZagDecode(std::uint64_t value)
{
	// Unsigned negation avoids signed overflow UB on UINT64_MAX.
	const std::uint64_t decoded = (value >> 1) ^ (0u - (value & 1u));
	return static_cast<std::int64_t>(decoded);
}

bool readFieldHeader(
	const std::uint8_t *data,
	std::size_t size,
	std::size_t &pos,
	std::uint8_t &typeOut,
	std::uint16_t &idOut)
{
	std::uint8_t raw = 0;
	if (!readByte(data, size, pos, raw))
		return false;

	typeOut = static_cast<std::uint8_t>(raw & 0x1Fu);
	if (typeOut == kBtStop)
	{
		idOut = 0;
		return true;
	}

	const std::uint8_t idTag = static_cast<std::uint8_t>(raw & 0xE0u);
	if (idTag == 0xC0u)
	{
		std::uint8_t idByte = 0;
		if (!readByte(data, size, pos, idByte))
			return false;
		idOut = idByte;
	}
	else if (idTag == 0xE0u)
	{
		std::uint8_t lo = 0;
		std::uint8_t hi = 0;
		if (!readByte(data, size, pos, lo) || !readByte(data, size, pos, hi))
			return false;
		idOut = static_cast<std::uint16_t>(lo) | static_cast<std::uint16_t>(hi << 8);
	}
	else
	{
		idOut = static_cast<std::uint16_t>(idTag >> 5);
	}
	return true;
}

bool skipValue(const std::uint8_t *data, std::size_t size, std::size_t &pos, std::uint8_t type, int depth)
{
	if (depth > kMaxNestingDepth)
		return false;

	std::uint64_t value = 0;
	switch (type)
	{
	case kBtBool:
	case kBtUInt8:
	case kBtInt8:
		if (size - pos < 1)
			return false;
		pos += 1;
		return true;
	case kBtUInt16:
	case kBtUInt32:
	case kBtUInt64:
	case kBtInt16:
	case kBtInt32:
	case kBtInt64:
		return readVarint(data, size, pos, value);
	case kBtFloat:
		if (size - pos < 4)
			return false;
		pos += 4;
		return true;
	case kBtDouble:
		if (size - pos < 8)
			return false;
		pos += 8;
		return true;
	case kBtString:
	case kBtWString:
	{
		if (!readVarint(data, size, pos, value))
			return false;
		const std::size_t unitSize = (type == kBtWString) ? 2u : 1u;
		if (value > (size - pos) / unitSize)
			return false;
		pos += static_cast<std::size_t>(value) * unitSize;
		return true;
	}
	case kBtStruct:
		for (;;)
		{
			std::uint8_t fieldType = 0;
			std::uint16_t fieldId = 0;
			if (!readFieldHeader(data, size, pos, fieldType, fieldId))
				return false;
			if (fieldType == kBtStop)
				return true;
			if (!skipValue(data, size, pos, fieldType, depth + 1))
				return false;
		}
	case kBtList:
	case kBtSet:
	{
		std::uint8_t elemRaw = 0;
		if (!readByte(data, size, pos, elemRaw))
			return false;
		const std::uint8_t elemType = static_cast<std::uint8_t>(elemRaw & 0x1Fu);
		if (!readVarint(data, size, pos, value))
			return false;
		if (value > (size - pos))
			return false;
		for (std::uint64_t i = 0; i < value; ++i)
		{
			if (!skipValue(data, size, pos, elemType, depth + 1))
				return false;
		}
		return true;
	}
	case kBtMap:
	{
		std::uint8_t keyRaw = 0;
		std::uint8_t valRaw = 0;
		if (!readByte(data, size, pos, keyRaw) || !readByte(data, size, pos, valRaw))
			return false;
		const std::uint8_t keyType = static_cast<std::uint8_t>(keyRaw & 0x1Fu);
		const std::uint8_t valType = static_cast<std::uint8_t>(valRaw & 0x1Fu);
		if (!readVarint(data, size, pos, value))
			return false;
		if (value > (size - pos) / 2u)
			return false;
		for (std::uint64_t i = 0; i < value; ++i)
		{
			if (!skipValue(data, size, pos, keyType, depth + 1) ||
				!skipValue(data, size, pos, valType, depth + 1))
			{
				return false;
			}
		}
		return true;
	}
	default:
		return false;
	}
}

bool extractInnerFromOuterEnvelope(
	const std::uint8_t *data,
	std::size_t size,
	const std::uint8_t *&innerData,
	std::size_t &innerSize)
{
	if (!hasCbMagic(data, size))
		return false;

	innerData = nullptr;
	innerSize = 0;
	std::size_t pos = sizeof(kCbMagic);

	for (;;)
	{
		std::uint8_t fieldType = 0;
		std::uint16_t fieldId = 0;
		if (!readFieldHeader(data, size, pos, fieldType, fieldId))
			return false;
		if (fieldType == kBtStop)
			break;

		if (fieldId == 1 && fieldType == kBtStruct)
		{
			for (;;)
			{
				std::uint8_t f1Type = 0;
				std::uint16_t f1Id = 0;
				if (!readFieldHeader(data, size, pos, f1Type, f1Id))
					return false;
				if (f1Type == kBtStop)
					break;

				if (f1Id == 1 && f1Type == kBtStruct)
				{
					for (;;)
					{
						std::uint8_t f2Type = 0;
						std::uint16_t f2Id = 0;
						if (!readFieldHeader(data, size, pos, f2Type, f2Id))
							return false;
						if (f2Type == kBtStop)
							break;

						if (f2Id == 1 && f2Type == kBtList)
						{
							std::uint8_t elemRaw = 0;
							if (!readByte(data, size, pos, elemRaw))
								return false;
							const std::uint8_t elemType = static_cast<std::uint8_t>(elemRaw & 0x1Fu);
							std::uint64_t length = 0;
							if (!readVarint(data, size, pos, length))
								return false;
							if (elemType != kBtInt8 && elemType != kBtUInt8)
								return false;
							if (length > size - pos)
								return false;
							innerData = data + pos;
							innerSize = static_cast<std::size_t>(length);
							pos += static_cast<std::size_t>(length);
						}
						else if (!skipValue(data, size, pos, f2Type, 2))
						{
							return false;
						}
					}
				}
				else if (!skipValue(data, size, pos, f1Type, 1))
				{
					return false;
				}
			}
		}
		else if (!skipValue(data, size, pos, fieldType, 0))
		{
			return false;
		}
	}

	return innerData != nullptr;
}

bool locateInnerPayload(
	const std::uint8_t *data,
	std::size_t size,
	bool allowLegacyHeader,
	const std::uint8_t *&innerData,
	std::size_t &innerSize)
{
	if (!data || size < sizeof(kCbMagic))
		return false;

	if (hasCbMagic(data, size))
		return extractInnerFromOuterEnvelope(data, size, innerData, innerSize);

	if (allowLegacyHeader && size >= kLegacyHeaderSize + sizeof(kCbMagic) &&
		hasCbMagic(data + kLegacyHeaderSize, size - kLegacyHeaderSize))
	{
		innerData = data + kLegacyHeaderSize;
		innerSize = size - kLegacyHeaderSize;
		return true;
	}

	return false;
}

bool parseInnerState(const std::uint8_t *data, std::size_t size, State &out)
{
	if (!hasCbMagic(data, size))
		return false;

	State parsed;
	std::size_t pos = sizeof(kCbMagic);
	bool sawStop = false;

	while (pos < size)
	{
		std::uint8_t fieldType = 0;
		std::uint16_t fieldId = 0;
		if (!readFieldHeader(data, size, pos, fieldType, fieldId))
			return false;
		if (fieldType == kBtStop)
		{
			sawStop = true;
			break;
		}

		std::uint64_t value = 0;
		if (fieldId == 0 && fieldType == kBtInt32)
		{
			if (!readVarint(data, size, pos, value))
				return false;
			parsed.active = (zigZagDecode(value) == 0);
		}
		else if (fieldId == 10 && fieldType == kBtInt32)
		{
			if (!readVarint(data, size, pos, value))
				return false;
			const std::int64_t decoded = zigZagDecode(value);
			if (decoded < std::numeric_limits<std::int32_t>::min() ||
				decoded > std::numeric_limits<std::int32_t>::max())
			{
				return false;
			}
			parsed.trigger = static_cast<std::int32_t>(decoded);
		}
		else if (fieldId == 20 && fieldType == kBtUInt64)
		{
			if (!readVarint(data, size, pos, parsed.changedOn))
				return false;
		}
		else if (fieldId == 30 && fieldType == kBtBool)
		{
			std::uint8_t flag = 0;
			if (!readByte(data, size, pos, flag))
				return false;
			parsed.usable = (flag != 0);
		}
		else if (!skipValue(data, size, pos, fieldType, 0))
		{
			return false;
		}
	}

	if (!sawStop)
		return false;

	out = parsed;
	return true;
}

bool parseInnerSettings(const std::uint8_t *data, std::size_t size, Settings &out)
{
	if (!hasCbMagic(data, size))
		return false;

	Settings parsed;
	std::size_t pos = sizeof(kCbMagic);
	bool sawStop = false;

	while (pos < size)
	{
		std::uint8_t fieldType = 0;
		std::uint16_t fieldId = 0;
		if (!readFieldHeader(data, size, pos, fieldType, fieldId))
			return false;
		if (fieldType == kBtStop)
		{
			sawStop = true;
			break;
		}

		if (fieldId == 0 && fieldType == kBtBool)
		{
			std::uint8_t flag = 0;
			if (!readByte(data, size, pos, flag))
				return false;
			parsed.enabled = (flag != 0);
		}
		else if (fieldId == 10 && fieldType == kBtBool)
		{
			std::uint8_t flag = 0;
			if (!readByte(data, size, pos, flag))
				return false;
			parsed.onSunSchedule = (flag != 0);
		}
		else if (fieldId == 40 && fieldType == kBtInt16)
		{
			std::uint64_t value = 0;
			if (!readVarint(data, size, pos, value))
				return false;
			parsed.colorTemperature = clampColorTemperature(zigZagDecode(value));
		}
		else if (fieldId == 70 && fieldType == kBtBool)
		{
			std::uint8_t flag = 0;
			if (!readByte(data, size, pos, flag))
				return false;
			parsed.previewing = (flag != 0);
		}
		else if (!skipValue(data, size, pos, fieldType, 0))
		{
			return false;
		}
	}

	if (!sawStop)
		return false;

	out = parsed;
	return true;
}

} // namespace

std::uint16_t clampColorTemperature(std::int64_t kelvin)
{
	if (kelvin < static_cast<std::int64_t>(kMinColorTemperature))
		return kMinColorTemperature;
	if (kelvin > static_cast<std::int64_t>(kMaxColorTemperature))
		return kMaxColorTemperature;
	return static_cast<std::uint16_t>(kelvin);
}

bool parseStateBlob(
	const std::uint8_t *data,
	std::size_t size,
	State &out,
	bool allowLegacyHeader)
{
	const std::uint8_t *innerData = nullptr;
	std::size_t innerSize = 0;
	if (!locateInnerPayload(data, size, allowLegacyHeader, innerData, innerSize))
		return false;
	return parseInnerState(innerData, innerSize, out);
}

bool parseSettingsBlob(
	const std::uint8_t *data,
	std::size_t size,
	Settings &out,
	bool allowLegacyHeader)
{
	const std::uint8_t *innerData = nullptr;
	std::size_t innerSize = 0;
	if (!locateInnerPayload(data, size, allowLegacyHeader, innerData, innerSize))
		return false;
	return parseInnerSettings(innerData, innerSize, out);
}

void TransitionSmoother::reset(bool active, bool previewing, std::uint16_t colorTemperature, std::int64_t nowMs)
{
	const std::uint16_t target = (active || previewing) ? clampColorTemperature(colorTemperature) : kMaxColorTemperature;
	m_initialized = true;
	m_active = active;
	m_previewing = previewing;
	m_startTemp = target;
	m_targetTemp = target;
	m_startMs = nowMs;
	m_durationMs = 0;
}

void TransitionSmoother::update(
	bool active,
	bool previewing,
	std::int32_t trigger,
	std::uint16_t colorTemperatureValue,
	std::int64_t nowMs)
{
	if (!m_initialized)
	{
		reset(active, previewing, colorTemperatureValue, nowMs);
		return;
	}

	const std::uint16_t current = colorTemperature(nowMs);
	const std::uint16_t newTarget = (active || previewing) ? clampColorTemperature(colorTemperatureValue) : kMaxColorTemperature;
	const bool activeChanged = (active != m_active);
	const bool wasPreviewing = m_previewing;

	m_active = active;
	m_previewing = previewing;

	if (previewing)
	{
		m_startTemp = newTarget;
		m_targetTemp = newTarget;
		m_startMs = nowMs;
		m_durationMs = 0;
	}
	else if (activeChanged && newTarget != current)
	{
		m_startTemp = current;
		m_targetTemp = newTarget;
		m_startMs = nowMs;
		m_durationMs = (trigger == kTriggerManual) ? kManualTransitionDurationMs : kAutoTransitionDurationMs;
	}
	else if (activeChanged)
	{
		// Active state toggled, but effective target already matches current temperature.
		m_startTemp = newTarget;
		m_targetTemp = newTarget;
		m_startMs = nowMs;
		m_durationMs = 0;
	}
	else if (wasPreviewing || newTarget != m_targetTemp)
	{
		m_startTemp = newTarget;
		m_targetTemp = newTarget;
		m_startMs = nowMs;
		m_durationMs = 0;
	}
}

std::uint16_t TransitionSmoother::colorTemperature(std::int64_t nowMs) const
{
	if (!m_initialized)
		return kMaxColorTemperature;
	if (m_durationMs <= 0)
		return m_targetTemp;
	if (nowMs <= m_startMs)
		return m_startTemp;

	const std::int64_t elapsed = nowMs - m_startMs;
	if (elapsed >= m_durationMs)
		return m_targetTemp;

	const double t = static_cast<double>(elapsed) / static_cast<double>(m_durationMs);
	const double interpolated = static_cast<double>(m_startTemp) +
		(static_cast<double>(m_targetTemp) - static_cast<double>(m_startTemp)) * t;
	return clampColorTemperature(static_cast<std::int64_t>(std::llround(interpolated)));
}

bool TransitionSmoother::isEngaged(std::int64_t nowMs) const
{
	if (!m_initialized)
		return false;
	return colorTemperature(nowMs) < kMaxColorTemperature ||
		((m_active || m_previewing) && m_targetTemp < kMaxColorTemperature);
}

} // namespace WinNightLight
} // namespace Grab
