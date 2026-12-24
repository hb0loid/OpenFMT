#pragma once

OPENMPT_NAMESPACE_BEGIN
namespace DarkUI
{
void Initialize(bool enabled);
bool Enabled();
COLORREF Color(int index);
HBRUSH Brush(int index);
// Frame with an optional fill (CLR_NONE: keep what is there); rounded in the new shell
void Panel(HDC dc, const RECT &rect, COLORREF fill, COLORREF border);
// Toolbar button in the look of the new shell; false: the caller draws its own
bool ToolButton(HDC dc, const RECT &rect, bool enabled, bool hot, bool pressed, bool checked);
}
OPENMPT_NAMESPACE_END

