/*
 * PulseAudioSoundManagerTest.hpp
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

#pragma once

#include <QObject>

class PulseAudioSoundManagerTest : public QObject
{
	Q_OBJECT
public:
	PulseAudioSoundManagerTest() = default;

private Q_SLOTS:
	void initTestCase();
	void testInitBuffersWeightsSizingAndSum();
	void testLowFrequencySineBin2();
	void testMidFrequencySineBin46();
	void testHighFrequencySineBin700();
	void testFractionalBinHannSidelobeSuppression();
	void testDcScalingAndAmplitudeProportionality();
	void testStreamBufferLeftoverSampleTracking();
	void testStereoChannelDownmix();
	void testMultiChannelDownmix();
	void testVisualizerRespondsToLowAndMidFrequencies();
	void testSetVisualizerClearsStaleColors();
	void testSampleRateUpdateAndReset();
	void testFftStagingIsolationAndConcurrentReadWrite();
	void testNonFiniteAudioSamplesSanitized();
	void testBuildConnectCandidatesForPipeWireAndSavedDevices();
	void testDeviceListGroupingSortingAndSetDeviceRecovery();
	void testReconnectBackoffAndStartFalseStopsTimer();
	void testSettingsProfileChangedLeavingSoundVizDoesNotRestartCapture();
};
