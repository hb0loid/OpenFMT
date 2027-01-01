/*
 * MouseConfigDlg.cpp
 * ------------------
 * Purpose: What the mouse wheel does in every window, and the settings page for it.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "MouseConfigDlg.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "resource.h"
#include "TrackerSettings.h"

#include <algorithm>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace Wheel
{
namespace
{
constexpr int ActionBits = 4;
static_assert(static_cast<int>(Action::NumActions) <= (1 << ActionBits) && NumCombinations * ActionBits <= 32);

constexpr uint32 Pack(Action plain, Action ctrl, Action shift, Action alt, Action ctrlShift)
{
	uint32 packed = 0;
	int at = 0;
	for(const Action action : {plain, ctrl, shift, alt, ctrlShift})
		packed |= static_cast<uint32>(action) << (ActionBits * at++);
	return packed;
}

constexpr Action Unpack(uint32 packed, Combination combination)
{
	return static_cast<Action>((packed >> (ActionBits * combination)) & ((1u << ActionBits) - 1));
}

constexpr uint32 Replace(uint32 packed, Combination combination, Action action)
{
	const int shift = ActionBits * combination;
	return (packed & ~(((1u << ActionBits) - 1) << shift)) | (static_cast<uint32>(action) << shift);
}

struct PlaceInfo
{
	const TCHAR *name, *note;
	std::vector<Action> actions;
	uint32 initial;
	CachedSetting<uint32> TrackerSettings::*setting;
};

const PlaceInfo &Info(Place place)
{
	using A = Action;
	static const PlaceInfo places[NumPlaces] =
	{
		{_T("Patterns"), _T("While recording with the song followed, scrolling moves along the song."),
			{A::Vertical, A::Horizontal, A::Cursor, A::Order, A::Value, A::ValueCoarse, A::Item, A::Octave, A::Nothing},
			Pack(A::Vertical, A::Value, A::Horizontal, A::Vertical, A::ValueCoarse), &TrackerSettings::wheelPatterns},
		{_T("Timeline: tracks"), _T("Over the bar numbers the wheel always zooms, over the track names it scrolls instead of zooming."),
			{A::Zoom, A::Vertical, A::Horizontal, A::Height, A::Transpose, A::Nothing},
			Pack(A::Zoom, A::Vertical, A::Horizontal, A::Height, A::Transpose), &TrackerSettings::wheelTracks},
		{_T("Timeline: piano roll"), _T("Over the bar numbers the wheel always zooms, over the keys it scrolls instead of zooming."),
			{A::Zoom, A::Vertical, A::Horizontal, A::Height, A::Transpose, A::Item, A::Value, A::Nothing},
			Pack(A::Zoom, A::Transpose, A::Item, A::Value, A::Vertical), &TrackerSettings::wheelNotes},
		{_T("Samples"), _T(""),
			{A::Vertical, A::Zoom, A::Item, A::Nothing},
			Pack(A::Vertical, A::Zoom, A::Nothing, A::Vertical, A::Nothing), &TrackerSettings::wheelSamples},
		{_T("Envelopes"), _T(""),
			{A::Vertical, A::Zoom, A::Item, A::Nothing},
			Pack(A::Vertical, A::Zoom, A::Nothing, A::Vertical, A::Nothing), &TrackerSettings::wheelEnvelopes},
		{_T("Piano roll of the song"), _T("Over the list of channels the wheel always scrolls it."),
			{A::Vertical, A::Horizontal, A::Zoom, A::Height, A::Nothing},
			Pack(A::Vertical, A::Zoom, A::Horizontal, A::Height, A::Zoom), &TrackerSettings::wheelKeys},
	};
	return places[static_cast<int>(place)];
}

const TCHAR *Name(Place place, Action action)
{
	switch(action)
	{
	case Action::Vertical: return (place == Place::Samples || place == Place::Envelopes) ? _T("Scroll") : _T("Scroll up and down");
	case Action::Horizontal: return _T("Scroll sideways");
	case Action::Zoom: return _T("Zoom");
	case Action::Height: return place == Place::Tracks ? _T("Track height") : _T("Key height");
	case Action::Transpose: return _T("Transpose the selection by a semitone");
	case Action::Value: return place == Place::Notes ? _T("Values of the selected notes, key height without them") : _T("Change values");
	case Action::ValueCoarse: return _T("Change values in big steps");
	case Action::Cursor: return _T("Move the cursor");
	case Action::Order: return _T("Previous or next pattern of the song");
	case Action::Item: return place == Place::Notes ? _T("Change the instrument of the selected notes") : place == Place::Samples ? _T("Previous or next sample") : _T("Previous or next instrument");
	case Action::Octave: return _T("Octave");
	default: return _T("Nothing");
	}
}

const TCHAR *Keys(Combination combination)
{
	constexpr const TCHAR *names[] = {_T("Wheel"), _T("Ctrl+wheel"), _T("Shift+wheel"), _T("Alt+wheel"), _T("Ctrl+Shift+wheel")};
	return names[combination];
}

uint32 Packed(Place place) { return TrackerSettings::Instance().*(Info(place).setting); }
}  // namespace


uint32 Default(Place place) { return Info(place).initial; }


Combination Held(UINT flags)
{
	if(flags & MK_CONTROL)
		return (flags & MK_SHIFT) ? CtrlShift : Ctrl;
	if(flags & MK_SHIFT)
		return Shift;
	return ::GetKeyState(VK_MENU) < 0 ? Alt : Plain;
}


Action Get(Place place, Combination combination)
{
	const auto &info = Info(place);
	// В файле настроек может оказаться что угодно
	const Action action = Unpack(Packed(place), combination);
	return std::find(info.actions.begin(), info.actions.end(), action) != info.actions.end() ? action : Unpack(info.initial, combination);
}

Action Get(Place place, UINT flags) { return Get(place, Held(flags)); }


CString Describe(Place place, bool help)
{
	const auto brief = [place](Action action) -> const TCHAR *
	{
		switch(action)
		{
		case Action::Vertical: return _T("up and down");
		case Action::Horizontal: return _T("sideways");
		case Action::Zoom: return _T("zoom");
		case Action::Height: return _T("height");
		case Action::Transpose: return _T("the selection by a semitone");
		case Action::Item: return _T("instrument of the selected notes");
		case Action::Value: return place == Place::Notes ? _T("volume, pan or what the strip shows for the selected notes, without them height") : nullptr;
		default: return nullptr;
		}
	};
	CString text;
	for(int i = 0; i < NumCombinations; i++)
	{
		const auto combination = static_cast<Combination>(i);
		const TCHAR *action = brief(Get(place, combination));
		if(!action || (combination == CtrlShift && !help))
			continue;
		if(!text.IsEmpty())
			text += _T("  ");
		text += Lang::Tr(Keys(combination)) + _T(": ") + Lang::Tr(action) + _T(".");
	}
	return text;
}


double TimelineSpeed() { return std::clamp<uint32>(TrackerSettings::Instance().wheelTimelineSpeed, 10, 1000) / 100.0; }


bool MayChange(CWnd *under, CPoint screen)
{
	if(TrackerSettings::Instance().wheelChangesValues || !under)
		return true;
	// Поле под мышью внутри редактора или сам редактор, если поля он рисует сам
	const HWND focus = ::GetFocus(), at = ::WindowFromPoint(screen);
	return focus && (focus == at || focus == under->m_hWnd);
}


void Apply()
{
#ifdef OPENFMT_QT
	QS_SetWheel(std::min<uint32>(TrackerSettings::Instance().wheelListLines, 100), TrackerSettings::Instance().wheelChangesValues);
	QS_SetSmooth(TrackerSettings::Instance().smoothMotion);
#endif
}
}  // namespace Wheel


////////////////////////////////////////////////////////////////////////////////
// Страница настроек

namespace
{
constexpr int ActionCombos[Wheel::NumCombinations] = {IDC_COMBO1, IDC_COMBO2, IDC_COMBO3, IDC_COMBO4, IDC_COMBO5};
constexpr uint32 Speeds[] = {0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 24, 32};
constexpr uint32 Percents[] = {25, 50, 75, 100, 150, 200, 300, 400};
constexpr uint32 InitialPercent = 100;

uint32 Chosen(const CComboBox &combo, uint32 otherwise)
{
	const int at = combo.GetCurSel();
	return at < 0 ? otherwise : static_cast<uint32>(combo.GetItemData(at));
}

void Choose(CComboBox &combo, uint32 value)
{
	for(int i = 0; i < combo.GetCount(); i++)
		if(combo.GetItemData(i) == value)
			return static_cast<void>(combo.SetCurSel(i));
	// Число вписали прямо в файл настроек
	CString text;
	text.Format(_T("%u"), value);
	const int at = combo.AddString(text);
	combo.SetItemData(at, value);
	combo.SetCurSel(at);
}
}  // namespace


BEGIN_MESSAGE_MAP(COptionsMouse, CPropertyPage)
	ON_LBN_SELCHANGE(IDC_LIST1, &COptionsMouse::OnPlaceChanged)
	ON_CONTROL_RANGE(CBN_SELCHANGE, IDC_COMBO1, IDC_COMBO5, &COptionsMouse::OnActionChanged)
	ON_CBN_SELCHANGE(IDC_COMBO6, &COptionsMouse::OnSettingsChanged)
	ON_CBN_SELCHANGE(IDC_COMBO7, &COptionsMouse::OnSettingsChanged)
	ON_CBN_SELCHANGE(IDC_COMBO8, &COptionsMouse::OnSettingsChanged)
	ON_COMMAND(IDC_CHECK1, &COptionsMouse::OnSettingsChanged)
	ON_COMMAND(IDC_CHECK2, &COptionsMouse::OnSettingsChanged)
	ON_COMMAND(IDC_CHECK3, &COptionsMouse::OnSettingsChanged)
	ON_COMMAND(IDC_BUTTON1, &COptionsMouse::OnRestoreDefaults)
END_MESSAGE_MAP()


COptionsMouse::COptionsMouse() : CPropertyPage{IDD_OPTIONS_MOUSE} { }


void COptionsMouse::DoDataExchange(CDataExchange *pDX)
{
	CPropertyPage::DoDataExchange(pDX);
	DDX_Control(pDX, IDC_LIST1, m_places);
	for(int i = 0; i < Wheel::NumCombinations; i++)
		DDX_Control(pDX, ActionCombos[i], m_combos[i]);
	DDX_Control(pDX, IDC_COMBO6, m_listSpeed);
	DDX_Control(pDX, IDC_COMBO7, m_patternSpeed);
	DDX_Control(pDX, IDC_COMBO8, m_timelineSpeed);
}


BOOL COptionsMouse::OnSetActive()
{
	CMainFrame::m_nLastOptionsPage = OPTIONS_PAGE_MOUSE;
	return CPropertyPage::OnSetActive();
}


BOOL COptionsMouse::OnInitDialog()
{
	CPropertyPage::OnInitDialog();
	const auto &settings = TrackerSettings::Instance();
	for(int i = 0; i < Wheel::NumPlaces; i++)
	{
		const auto place = static_cast<Wheel::Place>(i);
		m_places.AddString(Lang::Tr(Wheel::Info(place).name));
		m_actions[i] = 0;
		for(int c = 0; c < Wheel::NumCombinations; c++)
			m_actions[i] = Wheel::Replace(m_actions[i], static_cast<Wheel::Combination>(c), Wheel::Get(place, static_cast<Wheel::Combination>(c)));
	}
	for(CComboBox *combo : {&m_listSpeed, &m_patternSpeed})
	{
		for(const uint32 lines : Speeds)
		{
			CString text;
			text.Format(_T("%u"), lines);
			combo->SetItemData(combo->AddString(lines ? text : Lang::Tr(_T("As in the system"))), lines);
		}
	}
	for(const uint32 percent : Percents)
	{
		CString text;
		text.Format(_T("%u%%"), percent);
		m_timelineSpeed.SetItemData(m_timelineSpeed.AddString(text), percent);
	}
	ShowSpeed(settings.wheelListLines, settings.wheelPatternLines, settings.wheelTimelineSpeed);
	CheckDlgButton(IDC_CHECK1, settings.wheelChangesValues ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(IDC_CHECK2, settings.timelineOverview ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(IDC_CHECK3, settings.smoothMotion ? BST_CHECKED : BST_UNCHECKED);
	m_places.SetCurSel(0);
	ShowPlace();
	return TRUE;
}


void COptionsMouse::ShowSpeed(uint32 lists, uint32 patterns, uint32 timeline)
{
	Choose(m_listSpeed, lists);
	Choose(m_patternSpeed, patterns);
	Choose(m_timelineSpeed, timeline);
}


void COptionsMouse::ShowPlace()
{
	const int at = std::clamp(m_places.GetCurSel(), 0, Wheel::NumPlaces - 1);
	const auto place = static_cast<Wheel::Place>(at);
	const auto &info = Wheel::Info(place);
	for(int i = 0; i < Wheel::NumCombinations; i++)
	{
		auto &combo = m_combos[i];
		combo.ResetContent();
		for(const auto action : info.actions)
			combo.SetItemData(combo.AddString(Lang::Tr(Wheel::Name(place, action))), static_cast<DWORD_PTR>(action));
		Choose(combo, static_cast<uint32>(Wheel::Unpack(m_actions[at], static_cast<Wheel::Combination>(i))));
	}
	SetDlgItemText(IDC_TEXT1, info.note);
}


void COptionsMouse::OnActionChanged(UINT id)
{
	const int at = std::clamp(m_places.GetCurSel(), 0, Wheel::NumPlaces - 1);
	const int combination = static_cast<int>(std::find(std::begin(ActionCombos), std::end(ActionCombos), static_cast<int>(id)) - std::begin(ActionCombos));
	if(combination >= Wheel::NumCombinations)
		return;
	m_actions[at] = Wheel::Replace(m_actions[at], static_cast<Wheel::Combination>(combination), static_cast<Wheel::Action>(Chosen(m_combos[combination], 0)));
	OnSettingsChanged();
}


void COptionsMouse::OnRestoreDefaults()
{
	for(int i = 0; i < Wheel::NumPlaces; i++)
		m_actions[i] = Wheel::Default(static_cast<Wheel::Place>(i));
	ShowSpeed(0, 0, InitialPercent);
	CheckDlgButton(IDC_CHECK1, BST_CHECKED);
	CheckDlgButton(IDC_CHECK2, BST_CHECKED);
	CheckDlgButton(IDC_CHECK3, BST_CHECKED);
	ShowPlace();
	OnSettingsChanged();
}


void COptionsMouse::OnOK()
{
	auto &settings = TrackerSettings::Instance();
	for(int i = 0; i < Wheel::NumPlaces; i++)
		settings.*(Wheel::Info(static_cast<Wheel::Place>(i)).setting) = m_actions[i];
	settings.wheelListLines = Chosen(m_listSpeed, 0);
	settings.wheelPatternLines = Chosen(m_patternSpeed, 0);
	settings.wheelTimelineSpeed = Chosen(m_timelineSpeed, InitialPercent);
	settings.wheelChangesValues = IsDlgButtonChecked(IDC_CHECK1) != BST_UNCHECKED;
	settings.smoothMotion = IsDlgButtonChecked(IDC_CHECK3) != BST_UNCHECKED;
	settings.timelineOverview = IsDlgButtonChecked(IDC_CHECK2) != BST_UNCHECKED;
	Wheel::Apply();
	// Полоса песни и подсказки таймлайна
	CMainFrame::GetMainFrame()->RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	CPropertyPage::OnOK();
}

OPENMPT_NAMESPACE_END
