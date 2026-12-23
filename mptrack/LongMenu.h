/*
 * LongMenu.h
 * ----------
 * Purpose: Длинный список в меню: вложенные группы вместо колонок. Меню с колонками
 *          Windows рисует старым светлым видом даже в тёмном режиме.
 * Authors: OpenFMT
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include <vector>

OPENMPT_NAMESPACE_BEGIN

struct LongMenuItem
{
	UINT id = 0;
	int number = 0;  // Номер, которым называется группа
	CString text;
	bool checked = false;
};

inline void AppendLongMenu(CMenu &menu, const std::vector<LongMenuItem> &items, size_t groupSize = 32)
{
	const auto append = [](CMenu &target, const LongMenuItem &item) { target.AppendMenu(MF_STRING | (item.checked ? MF_CHECKED : 0), item.id, item.text); };
	if(items.size() <= groupSize)
	{
		for(const auto &item : items)
			append(menu, item);
		return;
	}
	for(size_t first = 0; first < items.size(); first += groupSize)
	{
		const size_t end = std::min(first + groupSize, items.size());
		CMenu group;
		group.CreatePopupMenu();
		bool checked = false;
		for(size_t i = first; i < end; i++)
		{
			append(group, items[i]);
			checked |= items[i].checked;
		}
		CString label;
		label.Format((first + 1 == end) ? _T("%d") : _T("%d \u2013 %d"), items[first].number, items[end - 1].number);
		menu.AppendMenu(MF_POPUP | (checked ? MF_CHECKED : 0), reinterpret_cast<UINT_PTR>(group.Detach()), label);
	}
}

OPENMPT_NAMESPACE_END
