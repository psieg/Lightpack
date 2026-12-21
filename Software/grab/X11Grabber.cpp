/*
 * X11Grabber.cpp
 *
 *  Created on: 25.06.11
 *     Project: Lightpack
 *
 *  Copyright (c) 2011 Andrey Isupov, Timur Sattarov, Mike Shatohin
 *
 *  Lightpack a USB content-driving ambient lighting system
 *
 *  Lightpack is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  Lightpack is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "X11Grabber.hpp"

#ifdef X11_GRAB_SUPPORT

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <X11/Xutil.h>
// x shared-mem extension
#include <X11/extensions/XShm.h>

namespace
{
struct XlibErrorHandlerTraits
{
    using DisplayType = Display;
    using EventType = XErrorEvent;
    using HandlerType = XErrorHandler;
    static HandlerType setHandler(HandlerType handler)
    {
        return XSetErrorHandler(handler);
    }
};

using ScopedXErrorHandler = X11Recovery::ScopedErrorHandlerGuard<XlibErrorHandlerTraits>;
} // namespace

struct X11GrabberData
{
    X11GrabberData()
        : image(nullptr)
        , shmAttached(false)
        , shmIdValid(false)
        , shmAddrAttached(false)
    {
        std::memset(&shminfo, 0, sizeof(shminfo));
        shminfo.shmid = -1;
        shminfo.shmaddr = reinterpret_cast<char *>(static_cast<std::uintptr_t>(-1));
        shminfo.readOnly = False;
    }

    XImage *image;
    XShmSegmentInfo shminfo;
    bool shmAttached;
    bool shmIdValid;
    bool shmAddrAttached;
};

X11Grabber::X11Grabber(QObject *parent, GrabberContext *context)
    : GrabberBase(parent, context)
    , _display(nullptr)
    , _displayBackoff(X11Recovery::kDisplayOpenInitialBackoffMs, X11Recovery::kDisplayOpenMaxBackoffMs)
    , _reallocBackoff(X11Recovery::kReallocateInitialBackoffMs, X11Recovery::kReallocateMaxBackoffMs)
    , _consecutiveGrabFailures(0)
    , _loggedDisplayOpenError(false)
    , _loggedShmUnsupported(false)
    , _loggedScreenQueryError(false)
{
    _clock.start();
}

X11Grabber::~X11Grabber()
{
    closeDisplay();
}

void X11Grabber::startGrabbing()
{
    _displayBackoff.reset();
    _reallocBackoff.reset();
    _consecutiveGrabFailures = 0;
    _loggedDisplayOpenError = false;
    _loggedShmUnsupported = false;
    _loggedScreenQueryError = false;
    GrabberBase::startGrabbing();
}

void X11Grabber::stopGrabbing()
{
    GrabberBase::stopGrabbing();
    closeDisplay();
}

void X11Grabber::onDisplayChange()
{
    _displayBackoff.reset();
    _reallocBackoff.reset();
    _consecutiveGrabFailures = 0;
    _loggedDisplayOpenError = false;
    _loggedShmUnsupported = false;
    _loggedScreenQueryError = false;
}

std::uint64_t X11Grabber::currentTimeMs() const
{
    const qint64 elapsed = _clock.elapsed();
    return elapsed > 0 ? static_cast<std::uint64_t>(elapsed) : 0;
}

bool X11Grabber::ensureDisplay()
{
    if (_display != nullptr)
        return true;

    const std::uint64_t nowMs = currentTimeMs();
    if (!_displayBackoff.canAttempt(nowMs))
        return false;

    Display *display = XOpenDisplay(nullptr);
    if (!display) {
        if (!_loggedDisplayOpenError) {
            qCritical() << Q_FUNC_INFO << "XOpenDisplay failed; will retry with backoff";
            _loggedDisplayOpenError = true;
        }
        _displayBackoff.recordFailure(nowMs);
        return false;
    }

    Bool shmSupported = False;
    bool shmQueryError = false;
    {
        ScopedXErrorHandler errorGuard(display);
        shmSupported = XShmQueryExtension(display);
        shmQueryError = errorGuard.hadError();
    }
    if (shmSupported == False || shmQueryError) {
        if (!_loggedShmUnsupported) {
            qCritical() << Q_FUNC_INFO << "X server does not support MIT-SHM extension";
            _loggedShmUnsupported = true;
        }
        {
            ScopedXErrorHandler errorGuard(display);
            XCloseDisplay(display);
        }
        _displayBackoff.recordFailure(nowMs);
        return false;
    }

    _display = display;
    _displayBackoff.reset();
    _loggedDisplayOpenError = false;
    _loggedShmUnsupported = false;
    return true;
}

void X11Grabber::closeDisplay()
{
    freeScreens();
    if (_display != nullptr) {
        Display *displayToClose = _display;
        _display = nullptr;
        ScopedXErrorHandler errorGuard(displayToClose);
        XCloseDisplay(displayToClose);
    }
}

QList<ScreenInfo> * X11Grabber::screensWithWidgets(QList<ScreenInfo> *result, const QList<GrabWidget *> &grabWidgets)
{
    result->clear();

    if (!ensureDisplay())
        return result;

    const int screenCount = ScreenCount(_display);
    bool hadScreenQueryError = false;
    for (int i = 0; i < screenCount; ++i) {
        XWindowAttributes xwa;
        std::memset(&xwa, 0, sizeof(xwa));
        Status attrStatus = 0;
        bool hadXError = false;
        unsigned char errorCode = 0;
        {
            ScopedXErrorHandler errorGuard(_display);
            attrStatus = XGetWindowAttributes(_display, RootWindow(_display, i), &xwa);
            hadXError = errorGuard.hadError();
            errorCode = errorGuard.errorCode();
        }
        if (attrStatus == 0 || hadXError) {
            hadScreenQueryError = true;
            if (!_loggedScreenQueryError) {
                qWarning() << Q_FUNC_INFO << "XGetWindowAttributes failed for screen" << i
                           << "(status:" << attrStatus << "xError:" << static_cast<int>(errorCode) << ")";
                _loggedScreenQueryError = true;
            }
            continue;
        }
        if (!X11Recovery::isValidScreenDimensions(xwa.width, xwa.height)) {
            hadScreenQueryError = true;
            if (!_loggedScreenQueryError) {
                qWarning() << Q_FUNC_INFO << "Invalid root window dimensions for screen" << i
                           << xwa.width << "x" << xwa.height;
                _loggedScreenQueryError = true;
            }
            continue;
        }

        ScreenInfo screen;
        std::intptr_t handle = i;
        screen.handle = reinterpret_cast<void *>(handle);
        screen.rect = QRect(xwa.x, xwa.y, xwa.width, xwa.height);
        for (int k = 0; k < grabWidgets.size(); ++k) {
            if (grabWidgets[k] && screen.rect.intersects(grabWidgets[k]->deviceFrameGeometry())) {
                result->append(screen);
                break;
            }
        }
    }

    if (!hadScreenQueryError) {
        _loggedScreenQueryError = false;
    }

    return result;
}

bool X11Grabber::isReallocationNeeded(const QList<ScreenInfo> &grabScreens) const
{
    if (grabScreens.isEmpty())
        return false;

    if (_screensWithWidgets.isEmpty()) {
        return X11Recovery::shouldAttemptReallocateWhenEmpty(_display != nullptr, _reallocBackoff, currentTimeMs());
    }

    if (!_display)
        return false;

    if (GrabberBase::isReallocationNeeded(grabScreens))
        return true;

    for (int i = 0; i < grabScreens.size(); ++i) {
        if (grabScreens[i].handle != _screensWithWidgets[i].screenInfo.handle)
            return true;
    }

    return false;
}

void X11Grabber::destroyScreenData(X11GrabberData *d)
{
    if (!d)
        return;

    if (d->shmAttached && _display != nullptr) {
        ScopedXErrorHandler errorGuard(_display);
        XShmDetach(_display, &d->shminfo);
        XSync(_display, False);
        d->shmAttached = false;
    }

    if (d->image != nullptr) {
        d->image->data = nullptr;
        XDestroyImage(d->image);
        d->image = nullptr;
    }

    if (d->shmAddrAttached) {
        if (X11Recovery::isValidShmAddr(d->shminfo.shmaddr)) {
            shmdt(d->shminfo.shmaddr);
        }
        d->shminfo.shmaddr = reinterpret_cast<char *>(static_cast<std::uintptr_t>(-1));
        d->shmAddrAttached = false;
    }

    if (d->shmIdValid) {
        if (X11Recovery::isValidShmId(d->shminfo.shmid)) {
            shmctl(d->shminfo.shmid, IPC_RMID, nullptr);
        }
        d->shminfo.shmid = -1;
        d->shmIdValid = false;
    }

    delete d;
}

void X11Grabber::freeScreens()
{
    if (_screensWithWidgets.isEmpty())
        return;

    if (_display != nullptr) {
        bool anyDetached = false;
        ScopedXErrorHandler errorGuard(_display);
        for (int i = 0; i < _screensWithWidgets.size(); ++i) {
            X11GrabberData *d = reinterpret_cast<X11GrabberData *>(_screensWithWidgets[i].associatedData);
            if (d && d->shmAttached) {
                XShmDetach(_display, &d->shminfo);
                d->shmAttached = false;
                anyDetached = true;
            }
        }
        if (anyDetached) {
            XSync(_display, False);
        }
    }

    for (int i = 0; i < _screensWithWidgets.size(); ++i) {
        X11GrabberData *d = reinterpret_cast<X11GrabberData *>(_screensWithWidgets[i].associatedData);
        _screensWithWidgets[i].associatedData = nullptr;
        _screensWithWidgets[i].imgData = nullptr;
        _screensWithWidgets[i].imgDataSize = 0;
        destroyScreenData(d);
    }

    _screensWithWidgets.clear();
}

bool X11Grabber::reallocate(const QList<ScreenInfo> &screens)
{
    freeScreens();

    if (screens.isEmpty())
        return false;

    if (!ensureDisplay())
        return false;

    auto failReallocate = [this](X11GrabberData *current) {
        if (current) {
            destroyScreenData(current);
        }
        freeScreens();
        _reallocBackoff.recordFailure(currentTimeMs());
        return false;
    };

    const int screenCount = ScreenCount(_display);

    for (int i = 0; i < screens.size(); ++i) {
        const int width = screens[i].rect.width();
        const int height = screens[i].rect.height();

        if (!X11Recovery::isValidScreenDimensions(width, height)) {
            qCritical() << Q_FUNC_INFO << "Invalid screen dimensions:" << width << "x" << height;
            return failReallocate(nullptr);
        }

        const std::intptr_t rawScreenId = reinterpret_cast<std::intptr_t>(screens[i].handle);
        if (!X11Recovery::isValidScreenIndex(rawScreenId, screenCount)) {
            qCritical() << Q_FUNC_INFO << "Invalid X11 screen index:" << rawScreenId << "screenCount:" << screenCount;
            return failReallocate(nullptr);
        }

        const int screenId = static_cast<int>(rawScreenId);
        DEBUG_HIGH_LEVEL << "dimensions " << width << "x" << height << screens[i].handle;

        Screen *xscreen = ScreenOfDisplay(_display, screenId);
        if (!xscreen) {
            qCritical() << Q_FUNC_INFO << "ScreenOfDisplay returned null for screen" << screenId;
            return failReallocate(nullptr);
        }

        Visual *visual = DefaultVisualOfScreen(xscreen);
        const int depth = DefaultDepthOfScreen(xscreen);
        if (!visual || depth <= 0) {
            qCritical() << Q_FUNC_INFO << "Invalid visual or depth for screen" << screenId << "depth:" << depth;
            return failReallocate(nullptr);
        }

        std::unique_ptr<X11GrabberData> d(new X11GrabberData());

        d->image = XShmCreateImage(_display, visual,
                                   static_cast<unsigned int>(depth),
                                   ZPixmap, nullptr, &d->shminfo,
                                   static_cast<unsigned int>(width),
                                   static_cast<unsigned int>(height));
        if (!d->image) {
            qCritical() << Q_FUNC_INFO << "XShmCreateImage returned null";
            return failReallocate(d.release());
        }
        if (!X11Recovery::isValidArgbImageLayout(
                d->image->width,
                d->image->height,
                d->image->bits_per_pixel,
                d->image->bytes_per_line)) {
            qCritical() << Q_FUNC_INFO << "Unsupported XShm image layout for BufferFormatArgb:"
                        << d->image->width << "x" << d->image->height
                        << "bpp=" << d->image->bits_per_pixel
                        << "bytes_per_line=" << d->image->bytes_per_line;
            return failReallocate(d.release());
        }

        std::size_t imageSize = 0;
        if (!X11Recovery::computeShmImageSize(d->image->bytes_per_line, d->image->height, imageSize)) {
            qCritical() << Q_FUNC_INFO << "XShm image size overflow:"
                        << d->image->bytes_per_line << "x" << d->image->height;
            return failReallocate(d.release());
        }

        d->shminfo.shmid = shmget(IPC_PRIVATE, imageSize, IPC_CREAT | 0600);
        if (!X11Recovery::isValidShmId(d->shminfo.shmid)) {
            const int err = errno;
            qCritical() << Q_FUNC_INFO << "error occurred while trying to get shared memory ("
                        << imageSize << "bytes):" << std::strerror(err);
            return failReallocate(d.release());
        }
        d->shmIdValid = true;

        void *mem = shmat(d->shminfo.shmid, nullptr, 0);
        if (!X11Recovery::isValidShmAddr(mem)) {
            const int err = errno;
            qCritical() << Q_FUNC_INFO << "shmat failed:" << std::strerror(err);
            return failReallocate(d.release());
        }
        d->shminfo.shmaddr = static_cast<char *>(mem);
        d->shmAddrAttached = true;
        d->image->data = d->shminfo.shmaddr;
        d->shminfo.readOnly = False;

        Bool attachStatus = False;
        bool attachXError = false;
        unsigned char attachErrorCode = 0;
        {
            ScopedXErrorHandler errorGuard(_display);
            attachStatus = XShmAttach(_display, &d->shminfo);
            if (attachStatus != False) {
                XSync(_display, False);
            }
            attachXError = errorGuard.hadError();
            attachErrorCode = errorGuard.errorCode();
        }

        // Mark segment for automatic kernel removal once both X server and Prismatik detach.
        // Called after XSync so the X server has already completed (or rejected) its attach.
        if (d->shmIdValid) {
            if (shmctl(d->shminfo.shmid, IPC_RMID, nullptr) == -1) {
                const int err = errno;
                qWarning() << Q_FUNC_INFO << "shmctl(IPC_RMID) failed:" << std::strerror(err);
            }
            d->shmIdValid = false;
        }

        if (!X11Recovery::isXShmAttachSucceeded(attachStatus, attachXError)) {
            qCritical() << Q_FUNC_INFO << "XShmAttach failed (status:" << attachStatus
                        << "xError:" << static_cast<int>(attachErrorCode) << ")";
            return failReallocate(d.release());
        }
        d->shmAttached = true;

        GrabbedScreen grabScreen;
        grabScreen.imgData = reinterpret_cast<const unsigned char *>(d->shminfo.shmaddr);
        grabScreen.imgDataSize = imageSize;
        grabScreen.bytesPerRow = static_cast<std::size_t>(d->image->bytes_per_line);
        grabScreen.imgFormat = BufferFormatArgb;
        grabScreen.screenInfo = screens[i];
        grabScreen.associatedData = d.release();
        _screensWithWidgets.append(grabScreen);
    }

    return true;
}

GrabResult X11Grabber::grabScreens()
{
    if (!_display) {
        freeScreens();
        return GrabResultError;
    }

    if (_screensWithWidgets.isEmpty()) {
        return GrabResultFrameNotReady;
    }

    const int screenCount = ScreenCount(_display);
    bool failed = false;
    unsigned char xErrorCode = 0;
    int failedScreenIndex = -1;

    {
        ScopedXErrorHandler errorGuard(_display);
        for (int i = 0; i < _screensWithWidgets.size(); ++i) {
            const std::intptr_t rawScreenId = reinterpret_cast<std::intptr_t>(_screensWithWidgets[i].screenInfo.handle);
            X11GrabberData *d = reinterpret_cast<X11GrabberData *>(_screensWithWidgets[i].associatedData);
            if (!X11Recovery::isValidScreenIndex(rawScreenId, screenCount) || !d || !d->image || !d->shmAttached) {
                failed = true;
                failedScreenIndex = i;
                break;
            }

            const Bool ok = XShmGetImage(
                _display,
                RootWindow(_display, static_cast<int>(rawScreenId)),
                d->image,
                0,
                0,
                AllPlanes);

            if (!X11Recovery::isXShmGetImageSucceeded(ok, errorGuard.hadError())) {
                failed = true;
                failedScreenIndex = i;
                xErrorCode = errorGuard.errorCode();
                break;
            }
        }
    }

    if (failed) {
        qWarning() << Q_FUNC_INFO << "XShmGetImage failed for screen entry" << failedScreenIndex
                   << "(xError:" << static_cast<int>(xErrorCode) << "); freeing buffers for reallocation";
        freeScreens();
        if (_consecutiveGrabFailures < (std::numeric_limits<std::uint32_t>::max)())
            ++_consecutiveGrabFailures;
        if (X11Recovery::shouldApplyGrabFailureBackoff(_consecutiveGrabFailures)) {
            _reallocBackoff.recordFailure(currentTimeMs());
        }
        return GrabResultError;
    }

    _consecutiveGrabFailures = 0;
    _reallocBackoff.reset();
    return GrabResultOk;
}

#endif // X11_GRAB_SUPPORT
