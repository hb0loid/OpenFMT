/*
 * PSGInstrDlg.cpp
 * ---------------
 * Purpose: Editor for SN76489 (Sega PSG) synth instruments
 * Notes  : (currently none)
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "../soundlib/ChipSampleIO.h"
#include <sstream>
#include "PSGInstrDlg.h"
#include "RandomKind.h"
#include "resource.h"
#include "UpdateHints.h"
#include "WindowMessages.h"
#include "../soundlib/Sndfile.h"
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

BEGIN_MESSAGE_MAP(PSGInstrDlg, DialogBase)
	ON_WM_MOUSEWHEEL()
	ON_WM_SIZE()
	ON_COMMAND(IDC_PSG_RESETNOISE, &PSGInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_PSG_EASYPITCH, &PSGInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_PSG_FURNACEPITCH, &PSGInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_PSG_PITCHREL, &PSGInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_PSG_RANDOM, &PSGInstrDlg::Randomize)
	ON_CBN_SELCHANGE(IDC_PSG_RANDOMKIND, &PSGInstrDlg::OnRandomKind)
	ON_COMMAND(IDC_PSG_RANDOMMIX, &PSGInstrDlg::OnRandomMix)
	ON_CBN_SELCHANGE(IDC_PSG_LANE, &PSGInstrDlg::ParamsChanged)
	ON_CBN_SELCHANGE(IDC_PSG_AYMODE, &PSGInstrDlg::ParamsChanged)
	ON_CBN_SELCHANGE(IDC_PSG_AYSHAPE, &PSGInstrDlg::ParamsChanged)
	ON_COMMAND(IDC_PSG_AYYM, &PSGInstrDlg::ParamsChanged)
	ON_CONTROL_RANGE(EN_CHANGE, IDC_PSG_SPEED1, IDC_PSG_SPEED1 + PSGPatch::Count - 1, &PSGInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(EN_CHANGE, IDC_PSG_DELAY1, IDC_PSG_DELAY1 + PSGPatch::Count - 1, &PSGInstrDlg::OnFieldChanged)
END_MESSAGE_MAP()


namespace
{
// Пределы значений у макросов разные: громкость это четыре бита, режим шума
// два, а высота и арпеджио ходят в обе стороны.
// Ниже этого строка перестаёт быть редактируемой мышью, но лучше тесная строка,
// чем строка за краем окна.
constexpr int MinRowHeight = 26;
// Выше этого графику уже незачем расти: шестнадцать уровней громкости на сотне
// пикселей это шесть пикселей на шаг, попасть легко, а дальше строки просто
// разъезжаются.
constexpr int MaxRowHeight = 96;

struct MacroRange { int32 low, high; };
constexpr MacroRange MacroRanges[PSGPatch::Count] =
{
	{0, 15},    // громкость
	{-24, 24},  // арпеджио
	{0, 3},     // режим шума
	{-64, 64},  // высота
	{0, 1},     // сброс фазы
};
// У AY: период шума вместо режима, режим голоса вместо сброса фазы.
constexpr MacroRange AYNoiseRange{0, 31}, AYModeRange{0, 7};
// Режимы голоса AY (бит 0 — тон, 1 — шум, 2 — огибающая).
constexpr std::pair<uint8, const TCHAR *> AYModes[] =
{
	{1, _T("Tone")}, {2, _T("Noise")}, {3, _T("Tone+Noise")},
	{5, _T("Env tone")}, {6, _T("Env noise")}, {7, _T("Env tone+noise")}, {4, _T("Env only")},
};
} // namespace


void PSGInstrDlg::DoDataExchange(CDataExchange *pDX)
{
	DialogBase::DoDataExchange(pDX);
	DDX_Control(pDX, IDC_PSG_LANE, m_lane);
}


PSGInstrDlg::PSGInstrDlg(CWnd &parent, const CSoundFile &sndFile)
	: m_parent(parent)
	, m_sndFile(sndFile)
{
	Create(IDD_PSG_PARAMS, &parent);
	CRect rect;
	GetClientRect(rect);
	m_windowSize = rect.BottomRight();
}


PSGInstrDlg::~PSGInstrDlg()
{
	DestroyWindow();
}


BOOL PSGInstrDlg::OnInitDialog()
{
	DialogBase::OnInitDialog();
	static constexpr const TCHAR *lanes[] = {_T("Tone 1"), _T("Tone 2"), _T("Tone 3"), _T("Noise")};
	for(const auto *name : lanes)
		m_lane.AddString(name);
	m_lane.SetCurSel(0);
	RandomSound::FillKinds(*static_cast<CComboBox *>(GetDlgItem(IDC_PSG_RANDOMKIND)));
	for(const auto &[mode, name] : AYModes)
		static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYMODE))->AddString(name);
	{
		auto *shape = static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYSHAPE));
		shape->AddString(_T("keep"));
		for(int i = 0; i < 16; i++)
			shape->AddString(mpt::cfmt::val(i));
	}

	for(int i = 0; i < PSGPatch::Count; i++)
	{
		m_graphs[i].SubclassDlgItem(IDC_PSG_SEQ1 + i, this);
		m_graphs[i].Init(&m_working.macros[i], MacroRanges[i].low, MacroRanges[i].high,
			[this] { ParamsChanged(); });
	}

	CRect client;
	GetClientRect(client);
	m_designed = client.Size();
	const auto remember = [this](int id)
	{
		CRect rect;
		if(const CWnd *wnd = GetDlgItem(id))
		{
			wnd->GetWindowRect(rect);
			ScreenToClient(rect);
			m_designedRects[id] = rect;
		}
	};
	for(int i = 0; i < PSGPatch::Count; i++)
	{
		remember(IDC_PSG_SEQ1 + i);
		remember(IDC_PSG_NAME1 + i);
		remember(IDC_PSG_SPEEDLABEL1 + i);
		remember(IDC_PSG_SPEED1 + i);
		remember(IDC_PSG_DELAYLABEL1 + i);
		remember(IDC_PSG_DELAY1 + i);
	}
	remember(IDC_PSG_GROUP);
	remember(IDC_PSG_PITCHREL);
	remember(IDC_PSG_HINT);
	remember(IDC_PSG_RANDOM);
	remember(IDC_PSG_RANDOMKIND);
	remember(IDC_PSG_RANDOMMIX);

	m_createdSize = m_designed;
	m_createdRects = m_designedRects;
	CRect units(0, 0, 400, 800);
	MapDialogRect(units);
	m_createdUnits = units.Size();
	UpdateMinimumHeight();
	return TRUE;
}


// Окно перешло на экран с другим масштабом: места из ресурсов растут вместе с диалогом.
void PSGInstrDlg::OnDPIChanged()
{
	CRect units(0, 0, 400, 800);
	MapDialogRect(units);
	if(!m_createdRects.empty() && m_createdUnits.cx > 0 && m_createdUnits.cy > 0 && units.Width() > 0 && units.Height() > 0)
	{
		const auto x = [&](int value) { return MulDiv(value, units.Width(), m_createdUnits.cx); };
		const auto y = [&](int value) { return MulDiv(value, units.Height(), m_createdUnits.cy); };
		for(const auto &[id, rect] : m_createdRects)
			m_designedRects[id] = CRect(x(rect.left), y(rect.top), x(rect.right), y(rect.bottom));
		m_designed = m_windowSize = CSize(x(m_createdSize.cx), y(m_createdSize.cy));
		UpdateMinimumHeight();
		LayoutMacros();
	}
	DialogBase::OnDPIChanged();
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CHIPEDITORSIZE);
}


void PSGInstrDlg::UpdateMinimumHeight()
{
	// Минимальный размер нарочно меньше нарисованного в ресурсах: вкладке
	// сэмплов часто достаётся полоса ниже диалога, и тогда нижние строки
	// уезжали за край. Со сжатыми строками видны все пять, а лишнюю высоту
	// раскладка всё равно раздаёт.
	const int footerHeight = m_designed.cy - m_designedRects[IDC_PSG_PITCHREL].top;
	m_minimumHeight = m_designedRects[IDC_PSG_SEQ1].top + MinRowHeight * PSGPatch::Count + footerHeight + 8;
}


void PSGInstrDlg::OnSize(UINT type, int cx, int cy)
{
	DialogBase::OnSize(type, cx, cy);
	LayoutMacros();
}


// Вкладке сэмплов обычно достаётся куда больше места, чем нарисовано в
// ресурсах, и строки по 36 пикселей на шестнадцать уровней громкости означают
// два пикселя на шаг: попасть мышью невозможно. Поэтому строки растягиваются на
// всю доступную высоту, а графики на всю ширину.
void PSGInstrDlg::LayoutMacros()
{
	if(!::IsWindow(m_hWnd) || m_designedRects.empty())
		return;
	CRect client;
	GetClientRect(client);
	const CRect &firstGraph = m_designedRects[IDC_PSG_SEQ1];
	const CRect &footer = m_designedRects[IDC_PSG_PITCHREL];
	const int footerHeight = m_designed.cy - footer.top;
	const int top = firstGraph.top - 8;
	const int bottom = client.Height() - footerHeight - 6;
	const int rowHeight = std::clamp((bottom - top) / PSGPatch::Count, MinRowHeight, MaxRowHeight);
	if(client.Width() < 200)
		return;

	// Поля скорости и задержки держатся правого края.
	const int blockWidth = m_designed.cx - m_designedRects[IDC_PSG_SPEEDLABEL1].left;
	const int graphRight = std::max<int>(client.Width() - blockWidth, firstGraph.left + 60);

	const auto place = [&](int id, int x, int y, int width, int height)
	{
		if(CWnd *wnd = GetDlgItem(id))
			wnd->SetWindowPos(nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
	};
	for(int i = 0; i < PSGPatch::Count; i++)
	{
		const int y = top + 4 + i * rowHeight;
		const int height = rowHeight - 8;
		place(IDC_PSG_SEQ1 + i, firstGraph.left, y, graphRight - firstGraph.left, height);
		const auto centred = [&](int id, int x)
		{
			const CRect &designed = m_designedRects[id];
			place(id, x, y + (height - designed.Height()) / 2, designed.Width(), designed.Height());
		};
		const int speedLabel = graphRight + 8;
		centred(IDC_PSG_SPEEDLABEL1 + i, speedLabel);
		centred(IDC_PSG_SPEED1 + i, speedLabel + m_designedRects[IDC_PSG_SPEEDLABEL1].Width() + 4);
		const int delayLabel = speedLabel + m_designedRects[IDC_PSG_SPEEDLABEL1].Width()
			+ m_designedRects[IDC_PSG_SPEED1].Width() + 12;
		centred(IDC_PSG_DELAYLABEL1 + i, delayLabel);
		centred(IDC_PSG_DELAY1 + i, delayLabel + m_designedRects[IDC_PSG_DELAYLABEL1].Width() + 4);
		centred(IDC_PSG_NAME1 + i, m_designedRects[IDC_PSG_NAME1].left);
	}

	// Рамка кончается сразу под последней строкой.
	const CRect &group = m_designedRects[IDC_PSG_GROUP];
	place(IDC_PSG_GROUP, group.left, group.top, client.Width() - group.left * 2,
		top + 4 + PSGPatch::Count * rowHeight - group.top + 4);
	// Флажок с подсказкой идут сразу под рамкой, а не по низу окна: иначе на
	// развёрнутом окне они уезжали бы от макросов на пол-экрана.
	const int underGroup = top + 4 + PSGPatch::Count * rowHeight + 10;
	const auto underneath = [&](int id)
	{
		const CRect &designed = m_designedRects[id];
		place(id, designed.left, underGroup, designed.Width(), designed.Height());
	};
	underneath(IDC_PSG_PITCHREL);
	underneath(IDC_PSG_HINT);
	underneath(IDC_PSG_RANDOM);
	underneath(IDC_PSG_RANDOMKIND);
	underneath(IDC_PSG_RANDOMMIX);
	Invalidate(TRUE);
}


// Поля и подписи под чип: у AY три голоса, свой режим, форма огибающей и
// разновидность микросхемы, а у SN76489 — флажки шума и шкалы.
void PSGInstrDlg::ShowChip(bool ay)
{
	if(m_shownAY == static_cast<int>(ay))
		return;
	m_shownAY = ay;
	SetDlgItemText(IDC_PSG_TITLE, ay ? _T("AY-3-8910 / SSG") : _T("SN76489 / PSG"));
	m_lane.ResetContent();
	static constexpr const TCHAR *snLanes[] = {_T("Tone 1"), _T("Tone 2"), _T("Tone 3"), _T("Noise")};
	static constexpr const TCHAR *ayLanes[] = {_T("A"), _T("B"), _T("C")};
	if(ay)
	{
		for(const auto *name : ayLanes)
			m_lane.AddString(name);
	} else
	{
		for(const auto *name : snLanes)
			m_lane.AddString(name);
	}
	for(int id : {IDC_PSG_RESETNOISE, IDC_PSG_EASYPITCH, IDC_PSG_FURNACEPITCH})
		GetDlgItem(id)->ShowWindow(ay ? SW_HIDE : SW_SHOW);
	for(int id : {IDC_PSG_AYMODELABEL, IDC_PSG_AYMODE, IDC_PSG_AYSHAPELABEL, IDC_PSG_AYSHAPE, IDC_PSG_AYYM})
		GetDlgItem(id)->ShowWindow(ay ? SW_SHOW : SW_HIDE);
	SetDlgItemText(IDC_PSG_NAME1 + PSGPatch::Duty, ay ? _T("Noise period") : _T("Noise mode"));
	SetDlgItemText(IDC_PSG_NAME1 + PSGPatch::Reset, ay ? _T("Mode") : _T("Phase reset"));
	const MacroRange &duty = ay ? AYNoiseRange : MacroRanges[PSGPatch::Duty];
	const MacroRange &last = ay ? AYModeRange : MacroRanges[PSGPatch::Reset];
	m_graphs[PSGPatch::Duty].Init(&m_working.macros[PSGPatch::Duty], duty.low, duty.high, [this] { ParamsChanged(); });
	m_graphs[PSGPatch::Reset].Init(&Sequence(m_working, PSGPatch::Reset), last.low, last.high, [this] { ParamsChanged(); });
}


void PSGInstrDlg::SetEnabled(bool enabled)
{
	// Как у редактора OPL/YM: только показ и скрытие, без EnableWindow каждому контролу
	// (долго и включает то, что выключено нарочно). Фокус из скрытого уводим сами.
	const bool shown = (GetStyle() & WS_VISIBLE) != 0;
	if(!enabled)
	{
		if(const HWND focus = ::GetFocus(); focus != nullptr && ::IsChild(m_hWnd, focus))
		{
			m_lastFocusItem = focus;
			GetParent()->SetFocus();
		}
		if(shown)
			ShowWindow(SW_HIDE);
		return;
	}
	if(!shown)
		ShowWindow(SW_SHOW);

	// Берём фокус у вида и у рамок вокруг него (смена вкладки), но не у соседних полей:
	// номер сэмпла листают колесом, и поле не должно его терять.
	const HWND focus = ::GetFocus(), view = ::GetParent(m_hWnd);
	if(focus == nullptr || focus == view || ::IsChild(focus, view) || (::IsChild(view, focus) && !::IsChild(m_hWnd, focus)))
	{
		if(::IsChild(m_hWnd, m_lastFocusItem))
			::SetFocus(m_lastFocusItem);
		else
			NextDlgCtrl();
	}
}


void PSGInstrDlg::SetPatch(std::shared_ptr<const PSGPatch> &holder)
{
	if(!holder)
		return;
	if(m_applying)
	{
		// Это отражение нашей же правки: поля трогать нельзя, иначе рисование
		// мышью сбрасывало бы само себя.
		m_patch = &holder;
		return;
	}
	SetRedraw(FALSE);
	m_filling = true;
	m_patch = nullptr;
	m_working = *holder;

	static_cast<CComboBox *>(GetDlgItem(IDC_PSG_RANDOMKIND))->SetCurSel(RandomSound::ChosenKind + 1);
	ShowChip(m_working.ay);
	m_lane.SetCurSel(std::min<int>(m_working.lane, m_working.ay ? 2 : 3));
	if(m_working.ay)
	{
		int sel = 0;
		for(int i = 0; i < static_cast<int>(std::size(AYModes)); i++)
		{
			if(AYModes[i].first == (m_working.ayDefaultMode & 7))
				sel = i;
		}
		static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYMODE))->SetCurSel(sel);
		static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYSHAPE))->SetCurSel(m_working.ayEnvShape < 16 ? m_working.ayEnvShape + 1 : 0);
		CheckDlgButton(IDC_PSG_AYYM, m_working.ayYM ? BST_CHECKED : BST_UNCHECKED);
	}
	CheckDlgButton(IDC_PSG_RESETNOISE, m_working.resetNoise ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(IDC_PSG_EASYPITCH, m_working.easyPitch ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(IDC_PSG_FURNACEPITCH, m_working.furnacePitch ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(IDC_PSG_PITCHREL, m_working.macros[PSGPatch::Pitch].relative ? BST_CHECKED : BST_UNCHECKED);
	for(int i = 0; i < PSGPatch::Count; i++)
	{
		auto &seq = Sequence(m_working, i);
		SetDlgItemInt(IDC_PSG_SPEED1 + i, seq.speed, FALSE);
		SetDlgItemInt(IDC_PSG_DELAY1 + i, seq.delay, FALSE);
		m_graphs[i].SetSequence(&seq);
	}

	m_filling = false;
	m_patch = &holder;
	SetRedraw(TRUE);
	Invalidate(FALSE);
}


void PSGInstrDlg::ParamsChanged()
{
	if(m_filling || m_patch == nullptr || !*m_patch)
		return;

	const PSGPatch &current = **m_patch;
	// Значения макросов правятся прямо в рабочей копии графиками, остальное
	// читается из полей.
	PSGPatch patch = m_working;
	patch.lane = static_cast<uint8>(std::max(0, m_lane.GetCurSel()));
	patch.resetNoise = IsDlgButtonChecked(IDC_PSG_RESETNOISE) != BST_UNCHECKED;
	patch.easyPitch = IsDlgButtonChecked(IDC_PSG_EASYPITCH) != BST_UNCHECKED;
	patch.furnacePitch = IsDlgButtonChecked(IDC_PSG_FURNACEPITCH) != BST_UNCHECKED;
	if(patch.ay)
	{
		patch.lane = std::min<uint8>(patch.lane, 2);
		const int mode = static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYMODE))->GetCurSel();
		if(mode >= 0 && mode < static_cast<int>(std::size(AYModes)))
			patch.ayDefaultMode = AYModes[mode].first;
		const int shape = static_cast<CComboBox *>(GetDlgItem(IDC_PSG_AYSHAPE))->GetCurSel();
		patch.ayEnvShape = (shape > 0) ? static_cast<uint8>(shape - 1) : uint8(0xFF);
		patch.ayYM = IsDlgButtonChecked(IDC_PSG_AYYM) != BST_UNCHECKED;
	}
	for(int i = 0; i < PSGPatch::Count; i++)
	{
		auto &seq = Sequence(patch, i);
		seq.speed = static_cast<uint8>(std::clamp<UINT>(GetDlgItemInt(IDC_PSG_SPEED1 + i, nullptr, FALSE), 1, 255));
		seq.delay = static_cast<uint8>(std::min<UINT>(GetDlgItemInt(IDC_PSG_DELAY1 + i, nullptr, FALSE), 255));
	}
	patch.macros[PSGPatch::Pitch].relative = IsDlgButtonChecked(IDC_PSG_PITCHREL) != BST_UNCHECKED;
	m_working = patch;

	const auto sameSequence = [](const PSGSequence &a, const PSGSequence &b)
	{
		return a.values == b.values && a.loop == b.loop && a.release == b.release
			&& a.speed == b.speed && a.delay == b.delay && a.relative == b.relative
			&& a.instantRelease == b.instantRelease;
	};
	if(patch.lane != current.lane
		|| patch.resetNoise != current.resetNoise
		|| patch.easyPitch != current.easyPitch
		|| patch.furnacePitch != current.furnacePitch
		|| patch.ayDefaultMode != current.ayDefaultMode
		|| patch.ayEnvShape != current.ayEnvShape
		|| patch.ayYM != current.ayYM
		|| !sameSequence(patch.ayMode, current.ayMode)
		|| patch.ayAutoNum != current.ayAutoNum
		|| patch.ayAutoDen != current.ayAutoDen
		|| !std::equal(patch.ayEnvelope.begin(), patch.ayEnvelope.end(), current.ayEnvelope.begin(), sameSequence)
		|| !std::equal(patch.macros.begin(), patch.macros.end(), current.macros.begin(), sameSequence))
	{
		m_applying = true;
		uint32 stroke = 0;
		for(const auto &graph : m_graphs)
			stroke = std::max(stroke, graph.GetStroke());
		if(!stroke || stroke != m_undoStroke)
			m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
		m_undoStroke = stroke;
		*m_patch = std::make_shared<const PSGPatch>(std::move(patch));
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
		m_applying = false;
	}
}


static RandomSound::Voice RandomPSGVoice(PSGPatch patch)
{
	patch.chip = 0;  // The target chip belongs to the song.
	std::ostringstream stream;
	WritePSGPatch(stream, patch);
	const auto bytes = stream.str();
	return RandomSound::Voice(bytes.begin(), bytes.end());
}


RandomSound::Browser PSGInstrDlg::RandomBrowser()
{
	using namespace RandomSound;
	return {m_working.ay ? Engine::AY : Engine::SN, [this]()
	{
		return RandomPSGVoice(m_working);
	}, [this](const Voice &data)
	{
		FileReader file{mpt::as_span(data)};
		auto patch = ReadPSGPatch(file);
		if(!m_patch || !patch || patch->ay != m_working.ay)
			return;
		patch->chip = m_working.chip;
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
		*m_patch = std::move(patch);
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
		SetPatch(*m_patch);
	}};
}


void PSGInstrDlg::Randomize()
{
	using namespace RandomSound;
	const auto &donor = PSGDonors[m_working.ay];
	if(!Ready(donor.has_value()))
		return;
	const uint32 parts = ActiveParts(PSGParts & (PartEnvelopes | PartScheme | PartFrequencies | PartWaves));
	if(m_patch == nullptr || !*m_patch || !parts)
		return;
	Generate(RandomBrowser(), [&]
	{
		PSGPatch patch = m_working;
		if(patch.ay)
		{
			patch.ayMode = {};
			patch.ayEnvelope = {};
			patch.ayAutoNum = patch.ayAutoDen = 0;
		}
		for(auto &seq : patch.macros)
		{
			seq.values.clear();
			seq.loop = seq.release = 255;
			seq.speed = 1;
			seq.delay = 0;
			seq.relative = false;
		}
		auto &random = RandomSound::Random();
		if(CurrentMode == Mode::Hybrid)
		{
			patch.macros = donor->macros;
			patch.ayDefaultMode = donor->ayDefaultMode;
			patch.ayMode = donor->ayMode;
			patch.ayEnvelope = (*donor).ayEnvelope;
			patch.ayAutoNum = (*donor).ayAutoNum;
			patch.ayAutoDen = (*donor).ayAutoDen;
			patch.lane = donor->lane;
		} else if(CurrentMode == Mode::Mutation)
		{
			patch = m_working;
			auto &vol = patch.macros[PSGPatch::Volume];
			if(vol.values.empty())
				vol.values.push_back(15);
			const int scale = Shift(100, 35, 50, 140);
			for(auto &v : vol.values)
				if(v > 0 && v <= 15)
					v = std::clamp((v * scale + 50) / 100, 1, 15);
			const int depth = Shift(100, 60, 40, 160);
			for(auto &v : patch.macros[PSGPatch::Pitch].values)
				if(v && v >= -127 && v <= 127)
					v = std::clamp(static_cast<int>(std::lround(v * depth / 100.0)), -127, 127);
			for(auto &v : patch.macros[PSGPatch::Arpeggio].values)
				if(v && v >= -48 && v <= 48 && Chance(Strength))
					v = Shift(v, 4, -48, 48);
		} else
		{
			const bool noise = patch.ay ? (patch.ayDefaultMode & 3) == 2 : patch.lane == 3;
			const int kind = ChosenKind == Any && noise ? (random.OneIn(2) ? HiHat : Snare) : random.PickKind(ChosenKind);
			PSGPatch other = patch;
			if(ChosenKind == Wild)
				RandomizeWild(patch);
			else
				RandomizeKind(patch, kind);
			if(CurrentMode == Mode::Creative)
			{
				RandomizeKind(other, random.PickKind(Any));
				patch.macros[PSGPatch::Volume] = other.macros[PSGPatch::Volume];
			} else if(CurrentMode == Mode::Experimental)
			{
				RandomizeWild(other);
				patch.macros[PSGPatch::Pitch] = other.macros[PSGPatch::Pitch];
				patch.macros[PSGPatch::Arpeggio] = other.macros[PSGPatch::Arpeggio];
			}
		}

		// Невыбранное в настройках кнопки Random остаётся прежним.
		if(!(parts & RandomSound::PartEnvelopes))
			patch.macros[PSGPatch::Volume] = m_working.macros[PSGPatch::Volume];
		if(!(parts & RandomSound::PartScheme))
			patch.macros[PSGPatch::Arpeggio] = m_working.macros[PSGPatch::Arpeggio];
		if(!(parts & RandomSound::PartFrequencies))
			patch.macros[PSGPatch::Pitch] = m_working.macros[PSGPatch::Pitch];
		if(!(parts & RandomSound::PartWaves))
		{
			patch.macros[PSGPatch::Duty] = m_working.macros[PSGPatch::Duty];
			patch.macros[PSGPatch::Reset] = m_working.macros[PSGPatch::Reset];
			patch.lane = m_working.lane;
			patch.ayDefaultMode = m_working.ayDefaultMode;
			patch.ayMode = m_working.ayMode;
			patch.ayEnvelope = m_working.ayEnvelope;
			patch.ayAutoNum = m_working.ayAutoNum;
			patch.ayAutoDen = m_working.ayAutoDen;
		}

		const auto &volume = patch.macros[PSGPatch::Volume].values;
		if((!volume.empty() && std::none_of(volume.begin(), volume.end(), [](int32 v) { return v > 0; }))
			|| RandomPSGVoice(patch) == RandomPSGVoice(m_working))
			return;
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
		*m_patch = std::make_shared<const PSGPatch>(std::move(patch));
		m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
		// Показать новый патч в полях и графиках.
		SetPatch(*m_patch);
	});
}


void PSGInstrDlg::OnRandomKind()
{
	RandomSound::ChosenKind = static_cast<CComboBox *>(GetDlgItem(IDC_PSG_RANDOMKIND))->GetCurSel() - 1;
	RandomSound::SaveChoices();
}


void PSGInstrDlg::OnRandomMix()
{
	CRect rect;
	GetDlgItem(IDC_PSG_RANDOMMIX)->GetWindowRect(rect);
	ScreenToClient(rect);
	RandomSound::ShowOptions(*this, rect, IDC_PSG_RANDOM, 0, true, [this](bool save)
	{
		auto &slot = RandomSound::PSGDonors[m_working.ay];
		if(save)
			slot = m_working;
		return slot.has_value();
	}, RandomBrowser());
}


// Инструмент выбранного вида: макросы такой длины и формы, как у настоящих
// инструментов SN76489 и AY.
void PSGInstrDlg::RandomizeKind(PSGPatch &patch, int kind)
{
	using namespace RandomSound;
	auto &random = RandomSound::Random();
	// Атака и спад в тиках, уровень удержания в процентах от пика.
	struct Shape { uint8 attackLow, attackHigh, decayLow, decayHigh, sustainLow, sustainHigh; };
	static constexpr Shape Shapes[NumKinds] =
	{
		{0, 0, 2, 10, 40, 100},   // Bass
		{0, 1, 2, 14, 50, 95},    // Lead
		{0, 0, 10, 30, 0, 45},    // Keys
		{0, 0, 18, 45, 0, 0},     // Bell
		{0, 0, 5, 24, 0, 60},     // Guitar
		{1, 3, 3, 10, 70, 90},    // Brass
		{2, 5, 6, 12, 70, 90},    // Woodwind
		{5, 14, 4, 10, 70, 95},   // Strings
		{0, 0, 0, 0, 100, 100},   // Organ
		{0, 0, 4, 12, 0, 0},      // Kick
		{0, 0, 8, 22, 0, 0},      // Snare
		{0, 0, 2, 16, 0, 0},      // Hi-hat
		{0, 0, 6, 16, 0, 0},      // Percussion
		{0, 6, 8, 40, 0, 60},     // Effect
	};
	const Shape &shape = Shapes[kind];
	// Перкуссия бывает трёх видов: барабан с падающим тоном, короткий стук повыше и шумовой удар.
	enum { Drum, Block, Clap };
	const int hit = kind == Percussion ? random.Int(0, 9) : 0, percussion = hit < 5 ? Drum : hit < 8 ? Block : Clap;
	const bool noise = kind == Snare || kind == HiHat || percussion == Clap || (kind == Effect && random.OneIn(3));
	if(patch.ay)
		patch.ayDefaultMode = noise ? uint8(kind == Snare && random.OneIn(2) ? 3 : 2) : uint8(1);
	else if(noise != (patch.lane == 3))
		patch.lane = noise ? uint8(3) : uint8(0);

	auto &vol = patch.macros[PSGPatch::Volume];
	const int peak = random.Int(13, 15), attack = random.Int(shape.attackLow, shape.attackHigh);
	const int decay = percussion == Block ? random.Int(2, 6) : random.Int(shape.decayLow, shape.decayHigh);
	int sustain = peak * random.Int(shape.sustainLow, shape.sustainHigh) / 100;
	if(sustain < 4)
		sustain = 0;
	for(int i = 1; i <= attack; i++)
		vol.values.push_back(peak * i / (attack + 1));
	// Спад у настоящих инструментов сначала быстрый, потом медленный.
	const double curve = 1.0 + random.Int(0, 8) / 10.0;
	for(int i = 0; i <= decay; i++)
		vol.values.push_back(sustain + static_cast<int>(std::lround((peak - sustain) * (decay ? std::pow(1.0 - static_cast<double>(i) / decay, curve) : 1.0))));
	if(sustain > 0)
		vol.loop = static_cast<uint8>(vol.values.size() - 1);

	auto &arp = patch.macros[PSGPatch::Arpeggio];
	if(noise && !patch.ay)
	{
		if(kind != HiHat && random.OneIn(2))
			arp.values = {random.Int(3, 7), 0};
	} else if(kind == Percussion && percussion == Block)
	{
		arp.values = {random.Int(16, 28), random.Int(10, 16)};
	} else if(kind == Kick || kind == Percussion)
	{
		// Высота падает сначала быстро, потом медленно.
		const double depth = kind == Kick ? random.Int(20, 36) : random.Int(6, 16), speed = random.Int(15, 45) / 100.0;
		for(int i = 0; i <= decay; i++)
			arp.values.push_back(-static_cast<int>(std::lround(depth * (1.0 - std::exp(-speed * i)))));
	} else if(kind == Snare)
	{
		for(int i = 0, steps = random.Int(4, 8); i < steps; i++)
			arp.values.push_back(8 - i * 2);
	} else if((kind == Lead && random.OneIn(3)) || (kind == Effect && random.OneIn(2)))
	{
		static constexpr std::array<std::array<int, 3>, 4> chords = {{{0, 4, 7}, {0, 3, 7}, {0, 7, 12}, {0, 5, 7}}};
		const auto &chord = chords[random.Int(0, 3)];
		arp.values.assign(chord.begin(), chord.end());
		arp.loop = 0;
	} else if((kind == Bell || kind == Bass || kind == Keys || kind == Guitar) && random.OneIn(3))
	{
		arp.values = {12, 0};
	} else if(kind == Organ && random.OneIn(2))
	{
		arp.values = {0, 12};
		arp.loop = 0;
	}

	if(noise)
	{
		auto &mode = patch.macros[PSGPatch::Duty];
		if(patch.ay)
			mode.values = {kind == HiHat ? random.Int(0, 3) : kind == Snare ? random.Int(2, 9) : random.Int(0, 31)};
		else
			mode.values = {kind == Effect && random.OneIn(3) ? 0 : 1};  // белый шум, у эффекта изредка периодический
	}

	auto &pitch = patch.macros[PSGPatch::Pitch];
	if(random.HasVibrato(kind))
	{
		const int depth = random.Int(1, 2);
		pitch.values = {0, depth, depth * 2, depth, 0, -depth, -depth * 2, -depth};
		pitch.loop = 0;
		pitch.delay = static_cast<uint8>(random.Int(8, 20));
		pitch.relative = true;
	} else if(kind == Effect && !noise)
	{
		pitch.values.assign(random.Int(6, 30), random.Int(1, 8) * (random.OneIn(2) ? 1 : -1));
		pitch.relative = true;
	}
}


// Всё случайно, вид звука не задан.
void PSGInstrDlg::RandomizeWild(PSGPatch &patch)
{
	const auto rnd = [](int lo, int hi) { return RandomSound::Random().Int(lo, hi); };
	const bool ay = patch.ay;
	const bool noise = ay ? (patch.ayDefaultMode & 3) == 2 : patch.lane == 3;

	// Громкость: короткая атака (не всегда), пик, спад к удержанию. У шума —
	// удар без удержания, как у ударных.
	auto &vol = patch.macros[PSGPatch::Volume];
	const int peak = rnd(12, 15);
	const int attack = rnd(0, 3) == 0 ? rnd(1, 3) : 0;
	for(int i = 1; i <= attack; i++)
		vol.values.push_back(peak * i / (attack + 1));
	const int sustain = noise ? 0 : (rnd(0, 2) == 0 ? 0 : rnd(5, 11));
	const int decay = noise ? rnd(3, 10) : rnd(4, 24);
	for(int i = 0; i <= decay; i++)
		vol.values.push_back(peak + (sustain - peak) * i / decay);
	if(sustain > 0)
		vol.loop = static_cast<uint8>(vol.values.size() - 1);
	vol.speed = static_cast<uint8>(rnd(1, 2));

	// Арпеджио: у тона иногда аккорд по кругу, иногда «щелчок» октавой в начале.
	auto &arp = patch.macros[PSGPatch::Arpeggio];
	static constexpr std::array<std::array<int, 3>, 4> chords = {{{0, 4, 7}, {0, 3, 7}, {0, 7, 12}, {0, 5, 7}}};
	const int arpChoice = rnd(0, 5);
	if(!noise && arpChoice <= 1)
	{
		const auto &chord = chords[rnd(0, 3)];
		arp.values.assign(chord.begin(), chord.end());
		arp.loop = 0;
	} else if(arpChoice == 2)
	{
		arp.values = {12, 0};
	}

	// Режим шума: у шумового канала — случайный, изредка смена после удара.
	// У AY это период шума.
	if(noise)
	{
		auto &mode = patch.macros[PSGPatch::Duty];
		const int top = ay ? 31 : 3;
		mode.values.push_back(rnd(0, top));
		if(rnd(0, 2) == 0)
			mode.values.push_back(rnd(0, top));
	}

	// Высота: иногда вибрато, иногда спад вниз (относительный макрос).
	auto &pitch = patch.macros[PSGPatch::Pitch];
	const int pitchChoice = rnd(0, 5);
	if(pitchChoice == 0)
	{
		const int depth = rnd(1, 3);
		pitch.values = {0, depth, depth * 2, depth, 0, -depth, -depth * 2, -depth};
		pitch.loop = 0;
		pitch.delay = static_cast<uint8>(rnd(4, 12));
		pitch.relative = true;
	} else if(pitchChoice == 1)
	{
		const int step = rnd(1, 4);
		const int steps = rnd(4, 10);
		for(int i = 0; i < steps; i++)
			pitch.values.push_back(-step);
		pitch.relative = true;
	}
}


BOOL PSGInstrDlg::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	if(WheelStep(delta, point))
		return TRUE;
	return DialogBase::OnMouseWheel(flags, delta, point);
}


bool PSGInstrDlg::WheelStep(short delta, CPoint screenPoint)
{
	if(m_patch == nullptr || !delta || !::IsWindow(m_hWnd))
		return false;
	const int step = delta > 0 ? 1 : -1;
	CPoint client = screenPoint;
	ScreenToClient(&client);
	CWnd *child = ChildWindowFromPoint(client, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
	if(child == nullptr || child->m_hWnd == m_hWnd)
		return false;
	const int id = child->GetDlgCtrlID();

	// Над графиком колесо обрабатывает он сам: ему известно, над каким шагом
	// стоит курсор.
	if(id >= IDC_PSG_SEQ1 && id < IDC_PSG_SEQ1 + PSGPatch::Count)
		return m_graphs[id - IDC_PSG_SEQ1].WheelStep(delta, screenPoint);
	if(id >= IDC_PSG_SPEED1 && id < IDC_PSG_SPEED1 + PSGPatch::Count)
	{
		SetDlgItemInt(id, std::clamp(static_cast<int>(GetDlgItemInt(id, nullptr, FALSE)) + step, 1, 255), FALSE);
		return true;
	}
	if(id >= IDC_PSG_DELAY1 && id < IDC_PSG_DELAY1 + PSGPatch::Count)
	{
		SetDlgItemInt(id, std::clamp(static_cast<int>(GetDlgItemInt(id, nullptr, FALSE)) + step, 0, 255), FALSE);
		return true;
	}
	return false;
}

OPENMPT_NAMESPACE_END
