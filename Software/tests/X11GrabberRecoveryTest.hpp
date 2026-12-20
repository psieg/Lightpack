/*
 * X11GrabberRecoveryTest.hpp
 *
 *	Project: Prismatik
 *
 *	Prismatik is a free, open-source software: you can redistribute it and/or
 *	modify it under the terms of the GNU General Public License as published
 *	by the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Prismatik and Lightpack files is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#ifndef X11GRABBERRECOVERYTEST_HPP
#define X11GRABBERRECOVERYTEST_HPP

#include <QObject>

class X11GrabberRecoveryTest : public QObject
{
	Q_OBJECT
public:
	X11GrabberRecoveryTest() = default;

private Q_SLOTS:
	void testShmImageSizeValidationAndOverflow();
	void testArgbImageLayoutValidation();
	void testScreenDimensionAndIndexValidation();
	void testShmIdAndShmAtSentinelValidation();
	void testXShmOperationResultChecks();
	void testRetryBackoffPolicy();
	void testGrabFailureBackoffAndEmptyReallocPolicy();
	void testScopedErrorHandlerGuard();
	void testScopedErrorHandlerInterveningAndConcurrent();
#ifdef X11_GRAB_SUPPORT
	void testRealX11GrabberWithoutDisplay();
#endif
};

#endif // X11GRABBERRECOVERYTEST_HPP
