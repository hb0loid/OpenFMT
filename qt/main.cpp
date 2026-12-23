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
#include <langinfo.h>
#include <locale.h>
#include <string_view>

// Имена файлов движок переводит по правилам языка системы. Если этот язык в
// системе не установлен или он не в UTF-8, песни не открывались бы.
static void EnsureLocale()
{
	const locale_t locale = newlocale(LC_ALL_MASK, "", nullptr);
	if(!locale || std::string_view(nl_langinfo_l(CODESET, locale)) != "UTF-8")
		qputenv("LC_ALL", "C.UTF-8");
	if(locale)
		freelocale(locale);
}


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
	EnsureLocale();  // После выбора языка окна: он берётся из тех же настроек системы
	MainWindow window(parser.isSet(stats));
	window.show();
	if(const QStringList songs = parser.positionalArguments(); !songs.isEmpty())
	{
		const QUrl url(songs.front());
		window.Open(url.isLocalFile() ? url.toLocalFile() : songs.front());
	}
	return app.exec();
}
