/*
 * Language.h
 * ----------
 * Назначение: перевод надписей по тем же словарям, что и в трекере.
 */

#pragma once

#include <QString>
#include <utility>
#include <vector>

namespace Language
{
	// Код и название каждого языка; первым английский.
	std::vector<std::pair<QString, QString>> List();
	// Пустой код — язык системы.
	void Select(const QString &code);
	QString Current();
	// Перевод английской строки; {} в ней заменяется на value.
	QString Text(const char *english);
	QString Text(const char *english, const QString &value);
}  // namespace Language
