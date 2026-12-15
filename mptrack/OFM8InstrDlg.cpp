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

#include <random>

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT EditId = 100;
// Размеры при масштабе 100 %.
constexpr int BaseRow = 17, BaseLabel = 88, BaseColumn = 62, BaseMatrixLabel = 46, BaseMatrixColumn = 34;
constexpr int PictureRows = 3;
constexpr int TableRows = 28;  // Кнопки, заголовок, две картинки по три строки, 19 параметров, подсказка

struct RowInfo { const TCHAR *name, *help; };

constexpr RowInfo OperatorRows[] =
{
	{_T("Waveform"), _T("Waveform of the operator")},
	{_T("Frequency"), _T("Whether the operator follows the note or stays at a fixed frequency")},
	{_T("Ratio / Hz"), _T("Frequency relative to the note, or the fixed frequency")},
	{_T("Detune"), _T("Detune in cents: the same interval on every note")},
	{_T("Offset"), _T("Frequency added to the note in Hz: the same beating speed on every note")},
	{_T("Level"), _T("Operator level: loudness of an output operator, modulation strength of a modulator")},
	{_T("Attack"), _T("Attack rate, 255 is instant")},
	{_T("Decay"), _T("Decay rate until the sustain level is reached")},
	{_T("Sustain level"), _T("Level where the decay ends")},
	{_T("Sustain rate"), _T("Fade rate while the note is held after the decay, 0 holds the level")},
	{_T("Release"), _T("Fade rate after the note is released")},
	{_T("Reverb"), _T("Slower release rate used below -18 dB, 0 turns it off")},
	{_T("Rate scaling"), _T("How much faster the envelope gets with higher notes")},
	{_T("Level scaling"), _T("How much quieter the operator gets with higher notes")},
	{_T("Env. shape"), _T("Repeating envelope (SSG-EG), drawn by the decay")},
	{_T("Env. depth"), _T("Reduces the depth of the envelope")},
	{_T("Vibrato"), _T("The pitch LFO acts on this operator")},
	{_T("Tremolo"), _T("The volume LFO acts on this operator")},
	{_T("Volume acts on"), _T("What the channel volume changes: the output of the operator or its level. Cutoff: the level follows the channel cutoff")},
};

constexpr RowInfo VoiceRows[] =
{
	{_T("Voice gain"), _T("Loudness of the whole voice")},
	{_T("Volume curve"), _T("How the channel volume changes the output of the operators")},
	{_T("Synthesis clock"), _T("Affects the character of strong feedback and of very high modulators")},
	{_T("Envelope steps"), _T("Envelope rates change with the note in steps, as on the chips, or smoothly")},
	{_T("Clipping"), _T("Limits the voice to the range of one operator, as on the YM2612")},
	{_T("Pitch LFO"), _T("Waveform of the pitch LFO")},
	{_T("Pitch LFO rate"), _T("Speed of the pitch LFO")},
	{_T("Pitch LFO depth"), _T("Depth of the pitch LFO")},
	{_T("Volume LFO"), _T("Waveform of the volume LFO")},
	{_T("Volume LFO rate"), _T("Speed of the volume LFO")},
	{_T("Volume LFO depth"), _T("Depth of the volume LFO")},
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
	if(seconds < 1.0)
		text.Format(_T("%.3g ms"), seconds * 1000.0);
	else
		text.Format(_T("%.3g s"), seconds);
	return text;
}

// Время, за которое огибающая проходит units единиц при скорости rate, секунды.
double RateTime(uint8 rate, double units)
{
	constexpr double stepsPerSecond = 53267.0 / 3.0;
	return rate ? units / (OFM8::RateSpeed(rate / 4.0) * stepsPerSecond) : 1e9;
}

double AttackTime(uint8 rate)
{
	// Атака экспоненциальная: за единицу скорости огибающая проходит 1/16 остатка.
	return rate >= 248 ? 0.0 : RateTime(rate, 16.0 * std::log((1023.0 + 8.5) / 8.5));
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
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_CAPTURECHANGED()
	ON_EN_KILLFOCUS(EditId, &OFM8InstrDlg::OnEditKillFocus)
END_MESSAGE_MAP()


OFM8InstrDlg::OFM8InstrDlg(CWnd &parent)
	: m_parent{parent}
{
	const CString className = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
	CreateEx(WS_EX_CONTROLPARENT, className, _T("OFM8"), WS_CHILD | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), &parent, 0);
	m_edit.Create(WS_CHILD | WS_BORDER | ES_AUTOHSCROLL | ES_CENTER, CRect(0, 0, 10, 10), this, EditId);
}


OFM8InstrDlg::~OFM8InstrDlg()
{
	m_editCell = {};
	DestroyWindow();
}


CSize OFM8InstrDlg::GetPreferredSize() const
{
	constexpr int width = 4 + BaseLabel + Ops * BaseColumn + 12 + BaseMatrixLabel + (Ops + 2) * BaseMatrixColumn + 4;
	return CSize(HighDPISupport::ScalePixels(width, m_hWnd), HighDPISupport::ScalePixels(TableRows * BaseRow + 16, m_hWnd));
}


CSize OFM8InstrDlg::GetMinimumSize() const
{
	const CSize size = GetPreferredSize();
	return CSize(size.cx * 3 / 4, size.cy * 3 / 4);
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
	if(m_holder != &patch)
	{
		FinishEdit(false);
		if(m_dragging)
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
	Invalidate(FALSE);
}


void OFM8InstrDlg::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	FinishEdit(true);
	Layout();
	Invalidate(FALSE);
}


void OFM8InstrDlg::Layout()
{
	CRect client;
	GetClientRect(client);
	if(client.Size() == m_layoutSize)
		return;
	m_layoutSize = client.Size();
	const CSize preferred = GetPreferredSize();
	const double scale = std::min(client.Width() / static_cast<double>(preferred.cx), client.Height() / static_cast<double>(preferred.cy));
	const auto scaled = [&](int pixels) { return std::max(1, static_cast<int>(HighDPISupport::ScalePixels(pixels, m_hWnd) * scale)); };
	m_rowHeight = scaled(BaseRow);
	m_labelWidth = scaled(BaseLabel);
	m_columnWidth = scaled(BaseColumn);
	m_matrixLabel = scaled(BaseMatrixLabel);
	m_matrixColumn = scaled(BaseMatrixColumn);
	m_margin = scaled(4);

	LOGFONT font{};
	font.lfHeight = -std::max(8, m_rowHeight * 11 / 16);
	font.lfCharSet = DEFAULT_CHARSET;
	font.lfQuality = CLEARTYPE_QUALITY;
	_tcscpy_s(font.lfFaceName, _T("Segoe UI"));
	m_font.DeleteObject();
	m_font.CreateFontIndirect(&font);
	font.lfWeight = FW_BOLD;
	m_boldFont.DeleteObject();
	m_boldFont.CreateFontIndirect(&font);

	m_cells.clear();
	const auto add = [&](Kind kind, int op, int row, int x, int y, int width)
	{
		m_cells.push_back({kind, op, row, CRect(x, y, x + width - 1, y + m_rowHeight - 1)});
	};
	add(Kind::Random, 0, 0, m_margin, m_margin, scaled(60));
	add(Kind::Init, 0, 0, m_margin + scaled(64), m_margin, scaled(60));
	const int header = 2 * m_margin + m_rowHeight;
	m_pictureTop = header + m_rowHeight;
	m_tableTop = m_pictureTop + PictureRows * 2 * m_rowHeight;
	const int buttonWidth = m_columnWidth * 2 / 7;
	for(int op = 0; op < Ops; op++)
	{
		const int x = m_margin + m_labelWidth + op * m_columnWidth;
		add(Kind::Mute, op, 0, x + m_columnWidth - 2 * buttonWidth, header, buttonWidth);
		add(Kind::Solo, op, 0, x + m_columnWidth - buttonWidth, header, buttonWidth);
		for(int row = 0; row < NumRows; row++)
			add(Kind::Operator, op, row, x, m_tableTop + row * m_rowHeight, m_columnWidth);
	}
	m_hintTop = m_tableTop + NumRows * m_rowHeight + m_margin;

	m_matrixLeft = m_margin + m_labelWidth + Ops * m_columnWidth + scaled(12);
	m_matrixTop = header + m_rowHeight;
	for(int src = 0; src < Ops; src++)
	{
		const int y = m_matrixTop + src * m_rowHeight;
		for(int op = 0; op < Ops; op++)
			add(Kind::Input, op, src, m_matrixLeft + m_matrixLabel + op * m_matrixColumn, y, m_matrixColumn);
		add(Kind::Output, src, 0, m_matrixLeft + m_matrixLabel + Ops * m_matrixColumn, y, m_matrixColumn);
		add(Kind::Pan, src, 0, m_matrixLeft + m_matrixLabel + (Ops + 1) * m_matrixColumn, y, m_matrixColumn);
	}
	m_voiceTop = m_matrixTop + (Ops + 1) * m_rowHeight;
	for(int row = 0; row < NumVoiceRows; row++)
		add(Kind::Voice, 0, row, m_matrixLeft + m_matrixLabel + 2 * m_matrixColumn, m_voiceTop + row * m_rowHeight, 4 * m_matrixColumn);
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


int OFM8InstrDlg::GetValue(const Cell &cell) const
{
	const auto &op = m_patch.ops[cell.op];
	switch(cell.kind)
	{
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
		case RowFreqMode: return {{0, _T("Ratio")}, {1, _T("Fixed")}};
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
	for(const auto &[id, name] : Choices(cell))
	{
		if(id == value)
			return name;
	}
	if(IsToggle(cell))
		return value ? _T("On") : _T("Off");
	CString text;
	switch(cell.kind)
	{
	case Kind::Mute: return _T("M");
	case Kind::Solo: return _T("S");
	case Kind::Random: return _T("Random");
	case Kind::Init: return _T("Init");
	case Kind::Input:
	case Kind::Output:
		if(value)
			text.Format(_T("%d"), value);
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
				text.Format(value % 64 == 0 ? _T("%.6g") : _T("%.3f"), value / static_cast<double>(OFM8Patch::RatioUnity));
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
		if(value && cell.row == RowAttack)
			text += _T(" (") + FormatTime(AttackTime(static_cast<uint8>(value))) + _T(" at C-5)");
		else if(value && (cell.row == RowDecay || cell.row == RowSustainRate || cell.row == RowRelease || cell.row == RowReverb))
			text += _T(" (") + FormatTime(RateTime(static_cast<uint8>(value), 1023.0)) + _T(" to silence at C-5)");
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
	case Kind::Solo: text.Format(_T("Solo: hear only the soloed operators (not saved)")); return text;
	case Kind::Random: return _T("Random instrument (undo with Ctrl+Z)");
	case Kind::Init: return _T("Start over with a simple voice (undo with Ctrl+Z)");
	default: return _T("Drag a value up or down or use the wheel, Shift: fine steps. Double-click: type a number. Right-click: reset.");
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


void OFM8InstrDlg::DrawWave(CDC &dc, const CRect &rect, const OFM8Patch::Operator &op) const
{
	const int middle = rect.CenterPoint().y, height = rect.Height() / 2 - 2;
	for(int x = 0; x < rect.Width(); x++)
	{
		const double value = OFM8::WaveValue(op.wave, (x + 0.5) / rect.Width());
		const CPoint point(rect.left + x, middle - mpt::saturate_round<int>(value * height));
		if(x)
			dc.LineTo(point);
		else
			dc.MoveTo(point);
	}
}


// Ширина участка — логарифм его длительности: и щелчок, и долгий спад видны вместе.
void OFM8InstrDlg::DrawEnvelope(CDC &dc, const CRect &rect, const OFM8Patch::Operator &op) const
{
	constexpr double Bottom = 512.0;  // −48 дБ — нижний край рисунка
	const double depth = 1.0 / (1 << op.envShift);
	const auto width = [](double seconds) { return std::log2(1.0 + std::min(seconds, 30.0) * 200.0); };
	const auto y = [&](double level) { return rect.top + 2 + static_cast<int>(std::min(level * depth, Bottom) * (rect.Height() - 5) / Bottom); };
	if(!op.attack)
	{
		dc.MoveTo(rect.left, y(1023.0));
		dc.LineTo(rect.right, y(1023.0));
		return;
	}
	const double sustain = std::min(op.sustain * 8.0, 1023.0);
	const bool reaches = op.decay != 0 || op.sustain == 0;
	// Клавиша отпускается через секунду после спада.
	const double held = !reaches ? 0.0 : std::min(1023.0, sustain + (op.sustainRate ? 1.0 / RateTime(op.sustainRate, 1.0) : 0.0));
	const double levels[5] = {1023.0, 0.0, reaches ? sustain : 0.0, held, op.release ? 1023.0 : held};
	const double widths[4] = {width(AttackTime(op.attack)), reaches ? width(op.sustain ? RateTime(op.decay, sustain) : 0.0) : 0.0, width(1.0), width(op.release ? RateTime(op.release, 1023.0 - held) : 1.0)};
	const double total = widths[0] + widths[1] + widths[2] + widths[3];
	const auto at = [&](double position) { return rect.left + static_cast<int>(position * (rect.Width() - 1) / total); };
	double x = 0.0;
	dc.MoveTo(rect.left, y(levels[0]));
	for(int i = 0; i < 4; i++)
	{
		const double from = levels[i] * depth, to = levels[i + 1] * depth;
		if(i && from < Bottom && to > Bottom)
			dc.LineTo(at(x + widths[i] * (Bottom - from) / (to - from)), y(1023.0));
		x += widths[i];
		dc.LineTo(at(x), y(levels[i + 1]));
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
	const COLORREF back = ::GetSysColor(COLOR_BTNFACE), window = ::GetSysColor(COLOR_WINDOW), text = ::GetSysColor(COLOR_WINDOWTEXT),
		label = ::GetSysColor(COLOR_BTNTEXT), gray = ::GetSysColor(COLOR_GRAYTEXT), accent = ::GetSysColor(COLOR_HIGHLIGHT);
	// В тёмной теме цвет выделения сам тёмный, поэтому линии — с примесью цвета текста,
	// а всё, что не звучит, — почти цвета фона.
	const COLORREF line = Blend(accent, text, 110), faint = Blend(window, gray, 110);
	dc.FillSolidRect(client, back);
	CFont *oldFont = dc.SelectObject(&m_font);
	const uint8 used = m_patch.UsedMask();
	const auto isUsed = [used](int op) { return ((used >> op) & 1) != 0; };
	const auto drawText = [&dc](const CString &string, CRect rect, UINT align, COLORREF color)
	{
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(color);
		rect.DeflateRect(2, 0);
		dc.DrawText(string, rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	};

	// Подписи строк и картинки операторов.
	const int header = m_pictureTop - m_rowHeight, labelRight = m_margin + m_labelWidth;
	for(int row = 0; row < NumRows; row++)
	{
		const int y = m_tableTop + row * m_rowHeight;
		drawText(OperatorRows[row].name, CRect(m_margin, y, labelRight, y + m_rowHeight), DT_LEFT, label);
	}
	drawText(_T("Envelope"), CRect(m_margin, m_pictureTop + PictureRows * m_rowHeight, labelRight, m_tableTop), DT_LEFT, label);
	for(int i = 0; i < Ops; i++)
	{
		const int x = labelRight + i * m_columnWidth;
		CString name;
		name.Format(_T("%d"), i + 1);
		dc.SelectObject(&m_boldFont);
		drawText(name, CRect(x, header, x + m_columnWidth / 2, header + m_rowHeight), DT_LEFT, isUsed(i) ? label : gray);
		dc.SelectObject(&m_font);
		CPen pen(PS_SOLID, 1, isUsed(i) ? line : faint);
		for(int picture = 0; picture < 2; picture++)
		{
			const int y = m_pictureTop + picture * PictureRows * m_rowHeight;
			CRect rect(x, y, x + m_columnWidth - 1, y + PictureRows * m_rowHeight - 1);
			dc.FillSolidRect(rect, window);
			rect.DeflateRect(2, 2);
			CPen *oldPen = dc.SelectObject(&pen);
			if(picture)
				DrawEnvelope(dc, rect, m_patch.ops[i]);
			else
				DrawWave(dc, rect, m_patch.ops[i]);
			dc.SelectObject(oldPen);
		}
	}

	// Матрица: строка — кто модулирует, столбец — кого.
	for(int i = 0; i < Ops; i++)
	{
		CString to, from;
		to.Format(_T("to %d"), i + 1);
		from.Format(_T("from %d"), i + 1);
		const int x = m_matrixLeft + m_matrixLabel + i * m_matrixColumn, y = m_matrixTop + i * m_rowHeight;
		drawText(to, CRect(x, header, x + m_matrixColumn, header + m_rowHeight), DT_CENTER, isUsed(i) ? label : gray);
		drawText(from, CRect(m_matrixLeft, y, m_matrixLeft + m_matrixLabel, y + m_rowHeight), DT_LEFT, isUsed(i) ? label : gray);
	}
	const int outLeft = m_matrixLeft + m_matrixLabel + Ops * m_matrixColumn;
	drawText(_T("Out"), CRect(outLeft, header, outLeft + m_matrixColumn, header + m_rowHeight), DT_CENTER, label);
	drawText(_T("Pan"), CRect(outLeft + m_matrixColumn, header, outLeft + 2 * m_matrixColumn, header + m_rowHeight), DT_CENTER, label);
	for(int row = 0; row < NumVoiceRows; row++)
	{
		const int y = m_voiceTop + row * m_rowHeight;
		drawText(VoiceRows[row].name, CRect(m_matrixLeft, y, m_matrixLeft + m_matrixLabel + 2 * m_matrixColumn, y + m_rowHeight), DT_LEFT, label);
	}

	for(const auto &cell : m_cells)
	{
		const int value = GetValue(cell);
		const bool perOperator = cell.kind == Kind::Operator || cell.kind == Kind::Output || cell.kind == Kind::Pan;
		const bool dimmed = perOperator && !isUsed(cell.op);
		const bool button = !cell.IsValue();
		COLORREF fill = button ? Blend(back, label, 28) : window;
		if(cell.kind == Kind::Input || cell.kind == Kind::Output)
		{
			// Чем сильнее связь, тем гуще цвет.
			if(value)
				fill = Blend(window, line, 40 + std::max(0, value - 64) * 2);
			else if(cell.kind == Kind::Input && cell.op == cell.row)
				fill = Blend(window, back, 160);
		} else if((cell.kind == Kind::Mute || cell.kind == Kind::Solo || IsToggle(cell)) && value)
		{
			fill = dimmed ? Blend(window, gray, 30) : Blend(window, line, 110);
		}
		dc.FillSolidRect(cell.rect, fill);
		if(cell.kind == Kind::Operator && cell.row >= RowLevel && cell.row <= RowRateScale)
		{
			const Range range = GetRange(cell);
			const int part = (range.inverted ? range.high - value : value - range.low) * cell.rect.Width() / (range.high - range.low);
			dc.FillSolidRect(CRect(cell.rect.left, cell.rect.top, cell.rect.left + part, cell.rect.bottom), dimmed ? Blend(window, gray, 30) : Blend(window, line, 80));
		}
		if(m_dragging ? cell == m_drag : cell == m_hover)
			dc.Draw3dRect(cell.rect, line, line);
		drawText(ValueText(cell), cell.rect, DT_CENTER, dimmed && !(cell.kind == Kind::Output && value) ? Blend(window, gray, 190) : button ? label : text);
	}

	drawText(HintText(m_dragging ? m_drag : m_hover), CRect(m_margin, m_hintTop, client.right, m_hintTop + m_rowHeight), DT_LEFT, label);
	dc.SelectObject(oldFont);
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
	*m_opMute = m_soloBits ? static_cast<uint8>(~m_soloBits) : m_muteBits;
	m_parent.SendMessage(WM_MOD_VIEWMSG, VIEWMSG_UPDATEFM);
	Invalidate(FALSE);
}


void OFM8InstrDlg::ShowChoices(const Cell &cell)
{
	CMenu menu;
	menu.CreatePopupMenu();
	const int current = GetValue(cell);
	for(const auto &[value, name] : Choices(cell))
		menu.AppendMenu(MF_STRING | (value == current ? MF_CHECKED : 0), value + 1, name);
	CPoint point(cell.rect.left, cell.rect.bottom);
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
	if(cell.kind == Kind::Operator || cell.kind == Kind::Voice)
		text = ValueText(cell).SpanIncluding(_T("+-.0123456789"));  // Без единиц измерения
	else
		text.Format(_T("%d"), GetValue(cell));
	m_editCell = cell;
	m_edit.SetFont(&m_font);
	m_edit.SetWindowText(text);
	CRect rect = cell.rect;
	rect.InflateRect(1, 2);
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


void OFM8InstrDlg::OnLButtonDown(UINT, CPoint point)
{
	FinishEdit(true);
	// Фокус остаётся у вида: ноты с клавиатуры играют и во время правки.
	m_parent.SetFocus();
	const Cell cell = CellAt(point);
	const uint8 bit = static_cast<uint8>(1u << cell.op);
	switch(cell.kind)
	{
	case Kind::None: return;
	case Kind::Random: Randomize(); return;
	case Kind::Init:
		if(m_holder)
		{
			PrepareUndo();
			m_patch = OFM8Patch::Default();
			Commit();
		}
		return;
	case Kind::Mute: m_muteBits ^= bit; ApplyMute(); return;
	case Kind::Solo: m_soloBits ^= bit; ApplyMute(); return;
	default: break;
	}
	if(IsToggle(cell))
	{
		Change(cell, !GetValue(cell));
	} else if(!Choices(cell).empty())
	{
		ShowChoices(cell);
	} else
	{
		m_drag = cell;
		m_dragPoint = point;
		m_dragging = true;
		m_dragUndo = false;
		SetCapture();
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnLButtonDblClk(UINT flags, CPoint point)
{
	const Cell cell = CellAt(point);
	if(cell.IsValue() && !IsToggle(cell) && Choices(cell).empty())
		StartEdit(cell);
	else
		OnLButtonDown(flags, point);
}


void OFM8InstrDlg::OnLButtonUp(UINT, CPoint)
{
	if(m_dragging)
		ReleaseCapture();
}


void OFM8InstrDlg::OnCaptureChanged(CWnd *wnd)
{
	CWnd::OnCaptureChanged(wnd);
	if(m_dragging)
	{
		m_dragging = false;
		m_undoCell = {};
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnRButtonDown(UINT, CPoint point)
{
	if(m_dragging)
		return;
	FinishEdit(true);
	const Cell cell = CellAt(point);
	if(!cell.IsValue())
		return;
	int value = 0;
	if(cell.kind == Kind::Input || cell.kind == Kind::Output)
	{
		// Связь: включить полностью или снять.
		value = GetValue(cell) ? 0 : OFM8Patch::MaxLevel;
	} else if(cell.kind != Kind::Operator || cell.row != RowLevel)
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
	if(m_dragging)
	{
		const int pixels = std::max(2, m_rowHeight / 5);
		const int steps = (m_dragPoint.y - point.y) / pixels;
		if(steps)
		{
			m_dragPoint.y -= steps * pixels;
			Change(m_drag, StepValue(m_drag, steps, (flags & MK_SHIFT) != 0));
		}
		return;
	}
	const Cell cell = CellAt(point);
	if(!(cell == m_hover))
	{
		m_hover = cell;
		Invalidate(FALSE);
	}
}


void OFM8InstrDlg::OnMouseLeave()
{
	m_tracking = false;
	if(m_hover.kind != Kind::None)
	{
		m_hover = {};
		Invalidate(FALSE);
	}
}


bool OFM8InstrDlg::WheelStep(short delta, CPoint screenPoint)
{
	ScreenToClient(&screenPoint);
	const Cell cell = CellAt(screenPoint);
	if(!cell.IsValue() || m_dragging || !delta)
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


// Случайный голос: от двух до четырёх веток «модуляторы → несущая» с общим
// характером огибающей, чтобы выходило похоже на инструмент, а не на шум.
void OFM8InstrDlg::Randomize()
{
	if(!m_holder)
		return;
	static std::mt19937 rng{std::random_device{}()};
	const auto rnd = [](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	static constexpr int Ratios[] = {512, 1024, 1024, 1024, 2048, 2048, 3072, 4096, 5120, 6144, 7168, 8192, 1434, 3584};
	enum { Pluck, Pad, Organ };

	OFM8Patch patch;
	patch.gain = m_patch.gain;
	const int character = rnd(Pluck, Organ), branches = rnd(2, 4);
	for(int branch = 0, first = 0; branch < branches; branch++)
	{
		const int carrier = (branch + 1) * Ops / branches - 1;
		first = carrier + 1 - rnd(2, std::min(4, Ops / branches));
		for(int i = first; i <= carrier; i++)
		{
			auto &op = patch.ops[i];
			const bool heard = i == carrier;
			op.wave = static_cast<uint8>(rnd(0, 3) ? OFM8Patch::WaveSine : rnd(0, OFM8Patch::WaveSaw));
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
	PrepareUndo();
	m_patch = patch;
	Commit();
}

OPENMPT_NAMESPACE_END
