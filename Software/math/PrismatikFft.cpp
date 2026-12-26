/*
 * PrismatikFft.cpp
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

#include "PrismatikFft.hpp"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr double kPi = 3.14159265358979323846;

	bool isPowerOfTwoAtLeast4(size_t n)
	{
		return n >= 4 && (n & (n - 1)) == 0;
	}
}

namespace PrismatikMath
{
	RealFftAnalyzer::RealFftAnalyzer(size_t sampleCount)
	{
		if (!isPowerOfTwoAtLeast4(sampleCount))
			return;

		m_sampleCount = sampleCount;
		m_window.resize(sampleCount);
		m_bitReverse.resize(sampleCount);
		m_twiddleCos.resize(sampleCount / 2);
		m_twiddleSin.resize(sampleCount / 2);
		m_re.resize(sampleCount);
		m_im.resize(sampleCount);

		// Normalized Hann window matching PulseAudioSoundManager (sum == 1.0)
		double windowSum = 0.0;
		const double denom = static_cast<double>(sampleCount - 1);
		for (size_t i = 0; i < sampleCount; ++i) {
			const double w = 0.5 * (1.0 - std::cos((2.0 * kPi * static_cast<double>(i)) / denom));
			m_window[i] = static_cast<float>(w);
			windowSum += static_cast<double>(m_window[i]);
		}
		if (windowSum > 0.0) {
			const double invSum = 1.0 / windowSum;
			for (size_t i = 0; i < sampleCount; ++i)
				m_window[i] = static_cast<float>(static_cast<double>(m_window[i]) * invSum);
		}

		size_t log2N = 0;
		for (size_t n = sampleCount; n > 1; n >>= 1)
			++log2N;

		for (size_t i = 0; i < sampleCount; ++i) {
			size_t rev = 0;
			size_t val = i;
			for (size_t bit = 0; bit < log2N; ++bit) {
				rev = (rev << 1) | (val & 1u);
				val >>= 1;
			}
			m_bitReverse[i] = rev;
		}

		for (size_t k = 0; k < sampleCount / 2; ++k) {
			const double angle = -2.0 * kPi * static_cast<double>(k) / static_cast<double>(sampleCount);
			m_twiddleCos[k] = static_cast<float>(std::cos(angle));
			m_twiddleSin[k] = static_cast<float>(std::sin(angle));
		}
	}

	size_t RealFftAnalyzer::sampleCount() const
	{
		return m_sampleCount;
	}

	size_t RealFftAnalyzer::spectrumSize() const
	{
		return m_sampleCount / 2;
	}

	const std::vector<float>& RealFftAnalyzer::window() const
	{
		return m_window;
	}

	void RealFftAnalyzer::computeSpectrum(const float* timeDomainSamples, float* outMagnitudes)
	{
		if (!timeDomainSamples || !outMagnitudes || m_sampleCount < 4)
			return;

		for (size_t i = 0; i < m_sampleCount; ++i) {
			const size_t rev = m_bitReverse[i];
			const float sample = std::isfinite(timeDomainSamples[i]) ? timeDomainSamples[i] : 0.0f;
			m_re[rev] = sample * m_window[i];
			m_im[rev] = 0.0f;
		}

		for (size_t len = 2; len <= m_sampleCount; len <<= 1) {
			const size_t half = len >> 1;
			const size_t stride = m_sampleCount / len;
			for (size_t base = 0; base < m_sampleCount; base += len) {
				for (size_t j = 0; j < half; ++j) {
					const size_t twIdx = j * stride;
					const float wr = m_twiddleCos[twIdx];
					const float wi = m_twiddleSin[twIdx];
					const size_t idx1 = base + j;
					const size_t idx2 = idx1 + half;
					const float tr = wr * m_re[idx2] - wi * m_im[idx2];
					const float ti = wr * m_im[idx2] + wi * m_re[idx2];
					const float ur = m_re[idx1];
					const float ui = m_im[idx1];
					m_re[idx1] = ur + tr;
					m_im[idx1] = ui + ti;
					m_re[idx2] = ur - tr;
					m_im[idx2] = ui - ti;
				}
			}
		}

		const size_t nBins = m_sampleCount / 2;
		for (size_t k = 0; k < nBins; ++k) {
			const float scale = (k == 0) ? 1.0f : 2.0f;
			outMagnitudes[k] = std::hypotf(m_re[k], m_im[k]) * scale;
		}
	}

	AudioRingBuffer::AudioRingBuffer(size_t capacity)
		: m_samples(capacity, 0.0f)
	{
	}

	void AudioRingBuffer::reset()
	{
		std::fill(m_samples.begin(), m_samples.end(), 0.0f);
		m_writePos = 0;
	}

	size_t AudioRingBuffer::capacity() const
	{
		return m_samples.size();
	}

	void AudioRingBuffer::pushSample(float monoSample)
	{
		if (m_samples.empty())
			return;
		m_samples[m_writePos] = std::isfinite(monoSample) ? monoSample : 0.0f;
		m_writePos = (m_writePos + 1) % m_samples.size();
	}

	void AudioRingBuffer::pushSilence(size_t frameCount)
	{
		if (m_samples.empty() || frameCount == 0)
			return;
		if (frameCount >= m_samples.size()) {
			std::fill(m_samples.begin(), m_samples.end(), 0.0f);
			m_writePos = (m_writePos + frameCount) % m_samples.size();
			return;
		}
		for (size_t i = 0; i < frameCount; ++i)
			pushSample(0.0f);
	}

	template <typename ReadSampleFn>
	void AudioRingBuffer::pushInterleavedImpl(size_t frameCount, size_t channels, ReadSampleFn&& readSample)
	{
		const size_t cap = m_samples.size();
		if (cap == 0 || frameCount == 0 || channels == 0)
			return;

		// Only the final `cap` frames survive in the ring buffer, so skip overwritten prefix.
		size_t startFrame = 0;
		if (frameCount > cap) {
			startFrame = frameCount - cap;
			m_writePos = (m_writePos + startFrame) % cap;
		}

		const float invChannels = 1.0f / static_cast<float>(channels);
		for (size_t frame = startFrame; frame < frameCount; ++frame) {
			float sum = 0.0f;
			const size_t base = frame * channels;
			for (size_t ch = 0; ch < channels; ++ch)
				sum += readSample(base + ch);
			pushSample(sum * invChannels);
		}
	}

	void AudioRingBuffer::pushInterleavedFloat32(const float* samples, size_t frameCount, size_t channels)
	{
		if (!samples)
			return;
		pushInterleavedImpl(frameCount, channels, [samples](size_t index) {
			const float s = samples[index];
			return std::isfinite(s) ? s : 0.0f;
		});
	}

	void AudioRingBuffer::pushInterleavedInt16(const int16_t* samples, size_t frameCount, size_t channels)
	{
		if (!samples)
			return;
		constexpr float kScale = 1.0f / 32768.0f;
		pushInterleavedImpl(frameCount, channels, [samples, kScale](size_t index) {
			return static_cast<float>(samples[index]) * kScale;
		});
	}

	void AudioRingBuffer::pushInterleavedInt24(const uint8_t* bytes, size_t frameCount, size_t channels)
	{
		if (!bytes)
			return;
		constexpr float kScale = 1.0f / 8388608.0f;
		pushInterleavedImpl(frameCount, channels, [bytes, kScale](size_t index) {
			const uint8_t* b = bytes + index * 3;
			const uint32_t raw = static_cast<uint32_t>(b[0])
				| (static_cast<uint32_t>(b[1]) << 8)
				| (static_cast<uint32_t>(b[2]) << 16);
			const int32_t signedVal = (raw & 0x00800000u)
				? (static_cast<int32_t>(raw) - 0x01000000)
				: static_cast<int32_t>(raw);
			return static_cast<float>(signedVal) * kScale;
		});
	}

	void AudioRingBuffer::pushInterleavedInt32(const int32_t* samples, size_t frameCount, size_t channels)
	{
		if (!samples)
			return;
		constexpr float kScale = 1.0f / 2147483648.0f;
		pushInterleavedImpl(frameCount, channels, [samples, kScale](size_t index) {
			return static_cast<float>(samples[index]) * kScale;
		});
	}

	void AudioRingBuffer::copyLinearized(float* outSamples) const
	{
		if (!outSamples || m_samples.empty())
			return;
		const size_t tailCount = m_samples.size() - m_writePos;
		std::copy_n(m_samples.data() + m_writePos, tailCount, outSamples);
		if (m_writePos > 0)
			std::copy_n(m_samples.data(), m_writePos, outSamples + tailCount);
	}
}
