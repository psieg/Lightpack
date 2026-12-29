/*
 * MacOSSoundManagerPolicy.hpp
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

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace MacOSSoundManagerPolicy
{

constexpr unsigned int kDefaultSampleRateHz = 44100u;
constexpr unsigned int kMaxSampleRateHz = 1000000u;
constexpr int kDefaultOutputId = -1;
constexpr int kDefaultInputId = -2;

inline unsigned int sanitizeSampleRate(double rawSampleRate, unsigned int defaultRate = kDefaultSampleRateHz)
{
	if (!std::isfinite(rawSampleRate) || rawSampleRate <= 0.0 || rawSampleRate > static_cast<double>(kMaxSampleRateHz))
		return defaultRate;
	return std::clamp<unsigned int>(static_cast<unsigned int>(std::lround(rawSampleRate)), 1u, kMaxSampleRateHz);
}

inline size_t scoreAudioFormat(
	bool isAudio,
	bool isLinearPcm,
	bool isSignedInt,
	bool isFloat,
	uint32_t bitsPerChannel,
	double sampleRate)
{
	if (!isAudio || !isLinearPcm)
		return 0;

	if (isSignedInt) {
		if (bitsPerChannel != 16u && bitsPerChannel != 24u && bitsPerChannel != 32u)
			return 0;
	} else if (isFloat) {
		if (bitsPerChannel != 32u && bitsPerChannel != 64u)
			return 0;
	} else {
		return 0;
	}

	size_t score = 0;
	if (bitsPerChannel == 16u)
		score += 3;
	else
		score += 1;

	if (sampleRate == 44100.0)
		score += 3;
	else if (sampleRate == 48000.0 || sampleRate == 32000.0)
		score += 1;

	return score;
}

struct AudioBufferLayout
{
	size_t bytesPerSample{ 0 };
	size_t stride{ 1 };
	size_t rightChannelOffset{ 0 };
	bool hasRightChannel{ false };
};

inline bool validateAudioBufferLayout(
	size_t totalLength,
	size_t numSamples,
	uint32_t bitsPerChannel,
	uint32_t channelsPerFrame,
	uint32_t bytesPerFrame,
	bool isPacked,
	bool isNonInterleaved,
	AudioBufferLayout &outLayout)
{
	outLayout = AudioBufferLayout{};

	if (totalLength == 0 || numSamples == 0 || bitsPerChannel == 0 || (bitsPerChannel % 8u) != 0 || channelsPerFrame == 0)
		return false;

	const size_t bytesPerSample = static_cast<size_t>(bitsPerChannel / 8u);
	const size_t channels = static_cast<size_t>(channelsPerFrame);
	if (!isPacked) {
		const size_t expectedBytesPerFrame = isNonInterleaved ? bytesPerSample : (bytesPerSample * channels);
		if (!isNonInterleaved && bytesPerSample > (static_cast<size_t>(bytesPerFrame) / channels))
			return false;
		if (expectedBytesPerFrame != static_cast<size_t>(bytesPerFrame))
			return false;
	}

	if (channels == 1) {
		if (numSamples > totalLength / bytesPerSample)
			return false;
		outLayout.bytesPerSample = bytesPerSample;
		outLayout.stride = 1;
		outLayout.rightChannelOffset = 0;
		outLayout.hasRightChannel = false;
		return true;
	}

	if (isNonInterleaved) {
		if ((totalLength % channels) != 0)
			return false;
		const size_t channelBytes = totalLength / channels;
		if (channelBytes == 0 || (channelBytes % bytesPerSample) != 0 || numSamples > channelBytes / bytesPerSample)
			return false;
		outLayout.bytesPerSample = bytesPerSample;
		outLayout.stride = 1;
		outLayout.rightChannelOffset = channelBytes;
		outLayout.hasRightChannel = true;
		return true;
	}

	if (bytesPerSample > totalLength / channels)
		return false;
	const size_t frameBytes = bytesPerSample * channels;
	if (numSamples > totalLength / frameBytes)
		return false;
	outLayout.bytesPerSample = bytesPerSample;
	outLayout.stride = channels;
	outLayout.rightChannelOffset = bytesPerSample;
	outLayout.hasRightChannel = true;
	return true;
}

struct DeviceSelectionResult
{
	int selectedIndex{ -1 };
	bool usedFallback{ false };
	bool outOfRange{ false };
	bool incompatibleSelected{ false };
};

inline DeviceSelectionResult selectDeviceIndex(
	int savedDevice,
	int defaultDeviceIndex,
	const std::vector<bool> &deviceCompatible)
{
	DeviceSelectionResult result;

	if (savedDevice >= 0 && static_cast<size_t>(savedDevice) < deviceCompatible.size()) {
		if (deviceCompatible[static_cast<size_t>(savedDevice)]) {
			result.selectedIndex = savedDevice;
			return result;
		}
		result.incompatibleSelected = true;
	} else if (savedDevice != kDefaultInputId && savedDevice != kDefaultOutputId) {
		result.outOfRange = true;
	}

	if (defaultDeviceIndex >= 0
		&& static_cast<size_t>(defaultDeviceIndex) < deviceCompatible.size()
		&& deviceCompatible[static_cast<size_t>(defaultDeviceIndex)])
	{
		result.selectedIndex = defaultDeviceIndex;
		result.usedFallback = (result.incompatibleSelected || result.outOfRange);
		return result;
	}

	for (size_t i = 0; i < deviceCompatible.size(); ++i) {
		if (deviceCompatible[i]) {
			result.selectedIndex = static_cast<int>(i);
			result.usedFallback = (result.incompatibleSelected || result.outOfRange);
			return result;
		}
	}

	result.selectedIndex = -1;
	result.usedFallback = (result.incompatibleSelected || result.outOfRange);
	return result;
}

struct PostAuthorizationAction
{
	bool shouldInit{ false };
	bool shouldRequestDeviceList{ false };
	bool shouldStart{ false };
	bool shouldClearEnabled{ false };
};

inline PostAuthorizationAction decidePostAuthorizationAction(bool granted, bool isRequested)
{
	if (granted)
		return { true, true, isRequested, false };
	return { false, false, false, true };
}

struct SharedCaptureState
{
	std::atomic<bool> alive{ true };
	std::atomic<uint64_t> generation{ 0 };
	std::atomic<bool> frameUpdatePending{ false };
	// Leaf mutex (never held across GCD dispatch or AVFoundation calls) protecting staged FFT & sample rate.
	std::mutex fftMutex;
	std::vector<float> fftStaging;
	unsigned int stagedSampleRate{ kDefaultSampleRateHz };
	bool hasStagedSampleRate{ false };

	explicit SharedCaptureState(size_t fftSize)
		: fftStaging(fftSize, 0.0f)
	{
	}

	void publishFft(const float *magnitudes, size_t count, unsigned int sampleRate)
	{
		std::lock_guard<std::mutex> lock(fftMutex);
		if (fftStaging.size() < count)
			fftStaging.resize(count, 0.0f);
		for (size_t i = 0; i < count; ++i) {
			const float v = magnitudes ? magnitudes[i] : 0.0f;
			fftStaging[i] = (std::isfinite(v) && v >= 0.0f) ? v : 0.0f;
		}
		stagedSampleRate = sampleRate;
		hasStagedSampleRate = true;
	}

	bool consumeFft(float *dest, size_t count, unsigned int &outSampleRate)
	{
		std::lock_guard<std::mutex> lock(fftMutex);
		if (dest != nullptr) {
			const size_t copyCount = std::min(count, fftStaging.size());
			std::copy_n(fftStaging.data(), copyCount, dest);
			if (copyCount < count)
				std::fill_n(dest + copyCount, count - copyCount, 0.0f);
		}
		outSampleRate = stagedSampleRate;
		return hasStagedSampleRate;
	}

	void clearFft()
	{
		std::lock_guard<std::mutex> lock(fftMutex);
		std::fill(fftStaging.begin(), fftStaging.end(), 0.0f);
		stagedSampleRate = kDefaultSampleRateHz;
		hasStagedSampleRate = false;
	}
};

} // namespace MacOSSoundManagerPolicy
