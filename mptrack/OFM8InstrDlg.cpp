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
#include "DarkUI.h"
#include "Lang.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Mainfrm.h"
#include "UpdateHints.h"
#include "WindowMessages.h"
#include "../soundlib/OFM8.h"

#include <functional>
#include "RandomKind.h"
#include "../soundlib/FMToOFM8.h"
#include "../soundlib/RandomPick.h"
#include "../soundlib/Sndfile.h"

#include <random>

// GDI+
#include <atlbase.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#ifdef OPENFMT_QT
#include "../shell/qt/vector.h"
#else
#include <gdiplus.h>
#endif
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif
#include "FMNodePaint.h"
#include "FMWireRoute.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT EditId = 100, EnvelopeId = 101, RandomCommand = 102;

// Редактор в единицах диалога: основная часть и Advanced с рамками справа.
constexpr double UnitToText = 0.104;
constexpr int BaseWidth = 410, AdvancedWidth = 606, BaseHeight = 292, AdvancedHeight = 354;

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

using FMNodes::Blend;
using FMNodes::GdipColor;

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
	ON_MESSAGE(WM_DPICHANGED_AFTERPARENT, &OFM8InstrDlg::OnDPIChanged)
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONDOWN()
	ON_WM_SETCURSOR()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_CAPTURECHANGED()
	ON_EN_KILLFOCUS(EditId, &OFM8InstrDlg::OnEditKillFocus)
	ON_EN_SETFOCUS(EditId, &OFM8InstrDlg::OnEditSetFocus)
	ON_COMMAND(RandomCommand, &OFM8InstrDlg::Randomize)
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
		// Выделено несколько операторов: огибающая общая, остальные сдвигаются
		// на столько же, сколько выбранный (атака раньше, отпускание позже и т. п.).
		if((m_group >> m_selected) & 1)
		{
			const int dA = attack - op.attack, dD = decay - op.decay, dS = sustain - op.sustain, dSR = sustainRate - op.sustainRate, dR = release - op.release;
			const auto shift = [](uint8 &value, int delta, int high) { value = static_cast<uint8>(std::clamp(value + delta, 0, high)); };
			for(int i = 0; i < Ops; i++)
			{
				if(i == m_selected || !((m_group >> i) & 1))
					continue;
				auto &other = m_patch.ops[i];
				shift(other.attack, dA, 255);
				shift(other.decay, dD, 255);
				shift(other.sustain, dS, 127);
				shift(other.sustainRate, dSR, 255);
				shift(other.release, dR, 255);
			}
		}
		op.attack = static_cast<uint8>(attack);
		op.decay = static_cast<uint8>(decay);
		op.sustain = static_cast<uint8>(sustain);
		op.sustainRate = static_cast<uint8>(sustainRate);
		op.release = static_cast<uint8>(release);
		Commit();
	};

	UpdateUnit();
}


void OFM8InstrDlg::UpdateUnit()
{
	// Единица диалога — из высоты шрифта, размеры выходят как у редакторов OPL и YM.
	CClientDC dc(this);
	auto *oldFont = dc.SelectObject(CMainFrame::GetGUIFont());
	m_textHeight = dc.GetTextExtent(_T("Ag")).cy;
	dc.SelectObject(oldFont);
	m_unit = m_textHeight * UnitToText;
}


// Окно перешло на экран с другим масштабом.
LRESULT OFM8InstrDlg::OnDPIChanged(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	UpdateUnit();
	Layout();
	m_parent.PostMessage(WM_MOD_VIEWMSG, VIEWMSG_CHIPEDITORSIZE);
	return result;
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
		if(m_dragging || m_graphDrag != Drag::None)
			ReleaseCapture();
		m_spot = {};
		m_activity = {};
		m_states = {};
		m_envelope.SetState({});
		for(auto &envelope : m_envelopes)
			envelope.Track({});
		m_group = 0;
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
	for(int i = 0; i < Ops; i++)
	{
		const auto &data = m_patch.ops[i];
		m_envelopes[i].SetOFM8Envelope(data.attack, data.decay, data.sustain, data.sustainRate, data.release);
	}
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
	button(Kind::RandomMix, 111, 5, 32);
	button(Kind::Init, 148, 5, 36);
	button(Kind::Arrange, 188, 5, 44);
	m_graphRect = box(6, 23, 398, 144);

	constexpr int panel = 171, left = 14, right = 208;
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
	button(Kind::Copy, left + 66, panel + 91, 36);
	button(Kind::Paste, left + 105, panel + 91, 36);
	button(Kind::Solo, right, panel + 91, 30);
	button(Kind::Mute, right + 33, panel + 91, 30);
	button(Kind::Lock, right + 66, panel + 91, 30);
	add(Kind::Operator, m_selected, RowFreqMode, right + 102, panel + 91, 13, 22, 64, 0);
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
	m_hintRect = box(6, more ? 342 : 280, more ? 590 : 398, 11);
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
	case Kind::Lock: return (m_patch.locked >> cell.op) & 1;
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
		case RowFreqMode: return {{0, _T("Follows note")}, {1, _T("Fixed")}};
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
	case Kind::Lock: return _T("Lock");
	case Kind::Copy: return _T("Copy");
	case Kind::Paste: return _T("Paste");
	case Kind::Random: return _T("Random");
	case Kind::RandomMix: return _T("Options");
	case Kind::Init: return _T("Init");
	case Kind::Arrange: return _T("Arrange");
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
	case Kind::Lock: text.Format(_T("Random leaves operator %d, its wires and its place exactly as they are"), cell.op + 1); return text;
	case Kind::Advanced: return _T("Show every setting of the operator, the settings of the whole voice and the strength of all links");
	case Kind::Random: return _T("Random instrument (undo with Ctrl+Z)");
	case Kind::RandomKind: return _T("What the Random button makes. The kinds are modelled on real instruments, \"Anything goes\" is pure chance.");
	case Kind::RandomMix: return RandomSound::OptionsTooltip;
	case Kind::Copy: text.Format(_T("Copy the sound of operator %d, without its wires. Or drag an operator onto another with Ctrl"), cell.op + 1); return text;
	case Kind::Paste:
		if(!m_copied)
			return _T("Nothing copied yet");
		if(GroupOf(cell.op) != (1u << cell.op))
			return _T("Paste the copied sound into all selected operators, their wires stay");
		text.Format(_T("Paste the copied sound into operator %d, its wires stay. Works between instruments too"), cell.op + 1);
		return text;
	case Kind::Arrange: return _T("Place the operators on the scheme automatically");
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
		bool back = false;      // Замыкает петлю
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
	for(const auto &edge : graph.edges)
	{
		if(edge.back)
			continue;
		int last = edge.from;
		for(int column = graph.column[edge.from] - 1; column > (edge.to < 0 ? -1 : graph.column[edge.to]); column--)
		{
			const int node = static_cast<int>(nodes.size());
			nodes.emplace_back();
			columns[column].push_back(node);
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
	// Пустые ряды между группами убираются.
	std::vector<std::pair<double, int>> order;
	for(const auto &column : columns)
	{
		for(const int node : column)
			order.emplace_back(nodes[node].row, node);
	}
	std::sort(order.begin(), order.end());
	double removed = 0.0;
	for(size_t i = 0; i < order.size(); i++)
	{
		if(i)
			removed += std::max(0.0, order[i].first - order[i - 1].first - 1.0);
		nodes[order[i].second].row = order[i].first - removed;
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


// Расстановка на экране. Размер операторов зависит только от окна, чтобы при
// перестановке и новых связях ничего не прыгало.
struct OFM8InstrDlg::Geometry
{
	struct Edge
	{
		Wire wire;
		std::vector<Gdiplus::PointF> bezier;  // начало, затем по три точки на звено
		std::vector<Gdiplus::PointF> line;    // та же кривая отрезками
		Gdiplus::PointF Middle() const { return line[line.size() / 2]; }
	};
	uint8 placed = 0;
	float nodeW = 0.0f, nodeH = 0.0f, port = 0.0f, lock = 0.0f, unit = 1.0f;
	Gdiplus::RectF area;  // где могут стоять середины операторов
	std::array<Gdiplus::PointF, Ops> node;
	Gdiplus::RectF out;
	std::vector<Edge> edges;
	std::vector<std::array<Gdiplus::PointF, 2>> guides;  // к кому прилип оператор

	Gdiplus::PointF Input(int op) const { return op < 0 ? Gdiplus::PointF(out.X, out.Y + out.Height / 2) : Gdiplus::PointF(node[op].X - nodeW / 2, node[op].Y); }
	Gdiplus::PointF Output(int op) const { return Gdiplus::PointF(node[op].X + nodeW / 2, node[op].Y); }
	// Замок — на верхнем крае оператора.
	Gdiplus::PointF Lock(int op) const { return Gdiplus::PointF(node[op].X, node[op].Y - nodeH / 2); }
	bool OnNode(int op, CPoint point) const { return std::abs(point.x - node[op].X) <= nodeW / 2 && std::abs(point.y - node[op].Y) <= nodeH / 2; }
};


bool OFM8InstrDlg::IsArranged() const
{
	return std::any_of(m_patch.ops.begin(), m_patch.ops.end(), [](const auto &op) { return op.placeX == OFM8Patch::AutoPlace || op.placeY == OFM8Patch::AutoPlace; });
}


void OFM8InstrDlg::Snap(Geometry &geo, float &atX, float &atY, uint8 skip) const
{
	const auto inside = [](float value, float low, float high) { return std::max(std::min(value, high), low); };
	const Gdiplus::PointF free(inside(atX, geo.area.X, geo.area.GetRight()), inside(atY, geo.area.Y, geo.area.GetBottom()));
	atX = free.X;
	atY = free.Y;
	// С Alt — без прилипания.
	if(::GetKeyState(VK_MENU) < 0)
		return;
	struct Best
	{
		float distance, value = 0.0f;
		Gdiplus::PointF to;
		bool found = false;
		void Try(float at, float target, float low, float high, Gdiplus::PointF from)
		{
			if(target < low || target > high || std::abs(at - target) >= distance)
				return;
			distance = std::abs(at - target);
			value = target;
			to = from;
			found = true;
		}
	};
	const float reach = m_textHeight * 0.5f, stepX = geo.nodeW * 1.5f, stepY = geo.nodeH * 1.4f;
	Best x{reach}, y{reach};
	const auto tryX = [&](float target, Gdiplus::PointF from) { x.Try(free.X, target, geo.area.X, geo.area.GetRight(), from); };
	const auto tryY = [&](float target, Gdiplus::PointF from) { y.Try(free.Y, target, geo.area.Y, geo.area.GetBottom(), from); };
	for(int op = 0; op < Ops; op++)
	{
		if((skip >> op) & 1)
			continue;
		const auto &node = geo.node[op];
		tryX(node.X, node);
		tryY(node.Y, node);
		if(std::abs(node.Y - free.Y) < geo.nodeH)
		{
			tryX(node.X - stepX, node);
			tryX(node.X + stepX, node);
		}
		if(std::abs(node.X - free.X) < geo.nodeW)
		{
			tryY(node.Y - stepY, node);
			tryY(node.Y + stepY, node);
		}
	}
	const Gdiplus::PointF out(geo.out.X + geo.out.Width / 2, geo.out.Y + geo.out.Height / 2);
	tryY(out.Y, out);
	const Gdiplus::PointF at(x.found ? x.value : free.X, y.found ? y.value : free.Y);
	if(x.found)
		geo.guides.push_back({at, x.to});
	if(y.found && !(x.found && x.to.Equals(y.to)))
		geo.guides.push_back({at, y.to});
	atX = at.X;
	atY = at.Y;
}


OFM8InstrDlg::Geometry OFM8InstrDlg::GetGeometry() const
{
	Geometry g;
	const Graph graph = Arrange(Targets(), HeardMask());
	g.placed = graph.placed;
	const float text = static_cast<float>(m_textHeight), margin = text * 0.5f, loop = text * 0.75f;
	const Gdiplus::RectF field(m_graphRect.left + margin, m_graphRect.top + margin + loop, m_graphRect.Width() - margin * 2, m_graphRect.Height() - margin * 2 - loop - text);
	g.unit = std::max(text / 11.0f, 1.0f);
	const float outW = text * 2.6f;
	g.nodeH = std::clamp(field.Height / Ops * 0.93f, 6.0f, text * 2.5f);
	g.nodeW = std::clamp((field.Width - outW) / Ops * 0.86f, text * 2.0f, text * 8.0f);
	g.lock = std::min(text * 0.52f, g.nodeH * 0.42f);
	g.port = std::clamp(g.nodeH * 0.2f, g.unit * 2.2f, g.unit * 4.5f);
	g.out = Gdiplus::RectF(field.GetRight() - outW, field.Y + field.Height / 2 - text, outW, text * 2);
	g.area.X = field.X + g.port + g.nodeW / 2;
	g.area.Y = field.Y + g.nodeH / 2;
	g.area.Width = std::max(g.out.X - g.nodeW * 0.4f - g.nodeW / 2 - g.area.X, 1.0f);
	g.area.Height = std::max(field.Height - g.nodeH, 1.0f);

	if(IsArranged())
	{
		// Незанятые операторы — столбцом у левого края.
		const int unused = Ops - static_cast<int>(std::popcount(g.placed)), columns = std::max(graph.columns + (unused ? 1 : 0), 2);
		// Проводу, который возвращается к первому столбцу, нужно место слева.
		const bool returns = !unused && std::any_of(graph.edges.begin(), graph.edges.end(), [](const auto &edge) { return edge.back; });
		const float room = g.area.Width - (returns ? g.nodeW * 0.25f : 0.0f), stepX = std::min(room / (columns - 1), g.nodeW * 2.4f);
		const float right = g.area.GetRight() - std::max(0.0f, (room - stepX * (columns - 1)) * 0.3f);
		const auto stepY = [&g](double rows) { return static_cast<float>(std::min(g.area.Height / std::max(rows - 1.0, 1.0), g.nodeH * 2.0)); };
		const float middle = g.area.Y + g.area.Height / 2, row = stepY(graph.rows), freeRow = stepY(unused);
		for(int op = 0, index = 0; op < Ops; op++)
		{
			if((g.placed >> op) & 1)
				g.node[op] = Gdiplus::PointF(right - graph.column[op] * stepX, middle + static_cast<float>(graph.row[op] - (graph.rows - 1.0) / 2.0) * row);
			else
				g.node[op] = Gdiplus::PointF(g.area.X, middle + (index++ - (unused - 1) / 2.0f) * freeRow);
		}
	} else
	{
		for(int op = 0; op < Ops; op++)
			g.node[op] = Gdiplus::PointF(g.area.X + g.area.Width * m_patch.ops[op].placeX / 65534.0f, g.area.Y + g.area.Height * m_patch.ops[op].placeY / 65534.0f);
	}
	const uint8 moved = m_graphDrag == Drag::Move && m_graphMoved ? GroupOf(m_dragOp) : uint8(0);
	if(moved)
	{
		// Группа движется целиком и упирается в край, не меняя своей формы.
		float left = FLT_MAX, top = FLT_MAX, right = -FLT_MAX, bottom = -FLT_MAX;
		for(int op = 0; op < Ops; op++)
		{
			if(!((moved >> op) & 1))
				continue;
			left = std::min(left, g.node[op].X);
			right = std::max(right, g.node[op].X);
			top = std::min(top, g.node[op].Y);
			bottom = std::max(bottom, g.node[op].Y);
		}
		const auto shift = [](float wanted, float low, float high) { return std::max(std::min(wanted, high), low); };
		Gdiplus::PointF wanted(static_cast<float>(m_graphPoint.x - m_graphGrab.x), static_cast<float>(m_graphPoint.y - m_graphGrab.y));
		Snap(g, wanted.X, wanted.Y, moved);
		const float dx = shift(wanted.X - g.node[m_dragOp].X, g.area.X - left, g.area.GetRight() - right);
		const float dy = shift(wanted.Y - g.node[m_dragOp].Y, g.area.Y - top, g.area.GetBottom() - bottom);
		// Группа упёрлась в край раньше — прилипания нет.
		if(std::abs(g.node[m_dragOp].X + dx - wanted.X) > 0.5f || std::abs(g.node[m_dragOp].Y + dy - wanted.Y) > 0.5f)
			g.guides.clear();
		for(int op = 0; op < Ops; op++)
		{
			if((moved >> op) & 1)
				g.node[op] = Gdiplus::PointF(g.node[op].X + dx, g.node[op].Y + dy);
		}
	}

	const auto addWire = [&g](const Wire &wire, std::vector<Gdiplus::PointF> bezier)
	{
		Geometry::Edge edge;
		edge.wire = wire;
		edge.line.push_back(bezier.front());
		const int steps = bezier.size() > 16 ? 3 : 16;
		for(size_t i = 0; i + 3 < bezier.size(); i += 3)
		{
			for(int step = 1; step <= steps; step++)
			{
				const float b = static_cast<float>(step) / steps, a = 1.0f - b, w0 = a * a * a, w1 = 3 * a * a * b, w2 = 3 * a * b * b, w3 = b * b * b;
				edge.line.emplace_back(bezier[i].X * w0 + bezier[i + 1].X * w1 + bezier[i + 2].X * w2 + bezier[i + 3].X * w3,
					bezier[i].Y * w0 + bezier[i + 1].Y * w1 + bezier[i + 2].Y * w2 + bezier[i + 3].Y * w3);
			}
		}
		edge.bezier = std::move(bezier);
		g.edges.push_back(std::move(edge));
	};
	for(int op = 0; op < Ops; op++)
	{
		if(!m_patch.ops[op].input[op])
			continue;
		// Обратная связь — петля над оператором.
		addWire({op, op}, FMNodes::FeedbackLoop(g.node[op], g.nodeW, g.nodeH, loop));
	}
	const auto targets = Targets();
	FMNodes::WireRouter router;
	router.width = g.nodeW;
	router.height = g.nodeH;
	router.outLeft = g.out.X;
	router.field = Gdiplus::RectF(m_graphRect.left + g.unit * 2, m_graphRect.top + g.unit * 3, m_graphRect.Width() - g.unit * 4, m_graphRect.Height() - text * 1.3f - g.unit * 3);
	// Свободный оператор можно вставить в провод, поэтому, пока его тащат, провода его не обходят.
	const int inserted = moved == (1u << std::max(m_dragOp, 0)) && IsFree(m_dragOp) ? m_dragOp : -1;
	std::vector<Wire> wires;
	for(int op = 0; op < Ops; op++)
	{
		const float x = g.node[op].X, y = g.node[op].Y;
		const float above = m_patch.ops[op].input[op] ? loop * 0.7f : 0.0f;
		if(op != inserted)
		{
			const bool listens = std::any_of(targets.begin(), targets.end(), [op](uint8 mask) { return (mask >> op) & 1; });
			router.boxes.push_back({x - g.nodeW / 2, y - g.nodeH / 2 - above, x + g.nodeW / 2, y + g.nodeH / 2, op, targets[op] | (m_patch.ops[op].output ? 0x80000000u : 0u), listens});
		}
		for(int to = -1; to < Ops; to++)
		{
			if(to < 0 ? m_patch.ops[op].output : (targets[op] >> to) & 1)
				wires.push_back({op, to});
		}
	}
	const auto order = [&g](const Wire &wire)
	{
		const float length = g.Input(wire.to).X - g.Output(wire.from).X;
		return std::make_pair(length < 0, std::abs(length));
	};
	std::stable_sort(wires.begin(), wires.end(), [&](const Wire &a, const Wire &b) { return order(a) < order(b); });
	for(const auto &wire : wires)
		addWire(wire, router.Route(g.Output(wire.from), g.Input(wire.to)));
	// Порядок проводов не должен зависеть от того, где стоят операторы.
	std::stable_sort(g.edges.begin(), g.edges.end(), [](const auto &a, const auto &b)
	{
		const auto key = [](const Wire &wire) { return wire.from == wire.to ? wire.from - Ops : wire.from * (Ops + 1) + wire.to + 1; };
		return key(a.wire) < key(b.wire);
	});
	return g;
}


static float LineDistance(const std::vector<Gdiplus::PointF> &line, float x, float y)
{
	float best = FLT_MAX;
	for(size_t i = 1; i < line.size(); i++)
	{
		const float dx = line[i].X - line[i - 1].X, dy = line[i].Y - line[i - 1].Y, length = dx * dx + dy * dy;
		const float at = length > 0 ? std::clamp(((x - line[i - 1].X) * dx + (y - line[i - 1].Y) * dy) / length, 0.0f, 1.0f) : 0.0f;
		best = std::min(best, std::hypot(line[i - 1].X + dx * at - x, line[i - 1].Y + dy * at - y));
	}
	return best;
}


OFM8InstrDlg::Spot OFM8InstrDlg::SpotAt(const Geometry &geo, CPoint point) const
{
	const float x = static_cast<float>(point.x), y = static_cast<float>(point.y), reach = std::max(geo.port * 1.6f, geo.unit * 5.0f);
	const auto onPort = [&](const Gdiplus::PointF &port) { return std::hypot(port.X - x, port.Y - y) <= reach; };
	// Сверху тот, кто нарисован последним.
	for(int op = Ops - 1; op >= 0; op--)
	{
		// Замок виден у запертых и у того, кто под мышью.
		if((((m_patch.locked >> op) & 1) || m_spot.op == op) && std::hypot(geo.Lock(op).X - x, geo.Lock(op).Y - y) <= geo.lock)
			return {Spot::Lock, op, {}};
		if(onPort(geo.Output(op)))
			return {Spot::Output, op, {}};
		if(onPort(geo.Input(op)))
			return {Spot::Input, op, {}};
		if(geo.OnNode(op, point))
			return {Spot::Node, op, {}};
	}
	if(onPort(geo.Input(-1)) || (x >= geo.out.X && x <= geo.out.GetRight() && y >= geo.out.Y && y <= geo.out.GetBottom()))
		return {Spot::Input, -1, {}};
	Spot spot;
	float best = geo.unit * 5.0f;
	for(const auto &edge : geo.edges)
	{
		if(const float distance = LineDistance(edge.line, x, y); distance < best)
		{
			best = distance;
			spot = {Spot::Link, -1, edge.wire};
		}
	}
	return spot;
}


bool OFM8InstrDlg::IsFree(int op) const
{
	if(op < 0 || m_patch.ops[op].output || Targets()[op])
		return false;
	for(int from = 0; from < Ops; from++)
	{
		if(from != op && m_patch.ops[op].input[from])
			return false;
	}
	return true;
}


OFM8InstrDlg::Wire OFM8InstrDlg::InsertAt(const Geometry &geo) const
{
	if(m_graphDrag != Drag::Move || !m_graphMoved || GroupOf(m_dragOp) != (1u << m_dragOp) || !IsFree(m_dragOp))
		return {};
	Wire wire;
	float best = geo.nodeH * 0.5f;
	for(const auto &edge : geo.edges)
	{
		if(edge.wire.from == edge.wire.to)
			continue;
		if(const float distance = LineDistance(edge.line, geo.node[m_dragOp].X, geo.node[m_dragOp].Y); distance < best)
		{
			best = distance;
			wire = edge.wire;
		}
	}
	return wire;
}


// Операторы, которых касается рамка.
uint8 OFM8InstrDlg::FramedMask(const Geometry &geo) const
{
	uint8 mask = m_frameKeep;
	CRect rect(m_graphStart, m_graphPoint);
	rect.NormalizeRect();
	for(int op = 0; op < Ops; op++)
	{
		const auto &node = geo.node[op];
		if(node.X + geo.nodeW / 2 >= rect.left && node.X - geo.nodeW / 2 <= rect.right && node.Y + geo.nodeH / 2 >= rect.top && node.Y - geo.nodeH / 2 <= rect.bottom)
			mask |= static_cast<uint8>(1u << op);
	}
	return mask;
}


// Связь как обычное значение редактора: перетаскивание, колесо, ввод числа.
OFM8InstrDlg::Cell OFM8InstrDlg::WireCell(const Geometry &geo, const Wire &wire) const
{
	Cell cell;
	cell.kind = wire.to < 0 ? Kind::Output : Kind::Input;
	cell.op = wire.to < 0 ? wire.from : wire.to;
	cell.row = wire.to < 0 ? 0 : wire.from;
	cell.style = Style::Link;
	for(const auto &edge : geo.edges)
	{
		if(!(edge.wire == wire))
			continue;
		const auto middle = edge.Middle();
		cell.rect = CRect(CPoint(static_cast<int>(middle.X) - m_textHeight * 5 / 4, static_cast<int>(middle.Y) - m_textHeight / 2 - 1), CSize(m_textHeight * 5 / 2, m_textHeight + 2));
		cell.control = cell.value = cell.rect;
	}
	return cell;
}


struct OFM8InstrDlg::Sprout
{
	int op = -1;
	Gdiplus::PointF at;
	Wire wire;
};


void OFM8InstrDlg::PaintGraph(CDC &dc)
{
	const COLORREF back = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT), dim = ::GetSysColor(COLOR_GRAYTEXT),
		frame = ::GetSysColor(COLOR_BTNSHADOW), accent = FMAccentColor();
	dc.FillSolidRect(m_graphRect, back);
	Geometry geo = GetGeometry();
	const Sprout sprout = GetSprout(geo);
	if(sprout.op >= 0)
		geo.node[sprout.op] = sprout.at;
	const uint8 heardMask = HeardMask(), mutedMask = MutedMask(), usedMask = m_patch.UsedMask();
	const float unit = geo.unit, halfW = geo.nodeW / 2, halfH = geo.nodeH / 2, reach = geo.port;
	const bool wiring = m_graphDrag == Drag::Wire && m_graphMoved, framing = m_graphDrag == Drag::Frame && m_graphMoved;
	const int copyTo = CopyTarget(geo);
	const uint8 group = framing ? FramedMask(geo) : m_group;
	const Wire target = wiring ? DropWire(geo) : Wire{};
	const Wire hot = m_dragging && m_drag.style == Style::Link ? (m_drag.kind == Kind::Output ? Wire{m_drag.op, -1} : Wire{m_drag.row, m_drag.op})
		: m_graphDrag == Drag::None ? m_spot.wire : InsertAt(geo);
	FMNodes::PaintGrid(dc, m_graphRect, m_textHeight, unit);
	dc.SetBkMode(TRANSPARENT);
	{
		Gdiplus::Graphics g(dc.m_hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
		g.SetClip(Gdiplus::RectF(static_cast<float>(m_graphRect.left), static_cast<float>(m_graphRect.top), static_cast<float>(m_graphRect.Width()), static_cast<float>(m_graphRect.Height())));
		if(!geo.guides.empty())
		{
			Gdiplus::Pen guide(GdipColor(accent, 130), unit);
			guide.SetDashStyle(Gdiplus::DashStyleDash);
			for(const auto &line : geo.guides)
				g.DrawLine(&guide, line[0], line[1]);
		}
		for(const auto &edge : geo.edges)
		{
			if(wiring && m_loose == edge.wire)
				continue;
			const bool silent = !((usedMask >> edge.wire.from) & 1) || ((mutedMask >> edge.wire.from) & 1), bright = hot == edge.wire;
			// Слабая связь тоньше.
			const float width = unit * (1.0f + 1.6f * Link(edge.wire) / OFM8Patch::MaxLevel);
			const float lit = FMNodes::Light(m_activity[edge.wire.from]) * (0.4f + 0.6f * Link(edge.wire) / OFM8Patch::MaxLevel);
			FMNodes::PaintWire(g, edge.bezier, width, unit, edge.wire.to < 0, silent, bright, lit, accent);
		}
		if(wiring)
		{
			const Gdiplus::PointF mouse(static_cast<float>(m_graphPoint.x), static_cast<float>(m_graphPoint.y));
			const Wire shown = sprout.op >= 0 ? sprout.wire : target;
			const auto curve = FMNodes::WireRouter::Curve(shown.from >= 0 ? geo.Output(shown.from) : mouse, shown.to >= -1 ? geo.Input(shown.to) : mouse, geo.nodeW);
			Gdiplus::Pen pen(GdipColor(accent), unit * 2.2f);
			if(!shown)
				pen.SetDashStyle(Gdiplus::DashStyleDash);
			g.DrawBeziers(&pen, curve.data(), static_cast<INT>(curve.size()));
		}
		const auto hotPort = [&](Spot::Type type, int op)
		{
			if(wiring)
				return target && (type == Spot::Output ? target.from : target.to) == op;
			return m_graphDrag == Drag::None && !m_dragging && m_spot.type == type && m_spot.op == op;
		};
		const auto targets = Targets();
		for(int op = 0; op < Ops; op++)
		{
			const auto &data = m_patch.ops[op];
			FMNodes::Node node;
			node.number = op + 1;
			node.at = geo.node[op];
			node.width = geo.nodeW;
			node.height = geo.nodeH;
			node.port = geo.port;
			node.lock = geo.lock;
			node.unit = unit;
			node.textHeight = m_textHeight;
			node.placed = (geo.placed >> op) & 1;
			node.heard = (heardMask >> op) & 1;
			node.silent = !((usedMask >> op) & 1);
			node.muted = (mutedMask >> op) & 1;
			node.selected = group ? ((group >> op) & 1) != 0 : op == m_selected;
			node.locked = (m_patch.locked >> op) & 1;
			node.showLock = m_graphDrag == Drag::None && !m_dragging && m_spot.op == op;
			node.hotLock = m_spot.type == Spot::Lock;
			node.inputWired = std::any_of(data.input.begin(), data.input.end(), [](uint8 v) { return v != 0; });
			node.outputWired = node.heard || targets[op] || data.input[op];
			node.hotInput = hotPort(Spot::Input, op);
			node.hotOutput = hotPort(Spot::Output, op);
			node.activity = m_activity[op];
			node.envelope = m_envelopes[op].GetPicture();
			node.level = (OFM8Patch::MaxLevel - std::min(data.level, OFM8Patch::MaxLevel)) / static_cast<float>(OFM8Patch::MaxLevel);
			Cell cell;
			cell.kind = Kind::Operator;
			cell.op = op;
			cell.row = RowRatio;
			node.ratio = ValueText(cell);
			cell.row = RowLevel;
			node.loudness = ValueText(cell);
			node.loudness.Replace(_T(" dB"), _T(""));  // Целиком не влезает
			FMNodes::PaintNode(dc, g, node, accent, [&data](Gdiplus::Graphics &to, float x, float y, float w, float h, COLORREF color, float line) { DrawWave(to, data.wave, x, y, w, h, color, line); });
		}
		Gdiplus::Pen accentPen(GdipColor(accent), unit * 1.5f);
		Gdiplus::SolidBrush outFill(GdipColor(Blend(back, accent, 50)));
		FMNodes::PaintBox(g, geo.out, unit * 4, &outFill, accentPen);
		FMNodes::PaintPort(g, geo.Input(-1), reach, unit, heardMask != 0, hotPort(Spot::Input, -1), accent);
		if(framing)
		{
			CRect rect(m_graphStart, m_graphPoint);
			rect.NormalizeRect();
			const Gdiplus::Rect box(rect.left, rect.top, rect.Width(), rect.Height());
			Gdiplus::SolidBrush fill(GdipColor(accent, 30));
			Gdiplus::Pen edge(GdipColor(accent), 1.0f);
			g.FillRectangle(&fill, box);
			g.DrawRectangle(&edge, box);
		}
	}
	DarkUI::Frame(dc, m_graphRect, ::GetSysColor(COLOR_BTNFACE), frame);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(accent);
	CRect out(static_cast<int>(geo.out.X + reach), static_cast<int>(geo.out.Y), static_cast<int>(geo.out.GetRight()), static_cast<int>(geo.out.GetBottom()));
	dc.DrawText(Lang::Tr(_T("Out")), out, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	if(m_graphDrag == Drag::Copy && m_graphMoved)
	{
		CRect target;
		if(copyTo >= 0)
			target.SetRect(static_cast<int>(geo.node[copyTo].X - halfW), static_cast<int>(geo.node[copyTo].Y - halfH), static_cast<int>(geo.node[copyTo].X + halfW), static_cast<int>(geo.node[copyTo].Y + halfH));
		FMNodes::PaintCopy(dc, m_graphRect, m_graphPoint, m_textHeight, unit, accent, m_copySwap, m_dragOp, copyTo, target);
	}
	// Сила связи под мышью — у самого провода.
	if(hot && m_graphDrag == Drag::None)
	{
		Cell cell = WireCell(geo, hot);
		dc.FillSolidRect(cell.rect, Blend(back, accent, 70));
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(text);
		dc.DrawText(Lang::Tr(ValueText(cell)), cell.rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}
	dc.SetTextColor(dim);
	CRect hint(m_graphRect.left + m_textHeight / 2, m_graphRect.bottom - m_textHeight - 3, m_graphRect.right - 4, m_graphRect.bottom - 1);
	dc.DrawText(Lang::Tr(_T("Drag from a right dot to a left dot or Out to connect. Drag over an empty place to select.")), hint, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}


CString OFM8InstrDlg::GraphHintText() const
{
	CString text;
	if(m_graphDrag == Drag::Wire)
		return m_loose ? _T("Release on another operator to move the wire, on an empty place to remove it") : FreeOperator() < 0
			? _T("Release on another operator or on Out to connect, on the operator's own other dot for feedback")
			: _T("Release on another operator or on Out to connect, on the operator's own other dot for feedback, on an empty place to put a free operator there");
	if(m_graphDrag == Drag::Move)
		return _T("The operator lines up with its neighbours, with Alt it moves freely. An unconnected operator dropped on a wire is inserted into it");
	if(m_graphDrag == Drag::Copy)
		return m_copySwap ? _T("Release on another operator: the two swap their sounds, wires stay") : _T("Release on another operator: it gets the sound of this one, wires stay");
	if(m_graphDrag == Drag::Frame)
		return _T("Operators touched by the frame are selected together. Shift or Ctrl: add to the selection");
	if(m_spot.type == Spot::Node && ((m_group >> m_spot.op) & 1))
		return _T("Selected operators: drag, wheel, padlock and right-click act on all of them. Shift or Ctrl + click: take one off, click on an empty place: deselect");
	switch(m_spot.type)
	{
	case Spot::Node: text.Format(_T("Operator %d: drag to move, wheel: volume, Shift + wheel: frequency multiplier, right-click: mute, Shift + right-click: add to solo or take off, hold the right button and sweep to catch more operators, drag onto another with Ctrl: copy, with Shift: swap"), m_spot.op + 1); break;
	case Spot::Lock: text.Format(((m_patch.locked >> m_spot.op) & 1) ? _T("Operator %d is locked: Random leaves it and its wires exactly as they are. Click to unlock.") : _T("Lock operator %d: Random will leave it and its wires exactly as they are"), m_spot.op + 1); break;
	case Spot::Output: text.Format(_T("Output of operator %d: drag to another operator or to Out"), m_spot.op + 1); break;
	case Spot::Input:
		if(m_spot.op < 0)
			return _T("What is connected to Out is heard. Drag from the dot to take a wire off.");
		text.Format(_T("Input of operator %d: drag to connect or to take a wire off"), m_spot.op + 1);
		break;
	case Spot::Link:
		text = HintText(WireCell(GetGeometry(), m_spot.wire));
		text += _T(". Drag up or down or turn the wheel: strength, right-click: remove");
		break;
	default: break;
	}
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
	m_envelope.SetState(m_states[op]);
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


// Расстановка редактора становится расстановкой инструмента: после этого новые
// связи не двигают операторы.
void OFM8InstrDlg::KeepPlaces()
{
	if(!IsArranged())
		return;
	const Geometry geo = GetGeometry();
	for(int op = 0; op < Ops; op++)
		SetPlace(geo, op);
}


void OFM8InstrDlg::SetPlace(const Geometry &geo, int op)
{
	const auto part = [](float value) { return static_cast<uint16>(std::clamp(mpt::saturate_round<int>(value * 65534.0f), 0, 65534)); };
	m_patch.ops[op].placeX = part((geo.node[op].X - geo.area.X) / geo.area.Width);
	m_patch.ops[op].placeY = part((geo.node[op].Y - geo.area.Y) / geo.area.Height);
}


// Молчащий оператор, который подключили, должен стать слышен.
void OFM8InstrDlg::WakeOperator(const Wire &wire)
{
	if(m_patch.ops[wire.from].level < OFM8Patch::MaxLevel)
		return;
	Cell level;
	level.kind = Kind::Operator;
	level.op = wire.from;
	level.row = RowLevel;
	StoreValue(level, wire.to < 0 ? 12 : 32);
}


void OFM8InstrDlg::SetLink(const Wire &wire, uint8 strength)
{
	if(!m_holder || !wire || Link(wire) == strength)
		return;
	PrepareUndo();
	m_undoCell = {};
	KeepPlaces();
	Link(wire) = strength;
	if(strength)
		WakeOperator(wire);
	Commit();
}


// Чем станет провод, который тянут, если отпустить его здесь. Петля на самого
// себя — только точно в свой вход (или из своего выхода), а не случайно.
OFM8InstrDlg::Wire OFM8InstrDlg::DropWire(const Geometry &geo) const
{
	Wire wire = m_dragWire;
	const Spot over = SpotAt(geo, m_graphPoint);
	if(over.type != Spot::Node && over.type != Spot::Lock && over.type != Spot::Input && over.type != Spot::Output)
		return wire;
	if(wire.from >= 0)
	{
		if(over.op != wire.from || over.type == Spot::Input)
			wire.to = over.op;
	} else if(over.op >= 0 && (over.op != wire.to || over.type == Spot::Output))
	{
		wire.from = over.op;
	}
	return wire;
}


// Первый оператор, который ни с чем не соединён и не заперт.
int OFM8InstrDlg::FreeOperator() const
{
	const auto targets = Targets();
	for(int op = 0; op < Ops; op++)
	{
		const auto &data = m_patch.ops[op];
		// От кого тянут провод, тот уже занят.
		if(op == m_dragWire.from || op == m_dragWire.to)
			continue;
		if(!data.output && !targets[op] && !((m_patch.locked >> op) & 1) && std::all_of(data.input.begin(), data.input.end(), [](uint8 v) { return !v; }))
			return op;
	}
	return -1;
}


OFM8InstrDlg::Sprout OFM8InstrDlg::GetSprout(Geometry &geo) const
{
	// Снятый со входа провод в пустоте пропадает, как и раньше.
	if(m_graphDrag != Drag::Wire || !m_graphMoved || m_loose || !m_graphRect.PtInRect(m_graphPoint))
		return {};
	const auto over = SpotAt(geo, m_graphPoint).type;
	if((over != Spot::Nothing && over != Spot::Link) || std::abs(m_graphPoint.x - m_graphStart.x) + std::abs(m_graphPoint.y - m_graphStart.y) < geo.nodeH)
		return {};
	Sprout sprout;
	sprout.op = FreeOperator();
	if(sprout.op < 0)
		return {};
	// Мышь держит ту точку, к которой придёт провод.
	const bool forward = m_dragWire.from >= 0;
	sprout.wire = forward ? Wire{m_dragWire.from, sprout.op} : Wire{sprout.op, m_dragWire.to};
	// Сам свободный оператор уйдёт со своего места.
	sprout.at = Gdiplus::PointF(m_graphPoint.x + (forward ? geo.nodeW / 2 : -geo.nodeW / 2), static_cast<float>(m_graphPoint.y));
	Snap(geo, sprout.at.X, sprout.at.Y, static_cast<uint8>(1u << sprout.op));
	return sprout;
}


void OFM8InstrDlg::FinishGraphDrag(CPoint point)
{
	m_graphPoint = point;
	Geometry geo = GetGeometry();
	const Sprout sprout = GetSprout(geo);
	const Drag drag = m_graphDrag;
	const bool moved = m_graphMoved;
	const int op = m_dragOp;
	const Wire insert = InsertAt(geo), loose = m_loose, wire = DropWire(geo);
	const int copyTo = CopyTarget(geo);
	const uint8 framed = drag != Drag::Frame ? uint8(0) : moved ? FramedMask(geo) : m_frameKeep;
	ReleaseCapture();
	m_graphMoved = false;
	if(!m_holder)
		return;
	if(drag == Drag::Copy)
	{
		if(!moved)
		{
			ToggleGroup(op);
			return;
		}
		if(copyTo >= 0)
		{
			PrepareUndo();
			m_undoCell = {};
			const OperatorSound from = GetSound(op), to = GetSound(copyTo);
			SetSound(copyTo, from);
			if(m_copySwap)
				SetSound(op, to);
			m_group = 0;
			Select(copyTo);
			Commit();
		}
		return;
	}
	if(drag == Drag::Frame)
	{
		// Один оператор — просто выбранный, а не группа.
		m_group = std::has_single_bit(framed) ? uint8(0) : framed;
		if(framed && !((framed >> m_selected) & 1))
			Select(std::countr_zero(framed));
		Invalidate(FALSE);
		return;
	}
	if(!moved)
	{
		if(drag == Drag::Wire && m_spot.op >= 0)
			Select(m_spot.op);
		return;
	}
	if(drag == Drag::Move)
	{
		PrepareUndo();
		m_undoCell = {};
		KeepPlaces();
		for(int i = 0; i < Ops; i++)
		{
			if((GroupOf(op) >> i) & 1)
				SetPlace(geo, i);
		}
		if(insert)
		{
			// Свободный оператор отпустили на провод — он встаёт в разрыв.
			const Wire before{insert.from, op}, after{op, insert.to};
			Link(after) = Link(insert);
			Link(before) = OFM8Patch::MaxLevel;
			Link(insert) = 0;
			WakeOperator(after);
		}
		Commit();
		return;
	}
	if(sprout.op >= 0)
	{
		PrepareUndo();
		m_undoCell = {};
		KeepPlaces();
		geo.node[sprout.op] = sprout.at;
		SetPlace(geo, sprout.op);
		Link(sprout.wire) = OFM8Patch::MaxLevel;
		WakeOperator(sprout.wire);
		m_group = 0;
		Select(sprout.op);
		Commit();
		return;
	}
	if(wire == loose)
		return;
	if(!loose)
	{
		if(wire && !Link(wire))
			SetLink(wire, wire.from == wire.to ? 95 : OFM8Patch::MaxLevel);
		return;
	}
	PrepareUndo();
	m_undoCell = {};
	KeepPlaces();
	const uint8 strength = Link(loose);
	Link(loose) = 0;
	if(wire && !Link(wire))
		Link(wire) = strength;
	Commit();
}


// Правая кнопка на схеме: оператор (или группа) замолкает или звучит снова; соло
// при этом снимается, а остальные остаются такими, какими слышны сейчас.
// С Shift — соло вдобавок к тем, кто уже в соло, или снять его.
void OFM8InstrDlg::ToggleOperator(int op, bool mute)
{
	const uint8 ops = GroupOf(op), muted = MutedMask();
	if(mute)
	{
		m_muteBits = static_cast<uint8>(((muted >> op) & 1) ? muted & ~ops : muted | ops);
		m_soloBits = 0;
	} else
	{
		m_soloBits = static_cast<uint8>(((m_soloBits >> op) & 1) ? m_soloBits & ~ops : m_soloBits | ops);
	}
	ApplyMute();
}


void OFM8InstrDlg::SetSound(int op, const OperatorSound &sound)
{
	const auto old = m_patch.ops[op];
	auto &data = m_patch.ops[op];
	data = sound.settings;
	data.output = old.output;
	data.input = old.input;
	data.input[op] = sound.feedback;
	data.placeX = old.placeX;
	data.placeY = old.placeY;
}


void OFM8InstrDlg::PasteOperator()
{
	if(!m_holder || !m_copied)
		return;
	const OFM8Patch before = m_patch;
	for(int op = 0; op < Ops; op++)
	{
		if((GroupOf(m_selected) >> op) & 1)
			SetSound(op, *m_copied);
	}
	if(m_patch == before)
		return;
	PrepareUndo();
	m_undoCell = {};
	Commit();
}


// Оператор, который получит звук, если отпустить мышь здесь; −1 — никто.
int OFM8InstrDlg::CopyTarget(const Geometry &geo) const
{
	if(m_graphDrag != Drag::Copy || !m_graphMoved)
		return -1;
	const Spot over = SpotAt(geo, m_graphPoint);
	return over.op != m_dragOp ? over.op : -1;
}


// Добавить к выделенным или убрать из них.
void OFM8InstrDlg::ToggleGroup(int op)
{
	m_group = static_cast<uint8>((m_group ? m_group : 1u << m_selected) ^ (1u << op));
	if(std::popcount(m_group) < 2)
	{
		if(m_group)
			Select(std::countr_zero(m_group));
		m_group = 0;
	} else if((m_group >> op) & 1)
	{
		Select(op);
	} else if(m_selected == op)
	{
		Select(std::countr_zero(m_group));
	}
	Invalidate(FALSE);
}


void OFM8InstrDlg::ToggleLock(int op)
{
	if(!m_holder)
		return;
	PrepareUndo();
	m_undoCell = {};
	const uint8 ops = GroupOf(op);
	m_patch.locked = static_cast<uint8>(((m_patch.locked >> op) & 1) ? m_patch.locked & ~ops : m_patch.locked | ops);
	Commit();
}


void OFM8InstrDlg::SetActivity(const std::array<uint8, OFM8Patch::Operators> &activity, const FMOperatorStates &states)
{
	m_states = states;
	m_envelope.SetState(states[m_selected]);
	for(int op = 0; op < Ops; op++)
		m_envelopes[op].Track(states[op]);
	if(!m_hWnd)
		return;
	std::array<int, OFM8Patch::Operators> positions;
	for(int op = 0; op < Ops; op++)
		positions[op] = static_cast<int>(m_envelopes[op].GetPicture().now * m_textHeight * 8.0f * 16.0f);
	const auto levels = FMNodes::DisplayLevels(activity, m_activity, m_lastActivity);
	if(levels == m_activity && positions == m_positions)
		return;
	m_activity = levels;
	m_positions = positions;
	InvalidateRect(m_graphRect, FALSE);
}


void OFM8InstrDlg::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	if(client.IsRectEmpty())
		return;
	const HDC canvas = m_canvas.Prepare(client.Width(), client.Height());
	if(!canvas)
		return;
	CDC memDC;
	memDC.Attach(canvas);
	// Пока играет музыка, меняется только схема.
	CRect part = dc.m_ps.rcPaint;
	if((part & m_graphRect) == part)
	{
		CFont *oldFont = memDC.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
		PaintGraph(memDC);
		memDC.SelectObject(oldFont);
	} else
	{
		Paint(memDC, client);
	}
	dc.BitBlt(part.left, part.top, part.Width(), part.Height(), &memDC, part.left, part.top, SRCCOPY);
	memDC.Detach();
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
		DarkUI::Panel(dc, rect, CLR_NONE, shadow);
		const CSize size = dc.GetTextExtent(Lang::Tr(caption));
		const CRect text(CPoint(rect.left + m_textHeight / 2, rect.top - m_textHeight / 2), CSize(size.cx + 6, size.cy));
		dc.FillSolidRect(text, back);
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(label);
		dc.TextOut(text.left + 3, text.top, Lang::Tr(caption));
	};
	const uint8 used = m_patch.UsedMask(), bit = static_cast<uint8>(1u << m_selected);
	CString caption;
	caption.Format(!(PlacedMask() & bit) ? _T("Operator %d: not connected") : !(used & bit) ? _T("Operator %d: silent") : (HeardMask() & bit) ? _T("Operator %d: heard") : _T("Operator %d: changes the tone"), m_selected + 1);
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
	dc.DrawText(Lang::Tr((m_spot.type != Spot::Nothing || m_graphDrag != Drag::None) && !m_dragging ? GraphHintText() : HintText(active)), m_hintRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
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
		dc.DrawText(Lang::Tr(string), rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	};
	switch(cell.style)
	{
	case Style::Button:
		{
			const bool on = cell.kind == Kind::Advanced ? m_showAdvanced : value != 0;
			DarkUI::Panel(dc, cell.rect, on ? Blend(back, accent, 90) : Blend(back, label, active ? 30 : 12), on ? accent : frame);
			draw(ValueText(cell), cell.rect, DT_CENTER, cell.kind == Kind::Paste && !m_copied ? ::GetSysColor(COLOR_GRAYTEXT) : label);
		}
		break;
	case Style::Wave:
		{
			const bool current = cell.wave == value;
			DarkUI::Panel(dc, cell.rect, current ? Blend(window, accent, 50) : window, current || active ? accent : frame);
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
				DarkUI::Panel(dc, cell.rect, CLR_NONE, accent);
			draw(ValueText(cell), cell.rect, DT_CENTER, text);
		}
		break;
	case Style::Check:
		{
			const int size = m_textHeight * 3 / 4, middle = cell.rect.CenterPoint().y;
			const CRect box(CPoint(cell.rect.left, middle - size / 2), CSize(size, size));
			DarkUI::Panel(dc, box, value ? Blend(window, accent, 150) : window, active || value ? accent : frame);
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
			DarkUI::Panel(dc, cell.control, window, active ? accent : frame);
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
	// Связь появилась или пропала: операторы остаются на своих местах.
	if((cell.kind == Kind::Input || cell.kind == Kind::Output) && (!value || !GetValue(cell)))
		KeepPlaces();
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
		m_spot = SpotAt(geo, point);
		m_graphStart = m_graphPoint = point;
		m_graphMoved = false;
		m_loose = m_dragWire = {};
		switch(m_spot.type)
		{
		case Spot::Nothing:
			m_graphDrag = Drag::Frame;
			m_frameKeep = (flags & (MK_SHIFT | MK_CONTROL)) ? (m_group ? m_group : static_cast<uint8>(1u << m_selected)) : uint8(0);
			break;
		case Spot::Lock: ToggleLock(m_spot.op); return;
		case Spot::Node:
			if(flags & (MK_SHIFT | MK_CONTROL))
			{
				// Щелчок меняет выделение, протягивание на другой оператор копирует.
				m_graphDrag = Drag::Copy;
				m_dragOp = m_spot.op;
				m_copySwap = !(flags & MK_CONTROL);
				break;
			}
			if(!((m_group >> m_spot.op) & 1))
				m_group = 0;
			Select(m_spot.op);
			m_graphDrag = Drag::Move;
			m_dragOp = m_spot.op;
			m_graphGrab = CPoint(point.x - static_cast<int>(geo.node[m_dragOp].X), point.y - static_cast<int>(geo.node[m_dragOp].Y));
			break;
		case Spot::Output:
			m_graphDrag = Drag::Wire;
			m_dragWire.from = m_spot.op;
			break;
		case Spot::Input:
			// С занятого входа снимается верхний провод, от свободного тянется новый.
			m_graphDrag = Drag::Wire;
			for(const auto &edge : geo.edges)
			{
				if(edge.wire.to == m_spot.op)
					m_loose = edge.wire;
			}
			if(m_loose)
				m_dragWire.from = m_loose.from;
			else
				m_dragWire.to = m_spot.op;
			break;
		case Spot::Link:
			// Провод — регулятор: сила связи идёт за мышью вверх и вниз.
			m_drag = WireCell(geo, m_spot.wire);
			m_dragPoint = point;
			m_dragging = true;
			m_dragUndo = m_dragSlider = false;
			break;
		}
		SetCapture();
		Invalidate(FALSE);
		return;
	}
	const Cell cell = CellAt(point);
	const uint8 bit = static_cast<uint8>(1u << cell.op);
	switch(cell.kind)
	{
	case Kind::None: return;
	case Kind::Random: Randomize(); return;
	case Kind::RandomMix: RandomSound::ShowOptions(*this, cell.rect, RandomCommand, RandomSound::AllWaves, false, [this](bool save)
		{
			if(save)
				RandomSound::OFM8Donor = m_patch;
			return RandomSound::OFM8Donor.has_value();
		}, RandomBrowser()); return;
	case Kind::Init:
		if(m_holder)
		{
			PrepareUndo();
			// Закон громкости остаётся: по нему в песне уже расставлены громкости нот
			const uint8 volumeLaw = m_patch.volumeLaw;
			m_patch = OFM8Patch::Default();
			m_patch.volumeLaw = volumeLaw;
			SelectPlaced();
			Commit();
		}
		return;
	case Kind::Arrange:
		if(m_holder && !IsArranged())
		{
			PrepareUndo();
			m_undoCell = {};
			for(auto &op : m_patch.ops)
				op.placeX = op.placeY = OFM8Patch::AutoPlace;
			Commit();
		}
		return;
	case Kind::Mute: m_muteBits ^= bit; ApplyMute(); return;
	case Kind::Solo: m_soloBits ^= bit; ApplyMute(); return;
	case Kind::Lock: ToggleLock(cell.op); return;
	case Kind::Copy:
		if(m_holder)
			m_copied = std::make_unique<const OperatorSound>(GetSound(cell.op));
		Invalidate(FALSE);
		return;
	case Kind::Paste: PasteOperator(); return;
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
	Cell cell = CellAt(point);
	if(m_graphRect.PtInRect(point))
	{
		const Geometry geo = GetGeometry();
		if(const Spot spot = SpotAt(geo, point); spot.type == Spot::Link)
			cell = WireCell(geo, spot.wire);
	}
	if(cell.style == Style::Slider || cell.style == Style::Link)
		StartEdit(cell);
	else
		OnLButtonDown(flags, point);
}


void OFM8InstrDlg::OnLButtonUp(UINT, CPoint point)
{
	if(m_graphDrag != Drag::None)
	{
		FinishGraphDrag(point);
		return;
	}
	if(m_dragging)
		ReleaseCapture();
}


void OFM8InstrDlg::OnCaptureChanged(CWnd *wnd)
{
	CWnd::OnCaptureChanged(wnd);
	if(m_graphDrag != Drag::None)
	{
		m_graphDrag = Drag::None;
		m_loose = m_dragWire = {};
		Invalidate(FALSE);
	}
	if(m_dragging)
	{
		m_dragging = false;
		m_undoCell = {};
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnRButtonDown(UINT flags, CPoint point)
{
	m_rightPaint = false;
	if(m_dragging || m_graphDrag != Drag::None)
		return;
	FinishEdit(true);
	if(m_graphRect.PtInRect(point))
	{
		// Мьют оператора, с Shift — соло; провод снимается.
		const Spot spot = SpotAt(GetGeometry(), point);
		if(spot.type == Spot::Link)
			SetLink(spot.wire, 0);
		else if(spot.op >= 0)
		{
			const bool mute = !(flags & MK_SHIFT);
			ToggleOperator(spot.op, mute);
			m_rightPaint = true;
			m_rightMute = mute;
			m_rightOn = (((mute ? MutedMask() : m_soloBits) >> spot.op) & 1) != 0;
			m_rightDone = GroupOf(spot.op);
		}
		return;
	}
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


void OFM8InstrDlg::OnMouseMove(UINT flags, CPoint point)
{
	if(!m_tracking)
	{
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&track) != FALSE;
	}
	if(m_rightPaint && !(flags & MK_RBUTTON))
		m_rightPaint = false;
	if(m_rightPaint && m_graphRect.PtInRect(point))
	{
		// Провели с зажатой правой кнопкой: соло или мьют как у первого узла.
		const Spot spot = SpotAt(GetGeometry(), point);
		if(spot.type == Spot::Node && spot.op >= 0 && !((m_rightDone >> spot.op) & 1))
		{
			const uint8 ops = GroupOf(spot.op);
			m_rightDone |= ops;
			uint8 &bits = m_rightMute ? m_muteBits : m_soloBits;
			bits = static_cast<uint8>(m_rightOn ? bits | ops : bits & ~ops);
			ApplyMute();
		}
	}
	if(m_graphDrag != Drag::None)
	{
		m_graphPoint = point;
		if(std::abs(point.x - m_graphStart.x) + std::abs(point.y - m_graphStart.y) > 3)
			m_graphMoved = true;
		if(m_graphMoved)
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
	const Spot spot = m_graphRect.PtInRect(point) ? SpotAt(GetGeometry(), point) : Spot{};
	const Cell cell = CellAt(point);
	if(!(cell == m_hover) || !(spot == m_spot))
	{
		m_hover = cell;
		m_spot = spot;
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnMouseLeave()
{
	m_tracking = false;
	if(m_hover.kind != Kind::None || m_spot.type != Spot::Nothing)
	{
		m_hover = {};
		m_spot = {};
		Invalidate(FALSE);
	}
}


BOOL OFM8InstrDlg::OnSetCursor(CWnd *wnd, UINT hitTest, UINT message)
{
	if(wnd == this && ((m_graphDrag != Drag::None && m_graphDrag != Drag::Frame) || m_spot.type != Spot::Nothing || m_hover.style == Style::Wave))
	{
		::SetCursor(::LoadCursor(nullptr, m_spot.type == Spot::Input || m_spot.type == Spot::Output ? IDC_CROSS : m_spot.type == Spot::Link ? IDC_SIZENS : IDC_HAND));
		return TRUE;
	}
	return CWnd::OnSetCursor(wnd, hitTest, message);
}


bool OFM8InstrDlg::WheelStep(short delta, CPoint screenPoint, bool shift)
{
	ScreenToClient(&screenPoint);
	Cell cell = CellAt(screenPoint);
	bool overNode = false;
	if(m_graphRect.PtInRect(screenPoint))
	{
		// Над оператором — его громкость, над проводом — сила связи.
		const Geometry geo = GetGeometry();
		const Spot spot = SpotAt(geo, screenPoint);
		if(spot.type == Spot::Link)
		{
			cell = WireCell(geo, spot.wire);
		} else if(spot.op >= 0)
		{
			// Shift — множитель частоты вместо громкости.
			cell.kind = Kind::Operator;
			cell.op = spot.op;
			cell.row = shift ? RowRatio : RowLevel;
			cell.style = Style::Slider;
			overNode = true;
		}
	}
	if(!cell.IsValue() || m_dragging || m_graphDrag != Drag::None || !delta)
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
		const bool fine = shift && !overNode;
		const int value = StepValue(cell, steps, fine);
		if(m_holder && value != GetValue(cell) && m_graphRect.PtInRect(screenPoint) && cell.kind == Kind::Operator)
		{
			// Громкость группы: остальные идут на столько же шагов, отмена одна.
			const DWORD now = ::GetTickCount();
			if(!(m_undoCell == cell && now - m_undoTime < 1000))
				PrepareUndo();
			m_undoCell = cell;
			m_undoTime = now;
			Cell other = cell;
			for(other.op = 0; other.op < Ops; other.op++)
			{
				if(other.op != cell.op && ((GroupOf(cell.op) >> other.op) & 1))
					StoreValue(other, StepValue(other, steps, fine));
			}
		}
		Change(cell, value);
	}
	return true;
}


RandomSound::Browser OFM8InstrDlg::RandomBrowser()
{
	using namespace RandomSound;
	return {Engine::OFM8, [this]()
	{
		auto patch = m_patch;
		patch.locked = 0;
		return patch.Serialize();
	}, [this](const Voice &data)
	{
		OFM8Patch patch;
		if(!m_holder || !OFM8Patch::Deserialize(data.data(), data.size(), patch))
			return;
		patch.locked = m_patch.locked;
		if(patch.locked)
			patch = MixUnlocked(m_patch, patch, AllParts);
		if(patch == m_patch)
			return;
		PrepareUndo();
		m_patch = patch;
		SelectPlaced();
		Commit();
	}};
}


void OFM8InstrDlg::Randomize()
{
	if(!m_holder || !RandomSound::Parts || m_patch.locked == 0xFF)
		return;
	using namespace RandomSound;
	if(!Ready(OFM8Donor.has_value()))
		return;
	Generate(RandomBrowser(), [&]
	{
		// Новый голос и то, что оставлено от прежнего, — вместе.
		const auto join = [this](OFM8Patch patch)
		{
			patch.gain = m_patch.gain;
			patch.locked = m_patch.locked;
			const auto parts = ActiveParts(Parts);
			patch = MixUnlocked(m_patch, patch, parts);
			SmoothOFM8(m_patch, patch, parts);
			if((Parts & PartScheme) && CurrentMode != Mode::Mutation)
				FitOperators(patch, ChosenOperators);
			return patch;
		};
		OFM8Patch patch = m_patch;
		if(CurrentMode == Mode::Hybrid)
			patch = join(*OFM8Donor);
		else if(CurrentMode == Mode::Mutation)
		{
			VaryOFM8(patch, false);
			VaryLinks(patch);
			patch = join(patch);
		} else
		{
			static Chooser chooser;
			const bool wild = ChosenKind == Wild;
			const int kind = wild ? Wild : RandomSound::Random().PickKind(ChosenKind);
			patch = chooser.Pick(kind, [&]
			{
				if(!wild)
					return join(FreshOFM8(kind));
				auto &random = RandomSound::Random();
				return join(random.OneIn(2) ? RandomWild() : WovenOFM8(random.Int(0, NumKinds - 1), 3, ChosenOperators));
			}, [](const OFM8Patch &voice) { return voice; });
		}
		if(patch == m_patch || std::none_of(patch.ops.begin(), patch.ops.end(), [](const auto &op)
			{ return op.output && op.level < 110 && op.attack; }))
			return;
		PrepareUndo();
		m_patch = patch;
		SelectPlaced();
		Commit();
	});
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



// Узлы целиком: со звуком, местом и связями между собой.
void OFM8InstrDlg::CopyNodes()
{
	auto clip = std::make_unique<NodeClip>();
	clip->mask = GroupOf(m_selected);
	clip->ops = m_patch.ops;
	m_nodeClip = std::move(clip);
	Invalidate(FALSE);
}


// Выделенные операторы становятся свободными: без связей и выхода, со звуком по умолчанию.
bool OFM8InstrDlg::DeleteNodes()
{
	const uint8 mask = GroupOf(m_selected) & ~m_patch.locked;
	if(!mask)
		return false;
	PrepareUndo();
	m_undoCell = {};
	for(int op = 0; op < Ops; op++)
	{
		if((mask >> op) & 1)
		{
			m_patch.ops[op] = {};
			continue;
		}
		for(int from = 0; from < Ops; from++)
			if((mask >> from) & 1)
				m_patch.ops[op].input[from] = 0;
	}
	m_group = 0;
	Commit();
	return true;
}


// Скопированные узлы ложатся на свободные операторы чуть в стороне от оригинала,
// связи между ними сохраняются, со всем остальным — нет. Вставленное выделяется.
bool OFM8InstrDlg::PasteNodes()
{
	if(!m_nodeClip || !m_nodeClip->mask)
		return false;
	const NodeClip &clip = *m_nodeClip;
	std::array<int, Ops> target;
	target.fill(-1);
	OFM8Patch patch = m_patch;
	uint8 used = 0;
	for(int from = 0; from < Ops; from++)
	{
		if(!((clip.mask >> from) & 1))
			continue;
		int to = -1;
		for(int op = 0; op < Ops && to < 0; op++)
		{
			const auto &data = patch.ops[op];
			const bool targeted = std::any_of(patch.ops.begin(), patch.ops.end(), [op](const auto &other) { return other.input[op] != 0; });
			if(!((used >> op) & 1) && !((patch.locked >> op) & 1) && !data.output && !targeted
				&& std::all_of(data.input.begin(), data.input.end(), [](uint8 v) { return !v; }))
				to = op;
		}
		if(to < 0)
		{
			::MessageBeep(MB_ICONWARNING);  // свободных операторов не хватает
			return true;
		}
		target[from] = to;
		used |= static_cast<uint8>(1u << to);
	}
	const auto shift = [](uint16 place) -> uint16
	{
		return place == OFM8Patch::AutoPlace ? place : static_cast<uint16>(std::min(place + 0x0C00, 0xF000));
	};
	for(int from = 0; from < Ops; from++)
	{
		if(target[from] < 0)
			continue;
		auto data = clip.ops[from];
		data.placeX = shift(data.placeX);
		data.placeY = shift(data.placeY);
		data.input.fill(0);
		for(int in = 0; in < Ops; in++)
			if(target[in] >= 0)
				data.input[target[in]] = clip.ops[from].input[in];
		patch.ops[target[from]] = data;
	}
	PrepareUndo();
	m_undoCell = {};
	m_patch = patch;
	m_group = std::has_single_bit(used) ? uint8(0) : used;
	Commit();
	Select(std::countr_zero(used));
	Invalidate(FALSE);
	return true;
}


bool OFM8InstrDlg::NodeCommand(int command)
{
	if(!m_holder || !IsWindowVisible())
		return false;
	switch(command)
	{
	case kcEditCopy: CopyNodes(); return true;
	case kcEditCut: CopyNodes(); DeleteNodes(); return true;
	case kcEditPaste: return PasteNodes();
	case kcSampleDelete: DeleteNodes(); return true;
	case kcEditSelectAll:
		{
			uint8 all = 0;
			const auto targets = Targets();
			for(int op = 0; op < Ops; op++)
				if(m_patch.ops[op].output || targets[op])
					all |= static_cast<uint8>(1u << op);
			m_group = std::popcount(all) > 1 ? all : uint8(0);
			Invalidate(FALSE);
			return true;
		}
	}
	return false;
}

OPENMPT_NAMESPACE_END
