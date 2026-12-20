//
//  MacOSAVGrabber.h
//  grab
//
//  Created by zomfg on 18/12/2018.
//
#pragma once

#include "../common/defs.h"

#ifdef MAC_OS_AV_GRAB_SUPPORT

#include "MacOSGrabberBase.hpp"
#include "MacOSAVRecoveryPolicy.hpp"
#include <QMap>
#include <cstdint>
#include <vector>
// http://philjordan.eu/article/mixing-objective-c-c++-and-objective-c++
#include <objc/objc-runtime.h>
#ifdef __OBJC__
@class MacOSNativeAVCapture;
#else
typedef struct objc_object MacOSNativeAVCapture;
#endif

class MacOSAVGrabber : public MacOSGrabberBase
{
public:
	MacOSAVGrabber(QObject *parent, GrabberContext *context);
	virtual ~MacOSAVGrabber();

	DECLARE_GRABBER_NAME("MacOSAVGrabber")

	void setGrabInterval(int msec) override;
	void startGrabbing() override;
	void stopGrabbing() override;
	void onSessionChange(SystemSession::Status change);
	void onDisplayChange();

	static std::uint64_t monotonicNowMs();

protected slots:
	GrabResult grabScreens() override;
	bool reallocate(const QList<ScreenInfo> &grabScreens) override;
	bool isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const override;
	GrabResult grabDisplay(const CGDirectDisplayID display, GrabbedScreen& screen) override;

private:
	void clearAllCaptures();
	void teardownCapture(CGDirectDisplayID display);
	bool createAndStartCapture(CGDirectDisplayID display);
	std::vector<MacOSAVRecovery::ExistingCaptureInfo> buildExistingCaptureInfos() const;

	QMap<CGDirectDisplayID, MacOSNativeAVCapture*> _captures;
	MacOSAVRecovery::RecoveryTracker _recoveryTracker;
	bool _grabbingActive{false};
};

#endif /* MAC_OS_AV_GRAB_SUPPORT */
