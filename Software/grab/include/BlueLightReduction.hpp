#pragma once
#include <QList>
#include <QRgb>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "PrismatikMath.hpp"

namespace BlueLightReduction
{
	inline constexpr std::uint16_t kNeutralColorTemperature = 6500;
	inline constexpr double kGammaBlendBandKelvin = 500.0;

	inline void applyBlueLightReduction(QList<QRgb>& colors, std::uint16_t colorTemperature, double gamma)
	{
		if (colors.isEmpty() || colorTemperature >= kNeutralColorTemperature)
			return;

		const double blend = std::clamp(
			static_cast<double>(kNeutralColorTemperature - colorTemperature) / kGammaBlendBandKelvin,
			0.0,
			1.0);
		if (blend >= 1.0)
		{
			PrismatikMath::applyColorTemperature(colors, colorTemperature, gamma);
			return;
		}

		const double safeGamma = (std::isfinite(gamma) && gamma > 0.0) ? gamma : 1.0;
		const double effectiveGamma = 1.0 + (safeGamma - 1.0) * blend;

		QList<QRgb> warmColors = colors;
		PrismatikMath::applyColorTemperature(warmColors, colorTemperature, effectiveGamma);

		for (int i = 0; i < colors.size(); ++i)
		{
			const QRgb orig = colors.at(i);
			const QRgb warm = warmColors.at(i);
			const auto lerpChannel = [blend](int a, int b) -> int {
				const int value = static_cast<int>(std::lround(a + (b - a) * blend));
				return std::clamp(value, 0, 255);
			};
			colors[i] = qRgba(
				lerpChannel(qRed(orig), qRed(warm)),
				lerpChannel(qGreen(orig), qGreen(warm)),
				lerpChannel(qBlue(orig), qBlue(warm)),
				qAlpha(orig));
		}
	}

	class Client
	{
		Q_DISABLE_COPY(Client)
	public:
		static bool isSupported() { Q_ASSERT_X(false, "BlueLightReduction::isSupported()", "not implemented"); return false; }
		virtual void apply(QList<QRgb>& colors, const double gamma = 1.2) = 0;
		virtual ~Client() = default;
		Client() = default;
	};

	Client* create();
};

