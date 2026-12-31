/****************************************************************************
**
** Copyright (C) 2013 Digia Plc and/or its subsidiary(-ies).
** Contact: http://www.qt-project.org/legal
**
** This file is part of the Qt Solutions component.
**
** $QT_BEGIN_LICENSE:BSD$
** You may use this file under the terms of the BSD license as follows:
**
** "Redistribution and use in source and binary forms, with or without
** modification, are permitted provided that the following conditions are
** met:
**	* Redistributions of source code must retain the above copyright
**		notice, this list of conditions and the following disclaimer.
**	* Redistributions in binary form must reproduce the above copyright
**		notice, this list of conditions and the following disclaimer in
**		the documentation and/or other materials provided with the
**		distribution.
**	* Neither the name of Digia Plc and its Subsidiary(-ies) nor the names
**		of its contributors may be used to endorse or promote products derived
**		from this software without specific prior written permission.
**
**
** THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
** "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
** LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
** A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
** OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
** SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
** LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
** DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
** THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
** (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
** OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."
**
** $QT_END_LICENSE$
**
****************************************************************************/


#include "qtlocalpeer.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QTime>
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
#include <QRegularExpression>
#endif

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#endif
#if defined(Q_OS_UNIX)
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if !defined(Q_OS_MACOS)
#include <QStandardPaths>
#include <fcntl.h>
#include <sys/stat.h>
#endif
#endif

namespace QtLP_Private {
#include "qtlockedfile.cpp"
#if defined(Q_OS_WIN)
#include "qtlockedfile_win.cpp"
#else
#include "qtlockedfile_unix.cpp"
#endif
}

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
namespace {

bool ensurePrivateUserDir(const QString &path, bool tightenPerms)
{
	const QByteArray encoded = QFile::encodeName(path);
	const int fd = ::open(encoded.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return false;

	bool ok = false;
	struct stat st;
	if (::fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == ::getuid()) {
		if ((st.st_mode & 0077) == 0) {
			ok = true;
		} else if (tightenPerms && ::fchmod(fd, 0700) == 0
			&& ::fstat(fd, &st) == 0 && (st.st_mode & 0077) == 0) {
			ok = true;
		}
	}
	::close(fd);
	return ok;
}

QString resolvePeerRuntimeDir()
{
	const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
	if (!runtimeDir.isEmpty()) {
		QDir().mkpath(runtimeDir);
		if (ensurePrivateUserDir(runtimeDir, false))
			return QDir(runtimeDir).absolutePath();
	}

	const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (!cacheDir.isEmpty()) {
		const QString subDir = cacheDir + QLatin1String("/qtsingleapp");
		QDir().mkpath(subDir);
		if (ensurePrivateUserDir(subDir, true))
			return QDir(subDir).absolutePath();
	}

	const QString tempDir = QDir(QDir::tempPath()).absolutePath();
	qWarning("QtLocalPeer: No private runtime/cache directory available; falling back to tempPath '%s'",
		qPrintable(tempDir));
	return tempDir;
}

} // namespace
#endif

const char* QtLocalPeer::ack = "ack";

QtLocalPeer::QtLocalPeer(QObject* parent, const QString &appId)
	: QObject(parent), id(appId)
{
	QString prefix = id;
	if (id.isEmpty()) {
		id = QCoreApplication::applicationFilePath();
#if defined(Q_OS_WIN)
		id = id.toLower();
#endif
		prefix = id.section(QLatin1Char('/'), -1);
	}
	#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	prefix.remove(QRegularExpression("[^a-zA-Z]"));
	#else
	prefix.remove(QRegExp("[^a-zA-Z]"));
	#endif
	prefix.truncate(6);

	QByteArray idc = id.toUtf8();
	#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	quint16 idNum = qChecksum(QByteArrayView(idc));
	#else
	quint16 idNum = qChecksum(idc.constData(), idc.size());
	#endif
	socketName = QLatin1String("qtsingleapp-") + prefix
					+ QLatin1Char('-') + QString::number(idNum, 16);

#if defined(Q_OS_WIN)
	DWORD sessionId = 0;
	if (ProcessIdToSessionId(GetCurrentProcessId(), &sessionId)) {
		socketName += QLatin1Char('-') + QString::number(sessionId, 16);
	}
#else
	socketName += QLatin1Char('-') + QString::number(::getuid(), 16);
#endif

	server = new QLocalServer(this);
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
	QString peerDir = resolvePeerRuntimeDir();
	QString resolvedSocketBasename = socketName;
	QString candidateSocketPath = peerDir + QLatin1Char('/') + resolvedSocketBasename;
	if (candidateSocketPath.toUtf8().size() >= 104) {
		const QString shortBasename = QLatin1String("lp-")
			+ QString::number(idNum, 16)
			+ QLatin1Char('-')
			+ QString::number(::getuid(), 16);
		const QString shortCandidate = peerDir + QLatin1Char('/') + shortBasename;
		if (shortCandidate.toUtf8().size() < 104) {
			resolvedSocketBasename = shortBasename;
			candidateSocketPath = shortCandidate;
		} else {
			const QString tempDir = QDir(QDir::tempPath()).absolutePath();
			qWarning("QtLocalPeer: Socket path '%s' exceeds Unix domain limit; falling back lockfile and socket to '%s'",
				qPrintable(candidateSocketPath), qPrintable(tempDir));
			peerDir = tempDir;
			const QString tempFullCandidate = peerDir + QLatin1Char('/') + resolvedSocketBasename;
			if (tempFullCandidate.toUtf8().size() < 104) {
				candidateSocketPath = tempFullCandidate;
			} else {
				resolvedSocketBasename = shortBasename;
				candidateSocketPath = peerDir + QLatin1Char('/') + resolvedSocketBasename;
			}
		}
	}
	const QString lockName = peerDir + QLatin1Char('/') + resolvedSocketBasename + QLatin1String("-lockfile");
	lockFile.setFileName(lockName);
	if (lockFile.open(QIODevice::ReadWrite))
		lockFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	socketPath = candidateSocketPath;
#else
	QString lockName = QDir(QDir::tempPath()).absolutePath()
						+ QLatin1Char('/') + socketName
						+ QLatin1String("-lockfile");
	socketPath = socketName;
	lockFile.setFileName(lockName);
	lockFile.open(QIODevice::ReadWrite);
#endif
}


QtLocalPeer::~QtLocalPeer()
{
	if (server) {
		server->close();
		delete server;
		server = nullptr;
	}
	if (lockFile.isOpen())
		lockFile.unlock();
}



bool QtLocalPeer::isClient()
{
	if (lockFile.isLocked())
		return false;

	if (!lockFile.lock(QtLP_Private::QtLockedFile::WriteLock, false))
		return true;

	server->setSocketOptions(QLocalServer::UserAccessOption);
	bool res = server->listen(socketPath);
#if defined(Q_OS_UNIX) && (QT_VERSION >= QT_VERSION_CHECK(4,5,0))
	// ### Workaround
	if (!res && server->serverError() == QAbstractSocket::AddressInUseError) {
		const QString staleSocketPath = socketPath.startsWith(QLatin1Char('/'))
			? socketPath
			: (QDir::cleanPath(QDir::tempPath()) + QLatin1Char('/') + socketPath);
		QFile::remove(staleSocketPath);
		res = server->listen(socketPath);
	}
#endif
	if (!res)
		qWarning("QtSingleCoreApplication: listen on local socket failed, %s", qPrintable(server->errorString()));
	QObject::connect(server, &QLocalServer::newConnection, this, &QtLocalPeer::receiveConnection);
	return false;
}


bool QtLocalPeer::sendMessage(const QString &message, int timeout)
{
	if (!isClient())
		return false;

	const qint64 totalTimeoutMs = (timeout > 0) ? static_cast<qint64>(timeout) : 0;
	if (totalTimeoutMs <= 0)
		return false;

	QElapsedTimer sendTimer;
	sendTimer.start();
	auto remainingMs = [&sendTimer, totalTimeoutMs]() -> int {
		const qint64 rem = totalTimeoutMs - sendTimer.elapsed();
		return rem > 0 ? static_cast<int>(rem) : 0;
	};

	qint64 sentBytes = 0;
	bool sendErrored = false;
	QLocalSocket socket;
	bool connOk = false;
	for(int i = 0; i < 2; i++) {
		const int rem = remainingMs();
		if (rem <= 0)
			return false;
		// Try twice, in case the other instance is just starting up
		socket.connectToServer(socketPath);
		const int connectWait = (i == 0) ? qMax(1, rem / 2) : rem;
		connOk = socket.waitForConnected(connectWait);
		if (connOk || i)
			break;
		socket.abort();
		const int sleepRem = remainingMs();
		if (sleepRem <= 0)
			return false;
		const int ms = qMin(250, sleepRem);
#if defined(Q_OS_WIN)
		Sleep(DWORD(ms));
#else
		struct timespec ts = { ms / 1000, (ms % 1000) * 1000 * 1000 };
		nanosleep(&ts, NULL);
#endif
	}
	if (!connOk)
		return false;

	QByteArray uMsg(message.toUtf8());
	QByteArray frame;
	{
		QDataStream ds(&frame, QIODevice::WriteOnly);
		ds.writeBytes(uMsg.constData(), static_cast<uint>(uMsg.size()));
	}
	QObject::connect(&socket, &QIODevice::bytesWritten, &socket, [&sentBytes](qint64 bytes) {
		sentBytes += bytes;
	});
	QObject::connect(&socket, &QLocalSocket::errorOccurred, &socket, [&sendErrored](QLocalSocket::LocalSocketError) {
		sendErrored = true;
	});
	if (socket.write(frame) != frame.size())
		return false;
	while (!sendErrored && (socket.bytesToWrite() > 0 || sentBytes < frame.size())) {
		const int rem = remainingMs();
		if (rem <= 0 || !socket.waitForBytesWritten(rem))
			return false;
	}
	if (sendErrored || sentBytes != frame.size() || socket.bytesToWrite() != 0)
		return false;

	const int ackLen = static_cast<int>(qstrlen(ack));
	QByteArray ackBuf;
	ackBuf.reserve(ackLen);
	while (ackBuf.size() < ackLen) {
		if (socket.bytesAvailable() == 0) {
			const int rem = remainingMs();
			if (rem <= 0 || !socket.waitForReadyRead(rem))
				return false;
		}
		const QByteArray chunk = socket.read(ackLen - ackBuf.size());
		if (chunk.isEmpty())
			return false;
		ackBuf.append(chunk);
	}
	return ackBuf == QByteArray(ack, ackLen);
}


void QtLocalPeer::receiveConnection()
{
	QLocalSocket* socket = server->nextPendingConnection();
	if (!socket)
		return;
	handleConnection(socket);
}


void QtLocalPeer::handleConnection(QLocalSocket* socket)
{
	if (!socket)
		return;

	static constexpr qint64 kTotalTimeoutMs = 2000;
	QElapsedTimer totalTimer;
	totalTimer.start();

	while (socket->bytesAvailable() < (int)sizeof(quint32)) {
		const qint64 remMs = kTotalTimeoutMs - totalTimer.elapsed();
		if (remMs <= 0 || !socket->waitForReadyRead(static_cast<int>(remMs))) {
			delete socket;
			return;
		}
	}
	QDataStream ds(socket);
	quint32 remaining = 0;
	ds >> remaining;
	if (remaining > 4096) {
		qWarning("QtLocalPeer: Rejecting oversized IPC message (%u bytes)", remaining);
		delete socket;
		return;
	}
	QByteArray uMsg(static_cast<int>(remaining), '\0');
	char* uMsgBuf = uMsg.data();
	while (remaining > 0) {
		if (socket->bytesAvailable() == 0) {
			const qint64 remMs = kTotalTimeoutMs - totalTimer.elapsed();
			if (remMs <= 0 || !socket->waitForReadyRead(static_cast<int>(remMs))) {
				qWarning("QtLocalPeer: Message reception timed out (%u bytes remaining)", remaining);
				delete socket;
				return;
			}
		}
		const int got = ds.readRawData(uMsgBuf, static_cast<int>(remaining));
		if (got <= 0) {
			qWarning("QtLocalPeer: Message reception failed %s", socket->errorString().toLatin1().constData());
			delete socket;
			return;
		}
		remaining -= static_cast<quint32>(got);
		uMsgBuf += got;
	}
	QString message(QString::fromUtf8(uMsg));
	const qint64 ackLen = static_cast<qint64>(qstrlen(ack));
	qint64 ackBytesWritten = 0;
	bool ackErrored = false;
	QObject::connect(socket, &QIODevice::bytesWritten, socket, [&ackBytesWritten](qint64 bytes) {
		ackBytesWritten += bytes;
	});
	QObject::connect(socket, &QLocalSocket::errorOccurred, socket, [&ackErrored](QLocalSocket::LocalSocketError) {
		ackErrored = true;
	});
	bool ackSent = (socket->state() == QLocalSocket::ConnectedState)
		&& (socket->write(ack, ackLen) == ackLen);
	if (ackSent) {
		QElapsedTimer ackTimer;
		ackTimer.start();
		while (!ackErrored && (socket->bytesToWrite() > 0 || ackBytesWritten < ackLen)) {
			const qint64 remMs = 500 - ackTimer.elapsed();
			if (remMs <= 0 || !socket->waitForBytesWritten(static_cast<int>(remMs))) {
				ackSent = false;
				break;
			}
		}
		if (ackErrored || ackBytesWritten != ackLen || socket->bytesToWrite() != 0)
			ackSent = false;
	}
	if (!ackSent) {
		qWarning("QtLocalPeer: Peer disconnected before ACK; dropping message");
		delete socket;
		return;
	}
	socket->waitForDisconnected(500); // make sure client reads ack
	delete socket;
	emit messageReceived(message); //### (might take a long time to return)
}
