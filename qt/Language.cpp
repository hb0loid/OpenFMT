/*
 * Language.cpp
 * ------------
 * Назначение: перевод надписей по тем же словарям, что и в трекере.
 *
 * Словари лежат в mptrack/res/lang, их собирают из общих списков. Чего в них
 * нет, то дописано в qt/lang: формат тот же — английская строка, под ней
 * перевод после табуляции, после двух — его сокращение.
 */

#include "Language.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QLocale>

static QHash<QString, QString> s_words;
static QString s_code = QStringLiteral("en");


static QString Unescape(QString line)
{
	return line.replace(QLatin1String("\\n"), QLatin1String("\n"));
}


static void Read(const QString &path)
{
	QFile file(path);
	if(!file.open(QIODevice::ReadOnly))
		return;
	QString english;
	for(const QString &line : QString::fromUtf8(file.readAll()).remove(QLatin1Char('\r')).split(QLatin1Char('\n')))
	{
		if(line.startsWith(QLatin1String("\t\t")))
			continue;  // Сокращение для тесных мест трекера; здесь места хватает
		if(line.startsWith(QLatin1Char('\t')))
			s_words.insert(english, Unescape(line.mid(1)));
		else if(!line.startsWith(QLatin1Char('#')))
			english = Unescape(line);
	}
}


std::vector<std::pair<QString, QString>> Language::List()
{
	std::vector<std::pair<QString, QString>> list{{QStringLiteral("en"), QStringLiteral("English")}};
	for(const QString &name : QDir(QStringLiteral(":/lang")).entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name))
	{
		QFile file(QStringLiteral(":/lang/") + name);
		if(!file.open(QIODevice::ReadOnly))
			continue;
		// Первая строка: «# OpenFMT: Русский»
		const QString title = QString::fromUtf8(file.readLine()).trimmed();
		list.emplace_back(name.chopped(4), title.mid(title.indexOf(QLatin1Char(':')) + 1).trimmed());
	}
	return list;
}


void Language::Select(const QString &code)
{
	s_code = code.isEmpty() ? QLocale::system().name().section(QLatin1Char('_'), 0, 0) : code;
	s_words.clear();
	Read(QStringLiteral(":/lang/") + s_code + QStringLiteral(".txt"));
	Read(QStringLiteral(":/lang/qt/") + s_code + QStringLiteral(".txt"));
	if(s_words.isEmpty())
		s_code = QStringLiteral("en");
}


QString Language::Current() { return s_code; }


QString Language::Text(const char *english)
{
	const QString key = QString::fromUtf8(english);
	return s_words.value(key, key);
}


QString Language::Text(const char *english, const QString &value)
{
	return Text(english).replace(QLatin1String("{}"), value);
}
