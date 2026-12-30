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
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QWeakPointer>
#include <QWizard>
#include <QWizardPage>
#include <algorithm>

#include "../src/GrabConfigWidget.hpp"
#include "../src/GrabWidget.hpp"
#include "../src/LedDeviceLightpack.hpp"
#include "../src/LedDeviceVirtual.hpp"
#include "../src/Settings.hpp"
#include "../src/wizard/ConfigureDevicePage.hpp"
#include "../src/wizard/ConfigureDevicePowerPage.hpp"
#include "../src/wizard/ConfigureUdpDevicePage.hpp"
#include "../src/wizard/GlobalColorCoefPage.hpp"
#include "../src/wizard/LightpackDiscoveryPage.hpp"
#include "../src/wizard/MonitorIdForm.hpp"
#include "../src/wizard/SelectDevicePage.hpp"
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

int countTopLevelWidgetsOfType(const char *className, bool visibleOnly = false)
{
	int count = 0;
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w && w->inherits(className) && (!visibleOnly || w->isVisible()))
			++count;
	}
	return count;
}

QColor sampleOpaqueIconColor(const QIcon &icon)
{
	const QImage img = icon.pixmap(16, 16).toImage().convertToFormat(QImage::Format_ARGB32);
	for (int y = 0; y < img.height(); ++y) {
		for (int x = 0; x < img.width(); ++x) {
			const QColor c = img.pixelColor(x, y);
			if (c.alpha() == 255)
				return c;
		}
	}
	return QColor();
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

void WizardUiTest::initTestCase()
{
	static QTemporaryDir s_configDir;
	QVERIFY(s_configDir.isValid());
	SettingsScope::Settings::Initialize(s_configDir.path(), false);
}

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

	// Real compiled icon resources must be loadable
	QVERIFY(!QPixmap(QStringLiteral(":/icons/profile_new.png")).isNull());
	QVERIFY(!QPixmap(QStringLiteral(":/buttons/settings_24px.png")).isNull());
	QVERIFY(!QPixmap(QStringLiteral(":/buttons/settings_dark_24px.png")).isNull());
	QVERIFY(!QPixmap(QStringLiteral(":/buttons/settings_light_24px.png")).isNull());

	const QIcon darkIcon = WizardThemeHelper::tintedIconFromResource(
		QStringLiteral(":/icons/profile_new.png"), darkPal, QPalette::ButtonText);
	QVERIFY(!darkIcon.isNull());
	QCOMPARE(sampleOpaqueIconColor(darkIcon), darkPal.color(QPalette::ButtonText));

	const QIcon lightIcon = WizardThemeHelper::tintedIconFromResource(
		QStringLiteral(":/icons/profile_new.png"), lightPal, QPalette::ButtonText);
	QVERIFY(!lightIcon.isNull());
	QCOMPARE(sampleOpaqueIconColor(lightIcon), lightPal.color(QPalette::ButtonText));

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

		// Verify dark-mode icon swap and LanguageChange preservation
		auto *infoLabel = coefPage->findChild<QLabel *>(QStringLiteral("label"));
		QVERIFY(infoLabel != nullptr);
		coefPage->setPalette(makeDarkPalette());
		QVERIFY(infoLabel->text().contains(QStringLiteral(":/buttons/settings_light_24px.png")));
		QEvent langEvent(QEvent::LanguageChange);
		QCoreApplication::sendEvent(coefPage, &langEvent);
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

		// GlobalColorCoefPage's MonitorIdForm must stay pure white for white-balance calibration
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (w && w->inherits("MonitorIdForm"))
				QCOMPARE(w->palette().color(QPalette::Window), QColor(Qt::white));
		}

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

		// Failed validatePage() (null device) must return false without tearing down the visible page
		const QSharedPointer<AbstractLedDevice> savedDev = ts->ledDevice;
		ts->ledDevice.clear();
		QVERIFY(!static_cast<QWizardPage *>(coefPage)->validatePage());
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 2);
		ts->ledDevice = savedDev;

		// Destroy QWizard while still on GlobalColorCoefPage (Cancel/close path)
	}

	QCoreApplication::processEvents();
	QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
	QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

	dev->wbUpdateCount = 0;
	QTest::qWait(300);
	QCOMPARE(dev->wbUpdateCount, 0);
}

void WizardUiTest::testZonePlacementPageBackNextAndNextBackNext()
{
	const QList<QScreen*> screens = QGuiApplication::screens();
	if (screens.isEmpty())
		QSKIP("No screens available in test environment");

	auto ts = QSharedPointer<TransientSettings>::create();
	auto *virtualDev = new LedDeviceVirtual();
	const int defaultLeds = virtualDev->defaultLedsCount();
	ts->ledDevice.reset(virtualDev);

	{
		QWizard wizard;
		wizard.setPage(0, new QWizardPage(&wizard));
		auto *zonePage = new ZonePlacementPage(false, ts, &wizard);
		wizard.setPage(1, zonePage);
		wizard.setPage(2, new QWizardPage(&wizard));
		wizard.show();

		const QPalette darkPal = makeDarkPalette();
		auto *labelHint = zonePage->findChild<QLabel *>(QStringLiteral("label_8"));
		QVERIFY(labelHint != nullptr);
		zonePage->setPalette(darkPal);
		QVERIFY(labelHint->text().contains(QStringLiteral(":/buttons/settings_light_24px.png")));
		QEvent langEvent(QEvent::LanguageChange);
		QCoreApplication::sendEvent(zonePage, &langEvent);
		QVERIFY(labelHint->text().contains(QStringLiteral(":/buttons/settings_light_24px.png")));

		auto *cbMonitor = zonePage->findChild<QComboBox *>(QStringLiteral("cbMonitorSelect"));
		auto *pbAndromeda = zonePage->findChild<QPushButton *>(QStringLiteral("pbAndromeda"));
		auto *pbCassiopeia = zonePage->findChild<QPushButton *>(QStringLiteral("pbCassiopeia"));
		auto *sbNumLeds = zonePage->findChild<QSpinBox *>(QStringLiteral("sbNumberOfLeds"));
		auto *sbBottomLeds = zonePage->findChild<QSpinBox *>(QStringLiteral("sbBottomLeds"));
		QVERIFY(cbMonitor != nullptr);
		QVERIFY(pbAndromeda != nullptr);
		QVERIFY(pbCassiopeia != nullptr);
		QVERIFY(sbNumLeds != nullptr);
		QVERIFY(sbBottomLeds != nullptr);

		// 1. Page 0 -> Page 1 (ZonePlacementPage)
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(sbNumLeds->value(), defaultLeds);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), defaultLeds);

		// ZonePlacementPage's MonitorIdForm respects the page's dark palette
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (w && w->inherits("MonitorIdForm"))
				QCOMPARE(w->palette().color(QPalette::Window), darkPal.color(QPalette::Window));
		}

		// Redistribute (populates _zonePool) and change sbNumberOfLeds to a custom value
		pbCassiopeia->click();
		const int modifiedLedCount = std::max(1, defaultLeds - 2);
		sbNumLeds->setValue(modifiedLedCount);

		// 2. Back to Page 0: clears _zonePool (no UAF!), stops _ledNumberUpdate, clears combo/monitors
		wizard.back();
		QCOMPARE(wizard.currentId(), 0);
		QCOMPARE(cbMonitor->count(), 0);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

		// Wait past the 500ms _ledNumberUpdate delay to confirm timer was stopped
		QTest::qWait(600);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);

		// 3. Re-enter Page 1 (Back -> Next): sbNumberOfLeds must be reset BEFORE onAndromeda_clicked()
		//    so placed zone count matches defaultLeds, and no _zonePool UAF occurs
		wizard.next();
		QCOMPARE(wizard.currentId(), 1);
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(sbNumLeds->value(), defaultLeds);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), defaultLeds);

		// 4. Open a GrabConfigWidget popup, then advance Page 1 -> Page 2:
		//    validatePage() must hide overlays AND hide any open GrabConfigWidget popup
		GrabWidget *firstZone = nullptr;
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (auto *gw = qobject_cast<GrabWidget *>(w)) {
				if (gw->isVisible()) {
					firstZone = gw;
					break;
				}
			}
		}
		QVERIFY(firstZone != nullptr);
		auto *gearBtn = firstZone->findChild<QPushButton *>(QStringLiteral("button_OpenConfig"));
		QVERIFY(gearBtn != nullptr);
		gearBtn->click();
		QCOMPARE(countTopLevelWidgetsOfType("GrabConfigWidget", true), 1);

		wizard.next();
		QCOMPARE(wizard.currentId(), 2);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm", true), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabConfigWidget", true), 0);
		QCOMPARE(ts->zonePositions.size(), defaultLeds);
		QCOMPARE(ts->zoneSizes.size(), defaultLeds);
		QCOMPARE(ts->zoneEnabled.size(), defaultLeds);
		QCOMPARE(ts->ledCount, defaultLeds);
		const QMap<int, QPoint> beforeCassiopeia = ts->zonePositions;

		// 5. Return via Back: Page 2 -> Page 1 (QWizard::back() does NOT re-run initializePage())
		//    Displays must remain listed, overlays must reappear, and controls must still be live!
		wizard.back();
		QCOMPARE(wizard.currentId(), 1);
		QCoreApplication::processEvents();
		QCOMPARE(cbMonitor->count(), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm", true), screens.size());
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), defaultLeds);

		// Live palette change on ZonePlacementPage must update MonitorIdForm backdrop too
		const QPalette lightPal = makeLightPalette();
		zonePage->setPalette(lightPal);
		QVERIFY(labelHint->text().contains(QStringLiteral(":/buttons/settings_24px.png")));
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (w && w->inherits("MonitorIdForm"))
				QCOMPARE(w->palette().color(QPalette::Window), lightPal.color(QPalette::Window));
		}

		// Clicking a distribution button after Next -> Back must still work and update geometry
		QVERIFY(sbBottomLeds->value() > 0);
		pbCassiopeia->click();
		QCOMPARE(sbBottomLeds->value(), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), defaultLeds);

		// 6. Advance forward again: Page 1 -> Page 2 must preserve updated zones (never wipe to 0)
		wizard.next();
		QCOMPARE(wizard.currentId(), 2);
		QCOMPARE(ts->zonePositions.size(), defaultLeds);
		QCOMPARE(ts->zoneSizes.size(), defaultLeds);
		QCOMPARE(ts->zoneEnabled.size(), defaultLeds);
		QCOMPARE(ts->ledCount, defaultLeds);
		QVERIFY(ts->zonePositions != beforeCassiopeia);
		QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm", true), 0);
		QCOMPARE(countTopLevelWidgetsOfType("GrabWidget", true), 0);
	}

	// Destroying wizard deletes all hidden/visible MonitorIdForms and GrabWidgets
	QCoreApplication::processEvents();
	QCOMPARE(countTopLevelWidgetsOfType("MonitorIdForm"), 0);
	QCOMPARE(countTopLevelWidgetsOfType("GrabWidget"), 0);
}

void WizardUiTest::testSelectProfilePageBackNextNoDuplicateProfiles()
{
	const QString prevProfile = SettingsScope::Settings::getCurrentProfileName();
	const QStringList beforeList = SettingsScope::Settings::findAllProfiles();
	const QSet<QString> beforeSet(beforeList.begin(), beforeList.end());

	auto cleanupProfiles = qScopeGuard([&prevProfile, &beforeSet]() {
		if (!prevProfile.isEmpty())
			SettingsScope::Settings::loadOrCreateProfile(prevProfile);
		const QDir profilesDir(SettingsScope::Settings::getProfilesPath());
		for (const QString &name : SettingsScope::Settings::findAllProfiles()) {
			if (!beforeSet.contains(name))
				QFile::remove(profilesDir.filePath(name + QStringLiteral(".ini")));
		}
	});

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

	// Verify real profile_new.png icon tinting under dark/light palettes and LanguageChange
	const QPalette darkPal = makeDarkPalette();
	profilePage->setPalette(darkPal);
	QVERIFY(!pbAddProfile->icon().isNull());
	QCOMPARE(sampleOpaqueIconColor(pbAddProfile->icon()), darkPal.color(QPalette::ButtonText));

	QEvent langEvent(QEvent::LanguageChange);
	QCoreApplication::sendEvent(profilePage, &langEvent);
	QCOMPARE(sampleOpaqueIconColor(pbAddProfile->icon()), darkPal.color(QPalette::ButtonText));

	const QPalette lightPal = makeLightPalette();
	profilePage->setPalette(lightPal);
	QCOMPARE(sampleOpaqueIconColor(pbAddProfile->icon()), lightPal.color(QPalette::ButtonText));

	const int initialProfileCount = beforeList.size();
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

void WizardUiTest::testSiblingWizardPagesBackNextAndNullDeviceSafety()
{
	using namespace SettingsScope;
	const int savedVirtualMa = Settings::getDeviceLedMilliAmps(SupportedDevices::DeviceTypeVirtual);
	const double savedVirtualAmps = Settings::getDevicePowerSupplyAmps(SupportedDevices::DeviceTypeVirtual);
	const int savedLightpackMa = Settings::getDeviceLedMilliAmps(SupportedDevices::DeviceTypeLightpack);
	const double savedLightpackAmps = Settings::getDevicePowerSupplyAmps(SupportedDevices::DeviceTypeLightpack);
	const int savedAdalightMa = Settings::getDeviceLedMilliAmps(SupportedDevices::DeviceTypeAdalight);
	const double savedAdalightAmps = Settings::getDevicePowerSupplyAmps(SupportedDevices::DeviceTypeAdalight);

	auto restorePowerSettings = qScopeGuard([=]() {
		Settings::setDeviceLedMilliAmps(SupportedDevices::DeviceTypeVirtual, savedVirtualMa);
		Settings::setDevicePowerSupplyAmps(SupportedDevices::DeviceTypeVirtual, savedVirtualAmps);
		Settings::setDeviceLedMilliAmps(SupportedDevices::DeviceTypeLightpack, savedLightpackMa);
		Settings::setDevicePowerSupplyAmps(SupportedDevices::DeviceTypeLightpack, savedLightpackAmps);
		Settings::setDeviceLedMilliAmps(SupportedDevices::DeviceTypeAdalight, savedAdalightMa);
		Settings::setDevicePowerSupplyAmps(SupportedDevices::DeviceTypeAdalight, savedAdalightAmps);
	});

	auto ts = QSharedPointer<TransientSettings>::create();
	QWizard wizard;
	auto *discoveryPage = new LightpackDiscoveryPage(false, ts, &wizard);
	auto *selectDevicePage = new SelectDevicePage(false, ts, &wizard);
	auto *cfgDevicePage = new ConfigureDevicePage(false, ts, &wizard);
	auto *cfgUdpPage = new ConfigureUdpDevicePage(false, ts, &wizard);
	auto *cfgPowerPage = new ConfigureDevicePowerPage(false, ts, &wizard);
	wizard.setPage(0, new QWizardPage(&wizard));
	wizard.setPage(1, discoveryPage);
	wizard.setPage(2, selectDevicePage);
	wizard.setPage(3, cfgDevicePage);
	wizard.setPage(4, cfgUdpPage);
	wizard.setPage(5, cfgPowerPage);
	wizard.show();

	// 1. Lightpack USB flow skipping SelectDevicePage must resolve ConfigureDevicePowerPage to
	//    DeviceTypeLightpack (even though SelectDevicePage defaults rbAdalight=true in ctor, or rbDrgb=true).
	auto *rbLightpack = discoveryPage->findChild<QRadioButton *>(QStringLiteral("rbLightpackSelected"));
	auto *rbChooseAnother = discoveryPage->findChild<QRadioButton *>(QStringLiteral("rbChooseAnotherDevice"));
	auto *rbDrgb = selectDevicePage->findChild<QRadioButton *>(QStringLiteral("rbDrgb"));
	auto *rbVirtual = selectDevicePage->findChild<QRadioButton *>(QStringLiteral("rbVirtual"));
	auto *sbLedMa = cfgPowerPage->findChild<QSpinBox *>(QStringLiteral("sbLedMilliAmps"));
	auto *sbPsAmps = cfgPowerPage->findChild<QDoubleSpinBox *>(QStringLiteral("sbPowerSupplyAmps"));
	QVERIFY(rbLightpack != nullptr);
	QVERIFY(rbChooseAnother != nullptr);
	QVERIFY(rbDrgb != nullptr);
	QVERIFY(rbVirtual != nullptr);
	QVERIFY(sbLedMa != nullptr);
	QVERIFY(sbPsAmps != nullptr);

	Settings::setDeviceLedMilliAmps(SupportedDevices::DeviceTypeLightpack, 42);
	Settings::setDevicePowerSupplyAmps(SupportedDevices::DeviceTypeLightpack, 1.5);
	Settings::setDeviceLedMilliAmps(SupportedDevices::DeviceTypeAdalight, 99);
	Settings::setDevicePowerSupplyAmps(SupportedDevices::DeviceTypeAdalight, 4.5);

	rbDrgb->setChecked(true); // simulate stale/default device radio on skipped SelectDevicePage
	rbLightpack->setEnabled(true);
	rbLightpack->setChecked(true);
	QWizardPage *cfgPowerBase = cfgPowerPage;
	cfgPowerBase->initializePage();
	QCOMPARE(sbLedMa->value(), 42);
	QCOMPARE(sbPsAmps->value(), 1.5);
	sbLedMa->setValue(55);
	sbPsAmps->setValue(2.5);
	ts->ledDevice.clear();
	QVERIFY(cfgPowerBase->validatePage()); // also verifies null ledDevice safety
	QCOMPARE(Settings::getDeviceLedMilliAmps(SupportedDevices::DeviceTypeLightpack), 55);
	QCOMPARE(Settings::getDevicePowerSupplyAmps(SupportedDevices::DeviceTypeLightpack), 2.5);
	QCOMPARE(Settings::getDeviceLedMilliAmps(SupportedDevices::DeviceTypeAdalight), 99);

	// 2. LightpackDiscoveryPage with 0 Lightpacks resets radio/labels; null _transSettings is safe
	auto *lblCount = discoveryPage->findChild<QLabel *>(QStringLiteral("labelLightpacksCount"));
	auto *lblZones = discoveryPage->findChild<QLabel *>(QStringLiteral("labelZonesAvailable"));
	QVERIFY(lblCount != nullptr);
	QVERIFY(lblZones != nullptr);
	lblCount->setText(QStringLiteral("1 Lightpack(s) found"));
	lblZones->setText(QStringLiteral("10 zones are available"));
	static_cast<QWizardPage *>(discoveryPage)->initializePage();
	if (auto *lpack = dynamic_cast<LedDeviceLightpack *>(ts->ledDevice.data())) {
		if (lpack->lightpacksFound() == 0) {
			QVERIFY(!rbLightpack->isEnabled());
			QVERIFY(!rbLightpack->isChecked());
			QVERIFY(rbChooseAnother->isChecked());
			QCOMPARE(lblCount->text(), QStringLiteral("No Lightpacks connected"));
			QCOMPARE(lblZones->text(), QStringLiteral("please connect Lightpack or setup another device"));
		}
	}
	rbChooseAnother->setEnabled(true);
	rbChooseAnother->setChecked(true);
	{
		QWizard nullWizard;
		auto *nullDiscovery = new LightpackDiscoveryPage(false, QSharedPointer<TransientSettings>(), &nullWizard);
		auto *nullSelect = new SelectDevicePage(false, QSharedPointer<TransientSettings>(), &nullWizard);
		auto *nullCfgDev = new ConfigureDevicePage(false, QSharedPointer<TransientSettings>(), &nullWizard);
		auto *nullCfgUdp = new ConfigureUdpDevicePage(false, QSharedPointer<TransientSettings>(), &nullWizard);
		auto *nullZone = new ZonePlacementPage(false, QSharedPointer<TransientSettings>(), &nullWizard);
		nullWizard.setPage(0, nullDiscovery);
		nullWizard.setPage(1, nullSelect);
		nullWizard.setPage(2, nullCfgDev);
		nullWizard.setPage(3, nullCfgUdp);
		nullWizard.setPage(4, nullZone);
		static_cast<QWizardPage *>(nullDiscovery)->initializePage();
		QVERIFY(!static_cast<QWizardPage *>(nullSelect)->validatePage());
		QVERIFY(!static_cast<QWizardPage *>(nullCfgDev)->validatePage());
		QVERIFY(!static_cast<QWizardPage *>(nullCfgUdp)->validatePage());
		QVERIFY(!static_cast<QWizardPage *>(nullZone)->validatePage());
	}

	// 3. SelectDevicePage Back -> Next (fields registered in ctor) & Virtual device selection
	QWizardPage *selectDeviceBase = selectDevicePage;
	selectDeviceBase->initializePage();
	selectDeviceBase->cleanupPage();
	selectDeviceBase->initializePage();
	rbVirtual->setChecked(true);
	QVERIFY(selectDeviceBase->validatePage());
	QVERIFY(!ts->ledDevice.isNull());

	// 4. ConfigureDevicePage non-default edit -> cleanupPage() resets typed fields cleanly
	auto *leSerialPort = cfgDevicePage->findChild<QLineEdit *>(QStringLiteral("leSerialPortName"));
	auto *cbColorFormat = cfgDevicePage->findChild<QComboBox *>(QStringLiteral("cbColorFormat"));
	QVERIFY(leSerialPort != nullptr);
	QVERIFY(cbColorFormat != nullptr);

	QWizardPage *cfgDeviceBase = cfgDevicePage;
	cfgDeviceBase->initializePage();
	leSerialPort->setText(QStringLiteral("COM99"));
	cbColorFormat->setCurrentText(QStringLiteral("BGR"));
	cfgDeviceBase->cleanupPage();
	QCOMPARE(leSerialPort->text(), QString());
	QCOMPARE(cbColorFormat->currentText(), QStringLiteral("RGB"));
	cfgDeviceBase->initializePage();
	cfgDeviceBase->cleanupPage();

	// 5. ConfigureUdpDevicePage non-default edit -> cleanupPage() resets typed fields cleanly
	auto *leAddress = cfgUdpPage->findChild<QLineEdit *>(QStringLiteral("leAddress"));
	auto *lePort = cfgUdpPage->findChild<QLineEdit *>(QStringLiteral("lePort"));
	auto *sbTimeout = cfgUdpPage->findChild<QSpinBox *>(QStringLiteral("sbTimeout"));
	QVERIFY(leAddress != nullptr);
	QVERIFY(lePort != nullptr);
	QVERIFY(sbTimeout != nullptr);

	QWizardPage *cfgUdpBase = cfgUdpPage;
	cfgUdpBase->initializePage();
	leAddress->setText(QStringLiteral("10.0.0.42"));
	lePort->setText(QStringLiteral("21324"));
	sbTimeout->setValue(123);
	cfgUdpBase->cleanupPage();
	QCOMPARE(leAddress->text(), QString());
	QCOMPARE(lePort->text(), QString());
	QCOMPARE(sbTimeout->value(), sbTimeout->maximum());
	cfgUdpBase->initializePage();
	cfgUdpBase->cleanupPage();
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
