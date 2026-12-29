/*
 * WizardUiTest.cpp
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

#include "WizardUiTest.hpp"

#include <QtTest>
#include <QApplication>
#include <QComboBox>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QWeakPointer>
#include <QWizard>
#include <QWizardPage>

#include "../src/GrabConfigWidget.hpp"
#include "../src/GrabWidget.hpp"
#include "../src/LedDeviceVirtual.hpp"
#include "../src/Settings.hpp"
#include "../src/wizard/GlobalColorCoefPage.hpp"
#include "../src/wizard/MonitorIdForm.hpp"
#include "../src/wizard/SelectProfilePage.hpp"
#include "../src/wizard/Wizard.hpp"
#include "../src/wizard/WizardThemeHelper.hpp"
#include "../src/wizard/ZonePlacementPage.hpp"

namespace {

QPalette makeDarkPalette()
{
	QPalette pal;
	pal.setColor(QPalette::Window, QColor(0x20, 0x20, 0x20));
	pal.setColor(QPalette::WindowText, QColor(0xf0, 0xf0, 0xf0));
	pal.setColor(QPalette::Base, QColor(0x18, 0x18, 0x18));
	pal.setColor(QPalette::Text, QColor(0xf0, 0xf0, 0xf0));
	pal.setColor(QPalette::Button, QColor(0x2d, 0x2d, 0x2d));
	pal.setColor(QPalette::ButtonText, QColor(0xf0, 0xf0, 0xf0));
	pal.setColor(QPalette::Mid, QColor(0x66, 0x66, 0x66));
	return pal;
}

QPalette makeLightPalette()
{
	QPalette pal;
	pal.setColor(QPalette::Window, QColor(0xf4, 0xf4, 0xf4));
	pal.setColor(QPalette::WindowText, QColor(0x10, 0x10, 0x10));
	pal.setColor(QPalette::Base, Qt::white);
	pal.setColor(QPalette::Text, QColor(0x10, 0x10, 0x10));
	pal.setColor(QPalette::Button, QColor(0xe6, 0xe6, 0xe6));
	pal.setColor(QPalette::ButtonText, QColor(0x10, 0x10, 0x10));
	pal.setColor(QPalette::Mid, QColor(0x99, 0x99, 0x99));
	return pal;
}

int countTopLevelWidgetsOfType(const char *className)
{
	int count = 0;
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w && w->inherits(className))
			++count;
	}
	return count;
}

class CountingVirtualDevice : public LedDeviceVirtual
{
public:
	explicit CountingVirtualDevice(QObject *parent = nullptr) : LedDeviceVirtual(parent) {}

	void updateWBAdjustments(const QList<WBAdjustment> &coefs, bool force = false) override
	{
		++wbUpdateCount;
		LedDeviceVirtual::updateWBAdjustments(coefs, force);
	}

	int wbUpdateCount{ 0 };
};

class LifetimeProbePage : public QWizardPage, private SettingsAwareTrait
{
public:
	LifetimeProbePage(
		const QSharedPointer<TransientSettings> &ts,
		QWeakPointer<TransientSettings> weakTs,
		bool *aliveInDtor,
		QWidget *parent = nullptr)
		: QWizardPage(parent)
		, SettingsAwareTrait(false, ts)
		, _weakTs(weakTs)
		, _aliveInDtor(aliveInDtor)
	{
	}

	~LifetimeProbePage() override
	{
		if (_aliveInDtor)
			*_aliveInDtor = (!_weakTs.isNull() && _transSettings != nullptr);
	}

private:
	QWeakPointer<TransientSettings> _weakTs;
	bool *_aliveInDtor{ nullptr };
};

} // namespace

void WizardUiTest::testGrabConfigWidgetUsesPaletteInDarkAndLightMode()
{
	GrabConfigWidget widget;
	const QPalette darkPal = makeDarkPalette();
	widget.setPalette(darkPal);

	// Off-screen geometry must not crash when QGuiApplication::screenAt() returns nullptr
	widget.showConfigFor(QRect(-10000, -10000, 80, 80), 20, true, true);
	widget.hide();

	// Position on primary screen (if present) so LeftSide arrow is selected
	const QScreen *primary = QGuiApplication::primaryScreen();
	const QRect anchor = primary
		? QRect(primary->geometry().left() + 20, primary->geometry().top() + 50, 80, 80)
		: QRect(20, 50, 80, 80);
	widget.showConfigFor(anchor, 20, true, true);

	auto renderBubble = [&widget]() {
		QImage img(widget.size(), QImage::Format_ARGB32);
		img.fill(Qt::transparent);
		widget.render(&img, QPoint(), QRegion(), QWidget::DrawWindowBackground);
		return img;
	};

	const QImage darkImg = renderBubble();
	// Margin is 10px on top/bottom/right, so (width()/2, 4) lies inside mainRect padding away from children
	const QPoint interiorSample(widget.width() / 2, 4);
	QCOMPARE(darkImg.pixelColor(interiorSample), darkPal.color(QPalette::Window));
	QVERIFY(darkImg.pixelColor(interiorSample) != QColor(Qt::white));
	QCOMPARE(darkImg.pixelColor(QPoint(widget.width() / 2, 0)), darkPal.color(QPalette::Mid));

	const QPalette lightPal = makeLightPalette();
	widget.setPalette(lightPal);
	const QImage lightImg = renderBubble();
	QCOMPARE(lightImg.pixelColor(interiorSample), lightPal.color(QPalette::Window));
	QCOMPARE(lightImg.pixelColor(QPoint(widget.width() / 2, 0)), lightPal.color(QPalette::Mid));

	widget.hide();
}

void WizardUiTest::testMonitorIdFormWhiteBackdropInDarkMode()
{
	const QPalette savedAppPalette = QApplication::palette();
	auto restorePalette = qScopeGuard([&savedAppPalette]() {
		QApplication::setPalette(savedAppPalette);
	});
	QApplication::setPalette(makeDarkPalette());

	MonitorIdForm form(QStringLiteral("Display 1"), QRect(0, 0, 320, 240));
	QVERIFY(form.autoFillBackground());
	QCOMPARE(form.palette().color(QPalette::Window), QColor(Qt::white));

	QImage img(form.size(), QImage::Format_ARGB32);
	img.fill(Qt::transparent);
	form.render(&img);
	QCOMPARE(img.pixelColor(QPoint(2, 2)), QColor(Qt::white));

	form.setActive(true);
	QCOMPARE(form.palette().color(QPalette::Window), QColor(Qt::white));
	form.setActive(false);
	QCOMPARE(form.palette().color(QPalette::Window), QColor(Qt::white));

	// Custom background color and degenerate zero-width geometry must remain safe
	MonitorIdForm customForm(QStringLiteral("Display 2"), QRect(0, 0, 0, 0), Qt::black, QColor(0xee, 0xdd, 0xcc));
	QVERIFY(customForm.autoFillBackground());
	QCOMPARE(customForm.palette().color(QPalette::Window), QColor(0xee, 0xdd, 0xcc));
}

void WizardUiTest::testWizardThemeHelperDarkAndLightAdaptation()
{
	const QPalette darkPal = makeDarkPalette();
	const QPalette lightPal = makeLightPalette();

	QVERIFY(WizardThemeHelper::isDarkPalette(darkPal));
	QVERIFY(!WizardThemeHelper::isDarkPalette(lightPal));

	const QString baseHtml = QStringLiteral(
		"<p>Click <img src=\":/buttons/settings_24px.png\" width=\"16\"/> for settings.</p>");
	const QString darkHtml = WizardThemeHelper::adaptSettingsIconInHtml(baseHtml, darkPal);
	QVERIFY(darkHtml.contains(QStringLiteral(":/buttons/settings_light_24px.png")));
	QVERIFY(!darkHtml.contains(QStringLiteral(":/buttons/settings_24px.png")));

	const QString roundTripLightHtml = WizardThemeHelper::adaptSettingsIconInHtml(darkHtml, lightPal);
	QCOMPARE(roundTripLightHtml, baseHtml);

	const QString darkVariantHtml = QStringLiteral(
		"<img src=\":/buttons/settings_dark_24px.png\" width=\"16\"/>");
	QVERIFY(WizardThemeHelper::adaptSettingsIconInHtml(darkVariantHtml, darkPal)
		.contains(QStringLiteral(":/buttons/settings_light_24px.png")));

	// Verify monochrome pixmap tinting preserves transparency and HiDPI devicePixelRatio
	QImage srcImg(8, 8, QImage::Format_ARGB32_Premultiplied);
	srcImg.fill(Qt::transparent);
	srcImg.setPixelColor(4, 4, QColor(0x5d, 0x50, 0x4f, 0xff));
	srcImg.setDevicePixelRatio(2.0);

	const QPixmap tinted = WizardThemeHelper::tintMonochromePixmap(
		QPixmap::fromImage(srcImg), QColor(0xee, 0xee, 0xee));
	QCOMPARE(tinted.devicePixelRatio(), 2.0);
	const QImage tintedImg = tinted.toImage();
	QCOMPARE(tintedImg.pixelColor(0, 0).alpha(), 0);
	QCOMPARE(tintedImg.pixelColor(4, 4), QColor(0xee, 0xee, 0xee));
}

void WizardUiTest::testGlobalColorCoefPageBackNextAndDestruction()
{
	const QList<QScreen*> screens = QGuiApplication::screens();
	if (screens.isEmpty())
		QSKIP("No screens available in test environment");

	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());
	SettingsScope::Settings::Initialize(tempDir.path(), false);

	auto ts = QSharedPointer<TransientSettings>::create();
	auto *dev = new CountingVirtualDevice();
	ts->ledDevice.reset(dev);
	ts->ledCount = 2;
	const QRect primaryGeom = screens.first()->geometry();
	ts->zonePositions.insert(0, primaryGeom.topLeft() + QPoint(20, 20));
	ts->zoneSizes.insert(0, QSize(60, 60));
	ts->zoneEnabled.insert(0, true);
	ts->zonePositions.insert(1, primaryGeom.topLeft() + QPoint(100, 20));
	ts->zoneSizes.insert(1, QSize(60, 60));
	ts->zoneEnabled.insert(1, true);

	{
		QWizard wizard;
		wizard.setPage(0, new QWizardPage(&wizard));
		auto *coefPage = new GlobalColorCoefPage(false, ts, &wizard);
		wizard.setPage(1, coefPage);
		wizard.show();

		// Verify dark-mode icon swap in page label HTML
		auto *infoLabel = coefPage->findChild<QLabel *>(QStringLiteral("label"));
		QVERIFY(infoLabel != nullptr);
		coefPage->setPalette(makeDarkPalette());
		QVERIFY(infoLabel->text().contains(QStringLiteral(":/buttons/settings_light_24px.png")));
		coefPage->setPalette(makeLightPalette());
		QVERIFY(infoLabel->text().contains(QStringLiteral(":/buttons/settings_24px.png")));

		auto *cbMonitor = coefPage->findChild<QComboBox *>(QStringLiteral("cbMonitorSelect"));
		auto *sbRed = coefPage->findChild<QSpinBox *>(QStringLiteral("sbRed"));
		auto *hsCt = coefPage->findChild<QSlider *>(QStringLiteral("hsColorTemperature"));
		QVERIFY(cbMonitor != nullptr);
		QVERIFY(sbRed != nullptr);
		QVERIFY(hsCt != nullptr);

		// First entry: Next from page 0 -> page 1
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 2);

		// Exercise coef and color temperature sliders
		sbRed->setValue(50);
		hsCt->setValue(4500);

		// Confirm _keepAlive timer runs while active on page
		dev->wbUpdateCount = 0;
		QTRY_VERIFY_WITH_TIMEOUT(dev->wbUpdateCount > 0, 1000);

		// Navigate Back -> cleanupPage() must stop timer, clear combo, delete monitors/grabAreas
		wizard.back();
		QCOMPARE(wizard.currentId(), 0);
		QCOMPARE(cbMonitor->count(), 0);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

		dev->wbUpdateCount = 0;
		QTest::qWait(300);
		QCOMPARE(dev->wbUpdateCount, 0);

		// Navigate Next again -> must not duplicate combo entries or crash on invalid indices
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(sbRed->value(), 100);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 2);

		// Out-of-range index must not default-insert an invalid MonitorSettings or crash
		QVERIFY(QMetaObject::invokeMethod(coefPage, "onMonitor_currentIndexChanged", Qt::DirectConnection, Q_ARG(int, -1)));
		QVERIFY(QMetaObject::invokeMethod(coefPage, "onMonitor_currentIndexChanged", Qt::DirectConnection, Q_ARG(int, 99)));
		sbRed->setValue(80);

		// Destroy QWizard while still on GlobalColorCoefPage (Cancel/close path)
	}

	QCoreApplication::processEvents();
	QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
	QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

	dev->wbUpdateCount = 0;
	QTest::qWait(300);
	QCOMPARE(dev->wbUpdateCount, 0);
}

void WizardUiTest::testZonePlacementPageBackNextNoZonePoolUaf()
{
	const QList<QScreen*> screens = QGuiApplication::screens();
	if (screens.isEmpty())
		QSKIP("No screens available in test environment");

	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());
	SettingsScope::Settings::Initialize(tempDir.path(), false);

	auto ts = QSharedPointer<TransientSettings>::create();
	ts->ledDevice.reset(new LedDeviceVirtual());

	{
		QWizard wizard;
		wizard.setPage(0, new QWizardPage(&wizard));
		auto *zonePage = new ZonePlacementPage(false, ts, &wizard);
		wizard.setPage(1, zonePage);
		wizard.show();

		auto *labelHint = zonePage->findChild<QLabel *>(QStringLiteral("label_8"));
		QVERIFY(labelHint != nullptr);
		zonePage->setPalette(makeDarkPalette());
		QVERIFY(labelHint->text().contains(QStringLiteral(":/buttons/settings_light_24px.png")));
		zonePage->setPalette(makeLightPalette());
		QVERIFY(labelHint->text().contains(QStringLiteral(":/buttons/settings_24px.png")));

		auto *cbMonitor = zonePage->findChild<QComboBox *>(QStringLiteral("cbMonitorSelect"));
		auto *pbAndromeda = zonePage->findChild<QPushButton *>(QStringLiteral("pbAndromeda"));
		auto *pbCassiopeia = zonePage->findChild<QPushButton *>(QStringLiteral("pbCassiopeia"));
		auto *sbNumLeds = zonePage->findChild<QSpinBox *>(QStringLiteral("sbNumberOfLeds"));
		QVERIFY(cbMonitor != nullptr);
		QVERIFY(pbAndromeda != nullptr);
		QVERIFY(pbCassiopeia != nullptr);
		QVERIFY(sbNumLeds != nullptr);

		// First entry: Next -> populates zones and puts zones into _zonePool on redistribution
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		pbCassiopeia->click();
		// Arm _ledNumberUpdate timer right before navigating Back
		sbNumLeds->setValue(std::max(1, sbNumLeds->value() - 1));

		// Back must clear _zonePool (no UAF!), stop _ledNumberUpdate, and clear combo/monitors
		wizard.back();
		QCOMPARE(wizard.currentId(), 0);
		QCOMPARE(cbMonitor->count(), 0);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

		// Wait past the 500ms _ledNumberUpdate delay to confirm timer was stopped
		QTest::qWait(600);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

		// Re-enter ZonePlacementPage and redistribute — would UAF under ASan if _zonePool wasn't cleared
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		pbAndromeda->click();
		pbCassiopeia->click();
		QVERIFY(countTopLevelWidgetsOfType("GrabWidget") > 0);
	}

	QCoreApplication::processEvents();
	QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
	QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);
}

void WizardUiTest::testSelectProfilePageBackNextNoDuplicateProfiles()
{
	QTemporaryDir tempDir;
	QVERIFY(tempDir.isValid());
	SettingsScope::Settings::Initialize(tempDir.path(), false);

	auto ts = QSharedPointer<TransientSettings>::create();
	QWizard wizard;
	wizard.setPage(0, new QWizardPage(&wizard));
	auto *profilePage = new SelectProfilePage(false, ts, &wizard);
	wizard.setPage(1, profilePage);
	wizard.show();

	auto *cbProfile = profilePage->findChild<QComboBox *>(QStringLiteral("cbProfile"));
	auto *pbAddProfile = profilePage->findChild<QPushButton *>(QStringLiteral("pbAddProfile"));
	QVERIFY(cbProfile != nullptr);
	QVERIFY(pbAddProfile != nullptr);

	const int initialProfileCount = SettingsScope::Settings::findAllProfiles().size();
	wizard.next();
	QCOMPARE(cbProfile->count(), initialProfileCount);

	wizard.back();
	QCOMPARE(cbProfile->count(), 0);

	wizard.next();
	QCOMPARE(cbProfile->count(), initialProfileCount);

	// Clicking Add Profile once after Back -> Next must add exactly one profile (no duplicate signal)
	pbAddProfile->click();
	QCOMPARE(cbProfile->count(), initialProfileCount + 1);
}

void WizardUiTest::testWizardTransientSettingsOutlivesChildPages()
{
	bool aliveInChildDtor = false;
	QWeakPointer<TransientSettings> weakTs;

	{
		Wizard wizard(false);
#ifdef Q_OS_WIN
		QCOMPARE(wizard.wizardStyle(), QWizard::ModernStyle);
#endif
		QVERIFY(!wizard.transientSettings().isNull());
		weakTs = wizard.transientSettings();

		// Attach a child page that inspects _transSettings during its own destructor
		wizard.setPage(999, new LifetimeProbePage(wizard.transientSettings(), weakTs, &aliveInChildDtor));
	}

	QVERIFY(aliveInChildDtor);
	QVERIFY(weakTs.isNull());
}
