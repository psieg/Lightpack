/*
 * WindowsSoundManagerPolicy.hpp
 *
 *	Project: Lightpack
 *
 *	Copyright (c) 2026 Lightpack team
 *
 *	Lightpack a USB content-driving ambient lighting system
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

#include <QString>
#include <cstdint>

namespace WindowsSoundManagerPolicy
{

constexpr uint16_t kWaveFormatPcm = 0x0001u;
constexpr uint16_t kWaveFormatIeeeFloat = 0x0003u;
constexpr uint16_t kWaveFormatExtensible = 0xFFFEu;
constexpr uint16_t kMinExtensibleCbSize = 22u; // sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)

constexpr uint32_t kAudclntEDeviceInvalidated = 0x88890004u;
constexpr uint32_t kAudclntEDeviceInUse = 0x8889000Au;
constexpr uint32_t kAudclntEEndpointCreateFailed = 0x8889000Fu;
constexpr uint32_t kAudclntEServiceNotRunning = 0x88890010u;
constexpr uint32_t kAudclntEResourcesInvalidated = 0x88890026u;
constexpr uint32_t kWinErrorNotFoundHr = 0x80070490u; // HRESULT_FROM_WIN32(ERROR_NOT_FOUND)

enum class SampleFormat
{
	Unknown,
	Float32,
	Int16,
	Int24,
	Int32
};

struct WaveFormatDescriptor
{
	uint16_t formatTag{ 0 };
	uint16_t channels{ 0 };
	uint16_t bitsPerSample{ 0 };
	uint16_t blockAlign{ 0 };
	uint16_t cbSize{ 0 };
	bool isSubFormatPcm{ false };
	bool isSubFormatIeeeFloat{ false };
};

inline SampleFormat detectSampleFormat(const WaveFormatDescriptor& fmt)
{
	if (fmt.channels == 0 || fmt.bitsPerSample == 0 || (fmt.bitsPerSample % 8u) != 0)
		return SampleFormat::Unknown;

	// Compute in uint32_t so large nChannels * bytesPerSample cannot truncate mod 65536
	// and match a small nBlockAlign on malformed WAVEFORMATEX headers.
	const uint32_t bytesPerSample = static_cast<uint32_t>(fmt.bitsPerSample / 8u);
	const uint32_t expectedBlockAlign = static_cast<uint32_t>(fmt.channels) * bytesPerSample;
	if (static_cast<uint32_t>(fmt.blockAlign) != expectedBlockAlign)
		return SampleFormat::Unknown;

	if (fmt.formatTag == kWaveFormatIeeeFloat)
		return (fmt.bitsPerSample == 32u) ? SampleFormat::Float32 : SampleFormat::Unknown;

	if (fmt.formatTag == kWaveFormatPcm) {
		switch (fmt.bitsPerSample) {
		case 16u: return SampleFormat::Int16;
		case 24u: return SampleFormat::Int24;
		case 32u: return SampleFormat::Int32;
		default: return SampleFormat::Unknown;
		}
	}

	if (fmt.formatTag == kWaveFormatExtensible && fmt.cbSize >= kMinExtensibleCbSize) {
		if (fmt.isSubFormatIeeeFloat)
			return (fmt.bitsPerSample == 32u) ? SampleFormat::Float32 : SampleFormat::Unknown;
		if (fmt.isSubFormatPcm) {
			switch (fmt.bitsPerSample) {
			case 16u: return SampleFormat::Int16;
			case 24u: return SampleFormat::Int24;
			case 32u: return SampleFormat::Int32;
			default: return SampleFormat::Unknown;
			}
		}
	}

	return SampleFormat::Unknown;
}

struct ParsedDeviceId
{
	bool useDefault{ true };
	bool isLoopback{ true };
	bool recognized{ true };
	QString endpointId;
};

inline ParsedDeviceId parseWasapiDeviceId(const QString& deviceId)
{
	ParsedDeviceId result;
	const QString trimmed = deviceId.trimmed();
	const QString loopbackPrefix = QStringLiteral("loopback:");
	const QString inputPrefix = QStringLiteral("input:");

	if (trimmed.isEmpty() || trimmed == QStringLiteral("default_output")) {
		result.useDefault = true;
		result.isLoopback = true;
		result.recognized = true;
	} else if (trimmed == QStringLiteral("default_input")) {
		result.useDefault = true;
		result.isLoopback = false;
		result.recognized = true;
	} else if (trimmed.startsWith(loopbackPrefix) && trimmed.size() > loopbackPrefix.size()) {
		result.useDefault = false;
		result.isLoopback = true;
		result.recognized = true;
		result.endpointId = trimmed.mid(loopbackPrefix.size());
	} else if (trimmed.startsWith(inputPrefix) && trimmed.size() > inputPrefix.size()) {
		result.useDefault = false;
		result.isLoopback = false;
		result.recognized = true;
		result.endpointId = trimmed.mid(inputPrefix.size());
	} else {
		result.useDefault = true;
		result.isLoopback = true;
		result.recognized = false;
	}

	return result;
}

enum class ErrorAction
{
	ReopenImmediately,
	ReopenWithBackoff
};

inline ErrorAction classifyWasapiError(uint32_t hr)
{
	switch (hr) {
	case kAudclntEDeviceInvalidated:
	case kAudclntEResourcesInvalidated:
		return ErrorAction::ReopenImmediately;
	case kAudclntEServiceNotRunning:
	case kAudclntEEndpointCreateFailed:
	case kAudclntEDeviceInUse:
	case kWinErrorNotFoundHr:
	default:
		return ErrorAction::ReopenWithBackoff;
	}
}

inline uint32_t reopenBackoffMs(int consecutiveFailures)
{
	if (consecutiveFailures <= 0)
		return 0u;
	if (consecutiveFailures == 1)
		return 100u;
	if (consecutiveFailures == 2)
		return 250u;
	if (consecutiveFailures == 3)
		return 500u;
	if (consecutiveFailures == 4)
		return 1000u;
	return 2000u;
}

constexpr uint64_t kHealthyStreamResetMs = 1000u;

inline bool shouldResetFailureCount(uint64_t healthyElapsedMs)
{
	return healthyElapsedMs >= kHealthyStreamResetMs;
}

} // namespace WindowsSoundManagerPolicy
