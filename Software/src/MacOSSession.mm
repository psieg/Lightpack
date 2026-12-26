//
//  MacOSSession.mm
//  Prismatik
//
//  Created by zomfg on 27/12/2018.
//

#include <optional>
#include <ApplicationServices/ApplicationServices.h>
#include <Foundation/Foundation.h>
#include <AppKit/AppKit.h>
#include "MacOSSession.h"
#include "debug.h"

namespace SystemSession {
    static const char* NSNotificationEventType = "mac_generic_NSNotification";

    static std::optional<bool> queryMacOSSessionLockedOrInactive()
    {
        CFDictionaryRef sessionDict = CGSessionCopyCurrentDictionary();
        if (!sessionDict)
            return std::nullopt;

        bool lockedOrInactive = false;
        CFTypeRef lockedRef = CFDictionaryGetValue(sessionDict, CFSTR("CGSSessionScreenIsLocked"));
        if (lockedRef && CFGetTypeID(lockedRef) == CFBooleanGetTypeID()
            && CFBooleanGetValue(static_cast<CFBooleanRef>(lockedRef)))
        {
            lockedOrInactive = true;
        }

        CFTypeRef onConsoleRef = CFDictionaryGetValue(sessionDict, kCGSessionOnConsoleKey);
        if (onConsoleRef && CFGetTypeID(onConsoleRef) == CFBooleanGetTypeID()
            && !CFBooleanGetValue(static_cast<CFBooleanRef>(onConsoleRef)))
        {
            lockedOrInactive = true;
        }

        CFRelease(sessionDict);
        return lockedOrInactive;
    }
}

@interface MacOSNativeEventListener : NSObject
@end

@implementation MacOSNativeEventListener {
    SystemSession::MacOSEventFilter* _delegate;
}

- (id) initWithDelegate:(SystemSession::MacOSEventFilter*)delegate
{
    self = [super init];
    if (self != nil)
        _delegate = delegate;
    return self;
}

- (void) invalidate
{
    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];
    [[NSDistributedNotificationCenter defaultCenter] removeObserver:self];
    _delegate = nullptr;
}

- (void) dealloc
{
    [self invalidate];
    [super dealloc];
}

- (void) receivedNotification:(NSNotification*)notif
{
    if (_delegate)
        _delegate->nativeEventFilter(QByteArray(SystemSession::NSNotificationEventType), notif, NULL);
}

- (void) registerNotification:(NSNotificationName)notifName
{
    [[[NSWorkspace sharedWorkspace] notificationCenter] addObserver:self selector:@selector(receivedNotification:) name:notifName object:nil];
}

- (void) registerDistributedNotification:(NSNotificationName)notifName
{
    [[NSDistributedNotificationCenter defaultCenter] addObserver:self
                                                        selector:@selector(receivedNotification:)
                                                            name:notifName
                                                          object:nil
                                              suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
}
@end

namespace SystemSession
{

    class MacOSEventFilter::NativeWrapper
    {
    public:
        NativeWrapper(MacOSEventFilter* detector)
        : _client([[MacOSNativeEventListener alloc] initWithDelegate:detector])
        {}

        ~NativeWrapper()
        {
            [_client invalidate];
            [_client release];
        }
        
        void registerNotification(NSNotificationName notifName)
        { [_client registerNotification:notifName]; }

        void registerDistributedNotification(NSNotificationName notifName)
        { [_client registerDistributedNotification:notifName]; }
        
    private:
        MacOSNativeEventListener* _client;
    };

    MacOSEventFilter::MacOSEventFilter()
    {
        _wrapper = new NativeWrapper(this);

        _wrapper->registerNotification(NSWorkspaceDidWakeNotification);
        _wrapper->registerNotification(NSWorkspaceWillSleepNotification);
        _wrapper->registerNotification(NSWorkspaceWillPowerOffNotification);

        _wrapper->registerNotification(NSWorkspaceSessionDidBecomeActiveNotification);
        _wrapper->registerNotification(NSWorkspaceSessionDidResignActiveNotification);

        _wrapper->registerNotification(NSWorkspaceScreensDidSleepNotification);
        _wrapper->registerNotification(NSWorkspaceScreensDidWakeNotification);

        _wrapper->registerDistributedNotification(@"com.apple.screenIsLocked");
        _wrapper->registerDistributedNotification(@"com.apple.screenIsUnlocked");
    }

    MacOSEventFilter::~MacOSEventFilter()
    {
        delete _wrapper;
        _wrapper = nullptr;
    }

    bool MacOSEventFilter::isInitiallyLocked() const
    {
        return queryMacOSSessionLockedOrInactive().value_or(false);
    }

    #if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    bool MacOSEventFilter::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result)
    #else
    bool MacOSEventFilter::nativeEventFilter(const QByteArray& eventType, void* message, long* result)
    #endif
    {
        Q_UNUSED(result);
        if (eventType != NSNotificationEventType)
            return false;

        NSNotification* notif = (NSNotification*)message;

        if ([notif.name isEqualToString:NSWorkspaceDidWakeNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: machine wakes from sleep";
            if (queryMacOSSessionLockedOrInactive().value_or(false))
            {
                DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: wake occurred while locked/inactive; marking session locked";
                emit sessionChangeDetected(Locking);
            }
            emit sessionChangeDetected(Resuming);
        }
        else if ([notif.name isEqualToString:NSWorkspaceWillSleepNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: machine goes to sleep";
            emit sessionChangeDetected(Sleeping);
        }
        else if ([notif.name isEqualToString:NSWorkspaceWillPowerOffNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: user has requested a logout or that the machine be powered off";
            emit sessionChangeDetected(Ending);
        }
        else if ([notif.name isEqualToString:NSWorkspaceSessionDidBecomeActiveNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: user session switched in";
            emit sessionChangeDetected(Unlocking);
        }
        else if ([notif.name isEqualToString:@"com.apple.screenIsUnlocked"])
        {
            const std::optional<bool> locked = queryMacOSSessionLockedOrInactive();
            if (locked.has_value() && *locked)
            {
                DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: ignoring spoofed/stale screenIsUnlocked while session is locked/inactive";
                return false;
            }
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: user session is unlocked";
            emit sessionChangeDetected(Unlocking);
        }
        else if ([notif.name isEqualToString:NSWorkspaceSessionDidResignActiveNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: user session switched out";
            emit sessionChangeDetected(Locking);
        }
        else if ([notif.name isEqualToString:@"com.apple.screenIsLocked"])
        {
            const std::optional<bool> locked = queryMacOSSessionLockedOrInactive();
            if (locked.has_value() && !*locked)
            {
                DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: ignoring spoofed/stale screenIsLocked while session is active and unlocked";
                return false;
            }
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: user session is locked";
            emit sessionChangeDetected(Locking);
        }
        else if ([notif.name isEqualToString:NSWorkspaceScreensDidSleepNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: screen goes to sleep";
            emit sessionChangeDetected(DisplayOff);
        }
        else if ([notif.name isEqualToString:NSWorkspaceScreensDidWakeNotification])
        {
            DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: screens wake";
            if (queryMacOSSessionLockedOrInactive().value_or(false))
            {
                DEBUG_LOW_LEVEL << Q_FUNC_INFO << "Session: screens woke while locked/inactive; marking session locked";
                emit sessionChangeDetected(Locking);
            }
            emit sessionChangeDetected(DisplayOn);
        }
        return false;
    }
}
