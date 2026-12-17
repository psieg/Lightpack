/*
 * HdrToneMappingTest.hpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be
 *	useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#ifndef HDRTONEMAPPINGTEST_HPP
#define HDRTONEMAPPINGTEST_HPP

#include <QObject>

class HdrToneMappingTest : public QObject
{
	Q_OBJECT
public:
	HdrToneMappingTest() = default;

private Q_SLOTS:
	void testHalfToNonNegativeLinear();
	void testAll65536HalfValuesAreFiniteAndNonNegative();
	void testLinearToSrgb8EdgeCases();
	void testSdrWhiteLevelToScale();
	void testSdrRoundTripWithoutClipping();
	void testHdrHighlightPreservesHue();
	void testLargeFiniteAndWhiteScaleEdgeCases();
	void testWideGamutNegativeChannelsClamped();
	void testConvertRgba16fToArgbWithPaddingAndAvgColor();
	void testConvertRgba16fToArgbSdrAndSpecialFp16Values();
	void testConvertRgba16fToArgbRejectsInvalidArgs();
};

#endif // HDRTONEMAPPINGTEST_HPP
