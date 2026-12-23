/*
 * main.cpp
 * --------
 * Назначение: запуск OpenFMT для Linux.
 */

#include "Language.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>
#include <QUrl>
#include <clocale>

int main(int argc, char *argv[])
{
	QApplication app(argc, argv);
	// Qt включает правила языка системы, и дробная часть отделялась бы запятой.
	// Движок разбирает числа в файлах сам и ждёт точку.
	std::setlocale(LC_NUMERIC, "C");
	QApplication::setOrganizationName(QStringLiteral("OpenFMT"));
	QApplication::setApplicationName(QStringLiteral("OpenFMT"));
	QGuiApplication::setDesktopFileName(QStringLiteral("openfmt"));

	QCommandLineParser parser;
	parser.addHelpOption();
	parser.addPositionalArgument(QStringLiteral("song"), QStringLiteral("Song to play."), QStringLiteral("[song]"));
	const QCommandLineOption stats(QStringLiteral("stats"), QStringLiteral("Print frame rate and sound latency every second."));
	parser.addOption(stats);
	parser.process(app);

	Theme::Apply(app);
	Language::Select(QSettings().value(QStringLiteral("Window/Language")).toString());
	MainWindow window(parser.isSet(stats));
	window.show();
	if(const QStringList songs = parser.positionalArguments(); !songs.isEmpty())
	{
		const QUrl url(songs.front());
		window.Open(url.isLocalFile() ? url.toLocalFile() : songs.front());
	}
	return app.exec();
}
