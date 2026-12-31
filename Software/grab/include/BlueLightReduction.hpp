#pragma once
#include <QList>
#include <QRgb>
#include <cstdint>

namespace BlueLightReduction
{
	inline constexpr std::uint16_t kMinColorTemperature = 1000;
	inline constexpr std::uint16_t kNeutralColorTemperature = 6500;
	inline constexpr double kGammaBlendBandKelvin = 500.0;

	void applyColorTemperature(QList<QRgb>& colors, std::uint16_t colorTemperature, double gamma);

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

