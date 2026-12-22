/*
 * Lang.h
 * ------
 * Purpose: Translation of the user interface.
 * Notes  : The source strings stay English everywhere. Their translations live in res/lang/*.txt.
 * Authors: OpenFMT
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

OPENMPT_NAMESPACE_BEGIN

namespace Lang
{
	struct Language
	{
		const TCHAR *code;  // Имя файла в res/lang и значение в настройках
		const TCHAR *name;  // Название на самом языке
		WORD resource;      // 0: английский, переводить нечего
	};
	mpt::span<const Language> Languages();

	// До создания окон. Неизвестный код — английский.
	void Initialize(const CString &code);
	bool Active();

	// Перевод готовой строки. Чего нет в словаре, возвращается как есть.
	// Меню, надписи и подсказки обычных контролов переводятся сами (см. Lang.cpp);
	// это нужно только тексту, который окно рисует само.
	CString Tr(const CString &text);
}

OPENMPT_NAMESPACE_END
