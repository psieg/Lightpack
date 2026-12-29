/*
 * BubbleWidget.cpp
 *
 *	Created on: 16.01.2012
 *		Project: Lightpack
 *
 *	Copyright (c) 2012 brunql
 *
 *	Lightpack a USB content-driving ambient lighting system
 *
 *	Lightpack is free software: you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation, either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	Lightpack is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program.	If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "GrabConfigWidget.hpp"
#include "ui_GrabConfigWidget.h"
#include <QEvent>
#include <QPainter>
#include <QBitmap>
#if (QT_VERSION < QT_VERSION_CHECK(5, 10, 0))
#include <QDesktopWidget>
#endif
#include <QScreen>
#include <QPainterPath>
#include "debug.h"

const unsigned GrabConfigWidget::MarginArrow = 20;
const unsigned GrabConfigWidget::Margin = 10;

GrabConfigWidget::GrabConfigWidget(QWidget *parent) :
	QWidget(parent),
	ui(new Ui::GrabConfigWidget)
{
	ui->setupUi(this);

	setWindowFlags(Qt::FramelessWindowHint | Qt::Popup);
	setAttribute(Qt::WA_TranslucentBackground);

	setArrow(RightSide);

	adjustSize();

	connect(ui->checkBox_IsAreaEnabled, &QCheckBox::toggled, this, &GrabConfigWidget::onIsAreaEnabled_Toggled);
	connect(ui->spinBox_Red, qOverload<int>(&QSpinBox::valueChanged), this, &GrabConfigWidget::onCoefRed_ValueChanged);
	connect(ui->spinBox_Green, qOverload<int>(&QSpinBox::valueChanged), this, &GrabConfigWidget::onCoefGreen_ValueChanged);
	connect(ui->spinBox_Blue, qOverload<int>(&QSpinBox::valueChanged), this, &GrabConfigWidget::onCoefBlue_ValueChanged);
}

GrabConfigWidget::~GrabConfigWidget()
{
	delete ui;
}

void GrabConfigWidget::showConfigFor(QRect widgetGeometry, int buttonCenter, const bool showEnable = true, const bool showCoefs = true)
{
	ui->checkBox_IsAreaEnabled->setVisible(showEnable);
	ui->label_Red->setVisible(showCoefs);
	ui->label_Green->setVisible(showCoefs);
	ui->label_Blue->setVisible(showCoefs);
	ui->spinBox_Red->setVisible(showCoefs);
	ui->spinBox_Green->setVisible(showCoefs);
	ui->spinBox_Blue->setVisible(showCoefs);
	adjustSize();

	#if (QT_VERSION >= QT_VERSION_CHECK(5, 10, 0))
	const QScreen *targetScreen = QGuiApplication::screenAt(widgetGeometry.center());
	if (!targetScreen)
		targetScreen = QGuiApplication::primaryScreen();
	const QRect screen = targetScreen ? targetScreen->geometry() : widgetGeometry;
	#else
	const QRect screen = QApplication::desktop()->screenGeometry(widgetGeometry.center());
	#endif
	move(widgetGeometry.right(), widgetGeometry.y() - height() / 2 + buttonCenter);

	QRect r = geometry();

	qDebug() << r;

	if (r.top() < screen.top())
		r.moveTop(screen.top());
	if (r.bottom() > screen.bottom())
		r.moveBottom(screen.bottom());

	if (r.right() > screen.right())
	{
		setArrow(RightSide);

		r = geometry();
		r.moveRight(widgetGeometry.left());
		r.moveTop(widgetGeometry.top() + widgetGeometry.height() / 2 - height() / 2);
	} else {
		setArrow(LeftSide);
	}

	move(r.topLeft());
	show();
}

void GrabConfigWidget::setCoefs(double red, double green, double blue)
{
	ui->spinBox_Red->setValue(red * 100);
	ui->spinBox_Green->setValue(green * 100);
	ui->spinBox_Blue->setValue(blue * 100);
}

void GrabConfigWidget::setIsAreaEnabled(bool isAreaEnabled)
{
	ui->checkBox_IsAreaEnabled->setChecked(isAreaEnabled);
}

bool GrabConfigWidget::isAreaEnabled()
{
	return ui->checkBox_IsAreaEnabled->isChecked();
}

void GrabConfigWidget::setArrow(ArrowSide arrowSide)
{
	m_arrowSide = arrowSide;

	QMargins margins(Margin, Margin, Margin, Margin);

	switch(arrowSide)
	{
	case LeftSide:
		margins.setLeft(MarginArrow);
		break;
	case RightSide:
		margins.setRight(MarginArrow);
		break;
	case TopSide:
		margins.setTop(MarginArrow);
		break;
	case BottomSide:
		margins.setBottom(MarginArrow);
		break;
	}

	ui->gridLayout->setContentsMargins(margins);
	adjustSize();

	QPolygon poly;

	// After resize update mask for window system show valid shadows
	switch(arrowSide)
	{
	case LeftSide:
		poly.append(QPoint(0, 0));
		poly.append(QPoint(width(), 0));
		poly.append(QPoint(width(), height()));
		poly.append(QPoint(Margin, height()));
		poly.append(QPoint(Margin, height() / 2 + Margin+1));
		poly.append(QPoint(0, height() / 2));
		poly.append(QPoint(0, 0));
		break;
	case RightSide:
		poly.append(QPoint(0, 0));
		poly.append(QPoint(width() - Margin + 1, 0));
		poly.append(QPoint(width() - Margin + 1, height() / 2 - Margin));
		poly.append(QPoint(width() + 1, height() / 2));
		poly.append(QPoint(width() - Margin + 1, height() / 2 + Margin));
		poly.append(QPoint(width() - Margin + 1, height()));
		poly.append(QPoint(0, height()));
		poly.append(QPoint(0, 0));
		break;
	case TopSide:
		// TODO
		break;
	case BottomSide:
		// TODO
		break;
	}

	// Update mask for window system show valid shadows
	setMask(QRegion(poly));
}

void GrabConfigWidget::paintArrow(QPainter *p, ArrowSide side)
{
	QRect mainRect(0, 0, width() - 1, height() - 1);
	QPainterPath pathArrow;
	QLine lineArrow;

	switch(side)
	{
	case LeftSide:
		mainRect.setLeft(Margin);

		pathArrow.moveTo(Margin, height() / 2 - Margin);
		pathArrow.lineTo(0,		height() / 2);
		pathArrow.lineTo(Margin, height() / 2 + Margin);

		lineArrow = QLine(pathArrow.elementAt(0).x,
						  pathArrow.elementAt(0).y + 1,
						  pathArrow.elementAt(2).x,
						  pathArrow.elementAt(2).y - 1);
		break;
	case RightSide:
		mainRect.setRight(width() - Margin - 1);

		pathArrow.moveTo(width() - Margin,	height() / 2 - Margin);
		pathArrow.lineTo(width(),			height() / 2);
		pathArrow.lineTo(width() - Margin,	height() / 2 + Margin);

		lineArrow = QLine(pathArrow.elementAt(0).x,
						  pathArrow.elementAt(0).y + 1,
						  pathArrow.elementAt(2).x,
						  pathArrow.elementAt(2).y - 1);
		break;
	case TopSide:
		mainRect.setTop(Margin);

		pathArrow.moveTo(width() / 2 - Margin,	Margin);
		pathArrow.lineTo(width() / 2,			0);
		pathArrow.lineTo(width() / 2 + Margin,	Margin);

		lineArrow = QLine(pathArrow.elementAt(0).x + 1,
						  pathArrow.elementAt(0).y,
						  pathArrow.elementAt(2).x - 1,
						  pathArrow.elementAt(2).y);

		break;
	case BottomSide:
		mainRect.setBottom(height() - Margin - 2);

		pathArrow.moveTo(width() / 2 - Margin,	height() - Margin - 1);
		pathArrow.lineTo(width() / 2,			height() - 1);
		pathArrow.lineTo(width() / 2 + Margin,	height() - Margin - 1);

		lineArrow = QLine(pathArrow.elementAt(0).x + 1,
						  pathArrow.elementAt(0).y,
						  pathArrow.elementAt(2).x - 1,
						  pathArrow.elementAt(2).y);

		break;
	}

	const QColor bgColor = palette().color(QPalette::Window);
	const QColor borderColor = palette().color(QPalette::Mid);

	p->setPen(borderColor);
	p->fillRect(mainRect, bgColor);
	p->drawRect(mainRect);

	p->fillPath(pathArrow, bgColor);
	p->drawPath(pathArrow);

	p->save();
	p->setCompositionMode(QPainter::CompositionMode_Source);
	p->setPen(bgColor);
	p->drawLine(lineArrow);
	p->restore();
}

void GrabConfigWidget::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	paintArrow(&painter, m_arrowSide);
}

void GrabConfigWidget::changeEvent(QEvent *e)
{
	DEBUG_MID_LEVEL << Q_FUNC_INFO << e->type();

	QWidget::changeEvent(e);
	switch (e->type()) {
	case QEvent::LanguageChange:
		ui->retranslateUi(this);
		break;
	case QEvent::PaletteChange:
	case QEvent::ApplicationPaletteChange:
	case QEvent::StyleChange:
		update();
		break;
	default:
		break;
	}
}

void GrabConfigWidget::onIsAreaEnabled_Toggled(bool state)
{
	ui->spinBox_Red->setEnabled(state);
	ui->spinBox_Green->setEnabled(state);
	ui->spinBox_Blue->setEnabled(state);

	emit isAreaEnabled_Toggled(state);
}

void GrabConfigWidget::onCoefRed_ValueChanged(int value)
{
	emit coefRed_ValueChanged(value / 100.0);
}

void GrabConfigWidget::onCoefGreen_ValueChanged(int value)
{
	emit coefGreen_ValueChanged(value / 100.0);
}

void GrabConfigWidget::onCoefBlue_ValueChanged(int value)
{
	emit coefBlue_ValueChanged(value / 100.0);
}
