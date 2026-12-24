//
//  MacOSAVGrabber.mm
//  grab
//
//  Created by zomfg on 11/12/2018.
//

#include "MacOSAVGrabber.h"

#ifdef MAC_OS_AV_GRAB_SUPPORT

#include "debug.h"
#include "GrabberContext.hpp"
#include "GrabWidget.hpp"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <unordered_set>
#include <vector>
#import <Foundation/Foundation.h>
#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

static_assert(sizeof(CGDirectDisplayID) <= sizeof(MacOSAVRecovery::DisplayId),
	"MacOSAVRecovery::DisplayId must be wide enough for CGDirectDisplayID");

namespace {
	// see notes below about pixel format and scaling
	static const double kScaleFactor = 0.2;

	struct CaptureStatus
	{
		MacOSAVRecovery::CaptureHealth health = MacOSAVRecovery::CaptureHealth::Missing;
		std::uint64_t stateTimestampMs = 0;
		QString errorDescription;
	};

	CGDirectDisplayID displayIdFromHandle(void* handle)
	{
		return static_cast<CGDirectDisplayID>(reinterpret_cast<std::uintptr_t>(handle));
	}

	std::vector<MacOSAVRecovery::ScreenDescriptor> buildScreenDescriptors(const QList<ScreenInfo>& screens)
	{
		std::vector<MacOSAVRecovery::ScreenDescriptor> result;
		result.reserve(static_cast<std::size_t>(screens.size()));
		for (const ScreenInfo& screen : screens)
		{
			MacOSAVRecovery::ScreenDescriptor desc;
			desc.displayId = static_cast<MacOSAVRecovery::DisplayId>(displayIdFromHandle(screen.handle));
			desc.x = screen.rect.x();
			desc.y = screen.rect.y();
			desc.width = screen.rect.width();
			desc.height = screen.rect.height();
			result.push_back(desc);
		}
		return result;
	}

	std::vector<MacOSAVRecovery::ScreenDescriptor> buildScreenDescriptors(const QList<GrabbedScreen>& screens)
	{
		std::vector<MacOSAVRecovery::ScreenDescriptor> result;
		result.reserve(static_cast<std::size_t>(screens.size()));
		for (const GrabbedScreen& screen : screens)
		{
			MacOSAVRecovery::ScreenDescriptor desc;
			desc.displayId = static_cast<MacOSAVRecovery::DisplayId>(displayIdFromHandle(screen.screenInfo.handle));
			desc.x = screen.screenInfo.rect.x();
			desc.y = screen.screenInfo.rect.y();
			desc.width = screen.screenInfo.rect.width();
			desc.height = screen.screenInfo.rect.height();
			result.push_back(desc);
		}
		return result;
	}
}

@interface MacOSNativeAVCapture : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>

- (instancetype) initWithDisplay:(CGDirectDisplayID)display;
- (BOOL) createCaptureSession;
- (BOOL) start;
- (void) invalidate;
- (void) setMaximumScreenInputFramerate:(double)maximumFramerate;
- (double) maximumPossibleFramerate;
- (CaptureStatus) captureStatus;
- (CVPixelBufferRef) copyLastPixelBufferWithStatus:(CaptureStatus *)outStatus;

@end

@interface MacOSNativeAVCapture ()
- (void) setHealth:(MacOSAVRecovery::CaptureHealth)health errorMessage:(NSString *)message;
- (void) destroyCaptureSessionOnQueue;
- (void) drainVideoPipeline;
- (void) captureSessionNotification:(NSNotification *)notification;
@end

@implementation MacOSNativeAVCapture {
	CGDirectDisplayID			_display;

	// Owned exclusively by _sessionQueue (except defensive cleanup in dealloc).
	AVCaptureSession*			_captureSession;
	AVCaptureScreenInput*		_captureScreenInput;
	AVCaptureVideoDataOutput*	_captureDataOutput;
	BOOL						_shouldRun;
	BOOL						_invalidated;

	// Guarded by @synchronized(self) (leaf lock only; never held across dispatch_sync or AVFoundation calls).
	CVPixelBufferRef				_currentPixelBuffer;
	MacOSAVRecovery::CaptureHealth	_health;
	std::uint64_t					_stateTimestampMs;
	NSString*						_lastErrorDescription;

	// Immutable for the lifetime of this instance; released in dealloc.
	dispatch_queue_t	_sessionQueue;
	dispatch_queue_t	_videoDataOutputQueue;
}

- (instancetype) initWithDisplay:(CGDirectDisplayID)display
{
	self = [super init];
	if (self)
	{
		_display = display;
		_captureSession = nil;
		_captureScreenInput = nil;
		_captureDataOutput = nil;
		_shouldRun = NO;
		_invalidated = NO;

		_currentPixelBuffer = NULL;
		_health = MacOSAVRecovery::CaptureHealth::Missing;
		_stateTimestampMs = MacOSAVGrabber::monotonicNowMs();
		_lastErrorDescription = nil;

		_sessionQueue = dispatch_queue_create("com.prismatik.avcapture.session", DISPATCH_QUEUE_SERIAL);
		_videoDataOutputQueue = dispatch_queue_create("com.prismatik.avcapture.videodata", DISPATCH_QUEUE_SERIAL);
		dispatch_set_target_queue(_videoDataOutputQueue, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0));
	}
	return self;
}

- (void) dealloc
{
	// Do NOT call dispatch_sync(_sessionQueue, ...) here: a trailing async block
	// on _sessionQueue may drop the final retain on self, running -dealloc on _sessionQueue.
	// Callers always invoke -invalidate before releasing; clean up defensively if anything remains.
	[[NSNotificationCenter defaultCenter] removeObserver:self];

	if (_captureDataOutput) {
		[_captureDataOutput setSampleBufferDelegate:nil queue:nil];
		[_captureDataOutput release];
		_captureDataOutput = nil;
	}
	if (_captureScreenInput) {
		[_captureScreenInput release];
		_captureScreenInput = nil;
	}
	if (_captureSession) {
		[_captureSession release];
		_captureSession = nil;
	}
	if (_currentPixelBuffer) {
		CVPixelBufferRelease(_currentPixelBuffer);
		_currentPixelBuffer = NULL;
	}
	if (_lastErrorDescription) {
		[_lastErrorDescription release];
		_lastErrorDescription = nil;
	}
	if (_sessionQueue) {
		dispatch_release(_sessionQueue);
		_sessionQueue = NULL;
	}
	if (_videoDataOutputQueue) {
		dispatch_release(_videoDataOutputQueue);
		_videoDataOutputQueue = NULL;
	}

	[super dealloc];
}

- (void) setHealth:(MacOSAVRecovery::CaptureHealth)health errorMessage:(NSString *)message
{
	NSString *copiedMessage = [message copy];
	@synchronized (self) {
		_health = health;
		_stateTimestampMs = MacOSAVGrabber::monotonicNowMs();
		[_lastErrorDescription release];
		_lastErrorDescription = copiedMessage;
	}
}

- (BOOL) createCaptureSession
{
	__block BOOL created = NO;
	dispatch_sync(_sessionQueue, ^{
		@autoreleasepool {
			if (_invalidated) {
				created = NO;
				return;
			}
			if (_captureSession) {
				created = YES;
				return;
			}

			/* Create a capture session. */
			AVCaptureSession* session = [[AVCaptureSession alloc] init];
			if (!session) {
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"Failed to allocate AVCaptureSession"];
				created = NO;
				return;
			}

			/*
			 - scaleFactor overrides SessionPreset's Width / Height (they are removed from output.videoSettings)
			 - setting Width / Height manually in videoSettings is technically possible, but does not provide advantage over scaleFactor
			 - AVCaptureSessionPresetLow limits framerate to ~15
			 */
//			if ([session canSetSessionPreset:AVCaptureSessionPresetLow])
//				[session setSessionPreset:AVCaptureSessionPresetLow];

			/* Add the display as a capture input. */
			AVCaptureScreenInput* captureScreenInput = [[AVCaptureScreenInput alloc] initWithDisplayID:_display];
			if (!captureScreenInput) {
				[session release];
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"Failed to create AVCaptureScreenInput for display"];
				created = NO;
				return;
			}

			const double safeScalingRatio = MacOSAVRecovery::computeSafeScalingRatio(
				MacOSAVGrabber::getDisplayScalingRatio(_display));
			captureScreenInput.scaleFactor = kScaleFactor / safeScalingRatio;
			captureScreenInput.minFrameDuration = CMTimeMake(1, 1); // default to 1 FPS until configured
			if (![session canAddInput:captureScreenInput]) {
				[captureScreenInput release];
				[session release];
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"AVCaptureSession cannot add screen input"];
				created = NO;
				return;
			}
			[session addInput:captureScreenInput];

			/* Add a video data output + delegate. */
			AVCaptureVideoDataOutput* captureDataOutput = [[AVCaptureVideoDataOutput alloc] init];
			if (!captureDataOutput) {
				[captureScreenInput release];
				[session release];
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"Failed to allocate AVCaptureVideoDataOutput"];
				created = NO;
				return;
			}
			[captureDataOutput setSampleBufferDelegate:self queue:_videoDataOutputQueue];
			captureDataOutput.alwaysDiscardsLateVideoFrames = YES;

			/*

			 On macOS 10.12.6 / 10.13 SDK
			 depending on pixel format, downscaled dimensions (through scaleFactor or Width/Height videoSettings keys) seem bugged:
			 vertical scaling is non-linear and does not follow horizontal scaling
			 @0.15 scaleFactor : vert scale is ~98% of what it should be
			 @0.05 scaleFactor : vert scale is ~74%
			 @0.03 scaleFactor : vert scale is ~25%

			 The resulting image/data itself still has the desired dimensions
			 but the content is vertically squeeshed towards the top and the remaining bottom part contains garbage pixels

			 among these available (on the test device) formats
				kCVPixelFormatType_422YpCbCr8
				kCVPixelFormatType_422YpCbCr8_yuvs
				kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
				kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
				kCVPixelFormatType_32ARGB
				kCVPixelFormatType_32BGRA

			 only kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange was not having this issue

			 On macOS 10.14.2 / 10.14 SDK no such issue

			 Bundling AVFoundation, CoreVideo, CoreMedia frameworks from 10.14 SDK does not help

			 April 2020 update: issue still present on 10.14 (see #326), setting scaleFactor to 0.2 for the time being

			 */
			captureDataOutput.videoSettings = @{ (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA) };

			if (![session canAddOutput:captureDataOutput]) {
				[captureDataOutput setSampleBufferDelegate:nil queue:nil];
				[captureDataOutput release];
				[captureScreenInput release];
				[session release];
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"AVCaptureSession cannot add video data output"];
				created = NO;
				return;
			}
			[session addOutput:captureDataOutput];

			_captureSession = session;
			_captureScreenInput = captureScreenInput;
			_captureDataOutput = captureDataOutput;

			[[NSNotificationCenter defaultCenter] addObserver:self
													 selector:@selector(captureSessionNotification:)
														 name:nil
													   object:_captureSession];

			created = YES;
		}
	});
	return created;
}

// Must only be called on _sessionQueue.
- (void) destroyCaptureSessionOnQueue
{
	if (_captureSession) {
		[[NSNotificationCenter defaultCenter] removeObserver:self name:nil object:_captureSession];
	}
	if (_captureDataOutput) {
		[_captureDataOutput setSampleBufferDelegate:nil queue:nil];
	}
	if (_captureSession) {
		[_captureSession stopRunning];
	}
	[self drainVideoPipeline];
	if (_captureDataOutput) {
		[_captureDataOutput release];
		_captureDataOutput = nil;
	}
	if (_captureScreenInput) {
		[_captureScreenInput release];
		_captureScreenInput = nil;
	}
	if (_captureSession) {
		[_captureSession release];
		_captureSession = nil;
	}
}

- (void) captureSessionNotification:(NSNotification *)notification
{
	@autoreleasepool {
		NSString *notificationName = [[notification.name copy] autorelease];
		AVCaptureSession *notifiedSession = notification.object;
		NSDictionary *userInfo = [[notification.userInfo copy] autorelease];

		dispatch_async(_sessionQueue, ^{
			@autoreleasepool {
				if (_invalidated || !_captureSession || notifiedSession != _captureSession) {
					return;
				}

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_10_14
				if (@available(macOS 10.14, *)) {
					if ([notificationName isEqualToString:AVCaptureSessionWasInterruptedNotification])
					{
						DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session interrupted for display" << _display;
						if (!_shouldRun) {
							return;
						}
						[self drainVideoPipeline];
						@synchronized (self) {
							if (_health == MacOSAVRecovery::CaptureHealth::NeedsRecovery) {
								return;
							}
							// Only refresh timestamp on transition into Interrupted so repeated
							// interruption notifications cannot starve the recovery timeout.
							if (_health != MacOSAVRecovery::CaptureHealth::Interrupted) {
								_health = MacOSAVRecovery::CaptureHealth::Interrupted;
								_stateTimestampMs = MacOSAVGrabber::monotonicNowMs();
								[_lastErrorDescription release];
								_lastErrorDescription = nil;
							}
						}
						return;
					}
					if ([notificationName isEqualToString:AVCaptureSessionInterruptionEndedNotification])
					{
						DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session interruption ended for display" << _display;
						if (!_shouldRun) {
							return;
						}
						BOOL isInterrupted = NO;
						@synchronized (self) {
							isInterrupted = (_health == MacOSAVRecovery::CaptureHealth::Interrupted);
						}
						if (!isInterrupted) {
							return;
						}
						if (![_captureSession isRunning]) {
							[_captureSession startRunning];
						}
						if ([_captureSession isRunning]) {
							[self setHealth:MacOSAVRecovery::CaptureHealth::Running errorMessage:nil];
						} else {
							qWarning() << Q_FUNC_INFO << "session failed to resume after interruption for display" << _display;
							_shouldRun = NO;
							if (_captureDataOutput) {
								[_captureDataOutput setSampleBufferDelegate:nil queue:nil];
							}
							[_captureSession stopRunning];
							[self drainVideoPipeline];
							[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
							   errorMessage:@"AVCaptureSession failed to resume after interruption"];
						}
						return;
					}
				}
#endif // __MAC_10_14

				if ([notificationName isEqualToString:AVCaptureSessionDidStartRunningNotification])
				{
					// Do not transition Interrupted -> Running here: start and
					// InterruptionEnded already set Running synchronously on _sessionQueue
					// after checking [_captureSession isRunning], whereas a stale queued
					// DidStartRunning notification could otherwise overwrite a subsequent
					// WasInterrupted notification and permanently stall recovery.
					DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session started running for display" << _display;
				}
				else if ([notificationName isEqualToString:AVCaptureSessionDidStopRunningNotification])
				{
					DEBUG_LOW_LEVEL << Q_FUNC_INFO << "session stopped running for display" << _display;
					if (_shouldRun) {
						BOOL transitionToRecovery = NO;
						@synchronized (self) {
							transitionToRecovery = (_health == MacOSAVRecovery::CaptureHealth::Running);
						}
						if (transitionToRecovery) {
							_shouldRun = NO;
							if (_captureDataOutput) {
								[_captureDataOutput setSampleBufferDelegate:nil queue:nil];
							}
							[self drainVideoPipeline];
							[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
							   errorMessage:@"AVCaptureSession stopped unexpectedly"];
						} else {
							[self drainVideoPipeline];
						}
					}
				}
				else if ([notificationName isEqualToString:AVCaptureSessionRuntimeErrorNotification])
				{
					NSError *error = userInfo[AVCaptureSessionErrorKey];
					NSString *desc = error.localizedDescription ?: @"Unknown AVCaptureSession runtime error";
					qWarning() << Q_FUNC_INFO << "session runtime error for display" << _display
							   << "code:" << (error ? static_cast<long>(error.code) : -1L)
							   << "desc:" << (desc.UTF8String ? desc.UTF8String : "");
					if (_shouldRun) {
						// Treat NeedsRecovery as terminal for this capture instance: stop accepting
						// callbacks, stop the session BEFORE draining _videoDataOutputQueue, and
						// let MacOSAVGrabber recreate a fresh capture instance after backoff.
						_shouldRun = NO;
						if (_captureDataOutput) {
							[_captureDataOutput setSampleBufferDelegate:nil queue:nil];
						}
						[_captureSession stopRunning];
						[self drainVideoPipeline];
						[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery errorMessage:desc];
					}
				}
			}
		});
	}
}

// Synchronous; drains in-flight callbacks on _videoDataOutputQueue. Must not be called from _videoDataOutputQueue.
- (void) drainVideoPipeline
{
	dispatch_sync(_videoDataOutputQueue, ^{
		@synchronized (self) {
			if (_currentPixelBuffer) {
				CVPixelBufferRelease(_currentPixelBuffer);
				_currentPixelBuffer = NULL;
			}
		}
	});
}

- (BOOL) start
{
	__block BOOL started = NO;
	dispatch_sync(_sessionQueue, ^{
		@autoreleasepool {
			if (_invalidated || !_captureSession) {
				started = NO;
				return;
			}
			_shouldRun = YES;
			[_captureSession startRunning];
			if ([_captureSession isRunning]) {
				[self setHealth:MacOSAVRecovery::CaptureHealth::Running errorMessage:nil];
				started = YES;
			} else {
				_shouldRun = NO;
				[self setHealth:MacOSAVRecovery::CaptureHealth::NeedsRecovery
				   errorMessage:@"AVCaptureSession failed to start running"];
				started = NO;
			}
		}
	});
	return started;
}

- (void) invalidate
{
	dispatch_sync(_sessionQueue, ^{
		@autoreleasepool {
			if (_invalidated)
				return;
			_invalidated = YES;
			_shouldRun = NO;
			[self destroyCaptureSessionOnQueue];
			[self setHealth:MacOSAVRecovery::CaptureHealth::Missing errorMessage:nil];
		}
	});
}

/* Set the screen input maximum frame rate. */
- (void) setMaximumScreenInputFramerate:(double)maximumFramerate
{
	const double safeFramerate = (maximumFramerate > 0.0 && std::isfinite(maximumFramerate)) ? maximumFramerate : 1.0;
	const CMTime minimumFrameDuration = CMTimeMakeWithSeconds(1.0 / safeFramerate, 1000);
	dispatch_async(_sessionQueue, ^{
		@autoreleasepool {
			if (_invalidated || !_captureScreenInput)
				return;
			[_captureScreenInput setMinFrameDuration:minimumFrameDuration];
		}
	});
}

- (double) maximumPossibleFramerate
{
	return MacOSAVGrabber::getDisplayRefreshRate(_display);
}

- (CaptureStatus) captureStatus
{
	CaptureStatus status;
	@synchronized (self) {
		status.health = _health;
		status.stateTimestampMs = _stateTimestampMs;
		if (_lastErrorDescription) {
			@autoreleasepool {
				const char *utf8 = [_lastErrorDescription UTF8String];
				if (utf8)
					status.errorDescription = QString::fromUtf8(utf8);
			}
		}
	}
	return status;
}

- (void) captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer fromConnection:(AVCaptureConnection *)connection
{
	Q_UNUSED(output);
	Q_UNUSED(connection);
	CVPixelBufferRef imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
	if (!imageBuffer)
		return;

	@synchronized (self) {
		if (_currentPixelBuffer != imageBuffer) {
			CVPixelBufferRetain(imageBuffer);
			if (_currentPixelBuffer)
				CVPixelBufferRelease(_currentPixelBuffer);
			_currentPixelBuffer = imageBuffer;
		}
	}
}

- (CVPixelBufferRef) copyLastPixelBufferWithStatus:(CaptureStatus *)outStatus
{
	CVPixelBufferRef buffer = NULL;
	@synchronized (self) {
		if (_currentPixelBuffer) {
			buffer = _currentPixelBuffer;
			_currentPixelBuffer = NULL;
		}
		if (outStatus) {
			outStatus->health = _health;
			outStatus->stateTimestampMs = _stateTimestampMs;
			if (_lastErrorDescription) {
				@autoreleasepool {
					const char *utf8 = [_lastErrorDescription UTF8String];
					if (utf8)
						outStatus->errorDescription = QString::fromUtf8(utf8);
				}
			}
		}
	}
	return buffer;
}

@end

#pragma mark - MacOSAVScreenData

namespace {
	struct MacOSAVScreenData : public MacOSGrabberBase::MacOSScreenData
	{
		MacOSAVScreenData() = default;
		~MacOSAVScreenData()
		{
			setImageRef(nullptr);
		}

		bool setImageRef(CVPixelBufferRef _displayImageRef)
		{
			if (_displayImageRef == displayImageRef)
				return !displayImageRef || locked;
			if (displayImageRef) {
				if (locked)
					CVPixelBufferUnlockBaseAddress(displayImageRef, kCVPixelBufferLock_ReadOnly);
				CVPixelBufferRelease(displayImageRef);
				locked = false;
			}
			displayImageRef = CVPixelBufferRetain(_displayImageRef);
			if (displayImageRef) {
				locked = (CVPixelBufferLockBaseAddress(displayImageRef, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess);
				if (!locked) {
					CVPixelBufferRelease(displayImageRef);
					displayImageRef = nullptr;
					return false;
				}
			}
			return true;
		}

		CVPixelBufferRef displayImageRef{nullptr};
		bool locked{false};
	};

	bool toGrabbedScreen(CVPixelBufferRef imageRef, GrabbedScreen& screen)
	{
		if (!screen.associatedData)
			screen.associatedData = new MacOSAVScreenData;
		MacOSAVScreenData* screenData = static_cast<MacOSAVScreenData*>(screen.associatedData);
		if (!screenData->setImageRef(imageRef)) {
			screen.imgData = nullptr;
			screen.imgDataSize = 0;
			screen.bytesPerRow = 0;
			return false;
		}
		void* baseAddress = CVPixelBufferGetBaseAddress(imageRef);
		if (!baseAddress) {
			screenData->setImageRef(nullptr);
			screen.imgData = nullptr;
			screen.imgDataSize = 0;
			screen.bytesPerRow = 0;
			return false;
		}
		screen.bytesPerRow = CVPixelBufferGetBytesPerRow(imageRef);
		const int logicalWidth = screen.screenInfo.rect.width();
		screen.scale = logicalWidth > 0
			? static_cast<double>(CVPixelBufferGetWidth(imageRef)) / logicalWidth
			: kScaleFactor;
		screen.imgData = static_cast<unsigned char*>(baseAddress);
		screen.imgDataSize = CVPixelBufferGetHeight(imageRef) * screen.bytesPerRow;
		return true;
	}
}


#pragma mark - MacOSAVGrabber

MacOSAVGrabber::MacOSAVGrabber(QObject *parent, GrabberContext *context):
MacOSGrabberBase(parent, context)
{
}

MacOSAVGrabber::~MacOSAVGrabber()
{
	_grabbingActive = false;
	if (m_timer)
		m_timer->stop();
	freeScreens();
	clearAllCaptures();
}

std::uint64_t MacOSAVGrabber::monotonicNowMs()
{
	const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	return elapsed > 0 ? static_cast<std::uint64_t>(elapsed) : 0ULL;
}

void MacOSAVGrabber::clearAllCaptures()
{
	for (auto it = _captures.begin(); it != _captures.end(); ++it)
	{
		if (MacOSNativeAVCapture* capture = it.value()) {
			[capture invalidate];
			[capture release];
		}
	}
	_captures.clear();
}

void MacOSAVGrabber::teardownCapture(CGDirectDisplayID display)
{
	auto it = _captures.find(display);
	if (it == _captures.end())
		return;
	if (MacOSNativeAVCapture* capture = it.value()) {
		[capture invalidate];
		[capture release];
	}
	_captures.erase(it);
}

bool MacOSAVGrabber::createAndStartCapture(CGDirectDisplayID display)
{
	MacOSNativeAVCapture* capture = [[MacOSNativeAVCapture alloc] initWithDisplay:display];
	if (!capture) {
		qWarning() << Q_FUNC_INFO << "Failed to allocate MacOSNativeAVCapture for display" << display;
		return false;
	}

	if (![capture createCaptureSession]) {
		const CaptureStatus status = [capture captureStatus];
		qWarning() << Q_FUNC_INFO << "Failed to create capture session for display" << display
				   << ":" << status.errorDescription;
		[capture invalidate];
		[capture release];
		return false;
	}

	const double maxCaptureFramerate = [capture maximumPossibleFramerate];
	const double targetFramerate = MacOSAVRecovery::computeTargetFramerate(
		m_timer ? m_timer->interval() : 0, maxCaptureFramerate);
	[capture setMaximumScreenInputFramerate:targetFramerate];

	if (![capture start]) {
		const CaptureStatus status = [capture captureStatus];
		qWarning() << Q_FUNC_INFO << "Failed to start capture session for display" << display
				   << ":" << status.errorDescription;
		[capture invalidate];
		[capture release];
		return false;
	}

	_captures.insert(display, capture);
	return true;
}

std::vector<MacOSAVRecovery::ExistingCaptureInfo> MacOSAVGrabber::buildExistingCaptureInfos() const
{
	std::vector<MacOSAVRecovery::ExistingCaptureInfo> result;
	result.reserve(static_cast<std::size_t>(_captures.size()));
	for (auto it = _captures.constBegin(); it != _captures.constEnd(); ++it)
	{
		MacOSAVRecovery::ExistingCaptureInfo info;
		info.displayId = static_cast<MacOSAVRecovery::DisplayId>(it.key());
		if (MacOSNativeAVCapture* capture = it.value()) {
			const CaptureStatus status = [capture captureStatus];
			info.health = status.health;
			info.stateTimestampMs = status.stateTimestampMs;
		} else {
			info.health = MacOSAVRecovery::CaptureHealth::Missing;
		}
		result.push_back(info);
	}
	return result;
}

void MacOSAVGrabber::setGrabInterval(int msec)
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << this->metaObject()->className();
	m_timer->setInterval(msec);

	for (auto it = _captures.constBegin(); it != _captures.constEnd(); ++it)
	{
		if (MacOSNativeAVCapture* capture = it.value()) {
			const double maxCaptureFramerate = [capture maximumPossibleFramerate];
			const double targetFramerate = MacOSAVRecovery::computeTargetFramerate(msec, maxCaptureFramerate);
			[capture setMaximumScreenInputFramerate:targetFramerate];
		}
	}
}

void MacOSAVGrabber::onSessionChange(SystemSession::Status change)
{
	if (!_grabbingActive)
		return;
	if (MacOSAVRecovery::shouldResetBackoffOnSession(change)) {
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "resetting AV capture recovery backoff after session change" << change;
		_recoveryTracker.onWakeOrDisplayChange(buildExistingCaptureInfos());
	}
}

void MacOSAVGrabber::onDisplayChange()
{
	if (!_grabbingActive)
		return;
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << "resetting AV capture recovery backoff after display change";
	_recoveryTracker.onWakeOrDisplayChange(buildExistingCaptureInfos());
}

QList<ScreenInfo> * MacOSAVGrabber::screensWithWidgets(
	QList<ScreenInfo> * result,
	const QList<GrabWidget *> &grabWidgets)
{
	MacOSGrabberBase::screensWithWidgets(result, grabWidgets);
	if (_grabbingActive && result && result->isEmpty()
		&& (!_captures.isEmpty() || !_screensWithWidgets.isEmpty()))
	{
		// GrabberBase::grab() returns early on empty screens2Grab before calling
		// reallocate(), so tear down stale captures and unlock pinned CVPixelBufferRefs here.
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "no active displays contain widgets; tearing down stale captures";
		reallocate(*result);
	}
	return result;
}

bool MacOSAVGrabber::isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const
{
	if (MacOSGrabberBase::isReallocationNeeded(grabScreens))
		return true;

	const std::uint64_t nowMs = monotonicNowMs();
	const auto previousScreens = buildScreenDescriptors(_screensWithWidgets);
	const auto desiredScreens = buildScreenDescriptors(grabScreens);
	const auto existingCaptures = buildExistingCaptureInfos();

	const auto plan = _recoveryTracker.planReconciliation(
		previousScreens, desiredScreens, existingCaptures, nowMs);
	return plan.needsReallocation();
}

bool MacOSAVGrabber::reallocate(const QList<ScreenInfo> &grabScreens)
{
	const std::uint64_t nowMs = monotonicNowMs();
	const auto previousScreens = buildScreenDescriptors(_screensWithWidgets);
	const auto desiredScreens = buildScreenDescriptors(grabScreens);
	const auto existingCaptures = buildExistingCaptureInfos();

	const auto plan = _recoveryTracker.planReconciliation(
		previousScreens, desiredScreens, existingCaptures, nowMs);

	// Preserve last valid pixel buffers for healthy displays kept across partial
	// reallocations so static healthy monitors do not flash black while a sibling recovers.
	std::unordered_set<MacOSAVRecovery::DisplayId> oldDisplaysWithBuffer;
	for (const GrabbedScreen& oldScreen : _screensWithWidgets)
	{
		if (oldScreen.imgData != nullptr) {
			oldDisplaysWithBuffer.insert(
				static_cast<MacOSAVRecovery::DisplayId>(displayIdFromHandle(oldScreen.screenInfo.handle)));
		}
	}

	std::unordered_set<MacOSAVRecovery::DisplayId> keepSet(
		plan.displaysToKeep.begin(), plan.displaysToKeep.end());
	QMap<CGDirectDisplayID, CVPixelBufferRef> preservedFrames;
	if (_grabbingActive && !keepSet.empty()) {
		for (const GrabbedScreen& oldScreen : _screensWithWidgets)
		{
			const CGDirectDisplayID cgDisplay = displayIdFromHandle(oldScreen.screenInfo.handle);
			if (keepSet.find(static_cast<MacOSAVRecovery::DisplayId>(cgDisplay)) != keepSet.end()
				&& oldScreen.associatedData != nullptr)
			{
				CVPixelBufferRef ref = static_cast<MacOSAVScreenData*>(oldScreen.associatedData)->displayImageRef;
				if (ref && !preservedFrames.contains(cgDisplay)) {
					CVPixelBufferRetain(ref);
					preservedFrames.insert(cgDisplay, ref);
				}
			}
		}
	}

	if (!MacOSGrabberBase::reallocate(grabScreens)) {
		for (auto it = preservedFrames.begin(); it != preservedFrames.end(); ++it) {
			CVPixelBufferRelease(it.value());
		}
		clearAllCaptures();
		_buffersClearedInReallocate = false;
		return false;
	}

	if (_grabbingActive && !preservedFrames.isEmpty()) {
		for (GrabbedScreen& newScreen : _screensWithWidgets)
		{
			const CGDirectDisplayID cgDisplay = displayIdFromHandle(newScreen.screenInfo.handle);
			auto it = preservedFrames.find(cgDisplay);
			if (it != preservedFrames.end()) {
				toGrabbedScreen(it.value(), newScreen);
			}
		}
	}
	for (auto it = preservedFrames.begin(); it != preservedFrames.end(); ++it) {
		CVPixelBufferRelease(it.value());
	}
	preservedFrames.clear();

	if (!_grabbingActive || _screensWithWidgets.isEmpty()) {
		_buffersClearedInReallocate = false;
	} else if (!oldDisplaysWithBuffer.empty()) {
		std::unordered_set<MacOSAVRecovery::DisplayId> newDisplaysWithBuffer;
		for (const GrabbedScreen& newScreen : _screensWithWidgets)
		{
			if (newScreen.imgData != nullptr) {
				newDisplaysWithBuffer.insert(
					static_cast<MacOSAVRecovery::DisplayId>(displayIdFromHandle(newScreen.screenInfo.handle)));
			}
		}
		if (MacOSAVRecovery::didReallocationClearAnyBuffer(oldDisplaysWithBuffer, newDisplaysWithBuffer)) {
			_buffersClearedInReallocate = true;
		}
	}

	// Stop and remove captures for displays that are no longer active.
	for (const auto displayId : plan.displaysToRemove)
	{
		const CGDirectDisplayID cgDisplay = static_cast<CGDirectDisplayID>(displayId);
		DEBUG_LOW_LEVEL << Q_FUNC_INFO << "removing capture for inactive display" << cgDisplay;
		teardownCapture(cgDisplay);
		_recoveryTracker.forgetDisplay(displayId);
	}
	_recoveryTracker.pruneAbsentDisplays(desiredScreens);

	// Reset backoff for displays whose geometry/mode changed so they retry cleanly.
	for (const auto displayId : plan.displaysWithRectChange)
	{
		_recoveryTracker.resetBackoffForDisplay(displayId);
	}

	if (!_grabbingActive) {
		clearAllCaptures();
		return true;
	}

	bool hadFailure = false;

	// Tear down captures that hit runtime errors or stopped unexpectedly and schedule backed-off recreation.
	for (const auto displayId : plan.displaysToTeardownForBackoff)
	{
		const CGDirectDisplayID cgDisplay = static_cast<CGDirectDisplayID>(displayId);
		if (MacOSNativeAVCapture* capture = _captures.value(cgDisplay, nullptr)) {
			const CaptureStatus status = [capture captureStatus];
			qWarning() << Q_FUNC_INFO << "tearing down errored capture for display" << cgDisplay
					   << "for backed-off recovery:" << status.errorDescription;
		}
		teardownCapture(cgDisplay);
		_recoveryTracker.recordFailure(displayId, monotonicNowMs());
		hadFailure = true;
	}

	// Create or recreate captures for newly active, mode-changed, timed-out interrupted, or backoff-due displays.
	for (const auto displayId : plan.displaysToCreateOrRecreate)
	{
		const CGDirectDisplayID cgDisplay = static_cast<CGDirectDisplayID>(displayId);
		teardownCapture(cgDisplay);

		if (createAndStartCapture(cgDisplay)) {
			_recoveryTracker.recordCaptureStarted(displayId);
		} else {
			_recoveryTracker.recordFailure(displayId, monotonicNowMs());
			hadFailure = true;
		}
	}

	// Allow grabbing to proceed when healthy sibling captures remain active so a
	// single display in recovery backoff does not stall or log allocation errors for all monitors.
	return !hadFailure || !_captures.isEmpty();
}

void MacOSAVGrabber::startGrabbing()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << this->metaObject()->className();
	grabScreensCount = 0;
	m_loggedNoScreensWithWidgets = false;
	_grabbingActive = true;

	freeScreens();
	clearAllCaptures();
	_recoveryTracker.resetAll();
	_buffersClearedInReallocate = false;

	QList<ScreenInfo> screens2Grab;
	screensWithWidgets(&screens2Grab, *_context->grabWidgets);
	reallocate(screens2Grab);

	m_timer->start();
}

void MacOSAVGrabber::stopGrabbing()
{
	DEBUG_LOW_LEVEL << Q_FUNC_INFO << this->metaObject()->className();
	DEBUG_MID_LEVEL << "grabbed" << grabScreensCount << "frames";
	_grabbingActive = false;
	_buffersClearedInReallocate = false;
	m_timer->stop();

	freeScreens();
	clearAllCaptures();
	_recoveryTracker.resetAll();
}

GrabResult MacOSAVGrabber::grabScreens()
{
	std::size_t errorCount = 0;
	bool anyNewFrame = false;
	bool anyBufferCleared = _buffersClearedInReallocate;
	_buffersClearedInReallocate = false;
	bool anyValidBuffer = false;

	for (GrabbedScreen& grabScreen : _screensWithWidgets)
	{
		const bool hadValidBuffer = (grabScreen.imgData != nullptr);
		const CGDirectDisplayID display = displayIdFromHandle(grabScreen.screenInfo.handle);

		const GrabResult result = grabDisplay(display, grabScreen);
		if (result == GrabResultOk) {
			anyNewFrame = true;
		} else if (result == GrabResultError) {
			++errorCount;
		}

		if (grabScreen.imgData != nullptr) {
			anyValidBuffer = true;
		} else if (hadValidBuffer) {
			anyBufferCleared = true;
		}
	}

	const auto outcome = MacOSAVRecovery::aggregateGrabResults(
		static_cast<std::size_t>(_screensWithWidgets.size()),
		errorCount,
		anyNewFrame,
		anyBufferCleared,
		anyValidBuffer);

	switch (outcome)
	{
	case MacOSAVRecovery::GrabOutcome::Ok:
		return GrabResultOk;
	case MacOSAVRecovery::GrabOutcome::Error:
		return GrabResultError;
	case MacOSAVRecovery::GrabOutcome::FrameNotReady:
	default:
		return GrabResultFrameNotReady;
	}
}

GrabResult MacOSAVGrabber::grabDisplay(const CGDirectDisplayID display, GrabbedScreen& screen)
{
	const auto displayId = static_cast<MacOSAVRecovery::DisplayId>(display);
	MacOSNativeAVCapture* capture = _captures.value(display, nullptr);
	if (capture == nullptr)
	{
		freeScreenImageData(screen);
		if (_recoveryTracker.hasPendingRetry(displayId)) {
			// Waiting for recovery backoff window before recreating capture session.
			return GrabResultFrameNotReady;
		}
		qWarning() << Q_FUNC_INFO << "No capture found for display" << display;
		return GrabResultError;
	}

	CaptureStatus status;
	CVPixelBufferRef imageRef = [capture copyLastPixelBufferWithStatus:&status];

	if (status.health == MacOSAVRecovery::CaptureHealth::NeedsRecovery) {
		if (imageRef)
			CVPixelBufferRelease(imageRef);
		freeScreenImageData(screen);
		qWarning() << Q_FUNC_INFO << "capture needs recovery for display" << display
				   << ":" << status.errorDescription;
		return GrabResultError;
	}

	if (status.health == MacOSAVRecovery::CaptureHealth::Interrupted) {
		if (imageRef)
			CVPixelBufferRelease(imageRef);
		freeScreenImageData(screen);
		return GrabResultFrameNotReady;
	}

	if (!imageRef) {
		// Healthy Running capture with no new frame this tick: preserve previous
		// screen buffer so static monitors do not flash black when siblings update.
		return GrabResultFrameNotReady;
	}

	const bool converted = toGrabbedScreen(imageRef, screen);
	CVPixelBufferRelease(imageRef);
	if (!converted) {
		qWarning() << Q_FUNC_INFO << "Failed to lock/convert pixel buffer for display" << display;
		return GrabResultError;
	}

	_recoveryTracker.recordFrameReceived(displayId);
	return GrabResultOk;
}

#endif // MAC_OS_AV_GRAB_SUPPORT
