#include "BlueLightReduction.hpp"
#include "PrismatikMath.hpp"
#include <algorithm>
#include <cmath>
#if defined(Q_OS_WIN)
#include "WinUtils.hpp"
#elif defined(Q_OS_MACOS)
#include "MacUtils.h"
#endif

namespace BlueLightReduction
{
	void applyBlueLightReduction(QList<QRgb>& colors, std::uint16_t colorTemperature, double gamma)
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

	Client* create()
	{
#if defined(Q_OS_WIN)
#ifdef NIGHTLIGHT_SUPPORT
		if (WinUtils::NightLight::isSupported())
			return new WinUtils::NightLight();
#endif // NIGHTLIGHT_SUPPORT
		if (WinUtils::GammaRamp::isSupported())
			return new WinUtils::GammaRamp();
#elif defined(Q_OS_MACOS)
        if (MacUtils::NightShift::isSupported())
            return new MacUtils::NightShift();
        if (MacUtils::GammaRamp::isSupported())
            return new MacUtils::GammaRamp();
#endif
		return nullptr;
	}
}
