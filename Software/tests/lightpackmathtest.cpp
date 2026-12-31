#include "lightpackmathtest.hpp"
#include "PrismatikMath.hpp"
#include <QtTest>
#include <limits>

LightpackMathTest::LightpackMathTest(QObject *parent) :
	QObject(parent)
{
}
void LightpackMathTest::testCase1()
{
	QVERIFY2( PrismatikMath::getValueHSV(qRgb(215,122,0)) == 215, "getValueHSV() is incorrect");
	QRgb testRgb = qRgb(200,100,0);
	QVERIFY2( PrismatikMath::withChromaHSV(testRgb, 100) == qRgb(200, 150, 100), "getChromaHSV() is incorrect");
	QVERIFY2( PrismatikMath::withChromaHSV(testRgb, 250) == qRgb(200, 75, 0), "getChromaHSV() is incorrect");

	QVERIFY2( PrismatikMath::withChromaHSV(testRgb, PrismatikMath::getChromaHSV(testRgb)) == testRgb, "getChromaHSV() is incorrect");
}

void LightpackMathTest::testApplyColorTemperatureGuards()
{
	const QList<QRgb> baseColors = {
		qRgb(0, 0, 0),
		qRgb(64, 64, 64),
		qRgb(128, 128, 128),
		qRgb(255, 255, 255)
	};

	// Empty list is a safe no-op
	QList<QRgb> empty;
	PrismatikMath::applyColorTemperature(empty, 4500, 1.2);
	QVERIFY(empty.isEmpty());

	// Lower-bound clamp [1000, ...] prevents quint8 underflow / log(0) / negative-to-unsigned UB
	QList<QRgb> ref1000 = baseColors;
	PrismatikMath::applyColorTemperature(ref1000, 1000, 1.2);
	for (quint16 lowTemp : { quint16{ 0 }, quint16{ 100 }, quint16{ 250 }, quint16{ 500 }, quint16{ 999 } })
	{
		QList<QRgb> out = baseColors;
		PrismatikMath::applyColorTemperature(out, lowTemp, 1.2);
		QCOMPARE(out, ref1000);
	}

	// Upper-bound clamp [..., 30000] prevents quint8 wrap above 30500 K
	QList<QRgb> ref30000 = baseColors;
	PrismatikMath::applyColorTemperature(ref30000, 30000, 1.2);
	for (quint16 highTemp : { quint16{ 31000 }, quint16{ 65535 } })
	{
		QList<QRgb> out = baseColors;
		PrismatikMath::applyColorTemperature(out, highTemp, 1.2);
		QCOMPARE(out, ref30000);
	}

	// Invalid gamma (<= 0, NaN, +inf) safely matches gamma = 1.0
	QList<QRgb> refGamma1 = baseColors;
	PrismatikMath::applyColorTemperature(refGamma1, 4500, 1.0);
	for (double badGamma : { 0.0, -1.5, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
	{
		QList<QRgb> out = baseColors;
		PrismatikMath::applyColorTemperature(out, 4500, badGamma);
		QCOMPARE(out, refGamma1);
	}

	// Alpha channel is preserved across warm, neutral, and cool temperatures
	for (quint16 temp : { quint16{ 1000 }, quint16{ 4500 }, quint16{ 6500 }, quint16{ 10000 } })
	{
		QList<QRgb> withAlpha = { qRgba(64, 128, 200, 0x5A) };
		PrismatikMath::applyColorTemperature(withAlpha, temp, 1.2);
		QCOMPARE(qAlpha(withAlpha.at(0)), 0x5A);
	}
}
