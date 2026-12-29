/*
 * WizardThemeHelper.hpp
 *
 *	Project: Prismatik
 *
 *	Lightpack is an open-source, USB content-driving ambient lighting
 *	hardware.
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

#include <QColor>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QString>

namespace WizardThemeHelper {

inline bool isDarkPalette(const QPalette &pal)
{
	return pal.color(QPalette::WindowText).lightness() > pal.color(QPalette::Window).lightness();
}

inline QPixmap tintMonochromePixmap(const QPixmap &src, const QColor &color)
{
	if (src.isNull())
		return src;

	QImage img = src.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const qreal dpr = img.devicePixelRatio();
	img.setDevicePixelRatio(1.0);

	QPainter painter(&img);
	painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
	painter.fillRect(img.rect(), color);
	painter.end();

	img.setDevicePixelRatio(dpr);
	return QPixmap::fromImage(img);
}

inline QIcon tintedIconFromResource(const QString &resourcePath, const QPalette &pal, QPalette::ColorRole role = QPalette::ButtonText)
{
	const QPixmap src(resourcePath);
	if (src.isNull())
		return QIcon();

	return QIcon(tintMonochromePixmap(src, pal.color(role)));
}

inline QString adaptSettingsIconInHtml(QString html, const QPalette &pal)
{
	if (isDarkPalette(pal)) {
		html.replace(QStringLiteral(":/buttons/settings_24px.png"),
					 QStringLiteral(":/buttons/settings_light_24px.png"));
		html.replace(QStringLiteral(":/buttons/settings_dark_24px.png"),
					 QStringLiteral(":/buttons/settings_light_24px.png"));
	} else {
		html.replace(QStringLiteral(":/buttons/settings_light_24px.png"),
					 QStringLiteral(":/buttons/settings_24px.png"));
	}
	return html;
}

} // namespace WizardThemeHelper
