/*
 * OFM8InstrDlg.cpp
 * ----------------
 * Purpose: Editor for OFM8 instruments (OpenFMT's own eight-operator FM synthesizer)
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "OFM8InstrDlg.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Mainfrm.h"
#include "UpdateHints.h"
#include "WindowMessages.h"
#include "../soundlib/OFM8.h"

#include <functional>
#include "RandomKind.h"
#include "../soundlib/FMToOFM8.h"
#include "../soundlib/Sndfile.h"

#include <random>

// GDI+
#include <atlbase.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#include <gdiplus.h>
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT EditId = 100, EnvelopeId = 101;

// Готовые схемы: кого модулирует каждый оператор и кто слышен (бит 0 — оператор 1).
struct Scheme
{
	std::array<uint8, OFM8Patch::Operators> targets;
	uint8 heard;
	const TCHAR *help;
};
constexpr Scheme Schemes[] =
{
	{{0x02, 0, 0x08, 0, 0, 0, 0, 0}, 0x0A, _T("Two pairs, four operators")},
	{{0x02, 0, 0x08, 0, 0x20, 0, 0x80, 0}, 0xAA, _T("Four pairs")},
	{{0x02, 0x04, 0x08, 0, 0x20, 0x40, 0x80, 0}, 0x88, _T("Two chains of four")},
	{{0x02, 0x04, 0, 0x10, 0x20, 0, 0x80, 0}, 0xA4, _T("Two chains of three and a pair")},
	{{0x08, 0x08, 0x08, 0, 0x80, 0x80, 0x80, 0}, 0x88, _T("Three operators change one, twice")},
	{{0x0E, 0, 0, 0, 0xE0, 0, 0, 0}, 0xEE, _T("One operator changes three, twice")},
	{{0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0}, 0x80, _T("One chain of eight")},
	{{0, 0, 0, 0, 0, 0, 0, 0}, 0xFF, _T("All eight are heard, none changes another")},
};
constexpr int NumSchemes = static_cast<int>(std::size(Schemes));
constexpr int SchemeColumns = 2;

// Редактор в единицах диалога: основная часть и Advanced с рамками справа.
constexpr double UnitToText = 0.104;
constexpr int BaseWidth = 410, AdvancedWidth = 606, BaseHeight = 248, AdvancedHeight = 310;

struct RowInfo { const TCHAR *name, *help; };

constexpr RowInfo OperatorRows[] =
{
	{_T("Waveform"), _T("Waveform of the operator")},
	{_T("Pitch"), _T("Whether the operator follows the note or stays at a fixed frequency")},
	{_T("Frequency"), _T("Frequency relative to the note, or the fixed frequency")},
	{_T("Detune"), _T("Detune in cents: the same interval on every note")},
	{_T("Offset"), _T("Frequency added to the note in Hz: the same beating speed on every note")},
	{_T("Volume"), _T("Operator level: loudness of an output operator, modulation strength of a modulator")},
	{_T("Attack"), _T("Attack rate, 255 is instant")},
	{_T("Decay"), _T("Decay rate until the sustain level is reached")},
	{_T("Sustain level"), _T("Level where the decay ends")},
	{_T("Fade"), _T("Fade rate while the note is held after the decay, 0 holds the level")},
	{_T("Release"), _T("Fade rate after the note is released")},
	{_T("Reverb"), _T("Slower release rate used below -18 dB, 0 turns it off")},
	{_T("Rate scale"), _T("How much faster the envelope gets with higher notes")},
	{_T("Level scale"), _T("How much quieter the operator gets with higher notes")},
	{_T("Env. shape"), _T("Repeating envelope (SSG-EG), drawn by the decay")},
	{_T("Env. depth"), _T("Reduces the depth of the envelope")},
	{_T("Vibrato"), _T("The pitch LFO acts on this operator")},
	{_T("Tremolo"), _T("The volume LFO acts on this operator")},
	{_T("Volume sets"), _T("What the channel volume changes: the output of the operator or its level. Cutoff: the level follows the channel cutoff")},
};

constexpr RowInfo VoiceRows[] =
{
	{_T("Voice gain"), _T("Loudness of the whole voice")},
	{_T("Volume curve"), _T("How the channel volume changes the output of the operators")},
	{_T("Synthesis clock"), _T("Affects the character of strong feedback and of very high modulators")},
	{_T("Envelope steps"), _T("Envelope rates change with the note in steps, as on the chips, or smoothly")},
	{_T("Clipping"), _T("Limits the voice to the range of one operator, as on the YM2612")},
	{_T("Pitch LFO"), _T("Waveform of the pitch LFO")},
	{_T("Pitch rate"), _T("Speed of the pitch LFO")},
	{_T("Pitch depth"), _T("Depth of the pitch LFO")},
	{_T("Volume LFO"), _T("Waveform of the volume LFO")},
	{_T("Volume rate"), _T("Speed of the volume LFO")},
	{_T("Volume depth"), _T("Depth of the volume LFO")},
	{_T("LFO restart"), _T("Starts both LFOs again with every note")},
	{_T("LFO commands"), _T("Which chip's LFO commands in the patterns act on this instrument")},
};

constexpr const TCHAR *WaveNames[OFM8Patch::NumWaves] =
{
	_T("Sine"), _T("Half"), _T("Abs"), _T("Pulse"), _T("Even"), _T("Even abs"), _T("Square"), _T("Log saw"),
	_T("Sine ^2"), _T("Half ^2"), _T("Even ^2"), _T("Even abs ^2"), _T("Triangle"), _T("Saw"), _T("Noise"),
};

// Что меняет громкость канала: выход оператора либо его уровень, по закону YM или OPL.
enum VolumeMode { VolumeOutput, VolumeOperator, VolumeOperatorOPL, VolumeCutoff, VolumeCutoffOPL };

int GetVolumeMode(const OFM8Patch::Operator &op)
{
	const bool step = op.volumeLevel == OFM8Patch::VolumeStep;
	if(op.flags & OFM8Patch::OpVolume)
		return step ? VolumeOperator : VolumeOperatorOPL;
	if(op.flags & OFM8Patch::OpCutoff)
		return step ? VolumeCutoff : VolumeCutoffOPL;
	return VolumeOutput;
}

COLORREF Blend(COLORREF a, COLORREF b, int amount)  // amount 0–256
{
	const auto mix = [amount](int x, int y) { return (x * (256 - amount) + y * amount) / 256; };
	return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

CString FormatTime(double seconds)
{
	CString text;
	if(std::isinf(seconds))
		return _T("never");
	if(seconds < 1.0)
		text.Format(_T("%d ms"), mpt::saturate_round<int>(seconds * 1000.0));
	else
		text.Format(_T("%.1f s"), seconds);
	return text;
}

Gdiplus::Color GdipColor(COLORREF c, int alpha = 255)
{
	return Gdiplus::Color(static_cast<BYTE>(alpha), GetRValue(c), GetGValue(c), GetBValue(c));
}

void DrawWave(Gdiplus::Graphics &g, uint8 wave, float x, float y, float width, float height, COLORREF color, float lineWidth)
{
	std::array<Gdiplus::PointF, 65> points;
	for(int i = 0; i <= 64; i++)
		points[i] = Gdiplus::PointF(x + width * i / 64.0f, y - static_cast<float>(OFM8::WaveValue(wave, std::min(i / 64.0, 0.9999))) * height);
	Gdiplus::Pen pen(GdipColor(color), lineWidth);
	pen.SetLineJoin(Gdiplus::LineJoinRound);
	g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
}
}  // namespace


BEGIN_MESSAGE_MAP(OFM8InstrDlg, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONDOWN()
	ON_WM_RBUTTONUP()
	ON_WM_SETCURSOR()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_CAPTURECHANGED()
	ON_EN_KILLFOCUS(EditId, &OFM8InstrDlg::OnEditKillFocus)
END_MESSAGE_MAP()


OFM8InstrDlg::OFM8InstrDlg(CWnd &parent)
	: m_parent{parent}
{
	RandomSound::LoadChoices();
	const CString className = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
	CreateEx(WS_EX_CONTROLPARENT, className, _T("OFM8"), WS_CHILD | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), &parent, 0);
	m_edit.Create(WS_CHILD | WS_BORDER | ES_AUTOHSCROLL | ES_CENTER, CRect(0, 0, 10, 10), this, EditId);
	m_envelope.Create(this, EnvelopeId);
	m_envelope.m_changed = [this](int attack, int decay, int sustain, int sustainRate, int release)
	{
		if(!m_holder)
			return;
		if(!m_envelope.DragContinues())
			PrepareUndo();
		m_undoCell = {};
		auto &op = m_patch.ops[m_selected];
		op.attack = static_cast<uint8>(attack);
		op.decay = static_cast<uint8>(decay);
		op.sustain = static_cast<uint8>(sustain);
		op.sustainRate = static_cast<uint8>(sustainRate);
		op.release = static_cast<uint8>(release);
		Commit();
	};

	// Единица диалога — из высоты шрифта, размеры выходят как у редакторов OPL и YM.
	CClientDC dc(this);
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	m_textHeight = dc.GetTextExtent(_T("Ag")).cy;
	dc.SelectObject(oldFont);
	m_unit = m_textHeight * UnitToText;
}


OFM8InstrDlg::~OFM8InstrDlg()
{
	m_editCell = {};
	DestroyWindow();
}


double OFM8InstrDlg::AttackTime(uint8 rate)
{
	// Атака экспоненциальная: за единицу скорости огибающая проходит 1/16 остатка.
	return rate >= 248 ? 0.0 : RateTime(rate, 16.0 * std::log((1023.0 + 8.5) / 8.5));
}


double OFM8InstrDlg::RateTime(uint8 rate, double units)
{
	constexpr double stepsPerSecond = 53267.0 / 3.0;
	return rate ? units / (OFM8::RateSpeed(rate / 4.0) * stepsPerSecond) : std::numeric_limits<double>::infinity();
}


CSize OFM8InstrDlg::GetPreferredSize() const
{
	return CSize(mpt::saturate_round<int>((m_showAdvanced ? AdvancedWidth : BaseWidth) * m_unit), mpt::saturate_round<int>((m_showAdvanced ? AdvancedHeight : BaseHeight) * m_unit));
}


CSize OFM8InstrDlg::GetMinimumSize() const
{
	return GetPreferredSize();
}


void OFM8InstrDlg::SetEnabled(bool enabled)
{
	const bool shown = (GetStyle() & WS_VISIBLE) != 0;
	if(enabled == shown)
		return;
	if(!enabled)
	{
		// Значение уже могло стать чужим: сэмпл сменился.
		FinishEdit(false);
		m_holder = nullptr;
		m_opMute = nullptr;
	}
	ShowWindow(enabled ? SW_SHOWNA : SW_HIDE);
}


void OFM8InstrDlg::SetPatch(std::shared_ptr<const OFM8Patch> &patch, uint8 &opMute)
{
	if(!patch)
		return;
	const bool other = m_holder != &patch;
	if(other)
	{
		FinishEdit(false);
		if(m_dragging || m_connectFrom >= 0)
			ReleaseCapture();
		m_soloBits = 0;
		m_muteBits = opMute;
		m_undoCell = {};
	}
	m_holder = &patch;
	m_opMute = &opMute;
	if(!(*patch == m_patch))
	{
		m_patch = *patch;
		m_undoCell = {};
	}
	if(other)
		SelectPlaced();
	ShowEnvelope();
	Invalidate(FALSE);
}


void OFM8InstrDlg::ShowEnvelope()
{
	const auto &op = m_patch.ops[m_selected];
	m_envelope.SetOFM8Envelope(op.attack, op.decay, op.sustain, op.sustainRate, op.release);
}


void OFM8InstrDlg::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	FinishEdit(true);
	Layout();
	Invalidate(FALSE);
}


// Сверху схема, под ней — один, выбранный на схеме оператор. Advanced добавляет
// остальные его параметры, а справа — общие для голоса и силу всех связей.
void OFM8InstrDlg::Layout()
{
	CRect client;
	GetClientRect(client);
	const bool more = m_showAdvanced;
	const CSize preferred = GetPreferredSize();
	m_scaleX = std::max(1.0, client.Width() / static_cast<double>(preferred.cx)) * m_unit;
	m_scaleY = std::max(1.0, client.Height() / static_cast<double>(preferred.cy)) * m_unit;
	const auto box = [this](double x, double y, double w, double h)
	{
		return CRect(mpt::saturate_round<int>(x * m_scaleX), mpt::saturate_round<int>(y * m_scaleY), mpt::saturate_round<int>((x + w) * m_scaleX), mpt::saturate_round<int>((y + h) * m_scaleY));
	};
	// Высота полей и кнопок за окном не тянется, как и текст.
	const auto fixed = [this](CRect rect, double height)
	{
		const int pixels = mpt::saturate_round<int>(height * m_unit), top = (rect.top + rect.bottom - pixels) / 2;
		return CRect(rect.left, top, rect.right, top + pixels);
	};
	m_cells.clear();
	const auto button = [&](Kind kind, double x, double y, double w)
	{
		Cell cell;
		cell.kind = kind;
		cell.op = m_selected;
		cell.rect = cell.control = cell.value = fixed(box(x, y, w, 13), 13);
		m_cells.push_back(cell);
	};
	// Подпись, ползунок или поле, значение.
	const auto add = [&](Kind kind, int op, int row, double x, double y, double h, double label, double control, double value)
	{
		Cell cell;
		cell.kind = kind;
		cell.op = op;
		cell.row = row;
		cell.label = kind == Kind::Voice ? VoiceRows[row].name : kind == Kind::Operator ? OperatorRows[row].name : kind == Kind::Pan ? _T("Pan") : _T("Feedback");
		cell.rect = box(x, y, label + control + value, h);
		if(IsToggle(cell))
		{
			cell.style = Style::Check;
			cell.control = cell.value = cell.rect;
		} else if(!Choices(cell).empty())
		{
			cell.style = Style::Choice;
			cell.control = cell.value = fixed(box(x + label, y, control + value, h), 11);
		} else
		{
			cell.style = Style::Slider;
			cell.control = box(x + label, y, control, h);
			cell.value = box(x + label + control, y, value, h);
		}
		m_cells.push_back(cell);
	};

	button(Kind::Random, 6, 5, 36);
	button(Kind::RandomKind, 46, 5, 62);
	m_cells.back().style = Style::Choice;
	button(Kind::RandomMix, 111, 5, 25);
	button(Kind::Init, 141, 5, 36);
	m_graphRect = box(6, 23, 398, 100);

	constexpr int panel = 127, left = 14, right = 208;
	m_operatorFrame = box(6, panel, 398, more ? 170 : 107);
	// Пятнадцать форм волны в два ряда.
	for(int wave = 0; wave < OFM8Patch::NumWaves; wave++)
	{
		Cell cell;
		cell.kind = Kind::Operator;
		cell.op = m_selected;
		cell.row = RowWave;
		cell.style = Style::Wave;
		cell.wave = wave;
		cell.rect = box(left + (wave % 8) * 23.4, panel + 11 + (wave / 8) * 16, 22.4, 15);
		cell.control = cell.value = cell.rect;
		m_cells.push_back(cell);
	}
	const auto wide = [&](Kind kind, int row, int line) { add(kind, m_selected, row, left, panel + 44 + line * 11.5, 11.5, 50, 98, 39); };
	wide(Kind::Operator, RowLevel, 0);
	wide(Kind::Operator, RowRatio, 1);
	wide(Kind::Operator, RowDetune, 2);
	wide(Kind::Input, m_selected, 3);
	button(Kind::Advanced, left, panel + 91, 60);
	button(Kind::Solo, right, panel + 91, 34);
	button(Kind::Mute, right + 37, panel + 91, 34);
	add(Kind::Operator, m_selected, RowFreqMode, right + 86, panel + 91, 13, 30, 72, 0);
	const CRect envelope = box(right, panel + 11, 188, 76);
	m_envelope.SetWindowPos(nullptr, envelope.left, envelope.top, envelope.Width(), envelope.Height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);

	m_voiceFrame = m_linkFrame = CRect(0, 0, 0, 0);
	if(more)
	{
		static constexpr int columns[3][5] =
		{
			{RowAttack, RowDecay, RowSustain, RowSustainRate, RowRelease},
			{RowReverb, RowRateScale, RowBeat, RowLevelScale, RowEnvShape},
			{RowEnvShift, RowVolume, NumRows, RowVibrato, RowTremolo},  // NumRows — место панорамы
		};
		for(int column = 0; column < 3; column++)
		{
			for(int line = 0; line < 5; line++)
			{
				const int row = columns[column][line];
				add(row == NumRows ? Kind::Pan : Kind::Operator, m_selected, row == NumRows ? 0 : row, left + column * 130, panel + 108 + line * 12, 12, 46, 44, 35);
			}
		}
		constexpr int side = 410, width = 190;
		m_voiceFrame = box(side, 19, width, 170);
		for(int row = 0; row < NumVoiceRows; row++)
			add(Kind::Voice, 0, row, side + 8, 30 + row * 12, 12, 55, 72, 48);
		m_linkFrame = box(side, 193, width, 104);
		for(int src = 0; src < Ops; src++)
		{
			for(int op = 0; op <= Ops; op++)
			{
				Cell cell;
				cell.kind = op == Ops ? Kind::Output : Kind::Input;
				cell.op = op == Ops ? src : op;
				cell.row = op == Ops ? 0 : src;
				cell.style = Style::Link;
				cell.rect = box(side + 22 + op * 18 + (op == Ops ? 2 : 0), 212 + src * 10, 18, 10);
				cell.rect.DeflateRect(0, 0, 1, 1);
				cell.control = cell.value = cell.rect;
				m_cells.push_back(cell);
			}
		}
	}
	m_hintRect = box(6, more ? 298 : 236, more ? 590 : 398, 11);
}


OFM8InstrDlg::Cell OFM8InstrDlg::CellAt(CPoint point) const
{
	for(const auto &cell : m_cells)
	{
		if(cell.rect.PtInRect(point))
			return cell;
	}
	return {};
}


// Ползунок. Мелкие расстройки и частоты важнее крупных, поэтому у них шкала
// сгущается к нулю, а отношения и герцы идут по октавам.
static constexpr int RatioLow = 256, RatioOctaves = 7;  // от 0,25 до 32

double OFM8InstrDlg::SliderPosition(const Cell &cell, int value) const
{
	const Range range = GetRange(cell);
	if(cell.kind == Kind::Operator && cell.row == RowRatio)
	{
		if(m_patch.ops[cell.op].flags & OFM8Patch::OpFixed)
			return std::clamp(std::log(std::max(value, 100) / 100.0) / std::log(range.high / 100.0), 0.0, 1.0);
		return std::clamp(std::log2(value / static_cast<double>(RatioLow)) / RatioOctaves, 0.0, 1.0);
	}
	const bool curved = (cell.kind == Kind::Operator && (cell.row == RowDetune || cell.row == RowBeat))
		|| (cell.kind == Kind::Voice && cell.row >= VoicePitchWave);
	double position = 0.0;
	if(range.low < 0)
	{
		const double part = value / static_cast<double>(range.high);
		position = 0.5 + 0.5 * (curved ? std::copysign(std::cbrt(std::abs(part)), part) : part);
	} else
	{
		position = (value - range.low) / static_cast<double>(range.high - range.low);
		if(curved)
			position = std::cbrt(position);
	}
	return std::clamp(range.inverted ? 1.0 - position : position, 0.0, 1.0);
}


int OFM8InstrDlg::SliderValue(const Cell &cell, double position, bool fine) const
{
	const Range range = GetRange(cell);
	position = std::clamp(position, 0.0, 1.0);
	const auto round = [](double value, int step) { return mpt::saturate_round<int>(value / step) * step; };
	if(cell.kind == Kind::Operator && cell.row == RowRatio)
	{
		if(m_patch.ops[cell.op].flags & OFM8Patch::OpFixed)
		{
			const double value = 100.0 * std::pow(range.high / 100.0, position);
			return std::clamp(round(value, fine ? 1 : value < 10000 ? 10 : value < 100000 ? 100 : 1000), range.low, range.high);
		}
		const double value = RatioLow * std::exp2(position * RatioOctaves);
		if(fine)
			return round(value, 8);
		return value < 362 ? 256 : value < 724 ? 512 : std::max(1024, round(value, 512));
	}
	const bool curved = (cell.kind == Kind::Operator && (cell.row == RowDetune || cell.row == RowBeat))
		|| (cell.kind == Kind::Voice && cell.row >= VoicePitchWave);
	if(range.inverted)
		position = 1.0 - position;
	double value = 0.0;
	if(range.low < 0)
	{
		const double part = position * 2.0 - 1.0;
		// Ноль посередине легко поймать.
		if(!fine && std::abs(part) < 0.03)
			return 0;
		value = range.high * (curved ? part * part * part : part);
	} else
	{
		value = range.low + (range.high - range.low) * (curved ? position * position * position : position);
	}
	return std::clamp(round(value, !curved || fine ? 1 : std::abs(value) < 1000 ? 10 : 100), range.low, range.high);
}


CRect OFM8InstrDlg::ThumbRect(const Cell &cell) const
{
	const int width = std::max(5, m_textHeight * 3 / 8), height = std::max(9, m_textHeight * 3 / 4);
	const int x = cell.control.left + mpt::saturate_round<int>(SliderPosition(cell, GetValue(cell)) * (cell.control.Width() - width));
	const int y = cell.control.CenterPoint().y - height / 2;
	return CRect(x, y, x + width, y + height);
}


int OFM8InstrDlg::GetValue(const Cell &cell) const
{
	const auto &op = m_patch.ops[cell.op];
	switch(cell.kind)
	{
	case Kind::RandomKind: return RandomSound::ChosenKind + 1;
	case Kind::Input: return op.input[cell.row];
	case Kind::Output: return op.output;
	case Kind::Pan: return op.pan;
	case Kind::Mute: return (m_muteBits >> cell.op) & 1;
	case Kind::Solo: return (m_soloBits >> cell.op) & 1;
	case Kind::Operator:
		switch(cell.row)
		{
		case RowWave: return op.wave;
		case RowFreqMode: return (op.flags & OFM8Patch::OpFixed) ? 1 : 0;
		case RowRatio: return (op.flags & OFM8Patch::OpFixed) ? static_cast<int>(op.fixedHz) : op.ratio;
		case RowDetune: return op.detune;
		case RowBeat: return op.beat;
		case RowLevel: return op.level;
		case RowAttack: return op.attack;
		case RowDecay: return op.decay;
		case RowSustain: return op.sustain;
		case RowSustainRate: return op.sustainRate;
		case RowRelease: return op.release;
		case RowReverb: return op.reverb;
		case RowRateScale: return op.rateScale;
		case RowLevelScale: return op.levelScale;
		case RowEnvShape: return op.envShape;
		case RowEnvShift: return op.envShift;
		case RowVibrato: return (op.flags & OFM8Patch::OpVibrato) ? 1 : 0;
		case RowTremolo: return (op.flags & OFM8Patch::OpTremolo) ? 1 : 0;
		case RowVolume: return GetVolumeMode(op);
		}
		break;
	case Kind::Voice:
		switch(cell.row)
		{
		case VoiceGain: return m_patch.gain;
		case VoiceVolumeLaw: return m_patch.volumeLaw;
		case VoiceClock: return m_patch.clock;
		case VoiceStepped: return (m_patch.flags & OFM8Patch::SteppedRates) ? 1 : 0;
		case VoiceClip: return (m_patch.flags & OFM8Patch::ClipVoice) ? 1 : 0;
		case VoicePitchWave: return m_patch.pitchLfoWave;
		case VoicePitchRate: return m_patch.pitchLfoRate;
		case VoicePitchDepth: return m_patch.pitchLfoDepth;
		case VoiceAmpWave: return m_patch.ampLfoWave;
		case VoiceAmpRate: return m_patch.ampLfoRate;
		case VoiceAmpDepth: return m_patch.ampLfoDepth;
		case VoiceKeySync: return (m_patch.flags & OFM8Patch::LfoKeySync) ? 1 : 0;
		case VoiceLfoUnits: return (m_patch.flags & OFM8Patch::LfoOPMUnits) ? 1 : 0;
		}
		break;
	default:
		break;
	}
	return 0;
}


void OFM8InstrDlg::StoreValue(const Cell &cell, int value)
{
	auto &op = m_patch.ops[cell.op];
	const auto setFlag = [value](uint8 &flags, uint8 flag) { flags = static_cast<uint8>(value ? (flags | flag) : (flags & ~flag)); };
	const uint8 byte = static_cast<uint8>(value);
	const uint16 word = static_cast<uint16>(value);
	switch(cell.kind)
	{
	case Kind::Input: op.input[cell.row] = byte; break;
	case Kind::Output: op.output = byte; break;
	case Kind::Pan: op.pan = static_cast<int8>(value); break;
	case Kind::Operator:
		switch(cell.row)
		{
		case RowWave: op.wave = byte; break;
		case RowFreqMode: setFlag(op.flags, OFM8Patch::OpFixed); break;
		case RowRatio:
			if(op.flags & OFM8Patch::OpFixed)
				op.fixedHz = static_cast<uint32>(value);
			else
				op.ratio = word;
			break;
		case RowDetune: op.detune = static_cast<int16>(value); break;
		case RowBeat: op.beat = static_cast<int16>(value); break;
		case RowLevel:
			op.level = byte;
			// Закон OPL считает от уровня самого оператора.
			if(op.volumeLevel != OFM8Patch::VolumeStep)
				op.volumeLevel = std::min<uint8>(byte, 63);
			break;
		case RowAttack: op.attack = byte; break;
		case RowDecay: op.decay = byte; break;
		case RowSustain: op.sustain = byte; break;
		case RowSustainRate: op.sustainRate = byte; break;
		case RowRelease: op.release = byte; break;
		case RowReverb: op.reverb = byte; break;
		case RowRateScale: op.rateScale = byte; break;
		case RowLevelScale: op.levelScale = byte; break;
		case RowEnvShape: op.envShape = byte; break;
		case RowEnvShift: op.envShift = byte; break;
		case RowVibrato: setFlag(op.flags, OFM8Patch::OpVibrato); break;
		case RowTremolo: setFlag(op.flags, OFM8Patch::OpTremolo); break;
		case RowVolume:
			op.flags &= static_cast<uint8>(~(OFM8Patch::OpVolume | OFM8Patch::OpCutoff));
			if(value == VolumeOperator || value == VolumeOperatorOPL)
				op.flags |= OFM8Patch::OpVolume;
			else if(value == VolumeCutoff || value == VolumeCutoffOPL)
				op.flags |= OFM8Patch::OpCutoff;
			op.volumeLevel = (value == VolumeOperatorOPL || value == VolumeCutoffOPL) ? std::min<uint8>(op.level, 63) : OFM8Patch::VolumeStep;
			break;
		}
		break;
	case Kind::Voice:
		switch(cell.row)
		{
		case VoiceGain: m_patch.gain = static_cast<int8>(value); break;
		case VoiceVolumeLaw: m_patch.volumeLaw = byte; break;
		case VoiceClock: m_patch.clock = byte; break;
		case VoiceStepped: setFlag(m_patch.flags, OFM8Patch::SteppedRates); break;
		case VoiceClip: setFlag(m_patch.flags, OFM8Patch::ClipVoice); break;
		case VoicePitchWave: m_patch.pitchLfoWave = byte; break;
		case VoicePitchRate: m_patch.pitchLfoRate = word; break;
		case VoicePitchDepth: m_patch.pitchLfoDepth = word; break;
		case VoiceAmpWave: m_patch.ampLfoWave = byte; break;
		case VoiceAmpRate: m_patch.ampLfoRate = word; break;
		case VoiceAmpDepth: m_patch.ampLfoDepth = word; break;
		case VoiceKeySync: setFlag(m_patch.flags, OFM8Patch::LfoKeySync); break;
		case VoiceLfoUnits: setFlag(m_patch.flags, OFM8Patch::LfoOPMUnits); break;
		}
		break;
	default:
		break;
	}
	m_patch.Sanitize();
}


// inverted — в патче ослабление, а на экране громкость: вверх — громче.
OFM8InstrDlg::Range OFM8InstrDlg::GetRange(const Cell &cell) const
{
	switch(cell.kind)
	{
	case Kind::Input:
	case Kind::Output: return {0, OFM8Patch::MaxLevel, false};
	case Kind::Pan: return {-64, 64, false};
	case Kind::Operator:
		switch(cell.row)
		{
		case RowRatio: return (m_patch.ops[cell.op].flags & OFM8Patch::OpFixed) ? Range{0, 2000000, false} : Range{1, 65535, false};
		case RowDetune: return {-12000, 12000, false};
		case RowBeat: return {-32000, 32000, false};
		case RowLevel:
		case RowSustain: return {0, OFM8Patch::MaxLevel, true};
		case RowAttack:
		case RowDecay:
		case RowSustainRate:
		case RowRelease:
		case RowReverb: return {0, 255, false};
		case RowRateScale: return {0, 32, false};
		}
		break;
	case Kind::Voice:
		switch(cell.row)
		{
		case VoiceGain: return {-127, 127, false};
		case VoicePitchRate:
		case VoiceAmpRate: return {0, 20000, false};
		case VoicePitchDepth: return {0, 12000, false};
		case VoiceAmpDepth: return {0, 9600, false};
		}
		break;
	default:
		break;
	}
	return {0, 1, false};
}


OFM8InstrDlg::ChoiceList OFM8InstrDlg::Choices(const Cell &cell)
{
	if(cell.kind == Kind::Operator)
	{
		switch(cell.row)
		{
		case RowWave:
			{
				ChoiceList list;
				for(int i = 0; i < OFM8Patch::NumWaves; i++)
					list.emplace_back(i, WaveNames[i]);
				return list;
			}
		case RowFreqMode: return {{0, _T("Follows the note")}, {1, _T("Fixed")}};
		case RowLevelScale: return {{0, _T("Off")}, {2, _T("1.5 dB/oct")}, {1, _T("3 dB/oct")}, {3, _T("6 dB/oct")}};
		case RowEnvShape: return {{0, _T("Off")}, {8, _T("\\\\\\\\")}, {9, _T("\\___")}, {10, _T("\\/\\/")}, {11, _T("\\---")}, {12, _T("////")}, {13, _T("/---")}, {14, _T("/\\/\\")}, {15, _T("/___")}};
		case RowEnvShift: return {{0, _T("Full")}, {1, _T("1/2")}, {2, _T("1/4")}, {3, _T("1/8")}};
		case RowVolume: return {{VolumeOutput, _T("Output")}, {VolumeOperator, _T("Level")}, {VolumeOperatorOPL, _T("Level OPL")}, {VolumeCutoff, _T("Cutoff")}, {VolumeCutoffOPL, _T("Cutoff OPL")}};
		}
	} else if(cell.kind == Kind::Voice)
	{
		switch(cell.row)
		{
		case VoiceVolumeLaw: return {{OFM8Patch::VolumeYM, _T("YM")}, {OFM8Patch::VolumeOPL, _T("OPL")}, {OFM8Patch::VolumeLinear, _T("Linear")}};
		case VoiceClock: return {{OFM8Patch::ClockYM2612, _T("YM2612, 53.3 kHz")}, {OFM8Patch::ClockYM2151, _T("YM2151, 55.9 kHz")}, {OFM8Patch::ClockOPL3, _T("OPL3, 49.7 kHz")}};
		case VoicePitchWave:
		case VoiceAmpWave: return {{OFM8Patch::LfoTriangle, _T("Triangle")}, {OFM8Patch::LfoSaw, _T("Saw")}, {OFM8Patch::LfoSquare, _T("Square")}, {OFM8Patch::LfoNoise, _T("Random")}, {OFM8Patch::LfoSine, _T("Sine")}};
		case VoiceLfoUnits: return {{0, _T("YM2612")}, {1, _T("YM2151")}};
		}
	}
	return {};
}


bool OFM8InstrDlg::IsToggle(const Cell &cell)
{
	return (cell.kind == Kind::Operator && (cell.row == RowVibrato || cell.row == RowTremolo))
		|| (cell.kind == Kind::Voice && (cell.row == VoiceStepped || cell.row == VoiceClip || cell.row == VoiceKeySync));
}


// Шаг протягивания и колеса: обычный — по осмысленным значениям, с Shift — мелкий.
int OFM8InstrDlg::StepValue(const Cell &cell, int steps, bool fine) const
{
	int value = GetValue(cell);
	const Range range = GetRange(cell);
	if(range.inverted)
		steps = -steps;
	int step = 1;
	if(cell.kind == Kind::Operator)
	{
		switch(cell.row)
		{
		case RowRatio:
			if(m_patch.ops[cell.op].flags & OFM8Patch::OpFixed)
			{
				// Частота — полутонами, мелко — по пять центов.
				const double scaled = std::max(value, 100) * std::exp2(steps / (fine ? 240.0 : 12.0));
				return std::clamp(mpt::saturate_round<int>(scaled), range.low, range.high);
			}
			if(fine)
				return std::clamp(value + steps * 8, range.low, range.high);
			// Выше единицы — через 0,5, ниже — вдвое.
			for(int i = 0; i < std::abs(steps); i++)
			{
				if(steps > 0)
					value = value < 1024 ? std::min(value * 2, 1024) : (value / 512 + 1) * 512;
				else
					value = value <= 1024 ? std::max(value / 2, 64) : (value - 1) / 512 * 512;
			}
			return std::clamp(value, range.low, range.high);
		case RowDetune: step = fine ? 10 : 100; break;
		case RowBeat: step = fine ? 1 : 10; break;
		case RowAttack:
		case RowDecay:
		case RowSustainRate:
		case RowRelease:
		case RowReverb: step = fine ? 1 : 4; break;
		}
	} else if(cell.kind == Kind::Voice)
	{
		switch(cell.row)
		{
		case VoiceGain: step = fine ? 1 : 2; break;
		case VoicePitchRate:
		case VoiceAmpRate: step = fine ? 1 : value < 1000 ? 10 : 100; break;
		case VoicePitchDepth: step = fine ? 1 : value < 500 ? 10 : 100; break;
		case VoiceAmpDepth: step = fine ? 10 : 50; break;
		}
	}
	return std::clamp(value + steps * step, range.low, range.high);
}


CString OFM8InstrDlg::ValueText(const Cell &cell) const
{
	const int value = GetValue(cell);
	if(cell.kind == Kind::RandomKind)
		return RandomSound::KindText(value);
	for(const auto &[id, name] : Choices(cell))
	{
		if(id == value)
			return name;
	}
	if(IsToggle(cell))
		return value ? _T("On") : _T("Off");
	CString text;
	const auto &op = m_patch.ops[cell.op];
	switch(cell.kind)
	{
	case Kind::Mute: return _T("Mute");
	case Kind::Solo: return _T("Solo");
	case Kind::Random: return _T("Random");
	case Kind::RandomMix: return _T("Mix");
	case Kind::Init: return _T("Init");
	case Kind::Advanced: return _T("Advanced");
	case Kind::Input:
	case Kind::Output:
		if(value)
			text.Format(_T("%d"), value);
		else if(cell.style == Style::Slider)
			return _T("Off");
		return text;
	case Kind::Pan:
		if(!value)
			return _T("C");
		text.Format(value < 0 ? _T("L%d") : _T("R%d"), std::abs(value));
		return text;
	case Kind::Operator:
		switch(cell.row)
		{
		case RowRatio:
			if(m_patch.ops[cell.op].flags & OFM8Patch::OpFixed)
				text.Format(value >= 100000 ? _T("%.0f Hz") : _T("%.1f Hz"), value / 100.0);
			else
				text.Format(value % 64 == 0 ? _T("x%.6g") : _T("x%.3f"), value / static_cast<double>(OFM8Patch::RatioUnity));
			return text;
		case RowDetune:
		case RowBeat:
			if(!value)
				return _T("0");
			text.Format(cell.row == RowDetune ? _T("%+.5g c") : _T("%+.5g Hz"), value / 100.0);
			return text;
		case RowLevel:
		case RowSustain:
			if(value >= OFM8Patch::MaxLevel)
				return _T("Off");
			text.Format(_T("%.5g dB"), value ? value * -0.75 : 0.0);
			return text;
		case RowAttack: return FormatTime(AttackTime(op.attack));
		case RowDecay: return value ? FormatTime(RateTime(op.decay, std::min(op.sustain * 8.0, 1023.0))) : CString(_T("holds"));
		case RowSustainRate: return value ? FormatTime(RateTime(op.sustainRate, 1023.0)) : CString(_T("holds"));
		case RowRelease: return FormatTime(RateTime(op.release, std::max(1023.0 - op.sustain * 8.0, 0.0)));
		case RowReverb: return value ? FormatTime(RateTime(op.reverb, 1023.0)) : CString(_T("Off"));
		}
		break;
	case Kind::Voice:
		switch(cell.row)
		{
		case VoiceGain: text.Format(value ? _T("%+.5g dB") : _T("%.5g dB"), value * 0.25); return text;
		case VoicePitchRate:
		case VoiceAmpRate: text.Format(_T("%.2f Hz"), value / 100.0); return text;
		case VoicePitchDepth: text.Format(_T("%.5g cents"), value / 10.0); return text;
		case VoiceAmpDepth: text.Format(_T("%.5g dB"), value / 100.0); return text;
		}
		break;
	default:
		break;
	}
	text.Format(_T("%d"), value);
	return text;
}


CString OFM8InstrDlg::HintText(const Cell &cell) const
{
	CString text;
	const int value = GetValue(cell);
	switch(cell.kind)
	{
	case Kind::Operator:
		text.Format(_T("Operator %d. %s"), cell.op + 1, OperatorRows[cell.row].help);
		if(cell.style == Style::Wave)
			text.Format(_T("Waveform: %s"), WaveNames[cell.wave]);
		else if(cell.row == RowAttack || cell.row == RowDecay || cell.row == RowSustainRate || cell.row == RowRelease || cell.row == RowReverb)
			text.AppendFormat(_T(". Rate %d of 255"), value);
		return text;
	case Kind::Voice: return VoiceRows[cell.row].help;
	case Kind::Input:
		if(cell.op == cell.row)
			text.Format(_T("Feedback of operator %d"), cell.op + 1);
		else
			text.Format(_T("Operator %d modulates operator %d"), cell.row + 1, cell.op + 1);
		break;
	case Kind::Output: text.Format(_T("How loud operator %d is heard"), cell.op + 1); break;
	case Kind::Pan: text.Format(_T("Panning of operator %d"), cell.op + 1); return text;
	case Kind::Mute: text.Format(_T("Mute operator %d while listening (not saved)"), cell.op + 1); return text;
	case Kind::Solo: text.Format(_T("Hear only operator %d and other soloed ones (not saved)"), cell.op + 1); return text;
	case Kind::Advanced: return _T("Show every setting of the operator, the settings of the whole voice and the strength of all links");
	case Kind::Random: return _T("Random instrument (undo with Ctrl+Z)");
	case Kind::RandomKind: return _T("What the Random button makes. The kinds are modelled on real instruments, \"Anything goes\" is pure chance.");
	case Kind::RandomMix: return RandomSound::MixTooltip;
	case Kind::Init: return _T("Start over with a simple voice (undo with Ctrl+Z)");
	default: return _T("Drag a slider or turn the wheel over it, Shift: fine steps. Double-click: type a number. Right-click: reset.");
	}
	if(value)
		text.AppendFormat(_T(": %.5g dB"), value == OFM8Patch::MaxLevel ? 0.0 : (OFM8Patch::MaxLevel - value) * -0.75);
	else
		text += _T(": off");
	return text;
}


bool OFM8InstrDlg::ParseText(const Cell &cell, CString text, int &value) const
{
	text.Replace(_T(','), _T('.'));
	TCHAR *end = nullptr;
	const double number = _tcstod(text, &end);
	if(end == text.GetString())
		return false;
	double unit = 1.0;
	if(cell.kind == Kind::Operator)
	{
		switch(cell.row)
		{
		case RowRatio: unit = (m_patch.ops[cell.op].flags & OFM8Patch::OpFixed) ? 100.0 : OFM8Patch::RatioUnity; break;
		case RowDetune:
		case RowBeat: unit = 100.0; break;
		// Ослабление: знак можно не писать.
		case RowLevel:
		case RowSustain: unit = (number < 0.0 ? -1.0 : 1.0) / 0.75; break;
		}
	} else if(cell.kind == Kind::Voice)
	{
		switch(cell.row)
		{
		case VoiceGain: unit = 4.0; break;
		case VoicePitchDepth: unit = 10.0; break;
		default: unit = 100.0; break;
		}
	}
	const Range range = GetRange(cell);
	value = std::clamp(mpt::saturate_round<int>(number * unit), range.low, range.high);
	return true;
}


// Схема: место каждого оператора и пути связей. Столбцы считаются от выхода,
// ряды — так, чтобы связи были короче и меньше пересекались.
struct OFM8InstrDlg::Graph
{
	struct Edge
	{
		int from = 0, to = -1;  // −1 — на выход
		bool back = false;      // Замыкает петлю: идёт понизу
		std::vector<double> via;  // ряды в промежуточных столбцах, от from к to
	};
	std::array<int, Ops> column{};  // 0 — у выхода
	std::array<double, Ops> row{};
	int columns = 1;
	double rows = 1.0;
	uint8 placed = 0;
	std::vector<Edge> edges;
};


OFM8InstrDlg::Graph OFM8InstrDlg::Arrange(const std::array<uint8, Ops> &allTargets, uint8 heard)
{
	Graph graph;
	uint8 placed = heard;
	for(uint8 previous = 0; previous != placed;)
	{
		previous = placed;
		for(int op = 0; op < Ops; op++)
		{
			if(allTargets[op] & placed)
				placed |= static_cast<uint8>(1u << op);
		}
	}
	graph.placed = placed;
	if(!placed)
		return graph;
	const auto isPlaced = [placed](int op) { return ((placed >> op) & 1) != 0; };

	// Столбец — самый длинный путь до выхода; связь, замыкающая круг, не в счёт.
	std::array<int, Ops> state{};
	const std::function<void(int)> visit = [&](int op)
	{
		state[op] = 1;
		for(int to = 0; to < Ops; to++)
		{
			if(to == op || !isPlaced(to) || !((allTargets[op] >> to) & 1))
				continue;
			Graph::Edge edge;
			edge.from = op;
			edge.to = to;
			edge.back = state[to] == 1;
			if(!state[to])
				visit(to);
			if(!edge.back)
				graph.column[op] = std::max(graph.column[op], graph.column[to] + 1);
			graph.edges.push_back(edge);
		}
		state[op] = 2;
	};
	for(int op = 0; op < Ops; op++)
	{
		if(isPlaced(op) && !state[op])
			visit(op);
		if(isPlaced(op))
			graph.columns = std::max(graph.columns, graph.column[op] + 1);
		if((heard >> op) & 1)
		{
			Graph::Edge edge;
			edge.from = op;
			graph.edges.push_back(edge);
		}
	}

	// Связь через несколько столбцов занимает в каждом своё место.
	struct Node
	{
		double row = 0.0;
		std::vector<int> left, right;  // соседи
	};
	std::vector<Node> nodes(Ops);
	std::vector<std::vector<int>> columns(graph.columns);
	for(int op = 0; op < Ops; op++)
	{
		if(isPlaced(op))
			columns[graph.column[op]].push_back(op);
	}
	std::vector<std::vector<int>> paths(graph.edges.size());
	for(size_t i = 0; i < graph.edges.size(); i++)
	{
		const auto &edge = graph.edges[i];
		if(edge.back)
			continue;
		int last = edge.from;
		for(int column = graph.column[edge.from] - 1; column > (edge.to < 0 ? -1 : graph.column[edge.to]); column--)
		{
			const int node = static_cast<int>(nodes.size());
			nodes.emplace_back();
			columns[column].push_back(node);
			paths[i].push_back(node);
			nodes[last].right.push_back(node);
			nodes[node].left.push_back(last);
			last = node;
		}
		if(edge.to >= 0)
		{
			nodes[last].right.push_back(edge.to);
			nodes[edge.to].left.push_back(last);
		}
	}
	const auto average = [&nodes](int node, bool left, bool right)
	{
		double sum = 0.0;
		int count = 0;
		for(const auto *side : {left ? &nodes[node].left : nullptr, right ? &nodes[node].right : nullptr})
		{
			if(!side)
				continue;
			for(const int other : *side)
				sum += nodes[other].row;
			count += static_cast<int>(side->size());
		}
		return count ? sum / count : nodes[node].row;
	};
	const auto spread = [&nodes](const std::vector<int> &column)
	{
		for(size_t i = 0; i < column.size(); i++)
			nodes[column[i]].row = i - (column.size() - 1) / 2.0;
	};
	for(const auto &column : columns)
		spread(column);
	for(int pass = 0; pass < 6; pass++)
	{
		for(int i = 0; i < graph.columns; i++)
		{
			const bool fromOutput = !(pass & 1);
			auto &column = columns[fromOutput ? i : graph.columns - 1 - i];
			std::vector<std::pair<double, int>> order;
			for(const int node : column)
				order.emplace_back(average(node, !fromOutput, fromOutput), node);
			std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first < b.first - 1e-6; });
			for(size_t k = 0; k < order.size(); k++)
				column[k] = order[k].second;
			spread(column);
		}
	}
	// Каждый — напротив соседей, но не ближе ряда друг к другу.
	for(int pass = 0; pass < 30; pass++)
	{
		for(int i = 0; i < graph.columns; i++)
		{
			const auto &column = columns[(pass & 1) ? graph.columns - 1 - i : i];
			std::vector<std::pair<double, int>> groups;  // сумма желаемых мест, сколько операторов
			for(size_t k = 0; k < column.size(); k++)
			{
				groups.emplace_back(average(column[k], true, true) - static_cast<double>(k), 1);
				while(groups.size() > 1 && groups[groups.size() - 2].first / groups[groups.size() - 2].second > groups.back().first / groups.back().second)
				{
					const auto group = groups.back();
					groups.pop_back();
					groups.back().first += group.first;
					groups.back().second += group.second;
				}
			}
			size_t k = 0;
			for(const auto &[sum, count] : groups)
			{
				for(int n = 0; n < count; n++, k++)
					nodes[column[k]].row = sum / count + static_cast<double>(k);
			}
		}
	}
	double top = DBL_MAX, bottom = -DBL_MAX;
	for(const auto &column : columns)
	{
		for(const int node : column)
		{
			top = std::min(top, nodes[node].row);
			bottom = std::max(bottom, nodes[node].row);
		}
	}
	graph.rows = bottom - top + 1.0;
	for(int op = 0; op < Ops; op++)
		graph.row[op] = nodes[op].row - top;
	for(size_t i = 0; i < graph.edges.size(); i++)
	{
		for(const int node : paths[i])
			graph.edges[i].via.push_back(nodes[node].row - top);
	}
	return graph;
}


std::array<uint8, OFM8InstrDlg::Ops> OFM8InstrDlg::Targets() const
{
	std::array<uint8, Ops> targets{};
	for(int from = 0; from < Ops; from++)
	{
		for(int to = 0; to < Ops; to++)
		{
			if(from != to && m_patch.ops[to].input[from])
				targets[from] |= static_cast<uint8>(1u << to);
		}
	}
	return targets;
}


uint8 OFM8InstrDlg::HeardMask() const
{
	uint8 heard = 0;
	for(int op = 0; op < Ops; op++)
	{
		if(m_patch.ops[op].output)
			heard |= static_cast<uint8>(1u << op);
	}
	return heard;
}


uint8 OFM8InstrDlg::PlacedMask() const
{
	return Arrange(Targets(), HeardMask()).placed;
}


int OFM8InstrDlg::CurrentScheme() const
{
	const auto targets = Targets();
	const uint8 heard = HeardMask();
	for(int i = 0; i < NumSchemes; i++)
	{
		if(targets == Schemes[i].targets && heard == Schemes[i].heard)
			return i;
	}
	return -1;
}


struct OFM8InstrDlg::Geometry
{
	Graph graph;
	double nodeW = 0.0, nodeH = 0.0, columnStep = 0.0, rowStep = 0.0, left = 0.0, top = 0.0;
	std::array<Gdiplus::PointF, Ops> node;  // середины
	Gdiplus::RectF out;
	std::array<CRect, NumSchemes> scheme;

	float ColumnX(int column) const { return static_cast<float>(left + (graph.columns - 1 - column) * columnStep + nodeW / 2.0); }
	float RowY(double row) const { return static_cast<float>(top + (row + 0.5) * rowStep); }
	int NodeAt(CPoint point) const
	{
		for(int op = 0; op < Ops; op++)
		{
			if(std::abs(point.x - node[op].X) <= nodeW / 2.0 && std::abs(point.y - node[op].Y) <= nodeH / 2.0)
				return op;
		}
		return -1;
	}
	int SchemeAt(CPoint point) const
	{
		for(int i = 0; i < NumSchemes; i++)
		{
			if(scheme[i].PtInRect(point))
				return i;
		}
		return -1;
	}
};


OFM8InstrDlg::Geometry OFM8InstrDlg::GetGeometry() const
{
	Geometry g;
	g.graph = Arrange(Targets(), HeardMask());
	const CRect &rect = m_graphRect;
	const int margin = m_textHeight / 2, gap = 4;
	const int top = rect.top + margin, bottom = rect.bottom - m_textHeight - margin;
	constexpr int schemeRows = (NumSchemes + SchemeColumns - 1) / SchemeColumns;
	const int cellH = (bottom - top - gap * (schemeRows - 1)) / schemeRows, cellW = std::clamp(rect.Width() / 10, m_textHeight * 4, std::max(m_textHeight * 4, cellH * 2));
	const int schemesLeft = rect.right - margin - SchemeColumns * cellW - (SchemeColumns - 1) * gap;
	for(int i = 0; i < NumSchemes; i++)
		g.scheme[i] = CRect(CPoint(schemesLeft + (i % SchemeColumns) * (cellW + gap), top + (i / SchemeColumns) * (cellH + gap)), CSize(cellW, cellH));

	const double outW = m_textHeight * 3.0, left = rect.left + margin, right = schemesLeft - m_textHeight * 1.5;
	const int unused = Ops - static_cast<int>(std::popcount(g.graph.placed));
	// Незанятые операторы — столбцом у левого края.
	const double columns = std::max(g.graph.columns, 4) + (unused ? 1.2 : 0.0);
	g.columnStep = std::min((right - left - outW) / columns, m_textHeight * 8.0);
	const double loop = m_textHeight * 0.8;  // петля обратной связи у верхнего ряда
	const double height = bottom - top - loop, rows = std::max({g.graph.rows, static_cast<double>(unused), 3.0});
	g.rowStep = std::min(height / rows, m_textHeight * 4.0);
	g.nodeW = std::min(g.columnStep * 0.64, m_textHeight * 6.0);
	g.nodeH = std::min(g.rowStep * (g.rowStep < m_textHeight * 1.25 ? 0.86 : 0.7), m_textHeight * 2.4);
	const double middle = top + loop + height / 2.0;
	const double total = columns * g.columnStep + outW, x0 = left + std::max(0.0, (right - left - total) / 2.0);
	g.out = Gdiplus::RectF(static_cast<float>(x0 + columns * g.columnStep), static_cast<float>(middle - m_textHeight), static_cast<float>(outW), m_textHeight * 2.0f);
	g.left = g.out.X - g.graph.columns * g.columnStep;
	g.top = middle - g.graph.rows * g.rowStep / 2.0;
	for(int op = 0, index = 0; op < Ops; op++)
	{
		if((g.graph.placed >> op) & 1)
			g.node[op] = Gdiplus::PointF(g.ColumnX(g.graph.column[op]), g.RowY(g.graph.row[op]));
		else
			g.node[op] = Gdiplus::PointF(static_cast<float>(left + g.nodeW / 2.0), static_cast<float>(middle + (index++ - (unused - 1) / 2.0) * g.rowStep));
	}
	return g;
}


void OFM8InstrDlg::PaintGraph(CDC &dc)
{
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT),
		frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	dc.FillSolidRect(m_graphRect, back);
	const Geometry geo = GetGeometry();
	const uint8 heardMask = HeardMask(), mutedMask = MutedMask(), usedMask = m_patch.UsedMask();
	const int scheme = CurrentScheme();
	const float unit = static_cast<float>(std::max(m_textHeight / 11.0, 1.0));
	const float halfW = static_cast<float>(geo.nodeW / 2), halfH = static_cast<float>(geo.nodeH / 2);
	{
		Gdiplus::Graphics g(dc.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		g.SetClip(Gdiplus::RectF(static_cast<float>(m_graphRect.left), static_cast<float>(m_graphRect.top), static_cast<float>(m_graphRect.Width()), static_cast<float>(m_graphRect.Height())));
		const float outY = geo.out.Y + geo.out.Height / 2;
		Gdiplus::AdjustableArrowCap cap(4.0f, 4.0f);
		for(const auto &edge : geo.graph.edges)
		{
			const auto &from = geo.node[edge.from];
			// Слабая связь тоньше.
			const int amount = edge.to < 0 ? m_patch.ops[edge.from].output : m_patch.ops[edge.to].input[edge.from];
			const bool silent = !((usedMask >> edge.from) & 1) || ((mutedMask >> edge.from) & 1);
			Gdiplus::Pen pen(GdipColor(silent ? frame : edge.to < 0 ? accent : dim), unit * (0.7f + 0.8f * amount / OFM8Patch::MaxLevel));
			if(edge.to >= 0)
				pen.SetCustomEndCap(&cap);
			Gdiplus::GraphicsPath path;
			if(edge.back)
			{
				const auto &to = geo.node[edge.to];
				const float y = std::max(from.Y, to.Y) + halfH + static_cast<float>((geo.rowStep - geo.nodeH) * 0.9);
				path.AddBezier(from.X, from.Y + halfH, from.X, y, to.X, y, to.X, to.Y + halfH + unit);
				g.DrawPath(&pen, &path);
				continue;
			}
			float x = from.X + halfW, y = from.Y;
			const auto curve = [&](float toX, float toY)
			{
				const float bend = (toX - x) / 2;
				path.AddBezier(x, y, x + bend, y, toX - bend, toY, toX, toY);
				x = toX;
				y = toY;
			};
			for(size_t i = 0; i < edge.via.size(); i++)
			{
				const float middle = geo.ColumnX(geo.graph.column[edge.from] - 1 - static_cast<int>(i));
				curve(middle - halfW, geo.RowY(edge.via[i]));
				curve(middle + halfW, geo.RowY(edge.via[i]));
			}
			if(edge.to < 0)
				curve(geo.out.X, outY);
			else
				curve(geo.node[edge.to].X - halfW - unit, geo.node[edge.to].Y);
			g.DrawPath(&pen, &path);
		}
		Gdiplus::SolidBrush backBrush(GdipColor(back)), accentFill(GdipColor(accent, 50)), plainFill(GdipColor(text, 14)), loopBrush(GdipColor(dim));
		const int target = m_connecting ? geo.NodeAt(m_connectPoint) : -1;
		for(int op = 0; op < Ops; op++)
		{
			const auto &node = geo.node[op];
			const bool placed = (geo.graph.placed >> op) & 1, muted = placed && ((mutedMask >> op) & 1), silent = placed && !((usedMask >> op) & 1);
			const bool heard = ((heardMask >> op) & 1) && !muted && !silent, selected = op == m_selected;
			if(m_patch.ops[op].input[op] && placed)
			{
				// Обратная связь — петля над оператором.
				const float w = halfW * 0.5f, y = node.Y - halfH, h = std::min(m_textHeight * 0.8f, static_cast<float>(geo.rowStep - geo.nodeH) * 0.8f), head = std::min(unit * 3.0f, h * 0.45f), tip = y - unit * 0.5f;
				const Gdiplus::PointF loop[4] = {{node.X + w, y}, {node.X + w, y - h}, {node.X - w, y - h}, {node.X - w, tip - head}};
				Gdiplus::Pen loopPen(GdipColor(dim), unit * 1.2f);
				loopPen.SetLineJoin(Gdiplus::LineJoinRound);
				g.DrawLines(&loopPen, loop, 4);
				const Gdiplus::PointF arrow[3] = {{node.X - w, tip}, {node.X - w - head, tip - head * 1.4f}, {node.X - w + head, tip - head * 1.4f}};
				g.FillPolygon(&loopBrush, arrow, 3);
			}
			const Gdiplus::RectF box(node.X - halfW, node.Y - halfH, halfW * 2, halfH * 2);
			g.FillRectangle(&backBrush, box);
			if(placed)
				g.FillRectangle(heard ? &accentFill : &plainFill, box);
			const bool picked = selected || (op == target && op != m_connectFrom);
			Gdiplus::Pen border(GdipColor(selected ? text : heard || picked ? accent : placed ? dim : frame), picked ? unit * 2.2f : unit);
			if(!placed)
				border.SetDashStyle(Gdiplus::DashStyleDash);
			g.DrawRectangle(&border, box);
			DrawWave(g, m_patch.ops[op].wave, box.X + box.Width * 0.42f, node.Y, box.Width * 0.46f, halfH * 0.55f, muted || silent || !placed ? frame : heard ? accent : text, unit * 1.3f);
			if(muted)
				g.DrawLine(&border, box.X, box.Y + box.Height, box.X + box.Width, box.Y);
		}
		Gdiplus::Pen accentPen(GdipColor(accent), unit * 1.5f);
		g.FillRectangle(&accentFill, geo.out);
		g.DrawRectangle(&accentPen, geo.out);
		if(m_connecting && m_connectFrom >= 0)
		{
			Gdiplus::Pen dash(GdipColor(accent), unit * 2.0f);
			dash.SetDashStyle(Gdiplus::DashStyleDash);
			g.DrawLine(&dash, geo.node[m_connectFrom].X, geo.node[m_connectFrom].Y, static_cast<float>(m_connectPoint.x), static_cast<float>(m_connectPoint.y));
		}
		// Готовые схемы.
		for(int i = 0; i < NumSchemes; i++)
		{
			const Graph tile = Arrange(Schemes[i].targets, Schemes[i].heard);
			const CRect &cell = geo.scheme[i];
			const bool current = i == scheme;
			const Gdiplus::RectF box(static_cast<float>(cell.left), static_cast<float>(cell.top), static_cast<float>(cell.Width()), static_cast<float>(cell.Height()));
			if(current)
				g.FillRectangle(&accentFill, box);
			Gdiplus::Pen border(GdipColor(current || m_graphHover == Ops + i ? accent : frame), unit);
			g.DrawRectangle(&border, box);
			const float stepX = box.Width / (tile.columns + 1.0f), stepY = std::min(box.Height / (static_cast<float>(tile.rows) + 0.6f), box.Height * 0.3f);
			const float radius = std::min({box.Height * 0.08f, stepY * 0.4f, stepX * 0.4f}) + unit * 0.4f;
			const auto at = [&](int op)
			{
				return Gdiplus::PointF(box.X + stepX * (tile.columns - 1 - tile.column[op] + 0.6f), box.Y + box.Height / 2 + stepY * static_cast<float>(tile.row[op] - (tile.rows - 1) / 2));
			};
			const Gdiplus::PointF end(box.X + box.Width - unit * 5, box.Y + box.Height / 2);
			Gdiplus::Pen thin(GdipColor(dim), unit), thinAccent(GdipColor(accent), unit);
			for(const auto &edge : tile.edges)
				g.DrawLine(edge.to < 0 ? &thinAccent : &thin, at(edge.from), edge.to < 0 ? end : at(edge.to));
			Gdiplus::SolidBrush dot(GdipColor(dim)), dotAccent(GdipColor(accent));
			for(int op = 0; op < Ops; op++)
			{
				if(!((tile.placed >> op) & 1))
					continue;
				const auto c = at(op);
				g.FillEllipse(((Schemes[i].heard >> op) & 1) ? &dotAccent : &dot, c.X - radius, c.Y - radius, radius * 2, radius * 2);
			}
		}
	}
	dc.Draw3dRect(m_graphRect, frame, frame);
	dc.SetBkMode(TRANSPARENT);
	for(int op = 0; op < Ops; op++)
	{
		const bool sounds = ((geo.graph.placed & usedMask & ~mutedMask) >> op) & 1;
		CString number;
		number.Format(_T("%d"), op + 1);
		const auto &node = geo.node[op];
		CRect rect(static_cast<int>(node.X - halfW), static_cast<int>(node.Y - m_textHeight), static_cast<int>(node.X - halfW * 0.24f), static_cast<int>(node.Y + m_textHeight));
		dc.SetTextColor(!sounds ? dim : ((heardMask >> op) & 1) ? accent : text);
		dc.DrawText(number, rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}
	dc.SetTextColor(accent);
	CRect out(static_cast<int>(geo.out.X), static_cast<int>(geo.out.Y), static_cast<int>(geo.out.GetRight()), static_cast<int>(geo.out.GetBottom()));
	dc.DrawText(_T("Out"), out, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	dc.SetTextColor(dim);
	CRect hint(m_graphRect.left + m_textHeight / 2, m_graphRect.bottom - m_textHeight - 3, m_graphRect.right - 4, m_graphRect.bottom - 1);
	dc.DrawText(_T("Blue operators are heard, grey ones change the tone, dashed ones are free. Click one to edit it, drag to connect or disconnect."), hint, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}


CString OFM8InstrDlg::GraphHintText() const
{
	CString text;
	if(m_graphHover >= Ops)
		return CString(Schemes[m_graphHover - Ops].help) + _T(" (undo with Ctrl+Z)");
	if(m_graphHover >= 0)
		text.Format(_T("Operator %d: click to edit, right-click to solo, mute or disconnect, drag to another operator or to Out to connect or disconnect"), m_graphHover + 1);
	return text;
}


void OFM8InstrDlg::Select(int op)
{
	if(op == m_selected)
		return;
	FinishEdit(true);
	m_selected = op;
	m_undoCell = {};
	m_hover = {};
	Layout();
	ShowEnvelope();
	Invalidate(FALSE);
}


// Выбранный оператор не участвует в звуке — выбирается первый из тех, кто участвует.
void OFM8InstrDlg::SelectPlaced()
{
	const uint8 placed = PlacedMask();
	if(!placed || ((placed >> m_selected) & 1))
		return;
	Select(std::countr_zero(placed));
}


// Соединяет или разъединяет два оператора; to меньше нуля — выход.
void OFM8InstrDlg::Connect(int from, int to)
{
	if(!m_holder)
		return;
	PrepareUndo();
	m_undoCell = {};
	uint8 &link = to < 0 ? m_patch.ops[from].output : m_patch.ops[to].input[from];
	link = link ? 0 : OFM8Patch::MaxLevel;
	// Молчащий оператор, который подключили, должен стать слышен.
	if(link && m_patch.ops[from].level >= OFM8Patch::MaxLevel)
	{
		Cell level;
		level.kind = Kind::Operator;
		level.op = from;
		level.row = RowLevel;
		StoreValue(level, to < 0 ? 12 : 32);
	}
	Commit();
}


void OFM8InstrDlg::Disconnect(int op)
{
	if(!m_holder)
		return;
	PrepareUndo();
	m_undoCell = {};
	m_patch.ops[op].output = 0;
	for(int other = 0; other < Ops; other++)
	{
		if(other != op)
			m_patch.ops[op].input[other] = m_patch.ops[other].input[op] = 0;
	}
	Commit();
}


// Связи, которые уже есть, сохраняют силу; обратная связь и звук операторов не меняются.
void OFM8InstrDlg::ApplyScheme(int index)
{
	if(!m_holder || index == CurrentScheme())
		return;
	PrepareUndo();
	m_undoCell = {};
	const Scheme &scheme = Schemes[index];
	const auto set = [](uint8 &link, bool on) { link = !on ? uint8(0) : link ? link : OFM8Patch::MaxLevel; };
	const uint8 placed = Arrange(scheme.targets, scheme.heard).placed;
	for(int op = 0; op < Ops; op++)
	{
		const bool heard = (scheme.heard >> op) & 1;
		set(m_patch.ops[op].output, heard);
		for(int to = 0; to < Ops; to++)
		{
			if(to != op)
				set(m_patch.ops[to].input[op], (scheme.targets[op] >> to) & 1);
		}
		if(((placed >> op) & 1) && m_patch.ops[op].level >= OFM8Patch::MaxLevel)
		{
			Cell level;
			level.kind = Kind::Operator;
			level.op = op;
			level.row = RowLevel;
			StoreValue(level, heard ? 8 + 2 * static_cast<int>(std::popcount(scheme.heard)) : 32);
		}
	}
	SelectPlaced();
	Commit();
}


void OFM8InstrDlg::ShowOperatorMenu(int op, CPoint point)
{
	const uint8 bit = static_cast<uint8>(1u << op);
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | ((m_soloBits & bit) ? MF_CHECKED : 0), 1, _T("&Solo"));
	menu.AppendMenu(MF_STRING | ((m_muteBits & bit) ? MF_CHECKED : 0), 2, _T("&Mute"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING | ((PlacedMask() & bit) ? 0 : MF_GRAYED), 3, _T("&Disconnect"));
	ClientToScreen(&point);
	switch(menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, this))
	{
	case 1: m_soloBits ^= bit; ApplyMute(); break;
	case 2: m_muteBits ^= bit; ApplyMute(); break;
	case 3: Disconnect(op); break;
	}
}


void OFM8InstrDlg::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	if(client.IsRectEmpty())
		return;
	CDC memDC;
	memDC.CreateCompatibleDC(&dc);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
	CBitmap *oldBitmap = memDC.SelectObject(&bitmap);
	Paint(memDC, client);
	dc.BitBlt(0, 0, client.Width(), client.Height(), &memDC, 0, 0, SRCCOPY);
	memDC.SelectObject(oldBitmap);
}


void OFM8InstrDlg::Paint(CDC &dc, const CRect &client)
{
	const COLORREF back = ::GetSysColor(COLOR_BTNFACE), label = ::GetSysColor(COLOR_BTNTEXT), gray = ::GetSysColor(COLOR_GRAYTEXT), shadow = ::GetSysColor(COLOR_BTNSHADOW);
	dc.FillSolidRect(client, back);
	CFont *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	PaintGraph(dc);
	dc.SetBkMode(TRANSPARENT);
	const auto frame = [&](CRect rect, const CString &caption)
	{
		rect.top += m_textHeight / 2;
		dc.Draw3dRect(rect, shadow, shadow);
		const CSize size = dc.GetTextExtent(caption);
		const CRect text(CPoint(rect.left + m_textHeight / 2, rect.top - m_textHeight / 2), CSize(size.cx + 6, size.cy));
		dc.FillSolidRect(text, back);
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(label);
		dc.TextOut(text.left + 3, text.top, caption);
	};
	const uint8 used = m_patch.UsedMask(), bit = static_cast<uint8>(1u << m_selected);
	CString caption;
	caption.Format(!(PlacedMask() & bit) ? _T("Operator %d: free, connect it on the scheme") : !(used & bit) ? _T("Operator %d: silent") : (HeardMask() & bit) ? _T("Operator %d: heard") : _T("Operator %d: changes the tone"), m_selected + 1);
	frame(m_operatorFrame, caption);
	if(m_showAdvanced)
	{
		frame(m_voiceFrame, _T("Whole voice"));
		frame(m_linkFrame, _T("Strength of links"));
		// Заголовки таблицы: строка — кто, столбец — кого.
		for(const auto &cell : m_cells)
		{
			if(cell.style != Style::Link)
				continue;
			CString number;
			if(cell.kind == Kind::Input && cell.op == 0)
			{
				number.Format(_T("%d"), cell.row + 1);
				dc.SetTextColor(((used >> cell.row) & 1) ? label : gray);
				dc.DrawText(number, CRect(m_linkFrame.left, cell.rect.top, cell.rect.left, cell.rect.bottom), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			}
			if(cell.kind == Kind::Output ? cell.op == 0 : cell.row == 0)
			{
				number.Format(cell.kind == Kind::Output ? _T("Out") : _T("to %d"), cell.op + 1);
				dc.SetTextColor(cell.kind == Kind::Output || ((used >> cell.op) & 1) ? label : gray);
				dc.DrawText(number, CRect(cell.rect.left, cell.rect.top - m_textHeight, cell.rect.right, cell.rect.top), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			}
		}
	}
	for(const auto &cell : m_cells)
		PaintCell(dc, cell);

	const Cell &active = m_dragging ? m_drag : m_hover;
	dc.SetTextColor(gray);
	dc.DrawText(m_graphHover >= 0 ? GraphHintText() : HintText(active), m_hintRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	dc.SelectObject(oldFont);
}


void OFM8InstrDlg::PaintCell(CDC &dc, const Cell &cell)
{
	const COLORREF back = ::GetSysColor(COLOR_BTNFACE), window = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT),
		label = ::GetSysColor(COLOR_BTNTEXT), frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	const int value = GetValue(cell);
	const bool active = m_dragging ? cell == m_drag : cell == m_hover;
	const auto draw = [&](const CString &string, CRect rect, UINT align, COLORREF color)
	{
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(color);
		dc.DrawText(string, rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	};
	switch(cell.style)
	{
	case Style::Button:
		{
			const bool on = cell.kind == Kind::Advanced ? m_showAdvanced : value != 0;
			dc.FillSolidRect(cell.rect, on ? Blend(back, accent, 90) : Blend(back, label, active ? 30 : 12));
			dc.Draw3dRect(cell.rect, on ? accent : frame, on ? accent : frame);
			draw(ValueText(cell), cell.rect, DT_CENTER, label);
		}
		break;
	case Style::Wave:
		{
			const bool current = cell.wave == value;
			dc.FillSolidRect(cell.rect, current ? Blend(window, accent, 50) : window);
			dc.Draw3dRect(cell.rect, current || active ? accent : frame, current || active ? accent : frame);
			Gdiplus::Graphics g(dc.m_hDC);
			g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			const CRect &r = cell.rect;
			DrawWave(g, static_cast<uint8>(cell.wave), r.left + r.Width() * 0.15f, r.top + r.Height() / 2.0f, r.Width() * 0.7f, r.Height() * 0.3f, current ? accent : text, std::max(r.Height() / 24.0f, 1.0f) * 1.2f);
		}
		break;
	case Style::Link:
		{
			const bool own = cell.kind == Kind::Input && cell.op == cell.row;
			// Чем сильнее связь, тем гуще цвет.
			dc.FillSolidRect(cell.rect, value ? Blend(window, accent, 30 + value * 110 / OFM8Patch::MaxLevel) : own ? Blend(window, back, 160) : window);
			if(active)
				dc.Draw3dRect(cell.rect, accent, accent);
			draw(ValueText(cell), cell.rect, DT_CENTER, text);
		}
		break;
	case Style::Check:
		{
			const int size = m_textHeight * 3 / 4, middle = cell.rect.CenterPoint().y;
			const CRect box(CPoint(cell.rect.left, middle - size / 2), CSize(size, size));
			dc.FillSolidRect(box, value ? Blend(window, accent, 150) : window);
			dc.Draw3dRect(box, active || value ? accent : frame, active || value ? accent : frame);
			if(value)
			{
				Gdiplus::Graphics g(dc.m_hDC);
				g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
				Gdiplus::Pen pen(GdipColor(text), std::max(size / 7.0f, 1.2f));
				const float s = static_cast<float>(size), x = static_cast<float>(box.left), y = static_cast<float>(box.top);
				const Gdiplus::PointF tick[3] = {{x + s * 0.22f, y + s * 0.5f}, {x + s * 0.42f, y + s * 0.72f}, {x + s * 0.78f, y + s * 0.28f}};
				g.DrawLines(&pen, tick, 3);
			}
			draw(cell.label, CRect(box.right + size / 2, cell.rect.top, cell.rect.right, cell.rect.bottom), DT_LEFT, label);
		}
		break;
	case Style::Choice:
		{
			draw(cell.label, CRect(cell.rect.left, cell.rect.top, cell.control.left, cell.rect.bottom), DT_LEFT, label);
			dc.FillSolidRect(cell.control, window);
			dc.Draw3dRect(cell.control, active ? accent : frame, active ? accent : frame);
			const int arrow = m_textHeight / 4;
			CRect inner = cell.control;
			inner.DeflateRect(4, 0, arrow * 3 + 2, 0);
			draw(ValueText(cell), inner, DT_LEFT | DT_END_ELLIPSIS, text);
			Gdiplus::Graphics g(dc.m_hDC);
			g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			Gdiplus::Pen pen(GdipColor(label), std::max(m_textHeight / 13.0f, 1.0f));
			const float x = static_cast<float>(cell.control.right - arrow * 3), y = static_cast<float>(cell.control.CenterPoint().y), a = static_cast<float>(arrow);
			const Gdiplus::PointF points[3] = {{x, y - a * 0.5f}, {x + a, y + a * 0.5f}, {x + a * 2, y - a * 0.5f}};
			g.DrawLines(&pen, points, 3);
		}
		break;
	case Style::Slider:
		{
			draw(cell.label, CRect(cell.rect.left, cell.rect.top, cell.control.left, cell.rect.bottom), DT_LEFT, label);
			const CRect thumb = ThumbRect(cell);
			const int middle = cell.control.CenterPoint().y, thick = std::max(2, m_textHeight / 6), half = thumb.Width() / 2;
			const CRect track(cell.control.left + half, middle - thick / 2, cell.control.right - half, middle - thick / 2 + thick);
			dc.FillSolidRect(track, Blend(back, label, 50));
			if(GetRange(cell).low < 0)  // Середина — ноль
				dc.FillSolidRect(CRect(track.CenterPoint().x, thumb.bottom - thick, track.CenterPoint().x + 1, thumb.bottom + 1), Blend(back, label, 90));
			dc.FillSolidRect(thumb, active ? accent : Blend(back, accent, 170));
			draw(ValueText(cell), cell.value, DT_RIGHT, text);
		}
		break;
	}
}


void OFM8InstrDlg::PrepareUndo()
{
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_PREPAREUNDO);
}


void OFM8InstrDlg::Commit()
{
	if(!m_holder)
		return;
	{
		auto patch = std::make_shared<const OFM8Patch>(m_patch);
		CriticalSection cs;
		*m_holder = std::move(patch);
	}
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_SETMODIFIED, SampleHint().Data().AsLPARAM());
	ShowEnvelope();
	Invalidate(FALSE);
}


// Одно протягивание — один шаг отмены; колесо над одним значением подряд — тоже.
void OFM8InstrDlg::Change(const Cell &cell, int value)
{
	if(!m_holder || value == GetValue(cell))
		return;
	const DWORD now = ::GetTickCount();
	const bool continued = m_dragging ? m_dragUndo : (m_undoCell == cell && now - m_undoTime < 1000);
	if(!continued)
		PrepareUndo();
	m_dragUndo = m_dragging;
	m_undoCell = cell;
	m_undoTime = now;
	StoreValue(cell, value);
	Commit();
}


void OFM8InstrDlg::ApplyMute()
{
	if(!m_opMute)
		return;
	*m_opMute = MutedMask();
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_UPDATEFM);
	Invalidate(FALSE);
}


void OFM8InstrDlg::ShowChoices(const Cell &cell)
{
	if(cell.kind == Kind::RandomKind)
	{
		CMenu menu;
		menu.CreatePopupMenu();
		for(int row = 0; row <= RandomSound::NumKinds + 1; row++)
			menu.AppendMenu(MF_STRING | (row == GetValue(cell) ? MF_CHECKED : 0), row + 1, RandomSound::KindText(row));
		CPoint point(cell.control.left, cell.control.bottom);
		ClientToScreen(&point);
		if(const int picked = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, this); picked > 0)
		{
			RandomSound::ChosenKind = picked - 2;
			RandomSound::SaveChoices();
		}
		Invalidate(FALSE);
		return;
	}
	CMenu menu;
	menu.CreatePopupMenu();
	const int current = GetValue(cell);
	for(const auto &[value, name] : Choices(cell))
		menu.AppendMenu(MF_STRING | (value == current ? MF_CHECKED : 0), value + 1, name);
	CPoint point(cell.control.left, cell.control.bottom);
	ClientToScreen(&point);
	const int picked = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, this);
	if(picked > 0)
		Change(cell, picked - 1);
}


void OFM8InstrDlg::StartEdit(const Cell &cell)
{
	if(m_dragging)
		ReleaseCapture();
	CString text;
	const bool rate = cell.kind == Kind::Operator && (cell.row == RowAttack || cell.row == RowDecay || cell.row == RowSustainRate || cell.row == RowRelease || cell.row == RowReverb);
	const bool off = cell.kind == Kind::Operator && GetValue(cell) >= OFM8Patch::MaxLevel && (cell.row == RowLevel || cell.row == RowSustain);
	if(off)
		text.Format(_T("%.5g"), GetValue(cell) * -0.75);
	else if((cell.kind == Kind::Operator && !rate) || cell.kind == Kind::Voice)
		text = ValueText(cell).TrimLeft(_T("x")).SpanIncluding(_T("+-.0123456789"));  // Без единиц измерения
	else
		text.Format(_T("%d"), GetValue(cell));
	m_editCell = cell;
	m_edit.SetFont(CFont::FromHandle(CMainFrame::GetGUIFont()));
	m_edit.SetWindowText(text);
	CRect rect = cell.value;
	const int grow = std::max(0, m_textHeight + 6 - rect.Height());
	rect.top -= grow / 2;
	rect.bottom += grow - grow / 2;
	m_edit.MoveWindow(rect);
	m_edit.ShowWindow(SW_SHOW);
	m_edit.SetFocus();
	m_edit.SetSel(0, -1);
}


void OFM8InstrDlg::FinishEdit(bool store)
{
	if(!m_editCell.IsValue())
		return;
	const Cell cell = m_editCell;
	m_editCell = {};
	CString text;
	m_edit.GetWindowText(text);
	const bool focused = ::GetFocus() == m_edit.m_hWnd;
	m_edit.ShowWindow(SW_HIDE);
	if(focused)
		m_parent.SetFocus();
	if(int value = 0; store && ParseText(cell, text, value))
	{
		m_undoCell = {};
		Change(cell, value);
	}
}


BOOL OFM8InstrDlg::PreTranslateMessage(MSG *msg)
{
	if(m_editCell.IsValue() && msg->hwnd == m_edit.m_hWnd && msg->message >= WM_KEYFIRST && msg->message <= WM_KEYLAST)
	{
		if(msg->message == WM_KEYDOWN && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE || msg->wParam == VK_TAB))
		{
			FinishEdit(msg->wParam != VK_ESCAPE);
			return TRUE;
		}
		// Клавиши — полю, а не нотам и командам трекера.
		::TranslateMessage(msg);
		::DispatchMessage(msg);
		return TRUE;
	}
	return CWnd::PreTranslateMessage(msg);
}


void OFM8InstrDlg::OnLButtonDown(UINT flags, CPoint point)
{
	FinishEdit(true);
	// Фокус остаётся у вида: ноты с клавиатуры играют и во время правки.
	m_parent.SetFocus();
	if(m_graphRect.PtInRect(point))
	{
		const Geometry geo = GetGeometry();
		if(const int op = geo.NodeAt(point); op >= 0)
		{
			m_connectFrom = op;
			m_connecting = false;
			m_connectPoint = point;
			SetCapture();
		} else if(const int scheme = geo.SchemeAt(point); scheme >= 0)
		{
			ApplyScheme(scheme);
		}
		return;
	}
	const Cell cell = CellAt(point);
	const uint8 bit = static_cast<uint8>(1u << cell.op);
	switch(cell.kind)
	{
	case Kind::None: return;
	case Kind::Random: Randomize(); return;
	case Kind::RandomMix: RandomSound::ShowMixMenu(*this, cell.control, RandomSound::AllWaves, false); return;
	case Kind::Init:
		if(m_holder)
		{
			PrepareUndo();
			m_patch = OFM8Patch::Default();
			SelectPlaced();
			Commit();
		}
		return;
	case Kind::Mute: m_muteBits ^= bit; ApplyMute(); return;
	case Kind::Solo: m_soloBits ^= bit; ApplyMute(); return;
	case Kind::Advanced:
		m_showAdvanced = !m_showAdvanced;
		m_hover = {};
		Layout();
		Invalidate(FALSE);
		if(m_resized)
			m_resized();
		return;
	default: break;
	}
	if(cell.style == Style::Wave)
	{
		Change(cell, cell.wave);
	} else if(cell.style == Style::Check)
	{
		Change(cell, !GetValue(cell));
	} else if(cell.style == Style::Choice)
	{
		ShowChoices(cell);
	} else
	{
		// Ползунок идёт за мышью вбок, число — вверх и вниз.
		m_drag = cell;
		m_dragPoint = point;
		m_dragging = true;
		m_dragUndo = false;
		m_dragSlider = cell.style == Style::Slider && point.x >= cell.control.left && point.x < cell.control.right;
		SetCapture();
		if(m_dragSlider)
		{
			const CRect thumb = ThumbRect(cell);
			const bool grabbed = point.x >= thumb.left - 2 && point.x < thumb.right + 2;
			m_dragGrab = grabbed ? point.x - thumb.left : thumb.Width() / 2;
			if(!grabbed)
			{
				m_dragPoint.x = -1;  // Щелчок мимо ручки переносит её сюда
				OnMouseMove(flags, point);
			}
		}
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnLButtonDblClk(UINT flags, CPoint point)
{
	const Cell cell = CellAt(point);
	if(cell.style == Style::Slider || cell.style == Style::Link)
		StartEdit(cell);
	else
		OnLButtonDown(flags, point);
}


void OFM8InstrDlg::OnLButtonUp(UINT, CPoint point)
{
	if(m_connectFrom >= 0)
	{
		const int from = m_connectFrom;
		const bool connecting = m_connecting;
		ReleaseCapture();
		if(!connecting)
		{
			Select(from);
			return;
		}
		const Geometry geo = GetGeometry();
		const int to = geo.NodeAt(point);
		const Gdiplus::RectF &out = geo.out;
		const bool toOut = to < 0 && point.x >= out.X - out.Width / 4 && point.x <= out.GetRight() + out.Width / 4 && m_graphRect.PtInRect(point);
		if((to >= 0 && to != from) || toOut)
			Connect(from, to);
		return;
	}
	if(m_dragging)
		ReleaseCapture();
}


void OFM8InstrDlg::OnCaptureChanged(CWnd *wnd)
{
	CWnd::OnCaptureChanged(wnd);
	if(m_connectFrom >= 0)
	{
		m_connectFrom = -1;
		m_connecting = false;
		Invalidate(FALSE);
	}
	if(m_dragging)
	{
		m_dragging = false;
		m_undoCell = {};
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnRButtonDown(UINT, CPoint point)
{
	if(m_dragging || m_connectFrom >= 0)
		return;
	FinishEdit(true);
	const Cell cell = CellAt(point);
	if(!cell.IsValue())
		return;
	int value = 0;
	if(cell.style == Style::Link)
	{
		// Связь: включить полностью или снять.
		value = GetValue(cell) ? 0 : OFM8Patch::MaxLevel;
	} else if(cell.kind != Kind::Input && (cell.kind != Kind::Operator || cell.row != RowLevel))
	{
		// Остальное — как в пустом патче.
		const OFM8Patch current = m_patch;
		m_patch = {};
		m_patch.ops[cell.op].flags |= current.ops[cell.op].flags & ((cell.kind == Kind::Operator && cell.row == RowRatio) ? OFM8Patch::OpFixed : 0);
		value = GetValue(cell);
		m_patch = current;
	}
	m_undoCell = {};
	Change(cell, value);
}


void OFM8InstrDlg::OnRButtonUp(UINT, CPoint point)
{
	if(m_dragging || m_connectFrom >= 0 || !m_graphRect.PtInRect(point))
		return;
	if(const int op = GetGeometry().NodeAt(point); op >= 0)
		ShowOperatorMenu(op, point);
}


void OFM8InstrDlg::OnMouseMove(UINT flags, CPoint point)
{
	if(!m_tracking)
	{
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&track) != FALSE;
	}
	if(m_connectFrom >= 0)
	{
		m_connectPoint = point;
		if(GetGeometry().NodeAt(point) != m_connectFrom)
			m_connecting = true;
		if(m_connecting)
			Invalidate(FALSE);
		return;
	}
	if(m_dragging && m_dragSlider)
	{
		const int length = m_drag.control.Width() - ThumbRect(m_drag).Width();
		const double position = (point.x - m_dragGrab - m_drag.control.left) / static_cast<double>(std::max(length, 1));
		if(point.x != m_dragPoint.x)
			Change(m_drag, SliderValue(m_drag, position, (flags & MK_SHIFT) != 0));
		m_dragPoint = point;
		return;
	}
	if(m_dragging)
	{
		const int pixels = std::max(2, m_textHeight / 4);
		const int steps = (m_dragPoint.y - point.y) / pixels;
		if(steps)
		{
			m_dragPoint.y -= steps * pixels;
			Change(m_drag, StepValue(m_drag, steps, (flags & MK_SHIFT) != 0));
		}
		return;
	}
	int graphHover = -1;
	if(m_graphRect.PtInRect(point))
	{
		const Geometry geo = GetGeometry();
		graphHover = geo.NodeAt(point);
		if(const int scheme = geo.SchemeAt(point); scheme >= 0)
			graphHover = Ops + scheme;
	}
	const Cell cell = CellAt(point);
	if(!(cell == m_hover) || graphHover != m_graphHover)
	{
		m_hover = cell;
		m_graphHover = graphHover;
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnMouseLeave()
{
	m_tracking = false;
	if(m_hover.kind != Kind::None || m_graphHover >= 0)
	{
		m_hover = {};
		m_graphHover = -1;
		Invalidate(FALSE);
	}
}


BOOL OFM8InstrDlg::OnSetCursor(CWnd *wnd, UINT hitTest, UINT message)
{
	if(wnd == this && (m_connectFrom >= 0 || m_graphHover >= 0 || m_hover.style == Style::Wave))
	{
		::SetCursor(::LoadCursor(nullptr, IDC_HAND));
		return TRUE;
	}
	return CWnd::OnSetCursor(wnd, hitTest, message);
}


bool OFM8InstrDlg::WheelStep(short delta, CPoint screenPoint)
{
	ScreenToClient(&screenPoint);
	const Cell cell = CellAt(screenPoint);
	if(!cell.IsValue() || m_dragging || m_connectFrom >= 0 || !delta)
		return false;
	FinishEdit(true);
	const int steps = delta > 0 ? 1 : -1;
	if(const auto choices = Choices(cell); !choices.empty())
	{
		const auto current = std::find_if(choices.begin(), choices.end(), [value = GetValue(cell)](const auto &choice) { return choice.first == value; });
		const int index = static_cast<int>(current - choices.begin()) - steps;
		Change(cell, choices[std::clamp(index, 0, static_cast<int>(choices.size()) - 1)].first);
	} else if(IsToggle(cell))
	{
		Change(cell, steps > 0 ? 1 : 0);
	} else
	{
		Change(cell, StepValue(cell, steps, CInputHandler::ShiftPressed()));
	}
	return true;
}


void OFM8InstrDlg::Randomize()
{
	if(!m_holder || !RandomSound::Parts)
		return;
	OFM8Patch patch = RandomSound::ChosenKind == RandomSound::Wild ? RandomWild() : RandomVoice(RandomSound::Random().PickKind(RandomSound::ChosenKind));
	patch.gain = m_patch.gain;
	patch = RandomSound::Mix(m_patch, patch, RandomSound::Parts);
	PrepareUndo();
	m_patch = patch;
	SelectPlaced();
	Commit();
}


// Голос выбранного вида — один или два четырёхоператорных слоя того же вида.
OFM8Patch OFM8InstrDlg::RandomVoice(int kind)
{
	auto &random = RandomSound::Random();
	const bool drum = kind >= RandomSound::Kick, wide = !drum && kind != RandomSound::Bass;
	ModSample sample;
	sample.Initialize(MOD_TYPE_MPT);
	sample.uFlags.set(CHN_ADLIB);
	sample.isOPN2 = true;
	sample.opn2 = random.YM(kind, false);
	OFM8Patch first = FMToOFM8::FromYM(sample);
	random.Waves(first, kind);
	// Слой либо повторяет первый с расстройкой, либо другой голос того же вида.
	const bool layered = random.OneIn(wide ? 1 : 2), chorus = layered && !drum && random.OneIn(2);
	OFM8Patch second = first;
	if(!chorus)
	{
		sample.opn2 = random.YM(kind, false);
		second = FMToOFM8::FromYM(sample);
		random.Waves(second, kind);
	}

	OFM8Patch patch;
	const int detune = wide ? random.Int(150, 700) : 0, pan = wide && random.OneIn(2) ? random.Int(8, 28) : 0;
	for(int layer = 0; layer < (layered ? 2 : 1); layer++)
	{
		const OFM8Patch &source = layer ? second : first;
		for(int i = 0; i < 4; i++)
		{
			auto &op = patch.ops[layer * 4 + i];
			op = source.ops[i];
			op.input = {};
			for(int from = 0; from < 4; from++)
				op.input[layer * 4 + from] = source.ops[i].input[from];
			op.flags &= static_cast<uint8>(~(OFM8Patch::OpVolume | OFM8Patch::OpCutoff));
			op.detune = static_cast<int16>(op.detune + (layer ? detune : -detune));
			if(!op.output)
				continue;
			op.pan = static_cast<int8>(layer ? pan : -pan);
			// Два слоя вместе — не громче одного; непохожий — чуть позади.
			if(layered)
				op.level = static_cast<uint8>(std::min<int>(op.level + 4 + (layer && !chorus ? 4 : 0), OFM8Patch::MaxLevel));
		}
	}
	if(random.HasVibrato(kind))
	{
		patch.pitchLfoDepth = static_cast<uint16>(random.Int(30, 120));
		patch.pitchLfoRate = static_cast<uint16>(random.Int(400, 650));
	}
	return patch;
}


// Всё случайно: от двух до четырёх веток «модуляторы → несущая» с общим
// характером огибающей, чтобы выходило похоже на инструмент, а не на шум.
OFM8Patch OFM8InstrDlg::RandomWild()
{
	static std::mt19937 rng{std::random_device{}()};
	const auto rnd = [](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	static constexpr int Ratios[] = {512, 1024, 1024, 1024, 2048, 2048, 3072, 4096, 5120, 6144, 7168, 8192, 1434, 3584};
	enum { Pluck, Pad, Organ };

	OFM8Patch patch;
	const int character = rnd(Pluck, Organ), branches = rnd(2, 4);
	for(int branch = 0, first = 0; branch < branches; branch++)
	{
		const int carrier = (branch + 1) * Ops / branches - 1;
		first = carrier + 1 - rnd(2, std::min(4, Ops / branches));
		for(int i = first; i <= carrier; i++)
		{
			auto &op = patch.ops[i];
			const bool heard = i == carrier;
			const int wave = rnd(0, 2) ? rnd(0, OFM8Patch::WaveSaw) : 0;
			op.wave = static_cast<uint8>(((RandomSound::WaveMask >> wave) & 1) ? wave : 0);
			op.ratio = static_cast<uint16>(heard ? (rnd(0, 3) ? 1024 : 2048) : Ratios[rnd(0, static_cast<int>(std::size(Ratios)) - 1)]);
			op.detune = static_cast<int16>(rnd(-600, 600));
			op.level = static_cast<uint8>(heard ? rnd(2, 10) + branches * 3 : rnd(24, 56));
			op.attack = static_cast<uint8>(character == Pad ? rnd(90, 150) : 255);
			op.decay = static_cast<uint8>(character == Pluck ? rnd(56, 110) : character == Pad ? rnd(24, 64) : 0);
			op.sustain = static_cast<uint8>(character == Pluck ? rnd(24, 60) : character == Pad ? rnd(4, 20) : 0);
			op.sustainRate = static_cast<uint8>(character == Pluck ? rnd(32, 64) : 0);
			op.release = static_cast<uint8>(character == Pad ? rnd(80, 120) : rnd(110, 170));
			op.rateScale = static_cast<uint8>(rnd(0, 8));
			if(heard)
			{
				op.output = OFM8Patch::MaxLevel;
				op.pan = static_cast<int8>(rnd(0, 2) ? 0 : rnd(-30, 30));
			} else
			{
				// Цепочкой или сразу на несущую.
				patch.ops[rnd(0, 2) ? i + 1 : carrier].input[i] = OFM8Patch::MaxLevel;
			}
		}
		if(rnd(0, 1))
			patch.ops[first].input[first] = static_cast<uint8>(rnd(70, 112));
	}
	if(rnd(0, 2) == 0)
	{
		patch.pitchLfoDepth = static_cast<uint16>(rnd(30, 150));
		patch.pitchLfoRate = static_cast<uint16>(rnd(400, 650));
	}
	return patch;
}

OPENMPT_NAMESPACE_END
