/*
 * PrismatikFft.hpp
 *
 *	Project: Lightpack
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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace PrismatikMath
{
	/**
	 * Pure-C++17 radix-2 real-to-magnitude FFT analyzer with normalized Hann windowing.
	 *
	 * Matches the normalization and scaling used by PulseAudioSoundManager and
	 * MacOSSoundManager: a unit-amplitude sine wave on an integer bin produces ~1.0
	 * at that bin (DC bin scaled by 1.0, positive bins scaled by 2.0).
	 */
	class RealFftAnalyzer
	{
	public:
		explicit RealFftAnalyzer(size_t sampleCount = 2048);

		size_t sampleCount() const;
		size_t spectrumSize() const;
		const std::vector<float>& window() const;

		void computeSpectrum(const float* timeDomainSamples, float* outMagnitudes);

	private:
		size_t m_sampleCount{0};
		std::vector<float> m_window;
		std::vector<size_t> m_bitReverse;
		std::vector<float> m_twiddleCos;
		std::vector<float> m_twiddleSin;
		std::vector<float> m_re;
		std::vector<float> m_im;
	};

	/**
	 * Fixed-capacity mono float32 ring buffer with interleaved PCM conversion and downmixing.
	 */
	class AudioRingBuffer
	{
	public:
		explicit AudioRingBuffer(size_t capacity = 2048);

		void reset();
		size_t capacity() const;

		void pushSample(float monoSample);
		void pushSilence(size_t frameCount);
		void pushInterleavedFloat32(const float* samples, size_t frameCount, size_t channels);
		void pushInterleavedInt16(const int16_t* samples, size_t frameCount, size_t channels);
		void pushInterleavedInt24(const uint8_t* bytes, size_t frameCount, size_t channels);
		void pushInterleavedInt32(const int32_t* samples, size_t frameCount, size_t channels);

		void copyLinearized(float* outSamples) const;

	private:
		template <typename ReadSampleFn>
		void pushInterleavedImpl(size_t frameCount, size_t channels, ReadSampleFn&& readSample);

		std::vector<float> m_samples;
		size_t m_writePos{0};
	};
}
