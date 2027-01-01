/*
 * PluginChainCtrl.cpp
 * -------------------
 * Purpose: A column of effect slots: one row per effect of a chain and a row to add one.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "PluginChainCtrl.h"
#include "Lang.h"
#include "AbstractVstEditor.h"
#include "DarkUI.h"
#include "dlg_misc.h"
#include "HighDPISupport.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "TimelineDraw.h"
#include "../soundlib/AudioCriticalSection.h"
#include "../soundlib/plugins/PlugInterface.h"

OPENMPT_NAMESPACE_BEGIN

namespace
{
enum MenuID : UINT
{
	idEditor = 1, idBypass, idUp, idDown, idReplace, idRename, idRemove, idAdd,
	idExpand, idDryMix, idAutoSuspend,
	idWet0 = 100,    // ..idWet0+10: 0%..100%
	idMode0 = 200,   // режимы смешивания
	idSidechain0 = 1000,
	idSidechainSample0 = 50000,  // ..+MAX_SAMPLES: голоса сэмпла
	idSidechainInstr0 = 60000,  // ..+MAX_INSTRUMENTS: голоса инструмента
	idAuxOutput0 = 2000,
	idGain0 = 300,   // усиление
};
constexpr UINT OutputRouteStride = MAX_BASECHANNELS + 1;
constexpr uint8 Gains[] = {5, 10, 15, 20, 30, 40};
}


BEGIN_MESSAGE_MAP(PluginChainCtrl, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_RBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_MESSAGE(WM_MOUSELEAVE, &PluginChainCtrl::OnMouseLeave)
	ON_WM_MOUSEWHEEL()
	ON_WM_CAPTURECHANGED()
END_MESSAGE_MAP()


bool PluginChainCtrl::Create(CWnd *parent, UINT id)
{
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW));
	return CWnd::Create(cls, _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 0, 0), parent, id) != FALSE;
}


void PluginChainCtrl::SetTarget(CModDoc *doc, ChainTarget target)
{
	m_doc = doc;
	m_target = target;
	m_scroll = 0;
	Refresh();
}


void PluginChainCtrl::Refresh()
{
	m_chain.clear();
	if(m_doc)
		m_chain = PluginChain::Get(m_doc->GetSoundFile(), m_target);
	if(m_hWnd)
	{
		CRect client;
		GetClientRect(client);
		const int height = FittedHeight();
		if(client.Height() != height)
			SetWindowPos(nullptr, 0, 0, client.Width(), height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		const int visible = std::max(1, (height - 2) / RowHeight());
		m_scroll = std::clamp(m_scroll, 0, std::max(0, Rows() - visible));
		Invalidate(FALSE);
	}
}


int PluginChainCtrl::RowHeight() const
{
	return HighDPISupport::ScalePixels(22, m_hWnd);
}


int PluginChainCtrl::FullHeight() const
{
	return Rows() * RowHeight() + 2;
}


int PluginChainCtrl::FittedHeight() const
{
	const int row = RowHeight();
	if(m_fillHeight)
		return std::max(row + 2, m_heightLimit);
	const int visibleRows = std::max(1, (m_heightLimit - 2) / row);
	return std::min(FullHeight(), visibleRows * row + 2);
}


CRect PluginChainCtrl::RowRect(int row) const
{
	CRect client;
	GetClientRect(client);
	const int h = RowHeight();
	return CRect(1, 1 + (row - m_scroll) * h, client.right - 1, 1 + (row - m_scroll + 1) * h);
}


CRect PluginChainCtrl::LampRect(int row) const
{
	CRect r = RowRect(row);
	const int size = HighDPISupport::ScalePixels(10, m_hWnd);
	const int x = r.left + HighDPISupport::ScalePixels(5, m_hWnd);
	const int y = r.top + (r.Height() - size) / 2;
	return CRect(x, y, x + size, y + size);
}


CRect PluginChainCtrl::WetRect(int row) const
{
	CRect r = RowRect(row);
	if(r.Width() < HighDPISupport::ScalePixels(200, m_hWnd))
		return {};
	r.right -= HighDPISupport::ScalePixels(38, m_hWnd);
	r.left = r.right - HighDPISupport::ScalePixels(64, m_hWnd);
	r.DeflateRect(0, (r.Height() - HighDPISupport::ScalePixels(12, m_hWnd)) / 2);
	return r;
}


void PluginChainCtrl::DragWet(CPoint point)
{
	if(!m_doc || m_wetRow < 0 || m_wetRow >= static_cast<int>(m_chain.size()))
		return;
	// С Shift — вдесятеро точнее.
	const int travel = std::max(1, static_cast<int>(WetRect(m_wetRow).Width()) - HighDPISupport::ScalePixels(8, m_hWnd));
	m_wet += (point.x - m_wetX) * 100.0 / travel * (::GetKeyState(VK_SHIFT) < 0 ? 0.1 : 1.0);
	m_wetX = point.x;
	const int wet = std::clamp(mpt::saturate_round<int>(m_wet), 0, 100);
	if(wet != PluginChain::Wet(m_doc->GetSoundFile(), m_chain[m_wetRow]))
		PluginChain::SetWet(*m_doc, m_chain[m_wetRow], wet);
}


CRect PluginChainCtrl::PanelAddRect() const
{
	CRect client;
	GetClientRect(client);
	const int pad = HighDPISupport::ScalePixels(8, m_hWnd);
	int preferredWidth = HighDPISupport::ScalePixels(102, m_hWnd);
	if(const HDC dc = ::GetDC(m_hWnd))
	{
		const HGDIOBJ old = ::SelectObject(dc, CMainFrame::GetGUIFont());
		const CString text = Lang::Tr(_T("+ Add effect"));
		SIZE size{};
		::GetTextExtentPoint32(dc, text, text.GetLength(), &size);
		::SelectObject(dc, old);
		::ReleaseDC(m_hWnd, dc);
		preferredWidth = std::max(preferredWidth, static_cast<int>(size.cx) + HighDPISupport::ScalePixels(20, m_hWnd));
	}
	const int width = std::min(preferredWidth, std::max(0, client.Width() - pad * 2));
	const int height = std::min(HighDPISupport::ScalePixels(28, m_hWnd), static_cast<int>(client.Height() - 2));
	const CPoint center = client.CenterPoint();
	return CRect(center.x - width / 2, center.y - height / 2, center.x - width / 2 + width, center.y - height / 2 + height);
}


int PluginChainCtrl::RowAt(CPoint point) const
{
	if(!m_doc)
		return -1;
	if(m_fillHeight && m_chain.empty())
		return PanelAddRect().PtInRect(point) ? 0 : -1;
	const int row = (point.y - 1) / RowHeight() + m_scroll;
	if(row < 0 || row >= Rows())
		return -1;
	CRect client;
	GetClientRect(client);
	const CRect hit = RowRect(row);
	return hit.bottom <= client.bottom - 1 && hit.PtInRect(point) ? row : -1;
}


void PluginChainCtrl::OnPaint()
{
	CPaintDC paintDC(this);
	CRect client;
	GetClientRect(client);
	CDC dc;
	dc.CreateCompatibleDC(&paintDC);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&paintDC, client.Width(), client.Height());
	CBitmap *oldBitmap = dc.SelectObject(&bitmap);
	HGDIOBJ oldFont = ::SelectObject(dc.m_hDC, CMainFrame::GetGUIFont());

	const COLORREF back = DarkUI::Color(COLOR_WINDOW), text = DarkUI::Color(COLOR_WINDOWTEXT), grey = DarkUI::Color(COLOR_GRAYTEXT);
	const COLORREF hover = DarkUI::Color(COLOR_3DLIGHT), border = DarkUI::Color(COLOR_BTNSHADOW);
	dc.FillSolidRect(client, DarkUI::Color(COLOR_BTNFACE));
	DarkUI::Panel(dc, client, back, border);
	dc.SetBkMode(TRANSPARENT);

	if(m_doc && m_fillHeight && m_chain.empty())
	{
		CRect action = PanelAddRect();
		DarkUI::Panel(dc, action, m_hover == 0 ? hover : DarkUI::Color(COLOR_BTNFACE), border);
		dc.SetTextColor(text);
		dc.DrawText(Lang::Tr(_T("+ Add effect")), action, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
	} else if(m_doc)
	{
		const CSoundFile &sndFile = m_doc->GetSoundFile();
		const int pad = HighDPISupport::ScalePixels(4, m_hWnd);
		for(int row = m_scroll; row < Rows(); row++)
		{
			CRect r = RowRect(row);
			if(r.bottom > client.bottom - 1)
				break;
			if(row == m_hover && !m_dragging)
				dc.FillSolidRect(r, hover);
			if(row == static_cast<int>(m_chain.size()))
			{
				dc.SetTextColor(grey);
				CRect textRect = r;
				textRect.left += pad;
				dc.DrawText(Lang::Tr(_T("+ Add effect")), textRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
				continue;
			}
			const PLUGINDEX slot = m_chain[row];
			const SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[slot];
			const int wet = PluginChain::Wet(sndFile, slot);
			// Доля обработанного звука видна полоской под строкой.
			const CRect slider = WetRect(row);
			if(wet < 100 && slider.IsRectEmpty())
			{
				CRect bar = r;
				bar.top = bar.bottom - HighDPISupport::ScalePixels(3, m_hWnd);
				bar.right = bar.left + bar.Width() * wet / 100;
				dc.FillSolidRect(bar, DarkUI::Color(COLOR_HIGHLIGHT));
			}
			CRect lamp = LampRect(row);
			const bool on = !plug.IsBypassed();
			const COLORREF rowBack = row == m_hover && !m_dragging ? hover : back;
			TimelineDraw::RoundBox(dc, lamp, on ? RGB(64, 176, 84) : border, rowBack, lamp.Width() / 2);
			lamp.DeflateRect(1, 1);
			TimelineDraw::RoundBox(dc, lamp, on ? RGB(96, 220, 112) : rowBack, on ? RGB(64, 176, 84) : border, lamp.Width() / 2);

			CString right = MPT_CFORMAT("FX{}")(slot + 1);
			if(wet < 100 && slider.IsRectEmpty())
				right = mpt::cfmt::val(wet) + _T("%  ") + right;
			CRect textRect = r;
			textRect.left = lamp.right + pad;
			textRect.right -= pad;
			if(!slider.IsRectEmpty())
			{
				const auto scale = [this](int n) { return HighDPISupport::ScalePixels(n, m_hWnd); };
				const int y = slider.CenterPoint().y, half = scale(4), x = slider.left + half + (slider.Width() - 2 * half) * wet / 100;
				const bool hot = m_wetRow == row || (m_wetRow < 0 && m_hoverWet && m_hover == row);
				TimelineDraw::RoundBox(dc, CRect(slider.left + scale(2), y - scale(2), slider.right - scale(2), y + scale(2)), border, rowBack, scale(2));
				if(wet > 0)
					TimelineDraw::RoundBox(dc, CRect(slider.left + scale(2), y - scale(2), x, y + scale(2)), on ? RGB(74, 128, 188) : grey, rowBack, scale(2));
				TimelineDraw::RoundBox(dc, CRect(x - half, slider.top, x + half, slider.bottom), hot ? text : TimelineDraw::Mix(text, back, on ? 82 : 50), rowBack, scale(3));
				dc.SetTextColor(wet < 100 ? text : grey);
				dc.DrawText(mpt::cfmt::val(wet) + _T("%"), CRect(slider.right, r.top, r.right - pad, r.bottom), DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
				textRect.right = slider.left - pad;
			}
			dc.SetTextColor(grey);
			CSize rightSize = dc.GetTextExtent(right);
			dc.DrawText(Lang::Tr(right), textRect, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
			textRect.right -= rightSize.cx + pad;
			CString name = mpt::ToCString(plug.GetName());
			if(name.IsEmpty())
				name = mpt::ToCString(plug.GetLibraryName());
			if(plug.pMixPlugin == nullptr)
				dc.SetTextColor(RGB(220, 64, 64));  // плагин не нашёлся
			else
				dc.SetTextColor(on ? text : grey);
			dc.DrawText(name, textRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		}
		if(m_dragging && m_dropRow >= 0)
		{
			const CRect r = RowRect(m_dropRow);
			const int y = (m_dropRow > m_dragRow) ? r.bottom - 1 : r.top;
			dc.FillSolidRect(CRect(r.left, y - 1, r.right, y + 1), DarkUI::Color(COLOR_HIGHLIGHT));
		}
	}

	paintDC.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	::SelectObject(dc.m_hDC, oldFont);
	dc.SelectObject(oldBitmap);
}


void PluginChainCtrl::OpenEditor(int row)
{
	if(m_doc && row >= 0 && row < static_cast<int>(m_chain.size()))
		m_doc->TogglePluginEditor(m_chain[row]);
}


void PluginChainCtrl::OnLButtonDown(UINT, CPoint point)
{
	SetFocus();
	const int row = RowAt(point);
	if(row < 0 || !m_doc)
		return;
	if(row == static_cast<int>(m_chain.size()))
	{
		PluginChain::Append(*m_doc, m_target, this);
		return;
	}
	CRect lamp = LampRect(row);
	lamp.InflateRect(HighDPISupport::ScalePixels(4, m_hWnd), HighDPISupport::ScalePixels(6, m_hWnd));
	if(lamp.PtInRect(point))
	{
		PluginChain::ToggleBypass(*m_doc, m_chain[row]);
		return;
	}
	if(const CRect slider = WetRect(row); slider.PtInRect(point))
	{
		// Взяли за ползунок — он не прыгает, мимо — встаёт под мышь.
		const int half = HighDPISupport::ScalePixels(4, m_hWnd), travel = std::max(1, static_cast<int>(slider.Width()) - 2 * half);
		m_wet = PluginChain::Wet(m_doc->GetSoundFile(), m_chain[row]);
		m_wetRow = row;
		m_wetX = point.x;
		if(std::abs(slider.left + half + travel * m_wet / 100 - point.x) > half + 1)
			m_wet = (point.x - slider.left - half) * 100.0 / travel;
		SetCapture();
		DragWet(point);
		Invalidate(FALSE);
		return;
	}
	m_dragRow = row;
	m_dropRow = row;
	m_dragStart = point;
	m_dragging = false;
	SetCapture();
}


void PluginChainCtrl::OnMouseMove(UINT, CPoint point)
{
	if(!m_tracking)
	{
		TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&tme) != FALSE;
	}
	if(m_wetRow >= 0 && GetCapture() == this)
		return DragWet(point);
	if(m_dragRow >= 0 && GetCapture() == this)
	{
		if(!m_dragging && std::abs(point.y - m_dragStart.y) > HighDPISupport::ScalePixels(4, m_hWnd))
			m_dragging = true;
		if(m_dragging)
		{
			const int row = RowAt(point);
			const int last = static_cast<int>(m_chain.size()) - 1;
			const int drop = (row < 0) ? (point.y < 0 ? m_scroll : last) : std::min(row, last);
			if(drop != m_dropRow)
			{
				m_dropRow = drop;
				Invalidate(FALSE);
			}
		}
		return;
	}
	const int row = RowAt(point);
	const bool wet = row >= 0 && row < static_cast<int>(m_chain.size()) && WetRect(row).PtInRect(point);
	if(row != m_hover || wet != m_hoverWet)
	{
		m_hover = row;
		m_hoverWet = wet;
		Invalidate(FALSE);
	}
}


LRESULT PluginChainCtrl::OnMouseLeave(WPARAM, LPARAM)
{
	m_tracking = false;
	if(m_hover >= 0)
	{
		m_hover = -1;
		Invalidate(FALSE);
	}
	return 0;
}


void PluginChainCtrl::OnLButtonUp(UINT, CPoint)
{
	if(m_wetRow >= 0)
	{
		m_wetRow = -1;
		if(GetCapture() == this)
			ReleaseCapture();
		Invalidate(FALSE);
		return;
	}
	if(m_dragRow < 0)
		return;
	const int from = m_dragRow, to = m_dropRow;
	const bool dragged = m_dragging;
	m_dragRow = m_dropRow = -1;
	m_dragging = false;
	if(GetCapture() == this)
		ReleaseCapture();
	Invalidate(FALSE);
	if(!m_doc)
		return;
	if(!dragged)
	{
		OpenEditor(from);
		return;
	}
	// Перетаскивание — это несколько перестановок соседей подряд.
	const int step = (to > from) ? 1 : -1;
	for(int row = from; row != to; row += step)
	{
		if(!PluginChain::Move(*m_doc, m_target, row, step))
			break;
	}
}


void PluginChainCtrl::OnCaptureChanged(CWnd *wnd)
{
	if(wnd != this && (m_dragRow >= 0 || m_wetRow >= 0))
	{
		m_dragRow = m_dropRow = m_wetRow = -1;
		m_dragging = false;
		Invalidate(FALSE);
	}
	CWnd::OnCaptureChanged(wnd);
}


void PluginChainCtrl::OnLButtonDblClk(UINT flags, CPoint point)
{
	// Двойной щелчок по ползунку — снова весь звук через эффект.
	if(const int row = RowAt(point); m_doc && row >= 0 && row < static_cast<int>(m_chain.size()) && WetRect(row).PtInRect(point))
	{
		PluginChain::SetWet(*m_doc, m_chain[row], 100);
		return;
	}
	// Двойной щелчок по лампе — два переключения, а не открытие окна.
	OnLButtonDown(flags, point);
}


BOOL PluginChainCtrl::OnMouseWheel(UINT, short delta, CPoint)
{
	CRect client;
	GetClientRect(client);
	const int visible = std::max(1, (client.Height() - 2) / RowHeight());
	const int maxScroll = std::max(0, Rows() - visible);
	if(maxScroll == 0)
		return FALSE;
	m_scroll = std::clamp(m_scroll + (delta > 0 ? -1 : 1), 0, maxScroll);
	Invalidate(FALSE);
	return TRUE;
}


void PluginChainCtrl::OnRButtonUp(UINT, CPoint point)
{
	const int row = RowAt(point);
	if(row < 0)
		return;
	CPoint screen = point;
	ClientToScreen(&screen);
	ShowMenu(row, screen);
}


void PluginChainCtrl::ShowMenu(int row, CPoint screen)
{
	if(!m_doc)
		return;
	CSoundFile &sndFile = m_doc->GetSoundFile();
	CMenu menu;
	menu.CreatePopupMenu();
	if(row >= static_cast<int>(m_chain.size()))
	{
		menu.AppendMenu(MF_STRING, idAdd, _T("&Add Effect..."));
	} else
	{
		const PLUGINDEX slot = m_chain[row];
		const SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[slot];
		const int last = static_cast<int>(m_chain.size()) - 1;
		menu.AppendMenu(MF_STRING | (plug.pMixPlugin ? 0 : MF_GRAYED), idEditor, _T("&Open"));
		menu.AppendMenu(MF_STRING | (plug.IsBypassed() ? MF_CHECKED : 0), idBypass, _T("&Bypass"));
		CMenu wetMenu;
		wetMenu.CreatePopupMenu();
		const int wet = PluginChain::Wet(sndFile, slot);
		for(int i = 10; i >= 0; i--)
		{
			const bool current = std::abs(wet - i * 10) < 5;
			wetMenu.AppendMenu(MF_STRING | (current ? MF_CHECKED : 0), idWet0 + i, mpt::cfmt::val(i * 10) + _T("%"));
		}
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(wetMenu.Detach()), _T("&Dry / Wet"));
		if(sndFile.GetType() == MOD_TYPE_MPT && plug.pMixPlugin && plug.pMixPlugin->HasSidechainInput())
		{
			CMenu sources;
			sources.CreatePopupMenu();
			sources.AppendMenu(MF_STRING | (!plug.HasSidechain() ? MF_CHECKED : 0), idSidechain0, _T("Off"));
			sources.AppendMenu(MF_SEPARATOR);
			const auto label = [](uint32 number, CString name)
			{
				name.Replace(_T("&"), _T("&&"));
				return name.IsEmpty() ? mpt::cfmt::val(number) : MPT_CFORMAT("{}  {}")(number, name);
			};
			// Отмеченная группа — та, откуда идёт сигнал.
			const auto group = [&sources](CMenu &items, bool on, const TCHAR *name)
			{
				if(items.GetMenuItemCount() > 0)
					sources.AppendMenu(MF_POPUP | (on ? MF_CHECKED : 0), reinterpret_cast<UINT_PTR>(items.Detach()), name);
			};
			CMenu channels, samples, instruments;
			channels.CreatePopupMenu();
			samples.CreatePopupMenu();
			instruments.CreatePopupMenu();
			for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
			{
				channels.AppendMenu(MF_STRING | (plug.sidechainSource == chn + 1u ? MF_CHECKED : 0), idSidechain0 + chn + 1,
					label(chn + 1, mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.ChnSettings[chn].szName)));
			}
			// Голоса выбранных сэмплов и инструментов, на каком бы канале они ни играли; можно несколько.
			for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
			{
				const bool on = mpt::contains(plug.sidechainSamples, smp);
				if(on || sndFile.GetSample(smp).HasSampleData())
					samples.AppendMenu(MF_STRING | (on ? MF_CHECKED : 0), idSidechainSample0 + smp, label(smp, mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[smp])));
			}
			for(INSTRUMENTINDEX ins = 1; ins <= sndFile.GetNumInstruments(); ins++)
			{
				const ModInstrument *instr = sndFile.Instruments[ins];
				const bool on = mpt::contains(plug.sidechainInstruments, ins);
				instruments.AppendMenu(MF_STRING | (on ? MF_CHECKED : 0) | (instr ? 0 : MF_GRAYED), idSidechainInstr0 + ins,
					label(ins, instr ? mpt::ToCString(sndFile.GetCharsetInternal(), instr->name) : CString()));
			}
			group(channels, plug.sidechainSource != 0, _T("&Channels"));
			group(samples, !plug.sidechainSamples.empty(), _T("&Samples"));
			group(instruments, !plug.sidechainInstruments.empty(), _T("&Instruments"));
			menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(sources.Detach()), _T("&Sidechain input"));
		}
		if(sndFile.GetType() == MOD_TYPE_MPT && plug.pMixPlugin && plug.pMixPlugin->IsInstrument())
		{
			CMenu outputs;
			outputs.CreatePopupMenu();
			for(size_t bus = 0; bus < plug.outputChannels.size(); bus++)
			{
				auto name = plug.pMixPlugin->GetAuxOutputName(bus);
				if(name.IsEmpty())
					continue;
				name.Replace(_T("&"), _T("&&"));
				CMenu destinations;
				destinations.CreatePopupMenu();
				const UINT id = idAuxOutput0 + static_cast<UINT>(bus) * OutputRouteStride;
				const auto selected = plug.outputChannels[bus];
				destinations.AppendMenu(MF_STRING | (!selected ? MF_CHECKED : 0), id, _T("Off"));
				for(CHANNELINDEX chn = 0; chn < sndFile.GetNumChannels(); chn++)
				{
					auto channelName = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.ChnSettings[chn].szName);
					channelName.Replace(_T("&"), _T("&&"));
					const auto label = channelName.IsEmpty() ? MPT_CFORMAT("Channel {}")(chn + 1) : MPT_CFORMAT("{}  {}")(chn + 1, channelName);
					destinations.AppendMenu(MF_STRING | (selected == chn + 1u ? MF_CHECKED : 0), id + chn + 1, label);
				}
				if(selected)
					name += MPT_CFORMAT("  →  Channel {}")(selected);
				outputs.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(destinations.Detach()), name);
			}
			if(outputs.GetMenuItemCount() > 0)
				menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(outputs.Detach()), _T("&Audio outputs"));
		}
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING | (row > 0 ? 0 : MF_GRAYED), idUp, _T("Move &Up"));
		menu.AppendMenu(MF_STRING | (row < last ? 0 : MF_GRAYED), idDown, _T("Move Do&wn"));
		menu.AppendMenu(MF_STRING, idReplace, _T("Re&place..."));
		menu.AppendMenu(MF_STRING, idRename, _T("Re&name..."));
		menu.AppendMenu(MF_STRING, idRemove, _T("&Remove"));
		menu.AppendMenu(MF_SEPARATOR);

		// Редкие режимы смешивания: старые песни ими пользуются, поэтому они остаются.
		CMenu advanced, modes, gains;
		advanced.CreatePopupMenu();
		modes.CreatePopupMenu();
		gains.CreatePopupMenu();
		static const TCHAR *const modeNames[] = {_T("Default"), _T("Wet Subtract"), _T("Dry Subtract"), _T("Mix Subtract"), _T("Middle Subtract"), _T("LR Balance"), _T("Instrument")};
		for(int i = 0; i < 7; i++)
			modes.AppendMenu(MF_STRING | (static_cast<int>(plug.GetMixMode()) == i ? MF_CHECKED : 0), idMode0 + i, modeNames[i]);
		const uint8 gain = plug.GetGain() ? plug.GetGain() : 10;
		for(size_t i = 0; i < std::size(Gains); i++)
		{
			CString text;
			text.Format(_T("x%.1f"), Gains[i] / 10.0);
			gains.AppendMenu(MF_STRING | (gain == Gains[i] ? MF_CHECKED : 0), idGain0 + i, text);
		}
		advanced.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(modes.Detach()), _T("Mix &Mode"));
		advanced.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(gains.Detach()), _T("&Gain"));
		advanced.AppendMenu(MF_STRING | (plug.IsExpandedMix() ? MF_CHECKED : 0), idExpand, _T("&Expand Dry/Wet"));
		advanced.AppendMenu(MF_STRING | (plug.IsDryMix() ? MF_CHECKED : 0), idDryMix, _T("&Dry Mix"));
		advanced.AppendMenu(MF_STRING | (plug.IsAutoSuspendable() ? MF_CHECKED : 0), idAutoSuspend, _T("&Auto-Suspend"));
		menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(advanced.Detach()), _T("Ad&vanced"));
	}

	const UINT choice = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, screen.x, screen.y, this);
	menu.DestroyMenu();
	if(!choice)
		return;
	if(choice == idAdd)
	{
		PluginChain::Append(*m_doc, m_target, this);
		return;
	}
	const PLUGINDEX slot = m_chain[row];
	SNDMIXPLUGIN &plug = sndFile.m_MixPlugins[slot];
	const bool pickInstrument = choice > idSidechainInstr0 && choice - idSidechainInstr0 <= sndFile.GetNumInstruments();
	const bool pickSample = choice > idSidechainSample0 && choice - idSidechainSample0 <= sndFile.GetNumSamples();
	if(pickInstrument || pickSample || (choice >= idSidechain0 && choice - idSidechain0 <= sndFile.GetNumChannels()))
	{
		// Источник — либо канал, либо набор сэмплов и инструментов.
		CHANNELINDEX source = 0;
		auto instruments = plug.sidechainInstruments;
		auto samples = plug.sidechainSamples;
		const auto toggle = [](auto &list, auto item)
		{
			if(const auto it = std::find(list.begin(), list.end(), item); it != list.end())
				list.erase(it);
			else
				list.push_back(item);
		};
		if(pickInstrument)
		{
			toggle(instruments, static_cast<INSTRUMENTINDEX>(choice - idSidechainInstr0));
		} else if(pickSample)
		{
			toggle(samples, static_cast<SAMPLEINDEX>(choice - idSidechainSample0));
		} else
		{
			source = static_cast<CHANNELINDEX>(choice - idSidechain0);
			instruments.clear();
			samples.clear();
		}
		if((source == plug.sidechainSource && instruments == plug.sidechainInstruments && samples == plug.sidechainSamples) || !plug.pMixPlugin)
			return;
		CriticalSection lock;
		const bool configured = plug.pMixPlugin->ConfigureSidechain(source != 0 || !instruments.empty() || !samples.empty());
		if(configured)
		{
			plug.sidechainSource = source;
			plug.sidechainInstruments = std::move(instruments);
			plug.sidechainSamples = std::move(samples);
		}
		lock.Leave();
		if(configured)
			PluginChain::Changed(*m_doc, slot);
		else
			Reporting::Notification("The plugin could not switch its sidechain input.", this);
		return;
	}
	if(choice >= idAuxOutput0 && choice < idAuxOutput0 + MaxPluginAudioOutputs * OutputRouteStride)
	{
		const size_t bus = (choice - idAuxOutput0) / OutputRouteStride;
		const auto target = static_cast<CHANNELINDEX>((choice - idAuxOutput0) % OutputRouteStride);
		if(!plug.pMixPlugin || target > sndFile.GetNumChannels() || plug.outputChannels[bus] == target)
			return;
		CriticalSection lock;
		const bool configured = plug.pMixPlugin->ConfigureAuxOutput(bus, target != 0);
		if(configured)
			plug.outputChannels[bus] = target;
		lock.Leave();
		if(configured)
			PluginChain::Changed(*m_doc, slot);
		else
			Reporting::Notification("The plugin could not switch this audio output.", this);
		return;
	}
	switch(choice)
	{
	case idEditor: OpenEditor(row); break;
	case idBypass: PluginChain::ToggleBypass(*m_doc, slot); break;
	case idUp: PluginChain::Move(*m_doc, m_target, row, -1); break;
	case idDown: PluginChain::Move(*m_doc, m_target, row, 1); break;
	case idReplace: PluginChain::Replace(*m_doc, slot, this); break;
	case idRemove: PluginChain::Remove(*m_doc, m_target, row); break;
	case idRename:
		{
			CInputDlg dlg(this, _T("Effect name:"), mpt::ToCString(plug.GetName()), 31);
			if(dlg.DoModal() == IDOK)
			{
				plug.Info.szName = mpt::ToCharset(mpt::Charset::Locale, dlg.resultAsString);
				if(plug.pMixPlugin && plug.pMixPlugin->GetEditor())
					plug.pMixPlugin->GetEditor()->SetTitle();
				PluginChain::Changed(*m_doc, slot);
			}
		}
		break;
	case idExpand: plug.SetExpandedMix(!plug.IsExpandedMix()); PluginChain::Changed(*m_doc, slot); break;
	case idDryMix: plug.SetDryMix(!plug.IsDryMix()); PluginChain::Changed(*m_doc, slot); break;
	case idAutoSuspend: plug.SetAutoSuspend(!plug.IsAutoSuspendable()); PluginChain::Changed(*m_doc, slot); break;
	default:
		if(choice >= idWet0 && choice <= idWet0 + 10)
		{
			PluginChain::SetWet(*m_doc, slot, (choice - idWet0) * 10);
		} else if(choice >= idMode0 && choice < idMode0 + 7)
		{
			plug.SetMixMode(static_cast<PluginMixMode>(choice - idMode0));
			PluginChain::Changed(*m_doc, slot);
		} else if(choice >= idGain0 && choice < idGain0 + std::size(Gains))
		{
			plug.SetGain(Gains[choice - idGain0]);
			PluginChain::Changed(*m_doc, slot);
		}
		break;
	}
}

OPENMPT_NAMESPACE_END
