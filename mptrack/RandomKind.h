/*
 * RandomKind.h
 * ------------
 * Purpose: The list next to the Random button of the FM and PSG instrument editors.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../soundlib/RandomSound.h"

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

// Строка списка: 0 — любой вид, дальше виды по порядку, последняя — «что угодно».
inline CString KindText(int row)
{
	if(row == 0)
		return _T("Any kind");
	if(row > NumKinds)
		return _T("Anything goes");
	return mpt::ToCString(mpt::Charset::ASCII, KindNames[row - 1]);
}

inline void FillKinds(CComboBox &box)
{
	for(int row = 0; row <= NumKinds + 1; row++)
		box.AddString(KindText(row));
	box.SetCurSel(ChosenKind + 1);
	box.SetMinVisibleItems(NumKinds + 2);
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
