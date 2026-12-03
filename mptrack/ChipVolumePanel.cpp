/*
 * ChipVolumePanel.cpp
 * -------------------
 * Purpose: Volume faders of the sound chips and of the samples, with the chip counts.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "ChipVolumePanel.h"
#include "DarkUI.h"
#include "HighDPISupport.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

// Номера нужны только внутри панели: какой ползунок двигают, видно по его окну.
static constexpr UINT FirstSliderID = 0x4000;
static constexpr UINT FirstChipCountID = 0x4200;
// Ход ползунка микросхемы: от тишины до вдвое громче, единица посередине.
static constexpr int MaxChipVolume = ChipVolumeUnity * 2;
// У сэмплов шкала своя, 0..255, и середина у неё 128 — столько же, сколько
// разрешает поле громкости в IT. Так полоска ведёт себя как остальные: внизу
// тишина, посередине единица, наверху вдвое громче.
static constexpr int MaxSampleVolume = 255;


BEGIN_MESSAGE_MAP(ChipSlider, CSliderCtrl)
	ON_WM_RBUTTONUP()
END_MESSAGE_MAP()


void ChipSlider::OnRButtonUp(UINT, CPoint)
{
	if(owner)
		owner->Reset(index);
}


BEGIN_MESSAGE_MAP(ChipVolumePanel, CWnd)
	ON_WM_VSCROLL()
	ON_CONTROL_RANGE(CBN_SELCHANGE, FirstChipCountID, FirstChipCountID + 2, &ChipVolumePanel::OnChipCountChanged)
	ON_WM_ERASEBKGND()
END_MESSAGE_MAP()


const TCHAR *ChipVolumePanel::StripName(uint8 strip)
{
	switch(strip)
	{
	case ChipOPL: return _T("OPL");
	case ChipOPN2: return _T("YM2612");
	case ChipOPM: return _T("YM2151");
	case ChipPSG: return _T("SN76489");
	case SampleStrip: return _T("Samples");
	default: return _T("?");
	}
}


bool ChipVolumePanel::Create(CWnd *parent, UINT id, CModDoc *doc)
{
	m_doc = doc;
	const CString cls = AfxRegisterWndClass(0, ::LoadCursor(nullptr, IDC_ARROW));
	if(!CWnd::CreateEx(WS_EX_CONTROLPARENT, cls, _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 0, 0), parent, id))
		return false;
	HFONT font = CMainFrame::GetGUIFont();
	m_lineHeight = HighDPISupport::ScalePixels(14, m_hWnd);
	if(CDC *dc = GetDC(); dc != nullptr)
	{
		HGDIOBJ oldFont = ::SelectObject(dc->m_hDC, font);
		TEXTMETRIC metrics{};
		if(dc->GetTextMetrics(&metrics))
			m_lineHeight = metrics.tmHeight + metrics.tmExternalLeading + HighDPISupport::ScalePixels(1, m_hWnd);
		::SelectObject(dc->m_hDC, oldFont);
		ReleaseDC(dc);
	}
	for(uint8 i = 0; i < NumStrips; i++)
	{
		Strip &strip = m_strips[i];
		strip.max = (i == SampleStrip) ? MaxSampleVolume : MaxChipVolume;
		strip.def = strip.max / 2;
		const CRect empty(0, 0, 0, 0);
		strip.name.Create(StripName(i), WS_CHILD | WS_VISIBLE | SS_CENTER, empty, this);
		strip.name.SendMessage(WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		strip.slider.owner = this;
		strip.slider.index = i;
		strip.slider.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_VERT | TBS_BOTH | TBS_NOTICKS,
			empty, this, FirstSliderID + i);
		strip.slider.SetRange(0, strip.max);
		strip.slider.SetPageSize(std::max(1, strip.max / 16));
		strip.slider.SetLineSize(1);
		strip.value.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTER, empty, this);
		strip.value.SendMessage(WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
	}
	for(uint8 type = 0; type < 3; type++)
	{
		CComboBox &combo = m_chipCount[type];
		combo.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, CRect(0, 0, 0, 0), this, FirstChipCountID + type);
		combo.SendMessage(WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
		const int voices = (type == 0) ? 6 : (type == 1) ? 8 : 3;  // у PSG — тоновые голоса
		for(int count = 1; count <= 4; count++)
		{
			CString text;
			text.Format(_T("x%d (%d)"), count, voices * count);
			combo.AddString(text);
		}
	}
	const CSize size = Needed();
	SetWindowPos(nullptr, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	Layout();
	ReadSong();
	return true;
}


int ChipVolumePanel::Value(uint8 strip) const
{
	if(!m_doc)
		return 0;
	const CSoundFile &sndFile = m_doc->GetSoundFile();
	if(strip == SampleStrip)
		return static_cast<int>(sndFile.m_nSamplePreAmp);
	return static_cast<int>(sndFile.m_chipVolume[strip]);
}


void ChipVolumePanel::SetValue(uint8 strip, int value)
{
	if(!m_doc)
		return;
	CSoundFile &sndFile = m_doc->GetSoundFile();
	if(strip == SampleStrip)
	{
		if(sndFile.m_nSamplePreAmp == static_cast<uint32>(value))
			return;
		sndFile.m_nSamplePreAmp = static_cast<uint32>(value);
	} else
	{
		if(sndFile.m_chipVolume[strip] == static_cast<uint16>(value))
			return;
		sndFile.m_chipVolume[strip] = static_cast<uint16>(value);
	}
	// Громкость сэмплов показана и в General, поэтому о правке сообщается всем:
	// копии одного числа не должны расходиться.
	m_updating = true;
	m_doc->SetModified();
	m_doc->UpdateAllViews(nullptr, GeneralHint().General());
	m_updating = false;
}


void ChipVolumePanel::Reset(uint8 strip)
{
	if(strip >= NumStrips)
		return;
	SetValue(strip, m_strips[strip].def);
	m_strips[strip].slider.SetPos(m_strips[strip].max - m_strips[strip].def);
	ShowValue(strip, m_strips[strip].def);
}


void ChipVolumePanel::OnChipCountChanged(UINT id)
{
	if(!m_doc || m_updating)
		return;
	const uint8 type = static_cast<uint8>(id - FirstChipCountID);
	const int sel = m_chipCount[type].GetCurSel();
	if(sel < 0)
		return;
	CSoundFile &sndFile = m_doc->GetSoundFile();
	const uint8 count = static_cast<uint8>(sel + 1);
	if(sndFile.m_fmChipCount[type] == count)
		return;
	sndFile.m_fmChipCount[type] = count;
	m_doc->SetModified();
	m_updating = true;
	m_doc->UpdateAllViews(nullptr, GeneralHint().General());
	m_updating = false;
}


CSize ChipVolumePanel::Needed() const
{
	const int stripWidth = HighDPISupport::ScalePixels(58, m_hWnd);
	const int sliderHeight = HighDPISupport::ScalePixels(84, m_hWnd);
	const int comboHeight = m_lineHeight + HighDPISupport::ScalePixels(10, m_hWnd);
	return CSize(NumStrips * stripWidth, m_lineHeight + sliderHeight + m_lineHeight * 2 + comboHeight);
}


void ChipVolumePanel::Layout()
{
	const int stripWidth = HighDPISupport::ScalePixels(58, m_hWnd);
	const int sliderWidth = HighDPISupport::ScalePixels(24, m_hWnd);
	const int sliderHeight = HighDPISupport::ScalePixels(84, m_hWnd);
	const int valueHeight = m_lineHeight * 2;
	for(uint8 i = 0; i < NumStrips; i++)
	{
		Strip &strip = m_strips[i];
		const int left = i * stripWidth;
		int top = 0;
		strip.name.SetWindowPos(nullptr, left, top, stripWidth, m_lineHeight, SWP_NOZORDER | SWP_NOACTIVATE);
		top += m_lineHeight;
		strip.slider.SetWindowPos(nullptr, left + (stripWidth - sliderWidth) / 2, top, sliderWidth, sliderHeight,
			SWP_NOZORDER | SWP_NOACTIVATE);
		top += sliderHeight;
		strip.value.SetWindowPos(nullptr, left, top, stripWidth, valueHeight, SWP_NOZORDER | SWP_NOACTIVATE);
		if(i == ChipOPN2 || i == ChipOPM || i == ChipPSG)
		{
			// Выпадающему списку высоту задаём с запасом на раскрытие.
			m_chipCount[i == ChipOPM ? 1 : (i == ChipPSG ? 2 : 0)].SetWindowPos(nullptr, left + 2, top + valueHeight + 2, stripWidth - 4, m_lineHeight * 8,
				SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
}


void ChipVolumePanel::ShowValue(uint8 strip, int value)
{
	// Проценты, а рядом децибелы: процентами удобно ставить ровную единицу,
	// а на слух разница измеряется всё-таки в децибелах.
	const int def = std::max(1, m_strips[strip].def);
	CString text = mpt::cfmt::val(value * 100 / def) + _T("%\n");
	if(value <= 0)
		text += _T("-inf dB");
	else
		text += mpt::cfmt::fix(20.0 * std::log10(static_cast<double>(value) / def), 1) + _T(" dB");
	m_strips[strip].value.SetWindowText(text);
}


void ChipVolumePanel::ReadSong()
{
	if(!m_hWnd || !m_doc || m_updating)
		return;
	m_updating = true;
	for(uint8 i = 0; i < NumStrips; i++)
	{
		const int value = std::clamp(Value(i), 0, m_strips[i].max);
		m_strips[i].slider.SetPos(m_strips[i].max - value);
		ShowValue(i, value);
	}
	const CSoundFile &sndFile = m_doc->GetSoundFile();
	for(uint8 type = 0; type < 3; type++)
		m_chipCount[type].SetCurSel(std::clamp<int>(sndFile.m_fmChipCount[type], 1, 4) - 1);
	m_updating = false;
}


void ChipVolumePanel::OnVScroll(UINT code, UINT pos, CScrollBar *bar)
{
	if(bar && m_doc)
	{
		for(uint8 i = 0; i < NumStrips; i++)
		{
			if(bar->m_hWnd != m_strips[i].slider.m_hWnd)
				continue;
			// Ход ползунка идёт сверху вниз, а громкость наоборот.
			const int value = std::clamp(m_strips[i].max - m_strips[i].slider.GetPos(), 0, m_strips[i].max);
			SetValue(i, value);
			ShowValue(i, value);
		}
	}
	CWnd::OnVScroll(code, pos, bar);
}


BOOL ChipVolumePanel::OnEraseBkgnd(CDC *dc)
{
	CRect client;
	GetClientRect(&client);
	dc->FillSolidRect(&client, DarkUI::Color(COLOR_BTNFACE));
	return TRUE;
}

OPENMPT_NAMESPACE_END
