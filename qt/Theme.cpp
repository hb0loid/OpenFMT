/*
 * Theme.cpp
 * ---------
 * Назначение: тёмное оформление с цветами трекера.
 */

#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

void Theme::Apply(QApplication &app)
{
	app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
	QPalette palette;
	palette.setColor(QPalette::Window, QColor(Surface));
	palette.setColor(QPalette::WindowText, QColor(Text));
	palette.setColor(QPalette::Base, QColor(Canvas));
	palette.setColor(QPalette::AlternateBase, QColor(Surface));
	palette.setColor(QPalette::Text, QColor(Text));
	palette.setColor(QPalette::PlaceholderText, QColor(Muted));
	palette.setColor(QPalette::Button, QColor(Raised));
	palette.setColor(QPalette::ButtonText, QColor(Text));
	palette.setColor(QPalette::BrightText, Qt::white);
	palette.setColor(QPalette::ToolTipBase, QColor(Raised));
	palette.setColor(QPalette::ToolTipText, QColor(Text));
	palette.setColor(QPalette::Highlight, QColor(Selection));
	palette.setColor(QPalette::HighlightedText, Qt::white);
	palette.setColor(QPalette::Link, QColor(110, 170, 230));
	palette.setColor(QPalette::Light, QColor(Border));
	palette.setColor(QPalette::Midlight, QColor(Raised));
	palette.setColor(QPalette::Mid, QColor(ButtonBorder));
	palette.setColor(QPalette::Dark, QColor(Canvas));
	palette.setColor(QPalette::Shadow, Qt::black);
	for(const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
		palette.setColor(QPalette::Disabled, role, QColor(Muted));
	app.setPalette(palette);

	const auto name = [](QRgb color) { return QColor(color).name(); };
	app.setStyleSheet(QStringLiteral(
		"QMenuBar { background: %1; } QMenuBar::item { padding: 4px 9px; background: transparent; } QMenuBar::item:selected { background: %2; }"
		"QMenu { background: %1; border: 1px solid %3; padding: 4px; } QMenu::item { padding: 5px 26px 5px 22px; } QMenu::item:selected { background: %2; }"
		"QMenu::item:disabled { color: %5; } QMenu::separator { height: 1px; background: %3; margin: 4px 6px; }"
		"QToolButton { background: transparent; border: 1px solid transparent; border-radius: 4px; padding: 5px; }"
		"QToolButton:hover { background: %4; border-color: %3; } QToolButton:pressed, QToolButton:checked { background: %2; }")
		.arg(name(Surface), name(Selection), name(Border), name(ButtonHot), name(Muted)));
}
