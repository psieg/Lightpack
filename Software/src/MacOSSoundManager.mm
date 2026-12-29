//
//  MacOSSoundManager.mm
//  Prismatik
//
//  Created by zomfg on 07/01/2019.
//

#include "MacOSSoundManager.h"
#include "PrismatikMath.hpp"
#include "debug.h"
#include <Accelerate/Accelerate.h>
#include <Foundation/Foundation.h>
#include <AVFoundation/AVFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
	constexpr int kMaxRecoverableRetries = 3;

	template <typename T>
	inline void floatcpy(const char* src, const size_t stride, float* dest, const size_t len) {
		if (stride == 1) {
			std::memcpy(dest, src, len * sizeof(*dest));
			return;
		}
		const T* ptr = reinterpret_cast<const T*>(src);
		for (size_t i = 0; i < len; ++i)
			dest[i] = static_cast<float>(ptr[i * stride]);
	}
}

@interface AVCaptureDeviceFormat (CompatiblityCheck)
- (size_t) score;
- (BOOL) isCompatible;
@end

@implementation AVCaptureDeviceFormat (CompatiblityCheck)

- (size_t) score
{
	const bool isAudio = [self.mediaType isEqualToString:AVMediaTypeAudio];
	const AudioStreamBasicDescription *description = isAudio
		? CMAudioFormatDescriptionGetStreamBasicDescription(self.formatDescription)
		: NULL;
	if (description == NULL)
		return 0;

	return MacOSSoundManagerPolicy::scoreAudioFormat(
		isAudio,
		description->mFormatID == kAudioFormatLinearPCM,
		(description->mFormatFlags & kLinearPCMFormatFlagIsSignedInteger) != 0,
		(description->mFormatFlags & kLinearPCMFormatFlagIsFloat) != 0,
		description->mBitsPerChannel,
		description->mSampleRate);
}

- (BOOL) isCompatible
{
	return (self.score > 0);
}

@end

@interface AVCaptureDevice (CompatibilityCheck)
- (BOOL) isCompatible;
- (AVCaptureDeviceFormat *) compatibleFormat;
@end
@implementation AVCaptureDevice (CompatibilityCheck)

- (BOOL) isCompatible
{
	return ([self compatibleFormat] != nil);
}

- (AVCaptureDeviceFormat *) compatibleFormat
{
	AVCaptureDeviceFormat *f = nil;
	size_t bestScore = 0;
	for (AVCaptureDeviceFormat *format in self.formats)
	{
		size_t score = format.score;

		if (score == 0 || score < bestScore)
			continue;
		bestScore = score;
		f = format;
	}
	return f;
}

@end

@interface MacOSNativeSoundCapture : NSObject<AVCaptureAudioDataOutputSampleBufferDelegate>

@property(nonatomic, retain) NSError* captureError;

- (instancetype) initWithDelegate:(MacOSSoundManager*)delegate
							queue:(dispatch_queue_t)queue
					  sharedState:(const std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState>&)sharedState
						  fftSize:(size_t)fftSize;
- (void) createSession;
- (void) destroySession;
- (BOOL) setCaptureDevice:(AVCaptureDevice *)audioDevice;
- (BOOL) start;
- (void) stop;
- (void) shutdown;

@end

// Strict acyclic queue/lock hierarchy:
//   Main (_delegateQueue) -> _sessionQueue -> _audioCaptureQueue -> _sharedState->fftMutex (leaf)
// Neither _sessionQueue nor _audioCaptureQueue ever calls dispatch_sync back to _delegateQueue.
@implementation MacOSNativeSoundCapture {
	AVCaptureSession* _captureSession;
	AVCaptureAudioDataOutput* _audioOutput;

	dispatch_queue_t _sessionQueue;
	dispatch_queue_t _audioCaptureQueue;
	dispatch_queue_t _delegateQueue;

	BOOL _running; // Accessed only on _sessionQueue
	int _recoverableRetryCount; // Accessed only on _sessionQueue

	MacOSSoundManager* _delegate; // Read on _sessionQueue/_audioCaptureQueue, cleared on _sessionQueue in shutdown; dereferenced only on _delegateQueue when _sharedState->alive is true
	std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState> _sharedState;
	size_t _fftSize;

	// vDSP buffers: accessed only on _audioCaptureQueue after init, freed in dealloc
	FFTSetup _fftsetup;
	DSPSplitComplex	_splitComplex;
	float* _window;
	float* _leftSamples;
	float* _rightSamples;
	float* _fftScratch;
	size_t _samplePosition;
	uint8_t _log2n;

	void*  _contiguousBuffer;
	size_t _contiguousBufferSize;
}

- (instancetype) initWithDelegate:(MacOSSoundManager*)delegate
							queue:(dispatch_queue_t)queue
					  sharedState:(const std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState>&)sharedState
						  fftSize:(size_t)fftSize
{
	self = [super init];
	if (self) {
		_running = NO;
		_recoverableRetryCount = 0;
		_delegate = delegate;
		_sharedState = sharedState;
		_fftSize = fftSize;
		_captureSession = nil;
		_audioOutput = nil;

		dispatch_retain(queue);
		_delegateQueue = queue;
		_sessionQueue = dispatch_queue_create("com.prismatik.avcapture.session", DISPATCH_QUEUE_SERIAL);
		_audioCaptureQueue = dispatch_queue_create("com.prismatik.avcapture.audio", DISPATCH_QUEUE_SERIAL);
		dispatch_set_target_queue(_audioCaptureQueue, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_BACKGROUND, 0));

		const size_t windowSize = _fftSize * 2;
		_log2n = static_cast<uint8_t>(std::log2(static_cast<double>(windowSize)));
		_fftsetup = vDSP_create_fftsetup(_log2n, kFFTRadix2);
		_window = (float *)calloc(windowSize, sizeof(float));
		_leftSamples = (float *)calloc(windowSize, sizeof(float));
		_rightSamples = (float *)calloc(windowSize, sizeof(float));
		_splitComplex.realp = (float *)calloc(windowSize, sizeof(float));
		_splitComplex.imagp = (float *)calloc(windowSize, sizeof(float));
		_fftScratch = (float *)calloc(_fftSize, sizeof(float));

		if (_window)
			vDSP_hann_window(_window, windowSize, 0);
		_samplePosition = 0;

		_contiguousBuffer = NULL;
		_contiguousBufferSize = 0;
	}
	return self;
}

- (void) dealloc
{
	self.captureError = nil;
	if (_captureSession) {
		[[NSNotificationCenter defaultCenter] removeObserver:self name:nil object:_captureSession];
		if (_running) {
			[_captureSession stopRunning];
			_running = NO;
		}
		if (_audioOutput) {
			[_audioOutput setSampleBufferDelegate:nil queue:nil];
			[_audioOutput release];
			_audioOutput = nil;
		}
		[_captureSession release];
		_captureSession = nil;
	}
	if (_audioCaptureQueue) {
		dispatch_sync(_audioCaptureQueue, ^{});
		dispatch_release(_audioCaptureQueue);
		_audioCaptureQueue = NULL;
	}
	if (_sessionQueue) {
		dispatch_release(_sessionQueue);
		_sessionQueue = NULL;
	}
	if (_delegateQueue) {
		dispatch_release(_delegateQueue);
		_delegateQueue = NULL;
	}

	if (_fftsetup) {
		vDSP_destroy_fftsetup(_fftsetup);
		_fftsetup = NULL;
	}
	free(_window);
	free(_leftSamples);
	free(_rightSamples);
	free(_splitComplex.realp);
	free(_splitComplex.imagp);
	free(_fftScratch);
	free(_contiguousBuffer);

	[super dealloc];
}

- (void) drainAudioPipelineLocked
{
	if (_audioCaptureQueue) {
		dispatch_sync(_audioCaptureQueue, ^{
			_samplePosition = 0;
		});
	}
	if (_sharedState) {
		_sharedState->clearFft();
		_sharedState->frameUpdatePending.store(false, std::memory_order_release);
	}
}

- (void) createSessionLocked
{
	if (_captureSession)
		return;
	_captureSession = [[AVCaptureSession alloc] init];

	_audioOutput = [[AVCaptureAudioDataOutput alloc] init];
	[_audioOutput setSampleBufferDelegate:self queue:_audioCaptureQueue];

	if ([_captureSession canAddOutput:_audioOutput])
		[_captureSession addOutput:_audioOutput];

	[[NSNotificationCenter defaultCenter] addObserver:self
											 selector:@selector(captureSessionNotification:)
												 name:nil
											   object:_captureSession];
}

- (void) destroySessionLocked
{
	if (_captureSession) {
		[[NSNotificationCenter defaultCenter] removeObserver:self name:nil object:_captureSession];
		if (_running) {
			[_captureSession stopRunning];
			_running = NO;
		}
		if (_audioOutput) {
			[_audioOutput setSampleBufferDelegate:nil queue:nil];
			[_audioOutput release];
			_audioOutput = nil;
		}
		[_captureSession release];
		_captureSession = nil;
	} else if (_audioOutput) {
		[_audioOutput setSampleBufferDelegate:nil queue:nil];
		[_audioOutput release];
		_audioOutput = nil;
	}
	_running = NO;
	[self drainAudioPipelineLocked];
}

- (void) createSession
{
	dispatch_sync(_sessionQueue, ^{
		[self createSessionLocked];
	});
}

- (void) destroySession
{
	dispatch_sync(_sessionQueue, ^{
		[self destroySessionLocked];
	});
}

- (void) shutdown
{
	if (_sharedState) {
		_sharedState->alive.store(false, std::memory_order_release);
		_sharedState->generation.fetch_add(1, std::memory_order_acq_rel);
	}
	dispatch_sync(_sessionQueue, ^{
		[self destroySessionLocked];
		_delegate = nullptr;
	});
}

- (void) captureSessionNotification:(NSNotification *)notification
{
	NSNotificationName name = [[notification.name copy] autorelease];
	NSError *error = [[notification.userInfo[AVCaptureSessionErrorKey] retain] autorelease];
	const uint64_t notificationGen = _sharedState
		? _sharedState->generation.load(std::memory_order_acquire)
		: 0;

	dispatch_async(_sessionQueue, ^{
		if (!_captureSession || !_sharedState
			|| !_sharedState->alive.load(std::memory_order_acquire)
			|| _sharedState->generation.load(std::memory_order_acquire) != notificationGen)
		{
			return;
		}

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_10_14
		if (@available(macOS 10.14, *)) {
			if ([name isEqualToString:AVCaptureSessionWasInterruptedNotification]) {
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session interrupted";
				[self drainAudioPipelineLocked];
				return;
			}
			if ([name isEqualToString:AVCaptureSessionInterruptionEndedNotification]) {
				DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session interruption ended";
				return;
			}
		}
#endif // __MAC_10_14

		if ([name isEqualToString:AVCaptureSessionDidStartRunningNotification]) {
			// Do not reset _recoverableRetryCount here: brief start/fail flaps would defeat kMaxRecoverableRetries.
			// Explicit resets happen in start and setCaptureDevice:.
			DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session started running";
		} else if ([name isEqualToString:AVCaptureSessionDidStopRunningNotification]) {
			DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session stopped running";
		} else if ([name isEqualToString:AVCaptureSessionRuntimeErrorNotification]) {
			[self drainAudioPipelineLocked];
			switch (error.code) {
				case AVErrorDisplayWasDisabled:
				case AVErrorSessionNotRunning:
					if (_recoverableRetryCount == 0) {
						qWarning() << Q_FUNC_INFO << "recoverable session runtime error:"
								   << (error ? error.code : 0)
								   << (error ? error.localizedDescription.UTF8String : "unknown");
					}
					[self handleRecoverableCaptureSessionRuntimeError:error];
					break;
				default:
					[self handleNonRecoverableCaptureSessionRuntimeError:error];
					break;
			}
		}
	});
}

- (void) handleRecoverableCaptureSessionRuntimeError:(NSError *)error
{
	if (!_sharedState || !_sharedState->alive.load(std::memory_order_acquire))
		return;
	if (!_captureSession || !_running)
		return;
	if (_recoverableRetryCount >= kMaxRecoverableRetries) {
		qWarning() << Q_FUNC_INFO << "recoverable capture retries exhausted for error"
				   << (error ? error.code : 0)
				   << (error ? error.localizedDescription.UTF8String : "unknown")
				   << "; escalating";
		[self handleNonRecoverableCaptureSessionRuntimeError:error];
		return;
	}
	++_recoverableRetryCount;
	[_captureSession startRunning];
	_running = [_captureSession isRunning];
	if (!_running) {
		qWarning() << Q_FUNC_INFO << "capture session failed to restart after recoverable error"
				   << (error ? error.code : 0)
				   << (error ? error.localizedDescription.UTF8String : "unknown")
				   << "; escalating";
		[self handleNonRecoverableCaptureSessionRuntimeError:error];
	}
}

- (void) handleNonRecoverableCaptureSessionRuntimeError:(NSError *)error
{
	qWarning() << Q_FUNC_INFO << "non-recoverable session runtime error:"
			   << (error ? error.code : 0)
			   << (error ? error.localizedDescription.UTF8String : "unknown");
	const uint64_t gen = _sharedState
		? (_sharedState->generation.fetch_add(1, std::memory_order_acq_rel) + 1)
		: 0;
	[self destroySessionLocked];
	self.captureError = error;

	std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState> state = _sharedState;
	MacOSSoundManager *delegate = _delegate;
	if (!state || !delegate || !_delegateQueue)
		return;

	dispatch_async(_delegateQueue, ^{
		if (!state->alive.load(std::memory_order_acquire)
			|| state->generation.load(std::memory_order_acquire) != gen)
		{
			return;
		}
		delegate->onCaptureRuntimeError(gen);
	});
}

- (BOOL) setCaptureDevice:(AVCaptureDevice *)audioDevice
{
	__block BOOL success = NO;
	dispatch_sync(_sessionQueue, ^{
		if (!audioDevice)
			return;
		if (!_captureSession)
			[self createSessionLocked];

		// Validate device input and format compatibility before removing the active input.
		NSError *inputError = nil;
		AVCaptureDeviceInput *audioIn = [[AVCaptureDeviceInput alloc] initWithDevice:audioDevice error:&inputError];
		if (!audioIn) {
			if (inputError)
				qWarning() << Q_FUNC_INFO << "could not create audio input:" << inputError.localizedDescription.UTF8String;
			return;
		}

		NSError *formatError = nil;
		if ([audioDevice lockForConfiguration:&formatError]) {
			AVCaptureDeviceFormat *bestFormat = audioDevice.compatibleFormat;
			if (bestFormat) {
				audioDevice.activeFormat = bestFormat;
			} else if (!audioDevice.activeFormat.isCompatible) {
				[audioDevice unlockForConfiguration];
				qCritical() << Q_FUNC_INFO << "no compatible format for device:" << audioDevice.description.UTF8String;
				[audioIn release];
				return;
			}
			[audioDevice unlockForConfiguration];
		} else {
			qWarning() << Q_FUNC_INFO << "could not set audio format:" << (formatError ? formatError.localizedDescription.UTF8String : "unknown");
			if (!audioDevice.activeFormat.isCompatible) {
				qCritical() << Q_FUNC_INFO << "active format is not supported:" << audioDevice.activeFormat.description.UTF8String;
				[audioIn release];
				return;
			}
		}

		if (_sharedState)
			_sharedState->generation.fetch_add(1, std::memory_order_acq_rel);

		const BOOL wasRunning = _running;
		if (_running) {
			[_captureSession stopRunning];
			_running = NO;
		}
		[self drainAudioPipelineLocked];

		AVCaptureDeviceInput *currentAudioIn = [_captureSession.inputs.lastObject retain];
		if (currentAudioIn)
			[_captureSession removeInput:currentAudioIn];

		if ([_captureSession canAddInput:audioIn]) {
			[_captureSession addInput:audioIn];
			_recoverableRetryCount = 0;
			success = YES;
		} else {
			qWarning() << Q_FUNC_INFO << "session rejected audio input for device:" << audioDevice.description.UTF8String;
			if (currentAudioIn && [_captureSession canAddInput:currentAudioIn])
				[_captureSession addInput:currentAudioIn];
		}

		[audioIn release];
		[currentAudioIn release];

		if (success && wasRunning && _captureSession.inputs.count > 0) {
			[_captureSession startRunning];
			_running = [_captureSession isRunning];
		}
	});
	return success;
}

- (BOOL) start
{
	__block BOOL started = NO;
	dispatch_sync(_sessionQueue, ^{
		if (!_captureSession)
			return;
		if (_sharedState)
			_sharedState->generation.fetch_add(1, std::memory_order_acq_rel);
		_recoverableRetryCount = 0;
		[self drainAudioPipelineLocked];
		[_captureSession startRunning];
		_running = [_captureSession isRunning];
		started = _running;
	});
	return started;
}

- (void) stop
{
	dispatch_sync(_sessionQueue, ^{
		if (_sharedState)
			_sharedState->generation.fetch_add(1, std::memory_order_acq_rel);
		if (_captureSession && _running)
			[_captureSession stopRunning];
		_running = NO;
		[self drainAudioPipelineLocked];
	});
}

- (size_t) copyBuffer:(const char* const)srcBuffer
			   stride:(const size_t)stride
				count:(const size_t)count
		  description:(const AudioStreamBasicDescription* const)desc
			toChannel:(float* const)destBuffer
{
	const vDSP_Stride vdspStride = static_cast<vDSP_Stride>(stride);
	if (desc->mFormatFlags & kLinearPCMFormatFlagIsSignedInteger) {
		if (desc->mBitsPerChannel == sizeof(short) * 8)
			vDSP_vflt16(reinterpret_cast<const short *>(srcBuffer), vdspStride, destBuffer, 1, count);
		else if (desc->mBitsPerChannel == sizeof(vDSP_int24) * 8)
			vDSP_vflt24(reinterpret_cast<const vDSP_int24 *>(srcBuffer), vdspStride, destBuffer, 1, count);
		else if (desc->mBitsPerChannel == sizeof(int) * 8)
			vDSP_vflt32(reinterpret_cast<const int *>(srcBuffer), vdspStride, destBuffer, 1, count);
		else {
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "unsupported integer BPC:" << desc->mBitsPerChannel;
			return 0;
		}
	} else if (desc->mFormatFlags & kLinearPCMFormatFlagIsFloat) {
		if (desc->mBitsPerChannel == sizeof(float) * 8)
			floatcpy<float>(srcBuffer, stride, destBuffer, count);
		else if (desc->mBitsPerChannel == sizeof(double) * 8)
			vDSP_vdpsp(reinterpret_cast<const double *>(srcBuffer), vdspStride, destBuffer, 1, count);
		else {
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "unsupported float BPC:" << desc->mBitsPerChannel;
			return 0;
		}
	} else {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "integer/float flags not set:" << desc->mFormatFlags;
		return 0;
	}
	return count;
}

- (size_t) copySamples:(const char* const)leftBuffer
		   rightBuffer:(const char* const)rightBuffer
				stride:(const size_t)stride
				 count:(size_t)count
		   description:(const AudioStreamBasicDescription* const)desc
{
	const size_t windowSize = _fftSize * 2;
	if (!_leftSamples || !_rightSamples || _samplePosition >= windowSize)
		return 0;
	count = std::min(count, windowSize - _samplePosition);

	if ([self copyBuffer:leftBuffer stride:stride count:count description:desc toChannel:(_leftSamples + _samplePosition)] != count)
		return 0;

	if (rightBuffer && [self copyBuffer:rightBuffer stride:stride count:count description:desc toChannel:(_rightSamples + _samplePosition)] == count) {
		const float _b = 1.0f;
		vDSP_vavlin(_rightSamples + _samplePosition, 1, &_b, _leftSamples + _samplePosition, 1, count);
	}

	return count;
}

- (void) captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer fromConnection:(AVCaptureConnection *)connection
{
	Q_UNUSED(output);
	Q_UNUSED(connection);

	if (!_sharedState || !_sharedState->alive.load(std::memory_order_acquire)
		|| !_fftsetup || !_window || !_leftSamples || !_rightSamples
		|| !_splitComplex.realp || !_splitComplex.imagp || !_fftScratch)
	{
		return;
	}

	const uint64_t gen = _sharedState->generation.load(std::memory_order_acquire);

	const CMItemCount rawNumSamples = CMSampleBufferGetNumSamples(sampleBuffer);
	if (rawNumSamples <= 0) {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "no samples";
		return;
	}
	const size_t numSamples = static_cast<size_t>(rawNumSamples);

	CMAudioFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sampleBuffer);
	if (format == NULL) {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "could not get audio format description";
		return;
	}

	const AudioStreamBasicDescription * const desc = CMAudioFormatDescriptionGetStreamBasicDescription(format);
	if (desc == NULL || desc->mFormatID != kAudioFormatLinearPCM) {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "unsupported audio format";
		return;
	}

	CMBlockBufferRef audioBuffer = CMSampleBufferGetDataBuffer(sampleBuffer);
	if (audioBuffer == NULL) {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "could not get audioBuffer";
		return;
	}

	size_t totalLength = 0;
	if (CMBlockBufferGetDataPointer(audioBuffer, 0, NULL, &totalLength, NULL) != kCMBlockBufferNoErr || totalLength == 0) {
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "could not get totalLength";
		return;
	}

	MacOSSoundManagerPolicy::AudioBufferLayout layout;
	if (!MacOSSoundManagerPolicy::validateAudioBufferLayout(
			totalLength,
			numSamples,
			desc->mBitsPerChannel,
			desc->mChannelsPerFrame,
			desc->mBytesPerFrame,
			(desc->mFormatFlags & kLinearPCMFormatFlagIsPacked) != 0,
			(desc->mFormatFlags & kLinearPCMFormatFlagIsNonInterleaved) != 0,
			layout))
	{
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "invalid audio buffer layout";
		return;
	}

	if (totalLength > _contiguousBufferSize) {
		void *resized = std::realloc(_contiguousBuffer, totalLength);
		if (!resized) {
			DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "failed to grow audio buffer";
			return;
		}
		_contiguousBuffer = resized;
		_contiguousBufferSize = totalLength;
	}

	char *inSamplesLeft = NULL;
	if (!_contiguousBuffer
		|| CMBlockBufferAccessDataBytes(audioBuffer, 0, totalLength, _contiguousBuffer, &inSamplesLeft) != kCMBlockBufferNoErr
		|| inSamplesLeft == NULL)
	{
		DEBUG_HIGH_LEVEL << Q_FUNC_INFO << "could not get contiguous data bytes";
		return;
	}

	const char *inSamplesRight = layout.hasRightChannel ? (inSamplesLeft + layout.rightChannelOffset) : NULL;
	const size_t windowSize = _fftSize * 2;
	const unsigned int capturedSampleRate = MacOSSoundManagerPolicy::sanitizeSampleRate(
		desc->mSampleRate, SoundVisualizerBase::kDefaultSampleRateHz);

	for (size_t totalCopied = 0; totalCopied < numSamples;) {
		if (!_sharedState->alive.load(std::memory_order_acquire)
			|| _sharedState->generation.load(std::memory_order_acquire) != gen)
		{
			return;
		}

		const size_t offset = layout.bytesPerSample * totalCopied * layout.stride;
		const size_t copiedSamples = [self copySamples:inSamplesLeft + offset
										   rightBuffer:(inSamplesRight ? inSamplesRight + offset : NULL)
												stride:layout.stride
												 count:(numSamples - totalCopied)
										   description:desc];

		totalCopied += copiedSamples;
		_samplePosition += copiedSamples;
		if (copiedSamples == 0 || _samplePosition < windowSize)
			return;

		for (size_t i = 0; i < windowSize; ++i) {
			if (!std::isfinite(_leftSamples[i]))
				_leftSamples[i] = 0.0f;
		}

		vDSP_vmul(_leftSamples, 1, _window, 1, _leftSamples, 1, windowSize);
		vDSP_ctoz((DSPComplex *)_leftSamples, 2, &_splitComplex, 1, _fftSize);
		vDSP_fft_zrip(_fftsetup, &_splitComplex, 1, _log2n, FFT_FORWARD);

		const float scale = 1.0f / static_cast<float>(_fftSize);
		vDSP_vsmul(_splitComplex.realp, 1, &scale, _splitComplex.realp, 1, _fftSize);
		vDSP_vsmul(_splitComplex.imagp, 1, &scale, _splitComplex.imagp, 1, _fftSize);
		// vDSP_fft_zrip packs the Nyquist bin into imagp[0]; clear it so bin 0 reflects pure DC magnitude.
		_splitComplex.imagp[0] = 0.0f;
		vDSP_zvabs(&_splitComplex, 1, _fftScratch, 1, _fftSize);

#ifndef QT_NO_DEBUG
		const float binres = static_cast<float>(capturedSampleRate) / static_cast<float>(windowSize);
		size_t maxbin = 0;
		float maxmag = 0.0f;
		vDSP_maxvi(_fftScratch, 1, &maxmag, &maxbin, _fftSize);
		NSLog(@"[%zu] %.2fHz = %f\n", maxbin, binres * maxbin + binres / 2.0f, maxmag);
#endif // QT_NO_DEBUG

		_samplePosition = 0;

		if (!_sharedState->alive.load(std::memory_order_acquire)
			|| _sharedState->generation.load(std::memory_order_acquire) != gen)
		{
			return;
		}

		_sharedState->publishFft(_fftScratch, _fftSize, capturedSampleRate);

		if (!_sharedState->frameUpdatePending.exchange(true, std::memory_order_acq_rel)) {
			std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState> state = _sharedState;
			MacOSSoundManager *delegate = _delegate;
			if (!delegate) {
				state->frameUpdatePending.store(false, std::memory_order_release);
				return;
			}
			dispatch_async(_delegateQueue, ^{
				if (!state->alive.load(std::memory_order_acquire))
					return;
				delegate->onAudioFrameReady(gen);
			});
		}
	}
}

@end

MacOSSoundManager::MacOSSoundManager(QObject *parent)
	: SoundManagerBase(parent)
	, m_sharedState(std::make_shared<MacOSSoundManagerPolicy::SharedCaptureState>(fftSize()))
{
	_capture = [[MacOSNativeSoundCapture alloc] initWithDelegate:this
														   queue:dispatch_get_main_queue()
													 sharedState:m_sharedState
														 fftSize:fftSize()];
}

MacOSSoundManager::~MacOSSoundManager()
{
	m_isEnabled = false;
	m_isRequested = false;
	if (_capture) {
		[_capture shutdown];
		[_capture release];
		_capture = nil;
	}
}

void MacOSSoundManager::onAuthorizationCompleted(bool granted)
{
	m_awaitingAuthorization = false;
	const MacOSSoundManagerPolicy::PostAuthorizationAction action =
		MacOSSoundManagerPolicy::decidePostAuthorizationAction(granted, m_isRequested);

	if (action.shouldInit) {
		qDebug() << Q_FUNC_INFO << "Audio capture: access granted";
		if (init()) {
			if (action.shouldRequestDeviceList)
				requestDeviceList();
			if (action.shouldStart)
				start(true);
		}
	} else {
		qCritical() << Q_FUNC_INFO << "Audio capture: access denied";
		if (action.shouldClearEnabled)
			m_isEnabled = false;
		if (m_visualizer)
			m_visualizer->stop();
	}
}

void MacOSSoundManager::onAudioFrameReady(uint64_t generation)
{
	if (generation != m_sharedState->generation.load(std::memory_order_acquire))
		return;
	m_sharedState->frameUpdatePending.store(false, std::memory_order_release);
	if (!m_isEnabled)
		return;
	updateColors();
}

void MacOSSoundManager::onCaptureRuntimeError(uint64_t generation)
{
	if (generation != m_sharedState->generation.load(std::memory_order_acquire))
		return;
	m_isEnabled = false;
	m_sharedState->clearFft();
	if (m_fft)
		std::fill_n(m_fft, fftSize(), 0.0f);
	setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
	if (m_visualizer)
		m_visualizer->stop();
	initColors(static_cast<int>(m_colors.size()));
	m_forceColorsUpdate = false;
	emit updateLedsColors(m_colors);
}

void MacOSSoundManager::updateFft()
{
	if (!m_fft)
		return;
	unsigned int stagedRate = SoundVisualizerBase::kDefaultSampleRateHz;
	const bool hasRate = m_sharedState->consumeFft(m_fft, fftSize(), stagedRate);
	if (hasRate)
		setSampleRate(stagedRate);
}

bool MacOSSoundManager::init()
{
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_10_14
	if (@available(macOS 10.14, *)) {
		AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];

		if (status == AVAuthorizationStatusNotDetermined) {
			if (m_awaitingAuthorization) {
				qDebug() << Q_FUNC_INFO << "Audio capture: already requested authorization";
				return false;
			}
			m_awaitingAuthorization = true;
			qWarning() << Q_FUNC_INFO << "Audio capture: authorization not determined, requesting access";
			std::shared_ptr<MacOSSoundManagerPolicy::SharedCaptureState> state = m_sharedState;
			MacOSSoundManager *selfPtr = this;
			[AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
				dispatch_async(dispatch_get_main_queue(), ^{
					if (!state->alive.load(std::memory_order_acquire))
						return;
					selfPtr->onAuthorizationCompleted(granted == YES);
				});
			}];
			return false;
		}
		m_isAuthorized = (status == AVAuthorizationStatusAuthorized);
		if (!m_isAuthorized) {
			qCritical() << Q_FUNC_INFO << "Audio capture: access denied, aborting";
			return false;
		}
	} else
#endif // __MAC_10_14
	{
		m_isAuthorized = true;
	}

	[_capture createSession];
	m_isInited = true;
	return true;
}

void MacOSSoundManager::populateDeviceList(QList<SoundManagerDeviceInfo>& deviceList, int& recommendedIdx)
{
	__block QList<SoundManagerDeviceInfo>& devices = deviceList;
	__block bool hasCompatible = false;

	[[AVCaptureDevice devicesWithMediaType:AVMediaTypeAudio] enumerateObjectsUsingBlock:^(AVCaptureDevice* device, NSUInteger index, BOOL *stop)
	{
		Q_UNUSED(stop);
		BOOL compatible = [device isCompatible];
		if (compatible)
			hasCompatible = true;

		QString name = QString::fromUtf8(device.localizedName.UTF8String);
		if (!compatible)
			name += tr(" (not supported)");

		devices.append(SoundManagerDeviceInfo(name, static_cast<int>(index), SoundManagerDeviceInfo::Input, static_cast<bool>(compatible)));
	}];

	if (hasCompatible) {
		recommendedIdx = SoundManagerDeviceInfo::DefaultInputId;
		devices.prepend(SoundManagerDeviceInfo(defaultInputDeviceName(), SoundManagerDeviceInfo::DefaultInputId, SoundManagerDeviceInfo::Default));
	} else {
		recommendedIdx = -1;
		qCritical() << Q_FUNC_INFO << "No supported devices (LPCM, 16/24/32-bit signed int or 32/64-bit float)";
	}
}

void MacOSSoundManager::start(bool isEnabled)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << isEnabled;

	m_isRequested = isEnabled;

	if (!isEnabled) {
		m_isEnabled = false;
		if (_capture)
			[_capture stop];
		if (m_fft)
			std::fill_n(m_fft, fftSize(), 0.0f);
		setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
		if (m_visualizer)
			m_visualizer->stop();
		return;
	}

	if (m_isEnabled)
		return;

	if (!m_isInited) {
		if (m_awaitingAuthorization)
			return;
		if (!init()) {
			m_isEnabled = false;
			if (m_visualizer)
				m_visualizer->stop();
			return;
		}
	}

	NSArray* devices = [AVCaptureDevice devicesWithMediaType:AVMediaTypeAudio];
	AVCaptureDevice* defaultDevice = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeAudio];
	int defaultIdx = -1;
	std::vector<bool> compatibleFlags;
	compatibleFlags.reserve(devices.count);
	for (NSUInteger i = 0; i < devices.count; ++i) {
		AVCaptureDevice *d = devices[i];
		compatibleFlags.push_back([d isCompatible] == YES);
		if (defaultDevice && [d.uniqueID isEqualToString:defaultDevice.uniqueID])
			defaultIdx = static_cast<int>(i);
	}

	const MacOSSoundManagerPolicy::DeviceSelectionResult selection =
		MacOSSoundManagerPolicy::selectDeviceIndex(m_device, defaultIdx, compatibleFlags);

	if (selection.incompatibleSelected && m_device >= 0 && m_device < static_cast<int>(devices.count)) {
		AVCaptureDevice *selected = devices[m_device];
		qWarning() << Q_FUNC_INFO << "Selected device is not supported:" << selected.description.UTF8String
				   << "(" << selected.activeFormat.description.UTF8String << ") - falling back to default input";
	} else if (selection.outOfRange) {
		qWarning() << Q_FUNC_INFO << "Saved device index" << m_device << "out of range - falling back to default input";
	}

	if (selection.selectedIndex < 0) {
		qWarning() << Q_FUNC_INFO << "No supported capture device found.";
		m_isEnabled = false;
		if (m_visualizer)
			m_visualizer->stop();
		return;
	}

	AVCaptureDevice* device = devices[selection.selectedIndex];
	if (selection.usedFallback || m_device == SoundManagerDeviceInfo::DefaultInputId || m_device == SoundManagerDeviceInfo::DefaultOutputId) {
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Using default/fallback capture device:" << device.description.UTF8String
						<< "(" << device.activeFormat.description.UTF8String << ")";
	}

	if (![_capture setCaptureDevice:device]) {
		qCritical() << Q_FUNC_INFO << "Failed to set device:" << device.description.UTF8String
					<< "(" << device.activeFormat.description.UTF8String << ")";
		m_isEnabled = false;
		if (m_fft)
			std::fill_n(m_fft, fftSize(), 0.0f);
		setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
		if (m_visualizer)
			m_visualizer->stop();
		return;
	}

	if (![_capture start]) {
		qCritical() << Q_FUNC_INFO << "Failed to start capture session for device:" << device.description.UTF8String;
		m_isEnabled = false;
		if (m_fft)
			std::fill_n(m_fft, fftSize(), 0.0f);
		setSampleRate(SoundVisualizerBase::kDefaultSampleRateHz);
		if (m_visualizer)
			m_visualizer->stop();
		return;
	}

	m_isEnabled = true;
	if (m_visualizer)
		m_visualizer->start();
}
