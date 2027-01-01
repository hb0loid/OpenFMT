/*
 * View_gen.cpp
 * ------------
 * Purpose: General tab, lower panel: one strip per channel, sample or instrument with its effects.
 * Notes  : (currently none)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 *          OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "View_gen.h"
#include "Childfrm.h"
#include "DarkUI.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "resource.h"
#include "TrackerSettings.h"
#include "Notification.h"
#include "WindowMessages.h"
#include "../soundlib/mod_specifications.h"


OPENMPT_NAMESPACE_BEGIN

namespace
{
// Номера элементов полоски: база полоски + часть.
constexpr UINT FirstStripID = 0x5000;
constexpr UINT StripIDs = 16;
enum StripPart : UINT
{
	partColor, partName, partVolume, partVolumeSpin, partVolumeSlider,
	partPan, partPanSpin, partPanSlider, partMute, partSurround, partChain, partSendSlider,
};
constexpr UINT ShowChannelsID = 0x4F00, ShowInstrumentsID = 0x4F01, ScrollBarID = 0x4F02, EmptyTextID = 0x4F03, PerPageID = 0x4F04, ShowSamplesID = 0x4F05;
// Варианты числа полосок на странице; 0 — сколько влезет в окно.
constexpr int PerPageChoices[] = {0, 1, 2, 4, 8, 16, 32};
}


IMPLEMENT_SERIAL(CViewGlobals, CFormView, 0)

BEGIN_MESSAGE_MAP(CViewGlobals, CFormView)
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_HSCROLL()
	ON_WM_MOUSEWHEEL()
	ON_WM_DESTROY()
	ON_CONTROL_RANGE(BN_CLICKED, FirstStripID, FirstStripID + 0xFFF, &CViewGlobals::OnStripButton)
	ON_CONTROL_RANGE(EN_UPDATE, FirstStripID, FirstStripID + 0xFFF, &CViewGlobals::OnStripEdit)
	ON_COMMAND(ShowChannelsID, &CViewGlobals::OnShowChannels)
	ON_COMMAND(ShowSamplesID, &CViewGlobals::OnShowSamples)
	ON_COMMAND(ShowInstrumentsID, &CViewGlobals::OnShowInstruments)
	ON_CBN_SELCHANGE(PerPageID, &CViewGlobals::OnPerPageChanged)
	ON_MESSAGE(WM_DPICHANGED_AFTERPARENT, &CViewGlobals::OnDPIChangedAfterParent)
	ON_MESSAGE(WM_MOD_MDIACTIVATE,   &CViewGlobals::OnMDIDeactivate)
	ON_MESSAGE(WM_MOD_MDIDEACTIVATE, &CViewGlobals::OnMDIDeactivate)
	ON_MESSAGE(WM_MOD_UNLOCKCONTROLS, &CViewGlobals::OnUnlockControls)
	ON_MESSAGE(WM_MOD_VIEWMSG, &CViewGlobals::OnModViewMsg)
	ON_MESSAGE(WM_MOD_MIDIMSG, &CViewGlobals::OnMidiMsg)
	ON_MESSAGE(WM_MOD_PLUGINDRYWETRATIOCHANGED, &CViewGlobals::OnPluginChanged)
	ON_MESSAGE(WM_MOD_UPDATEPOSITION, &CViewGlobals::OnUpdatePosition)
	ON_COMMAND(ID_EDIT_UNDO, &CViewGlobals::OnEditUndo)
	ON_COMMAND(ID_EDIT_REDO, &CViewGlobals::OnEditRedo)
	ON_UPDATE_COMMAND_UI(ID_EDIT_UNDO, &CViewGlobals::OnUpdateUndo)
	ON_UPDATE_COMMAND_UI(ID_EDIT_REDO, &CViewGlobals::OnUpdateRedo)
END_MESSAGE_MAP()


CViewGlobals::CViewGlobals() : CFormView{IDD_VIEW_GLOBALS} { }


CModDoc *CViewGlobals::GetDocument() const { return static_cast<CModDoc *>(m_pDocument); }


void CViewGlobals::OnInitialUpdate()
{
	CFormView::OnInitialUpdate();
	// По ширине полоски раскладываются сами, а высоту прокрутки задаёт Layout.
	SetScrollSizes(MM_TEXT, CSize(1, 1));

	if(CChildFrame *frame = static_cast<CChildFrame *>(GetParentFrame()); frame != nullptr)
	{
		const GeneralViewState &state = frame->GetGeneralViewState();
		if(state.initialized)
		{
			m_first = state.nTab;
			m_mode = (state.nPlugin == 1) ? Mode::Instruments : (state.nPlugin == 2) ? Mode::Samples : Mode::Channels;
		}
	}

	HFONT font = CMainFrame::GetGUIFont();
	m_showChannels.Create(_T("Channels"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP, CRect(), this, ShowChannelsID);
	m_showSamples.Create(_T("Samples"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE, CRect(), this, ShowSamplesID);
	m_showInstruments.Create(_T("Instruments"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE, CRect(), this, ShowInstrumentsID);
	m_showChannels.SetFont(CFont::FromHandle(font));
	m_showSamples.SetFont(CFont::FromHandle(font));
	m_showInstruments.SetFont(CFont::FromHandle(font));
	m_showChannels.SetCheck(m_mode == Mode::Channels ? BST_CHECKED : BST_UNCHECKED);
	m_showSamples.SetCheck(m_mode == Mode::Samples ? BST_CHECKED : BST_UNCHECKED);
	m_showInstruments.SetCheck(m_mode == Mode::Instruments ? BST_CHECKED : BST_UNCHECKED);
	m_perPageLabel.Create(_T("Per page:"), WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE, CRect(), this);
	m_perPageLabel.SetFont(CFont::FromHandle(font));
	m_perPage.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, CRect(), this, PerPageID);
	m_perPage.SetFont(CFont::FromHandle(font));
	for(int choice : PerPageChoices)
	{
		const int item = m_perPage.AddString(choice ? mpt::cfmt::val(choice) : CString(_T("Fit window")));
		if(choice == TrackerSettings::Instance().generalStripsPerPage)
			m_perPage.SetCurSel(item);
	}
	if(m_perPage.GetCurSel() < 0)
		m_perPage.SetCurSel(0);
	m_scrollBar.Create(WS_CHILD | SBS_HORZ, CRect(), this, ScrollBarID);
	m_emptyText.Create(_T("This song has no instruments."), WS_CHILD | SS_LEFT, CRect(), this, EmptyTextID);
	m_emptyText.SetFont(CFont::FromHandle(font));

	Layout();
	m_lockCount = 0;
}


void CViewGlobals::OnDestroy()
{
	if(CChildFrame *frame = static_cast<CChildFrame *>(GetParentFrame()); frame != nullptr)
	{
		GeneralViewState &state = frame->GetGeneralViewState();
		state.initialized = true;
		state.nTab = static_cast<CHANNELINDEX>(std::min(m_first, uint32(CHANNELINDEX_INVALID - 1)));
		state.nPlugin = (m_mode == Mode::Instruments) ? 1 : (m_mode == Mode::Samples) ? 2 : 0;
	}
	CFormView::OnDestroy();
}


uint32 CViewGlobals::ItemCount() const
{
	const CModDoc *doc = GetDocument();
	if(!doc)
		return 0;
	const CSoundFile &sndFile = doc->GetSoundFile();
	return (m_mode == Mode::Channels) ? sndFile.GetNumChannels() : (m_mode == Mode::Samples) ? sndFile.GetNumSamples() : sndFile.GetNumInstruments();
}


// Ширина надписи окна в его шрифте: переводы бывают длиннее английского текста.
static int CaptionWidth(CWnd &wnd, const CString &text = {})
{
	CString caption = text;
	if(caption.IsEmpty())
		wnd.GetWindowText(caption);
	CClientDC dc(&wnd);
	CFont *old = dc.SelectObject(wnd.GetFont());
	const int width = dc.GetTextExtent(caption).cx;
	dc.SelectObject(old);
	return width;
}


int CViewGlobals::StripWidth() const
{
	return HighDPISupport::ScalePixels(150, m_hWnd);
}


void CViewGlobals::CreateStrip(Strip &strip, size_t index)
{
	const UINT base = FirstStripID + static_cast<UINT>(index) * StripIDs;
	CFont *font = CFont::FromHandle(CMainFrame::GetGUIFont());
	const CRect none;
	const DWORD child = WS_CHILD;
	strip.title.Create(_T(""), child | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, none, this);
	strip.color.Create(_T(""), child | WS_TABSTOP | BS_OWNERDRAW, none, this, base + partColor);
	strip.name.Create(child | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, none, this, base + partName);
	strip.volumeLabel.Create(_T("Volume:"), child | SS_LEFT | SS_CENTERIMAGE, none, this);
	strip.volume.Create(child | WS_TABSTOP | WS_BORDER | ES_NUMBER, none, this, base + partVolume);
	strip.volumeSpin.Create(child | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, none, this, base + partVolumeSpin);
	strip.volumeSlider.Create(child | WS_TABSTOP | TBS_AUTOTICKS | TBS_BOTH, none, this, base + partVolumeSlider);
	strip.panLabel.Create(_T("Pan:"), child | SS_LEFT | SS_CENTERIMAGE, none, this);
	strip.pan.Create(child | WS_TABSTOP | WS_BORDER | ES_NUMBER, none, this, base + partPan);
	strip.panSpin.Create(child | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, none, this, base + partPanSpin);
	strip.panSlider.Create(child | WS_TABSTOP | TBS_AUTOTICKS | TBS_BOTH, none, this, base + partPanSlider);
	strip.mute.Create(_T("Mute"), child | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, none, this, base + partMute);
	strip.surround.Create(_T("Surround"), child | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE, none, this, base + partSurround);
	strip.sendLabel.Create(_T("Send:"), child | SS_LEFT | SS_CENTERIMAGE, none, this);
	strip.sendSlider.Create(child | WS_TABSTOP | TBS_NOTICKS | TBS_BOTH, none, this, base + partSendSlider);
	strip.sendSlider.SetRange(0, 100);
	strip.sendSlider.SetPageSize(10);
	strip.effectsLabel.Create(_T("Effects:"), child | SS_LEFT | SS_CENTERIMAGE, none, this);
	strip.chain.Create(this, base + partChain);
	for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.title, &strip.name, &strip.volumeLabel, &strip.volume, &strip.panLabel, &strip.pan, &strip.mute, &strip.surround, &strip.sendLabel, &strip.effectsLabel})
		wnd->SetFont(font);
	strip.name.LimitText(MAX_CHANNELNAME - 1);
	strip.volumeSpin.SetBuddy(&strip.volume);
	strip.panSpin.SetBuddy(&strip.pan);
	strip.volumeSpin.SetRange(0, 64);
	strip.panSpin.SetRange(0, 256);
	strip.volumeSlider.SetRange(0, 64);
	strip.volumeSlider.SetTicFreq(8);
	strip.panSlider.SetRange(0, 64);
	strip.panSlider.SetTicFreq(8);
}


void CViewGlobals::Layout(bool refill)
{
	if(!m_showChannels.m_hWnd || m_updatingScroll)
		return;
	auto px = [this](int v) { return HighDPISupport::ScalePixels(v, m_hWnd); };
	const int margin = px(6), gap = px(6), width = StripWidth();
	const int buttonHeight = px(22);
	constexpr UINT layoutFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW;

	// В низком окне полоски не сжимаются сильнее этого: вид прокручивается по вертикали.
	const int minStripHeight = px(245) + std::max(px(22), m_strips.empty() ? 0 : m_strips.front()->chain.RowHeight() + 2) + px(6);
	const uint32 count = ItemCount();
	CRect client;
	size_t fits = 1;
	bool needScroll = false;
	int scrollHeight = 0;
	// Второй проход — если вертикальная полоса прокрутки отняла ширину.
	for(int pass = 0; pass < 2; pass++)
	{
		GetClientRect(client);
		fits = static_cast<size_t>(std::max(1, (client.Width() - margin * 2 + gap) / (width + gap)));
		if(const int perPage = TrackerSettings::Instance().generalStripsPerPage; perPage > 0)
			fits = std::min(fits, static_cast<size_t>(perPage));
		needScroll = count > fits;
		scrollHeight = needScroll ? GetSystemMetrics(SM_CYHSCROLL) + px(4) : 0;
		const CSize total{1, margin + buttonHeight + px(6) + minStripHeight + scrollHeight + margin};
		if(total == GetTotalSize())
			break;
		m_updatingScroll = true;
		SetScrollSizes(MM_TEXT, total);
		m_updatingScroll = false;
	}
	GetClientRect(client);
	const int offsetY = -GetScrollPosition().y;
	const int headerY = margin + offsetY;

	const int modeWidth = std::max({px(80), CaptionWidth(m_showChannels) + px(16), CaptionWidth(m_showSamples) + px(16), CaptionWidth(m_showInstruments) + px(16)});
	const int perPageWidth = std::max(px(60), CaptionWidth(m_perPageLabel) + px(4));
	CString fitWindow;
	m_perPage.GetLBText(0, fitWindow);
	int headerX = margin;
	const auto header = [&](CWnd &wnd, int headerWidth, int height, int space)
	{
		wnd.SetWindowPos(nullptr, headerX, headerY, headerWidth, height, layoutFlags);
		headerX += headerWidth + space;
	};
	header(m_showChannels, modeWidth, buttonHeight, px(2));
	header(m_showSamples, modeWidth, buttonHeight, px(2));
	header(m_showInstruments, modeWidth, buttonHeight, px(8));
	header(m_perPageLabel, perPageWidth, buttonHeight, px(4));
	header(m_perPage, std::max(px(90), CaptionWidth(m_perPage, fitWindow) + px(30)), px(200), 0);
	m_emptyText.SetWindowPos(nullptr, margin, headerY + buttonHeight + px(10), px(300), px(20), layoutFlags);

	const size_t wanted = std::min(fits, static_cast<size_t>(std::max(count, uint32(1))));

	const bool stripsChanged = m_strips.size() != wanted;
	const auto oldFirst = m_first;
	// Пока полоски прячутся, создаются и заполняются, вид не рисуется: иначе они
	// появляются по частям. Показывается один раз в конце.
	const bool freeze = stripsChanged && IsWindowVisible();
	if(freeze)
		SetRedraw(FALSE);
	LockControls();
	m_defer = ::BeginDeferWindowPos(static_cast<int>(std::max(wanted, m_strips.size())) * 20);
	while(m_strips.size() > wanted)
	{
		// Порядок важен: номера окон полоски зависят от её места, поэтому запас — стопка.
		auto strip = std::move(m_strips.back());
		m_strips.pop_back();
		strip->item = uint32_max;
		FillStrip(*strip);
		m_spareStrips.push_back(std::move(strip));
	}
	while(m_strips.size() < wanted)
	{
		if(!m_spareStrips.empty())
		{
			m_strips.push_back(std::move(m_spareStrips.back()));
			m_spareStrips.pop_back();
			continue;
		}
		auto strip = std::make_unique<Strip>();
		CreateStrip(*strip, m_strips.size());
		m_strips.push_back(std::move(strip));
	}

	const int top = headerY + buttonHeight + px(6);
	const int bottom = std::max(top + minStripHeight, static_cast<int>(client.bottom) - margin - scrollHeight);
	const int lineHeight = px(20), pad = px(6);
	for(size_t i = 0; i < m_strips.size(); i++)
	{
		Strip &strip = *m_strips[i];
		const int left = margin + static_cast<int>(i) * (width + gap);
		strip.frame.SetRect(left, top, left + width, bottom);
		const int x = left + pad, w = width - pad * 2;
		int y = top + pad;
		auto place = [this](CWnd &wnd, int px_, int py, int pw, int ph)
		{
			if(m_defer)
				m_defer = ::DeferWindowPos(m_defer, wnd, nullptr, px_, py, pw, ph, layoutFlags);
			else
				wnd.SetWindowPos(nullptr, px_, py, pw, ph, layoutFlags);
		};
		const int colorWidth = px(40);
		place(strip.title, x, y, w - colorWidth - px(4), lineHeight - px(4));
		place(strip.color, x + w - colorWidth, y + px(2), colorWidth, lineHeight - px(8));
		y += lineHeight;
		place(strip.name, x, y, w, lineHeight);
		y += lineHeight + px(4);
		strip.meter.SetRect(x, y, x + w, y + px(9));
		y += px(9) + px(8);
		const int labelWidth = std::clamp(std::max(CaptionWidth(strip.volumeLabel), CaptionWidth(strip.panLabel)) + px(4), px(56), w - px(56));
		const int editWidth = w - labelWidth;
		place(strip.volumeLabel, x, y, labelWidth, lineHeight);
		place(strip.volume, x + labelWidth, y, editWidth, lineHeight);
		y += lineHeight + px(2);
		place(strip.volumeSlider, x - px(2), y, w + px(4), px(26));
		y += px(30);
		place(strip.panLabel, x, y, labelWidth, lineHeight);
		place(strip.pan, x + labelWidth, y, editWidth, lineHeight);
		y += lineHeight + px(2);
		place(strip.panSlider, x - px(2), y, w + px(4), px(26));
		y += px(32);
		place(strip.mute, x, y, w / 2 - px(2), px(22));
		place(strip.surround, x + w / 2 + px(2), y, w - w / 2 - px(2), px(22));
		y += px(28);
		// Место под самое длинное значение, чтобы ползунок не ездил
		const int sendWidth = std::clamp(CaptionWidth(strip.sendLabel, Lang::Tr(_T("Send 9: 100%"))) + px(2), px(60), w - px(50));
		place(strip.sendLabel, x, y, sendWidth, lineHeight);
		place(strip.sendSlider, x + sendWidth, y, w - sendWidth + px(2), lineHeight);
		y += lineHeight + px(6);
		place(strip.effectsLabel, x, y, w, px(16));
		y += px(18);
		strip.chain.SetHeightLimit(bottom - pad - y);
		place(strip.chain, x, y, w, strip.chain.FittedHeight());
	}

	if(m_defer)
		::EndDeferWindowPos(m_defer);
	m_defer = nullptr;
	// Стрелки прилипают к полю по его новому месту.
	for(auto &strip : m_strips)
	{
		strip->volumeSpin.SetBuddy(&strip->volume);
		strip->panSpin.SetBuddy(&strip->pan);
	}

	if(needScroll)
	{
		SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, static_cast<int>(count) - 1, static_cast<UINT>(fits), static_cast<int>(m_first)};
		m_first = std::min(m_first, count - static_cast<uint32>(fits));
		info.nPos = static_cast<int>(m_first);
		m_scrollBar.SetScrollInfo(&info, FALSE);
		m_scrollBar.SetWindowPos(nullptr, margin, bottom + px(4), client.Width() - margin * 2, scrollHeight - px(4), layoutFlags | SWP_SHOWWINDOW);
	} else
	{
		m_first = 0;
		m_scrollBar.ShowWindow(SW_HIDE);
	}
	UnlockControls();
	if(refill || stripsChanged || m_first != oldFirst)
		FillStrips();
	if(freeze)
		SetRedraw(TRUE);
	if(freeze || !(refill || stripsChanged || m_first != oldFirst))
		RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}


// Текст окна меняется, только если он другой: замена шлёт уведомления и перерисовку.
static void SetTextIfChanged(CWnd &wnd, const CString &text)
{
	CString current;
	wnd.GetWindowText(current);
	if(current != text)
		wnd.SetWindowText(text);
}


void CViewGlobals::FillStrip(Strip &strip)
{
	CModDoc *doc = GetDocument();
	const CSoundFile &sndFile = doc->GetSoundFile();
	const bool hasItem = strip.item != uint32_max;
	auto show = [this](CWnd &wnd, bool visible) {
		if(visible == !!(wnd.GetStyle() & WS_VISIBLE))
			return;
		const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
		if(m_defer)
			m_defer = ::DeferWindowPos(m_defer, wnd, nullptr, 0, 0, 0, 0, flags);
		else
			wnd.SetWindowPos(nullptr, 0, 0, 0, 0, flags);
	};
	for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.title, &strip.name, &strip.volumeLabel, &strip.volume, &strip.volumeSpin, &strip.volumeSlider,
		&strip.panLabel, &strip.pan, &strip.panSpin, &strip.panSlider, &strip.mute, &strip.effectsLabel, &strip.chain})
	{
		show(*wnd, hasItem);
	}
	const bool showSend = hasItem && (m_mode == Mode::Channels || sndFile.GetType() == MOD_TYPE_MPT);
	show(strip.sendLabel, showSend);
	show(strip.sendSlider, showSend);
	if(!hasItem)
	{
		show(strip.color, false);
		show(strip.surround, false);
		strip.chain.SetTarget(nullptr, {});
		return;
	}

	const MODTYPE type = sndFile.GetType();
	const bool plugins = sndFile.GetModSpecifications().supportsPlugins;
	if(m_mode == Mode::Channels)
	{
		const CHANNELINDEX chn = static_cast<CHANNELINDEX>(strip.item);
		const auto &settings = sndFile.ChnSettings[chn];
		const bool itLike = !!(type & (MOD_TYPE_IT | MOD_TYPE_MPT));
		const bool hasPan = !(type & (MOD_TYPE_XM | MOD_TYPE_MOD));
		SetTextIfChanged(strip.title, MPT_CFORMAT("Channel {}")(chn + 1));
		show(strip.color, true);
		strip.color.SetColor(settings.color);
		strip.name.LimitText(MAX_CHANNELNAME - 1);
		SetTextIfChanged(strip.name, mpt::ToCString(sndFile.GetCharsetInternal(), settings.szName));
		strip.name.EnableWindow(!!(type & (MOD_TYPE_XM | MOD_TYPE_IT | MOD_TYPE_MPT)));
		SetTextIfChanged(strip.volume, mpt::cfmt::val(settings.nVolume));
		strip.volumeSlider.SetPos(settings.nVolume);
		SetTextIfChanged(strip.pan, mpt::cfmt::val(settings.nPan));
		strip.panSlider.SetPos(settings.nPan / 4);
		for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.volume, &strip.volumeSpin, &strip.volumeSlider})
			wnd->EnableWindow(itLike);
		for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.pan, &strip.panSpin, &strip.panSlider})
			wnd->EnableWindow(hasPan);
		SetTextIfChanged(strip.mute, _T("Mute"));
		strip.mute.SetCheck(settings.dwFlags[CHN_MUTE] ? BST_CHECKED : BST_UNCHECKED);
		show(strip.surround, true);
		strip.surround.EnableWindow(itLike);
		strip.surround.SetCheck(settings.dwFlags[CHN_SURROUND] ? BST_CHECKED : BST_UNCHECKED);
		strip.chain.SetTarget(plugins ? doc : nullptr, ChainTarget::ForChannel(chn));
		strip.sendSlider.SetPos(settings.sendLevels[m_sendBus]);
		strip.sendSlider.EnableWindow(plugins);
		SetTextIfChanged(strip.sendLabel, MPT_CFORMAT("Send {}: {}%")(m_sendBus + 1, settings.sendLevels[m_sendBus]));
	} else if(m_mode == Mode::Samples)
	{
		const SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(strip.item);
		const ModSample &sample = sndFile.GetSample(smp);
		const bool itLike = !!(type & (MOD_TYPE_IT | MOD_TYPE_MPT)), xm = type == MOD_TYPE_XM, mixer = plugins && type == MOD_TYPE_MPT;
		SetTextIfChanged(strip.title, MPT_CFORMAT("Sample {}")(smp));
		show(strip.color, false);
		strip.name.LimitText(MAX_SAMPLENAME - 1);
		SetTextIfChanged(strip.name, mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[smp]));
		strip.name.EnableWindow(TRUE);
		const int volume = itLike ? sample.nGlobalVol : sample.nVolume / 4;
		SetTextIfChanged(strip.volume, mpt::cfmt::val(volume));
		strip.volumeSlider.SetPos(volume);
		SetTextIfChanged(strip.pan, mpt::cfmt::val(sample.nPan));
		strip.panSlider.SetPos(sample.nPan / 4);
		for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.volume, &strip.volumeSpin, &strip.volumeSlider})
			wnd->EnableWindow(TRUE);
		for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.pan, &strip.panSpin, &strip.panSlider})
			wnd->EnableWindow(itLike || xm);
		SetTextIfChanged(strip.mute, _T("Set Pan"));
		strip.mute.EnableWindow(itLike);
		strip.mute.SetCheck((xm || sample.uFlags[CHN_PANNING]) ? BST_CHECKED : BST_UNCHECKED);
		show(strip.surround, false);
		strip.chain.SetTarget(mixer ? doc : nullptr, ChainTarget::ForSample(smp));
		strip.sendSlider.SetPos(sample.SendLevel(m_sendBus));
		strip.sendSlider.EnableWindow(mixer);
		SetTextIfChanged(strip.sendLabel, MPT_CFORMAT("Send {}: {}%")(m_sendBus + 1, sample.SendLevel(m_sendBus)));
	} else
	{
		const INSTRUMENTINDEX ins = static_cast<INSTRUMENTINDEX>(strip.item);
		const ModInstrument *instr = sndFile.Instruments[ins];
		SetTextIfChanged(strip.title, MPT_CFORMAT("Instrument {}")(ins));
		show(strip.color, false);
		strip.name.LimitText(MAX_INSTRUMENTNAME - 1);
		SetTextIfChanged(strip.name, instr ? mpt::ToCString(sndFile.GetCharsetInternal(), instr->name) : CString());
		strip.name.EnableWindow(instr != nullptr);
		const int volume = instr ? instr->nGlobalVol : 64, pan = instr ? instr->nPan : 128;
		SetTextIfChanged(strip.volume, mpt::cfmt::val(volume));
		strip.volumeSlider.SetPos(volume);
		SetTextIfChanged(strip.pan, mpt::cfmt::val(pan));
		strip.panSlider.SetPos(pan / 4);
		for(CWnd *wnd : std::initializer_list<CWnd *>{&strip.volume, &strip.volumeSpin, &strip.volumeSlider, &strip.pan, &strip.panSpin, &strip.panSlider, &strip.mute})
			wnd->EnableWindow(instr != nullptr);
		// У инструмента вместо «Mute» — включение своей панорамы.
		SetTextIfChanged(strip.mute, _T("Set Pan"));
		strip.mute.SetCheck((instr && instr->dwFlags[INS_SETPANNING]) ? BST_CHECKED : BST_UNCHECKED);
		show(strip.surround, false);
		strip.chain.SetTarget(plugins && instr ? doc : nullptr, ChainTarget::ForInstrument(ins));
		const int send = instr ? instr->sendLevels[m_sendBus] : 0;
		strip.sendSlider.SetPos(send);
		strip.sendSlider.EnableWindow(instr && sndFile.GetType() == MOD_TYPE_MPT);
		SetTextIfChanged(strip.sendLabel, MPT_CFORMAT("Send {}: {}%")(m_sendBus + 1, send));
	}
}


void CViewGlobals::FillStrips()
{
	if(!GetDocument() || !m_showChannels.m_hWnd)
		return;
	LockControls();
	const uint32 count = ItemCount();
	const bool ownDefer = !m_defer;
	if(ownDefer)
		m_defer = ::BeginDeferWindowPos(static_cast<int>(m_strips.size()) * 20);
	for(size_t i = 0; i < m_strips.size(); i++)
	{
		const uint32 index = m_first + static_cast<uint32>(i);
		m_strips[i]->item = (index < count) ? ((m_mode == Mode::Channels) ? index : index + 1) : uint32_max;
		FillStrip(*m_strips[i]);
	}
	if(ownDefer)
	{
		if(m_defer)
			::EndDeferWindowPos(m_defer);
		m_defer = nullptr;
	}
	m_emptyText.ShowWindow((m_mode == Mode::Instruments && count == 0) ? SW_SHOW : SW_HIDE);
	UnlockControls();
	// Рамки полосок рисуются фоном вида: пустая полоска должна их потерять, новая — получить.
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}


void CViewGlobals::RefreshChains()
{
	for(auto &strip : m_strips)
		strip->chain.Refresh();
	Invalidate();
}


void CViewGlobals::ScrollTo(int first)
{
	const uint32 count = ItemCount();
	const int maxFirst = std::max(0, static_cast<int>(count) - static_cast<int>(m_strips.size()));
	first = std::clamp(first, 0, maxFirst);
	if(static_cast<uint32>(first) == m_first)
		return;
	m_first = first;
	m_scrollBar.SetScrollPos(first);
	m_lastEdit = CHANNELINDEX_INVALID;
	m_lastSampleEdit = 0;
	FillStrips();
}


void CViewGlobals::OnUpdate(CView *pView, LPARAM lHint, CObject *pHint)
{
	if(pView != this)
		UpdateView(UpdateHint::FromLPARAM(lHint), pHint);
}


void CViewGlobals::UpdateView(UpdateHint hint, CObject *pObject)
{
	if(!GetDocument() || pObject == this || !m_showChannels.m_hWnd)
		return;
	const GeneralHint genHint = hint.ToType<GeneralHint>();
	const SampleHint smpHint = hint.ToType<SampleHint>();
	const InstrumentHint insHint = hint.ToType<InstrumentHint>();
	const PluginHint plugHint = hint.ToType<PluginHint>();
	const bool modType = hint.GetType()[HINT_MODTYPE];
	const bool items = (m_mode == Mode::Channels) ? genHint.GetType()[HINT_MODCHANNELS] : (m_mode == Mode::Samples) ? smpHint.GetType()[HINT_SAMPLEINFO | HINT_SMPNAMES] : insHint.GetType()[HINT_INSTRUMENT | HINT_INSNAMES];
	if(modType || items)
	{
		// Число каналов или инструментов могло измениться — тогда и полосок нужно другое число.
		Layout();
	} else if(plugHint.GetType()[HINT_MIXPLUGINS | HINT_PLUGINNAMES])
	{
		RefreshChains();
	}
}


LRESULT CViewGlobals::OnPluginChanged(WPARAM, LPARAM)
{
	RefreshChains();
	return 0;
}


CViewGlobals::Strip *CViewGlobals::StripFromID(UINT id, UINT &part)
{
	if(id < FirstStripID)
		return nullptr;
	const size_t index = (id - FirstStripID) / StripIDs;
	part = (id - FirstStripID) % StripIDs;
	if(index >= m_strips.size() || m_strips[index]->item == uint32_max)
		return nullptr;
	return m_strips[index].get();
}


void CViewGlobals::PrepareUndo(CHANNELINDEX chn)
{
	if(m_lastEdit != chn)
	{
		m_lastEdit = chn;
		GetDocument()->GetPatternUndo().PrepareChannelUndo(chn, 1, "Channel Settings");
	}
}


// Пока крутят одну ручку одного сэмпла, шаг отмены один.
void CViewGlobals::PrepareSampleUndo(SAMPLEINDEX smp, UINT part, const char *description)
{
	const uint32 edit = smp * StripIDs + part;
	if(m_lastSampleEdit != edit)
	{
		m_lastSampleEdit = edit;
		GetDocument()->GetSampleUndo().PrepareUndo(smp, sundo_none, description);
	}
}


void CViewGlobals::OnStripButton(UINT id)
{
	UINT part = 0;
	Strip *strip = StripFromID(id, part);
	CModDoc *doc = GetDocument();
	if(!strip || !doc || m_lockCount)
		return;
	CSoundFile &sndFile = doc->GetSoundFile();
	if(m_mode == Mode::Channels)
	{
		const CHANNELINDEX chn = static_cast<CHANNELINDEX>(strip->item);
		switch(part)
		{
		case partColor:
			if(auto color = strip->color.PickChannelColor(sndFile, chn); color.has_value())
			{
				PrepareUndo(chn);
				sndFile.ChnSettings[chn].color = *color;
				if(doc->SupportsChannelColors())
					doc->SetModified();
				doc->UpdateAllViews(nullptr, GeneralHint(chn).Channels());
			}
			break;
		case partMute:
			doc->MuteChannel(chn, strip->mute.GetCheck() != BST_UNCHECKED);
			doc->UpdateAllViews(this, GeneralHint(chn).Channels());
			break;
		case partSurround:
			PrepareUndo(chn);
			doc->SurroundChannel(chn, strip->surround.GetCheck() != BST_UNCHECKED);
			doc->UpdateAllViews(nullptr, GeneralHint(chn).Channels());
			break;
		}
	} else if(m_mode == Mode::Samples)
	{
		const SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(strip->item);
		if(part == partMute && smp <= sndFile.GetNumSamples())
		{
			m_lastSampleEdit = 0;
			PrepareSampleUndo(smp, partMute, "Toggle Panning");
			sndFile.GetSample(smp).uFlags.set(CHN_PANNING, strip->mute.GetCheck() != BST_UNCHECKED);
			m_lastSampleEdit = 0;
			doc->SetModified();
			doc->UpdateAllViews(this, SampleHint(smp).Info());
		}
	} else if(part == partMute)
	{
		const INSTRUMENTINDEX ins = static_cast<INSTRUMENTINDEX>(strip->item);
		if(ModInstrument *instr = sndFile.Instruments[ins]; instr != nullptr)
		{
			instr->dwFlags.set(INS_SETPANNING, strip->mute.GetCheck() != BST_UNCHECKED);
			doc->SetModified();
			doc->UpdateAllViews(this, InstrumentHint(ins).Info());
		}
	}
}


void CViewGlobals::OnStripEdit(UINT id)
{
	UINT part = 0;
	Strip *strip = StripFromID(id, part);
	CModDoc *doc = GetDocument();
	if(!strip || !doc || m_lockCount)
		return;
	CSoundFile &sndFile = doc->GetSoundFile();
	CString text;
	GetDlgItemText(id, text);
	const int number = (!text.IsEmpty() && text[0] >= _T('0') && text[0] <= _T('9')) ? _ttoi(text) : -1;

	LockControls();
	if(m_mode == Mode::Channels)
	{
		const CHANNELINDEX chn = static_cast<CHANNELINDEX>(strip->item);
		if(part == partName)
		{
			const std::string name = mpt::ToCharset(sndFile.GetCharsetInternal(), text);
			if((sndFile.GetType() & (MOD_TYPE_XM | MOD_TYPE_IT | MOD_TYPE_MPT)) && name != sndFile.ChnSettings[chn].szName)
			{
				PrepareUndo(chn);
				sndFile.ChnSettings[chn].szName = name;
				doc->SetModified();
				doc->UpdateAllViews(this, GeneralHint(chn).Channels());
			}
		} else if(part == partVolume && number >= 0 && number <= 64)
		{
			PrepareUndo(chn);
			if(doc->SetChannelGlobalVolume(chn, static_cast<uint16>(number)))
			{
				strip->volumeSlider.SetPos(number);
				doc->UpdateAllViews(this, GeneralHint(chn).Channels());
			}
		} else if(part == partPan && number >= 0 && number <= 256)
		{
			PrepareUndo(chn);
			if(doc->SetChannelDefaultPan(chn, static_cast<uint16>(number)))
			{
				strip->panSlider.SetPos(number / 4);
				strip->surround.SetCheck(BST_UNCHECKED);  // своя панорама выключает surround
				doc->UpdateAllViews(this, GeneralHint(chn).Channels());
			}
		}
	} else if(m_mode == Mode::Samples)
	{
		const SAMPLEINDEX smp = static_cast<SAMPLEINDEX>(strip->item);
		if(smp <= sndFile.GetNumSamples())
		{
			ModSample &sample = sndFile.GetSample(smp);
			const bool itLike = !!(sndFile.GetType() & (MOD_TYPE_IT | MOD_TYPE_MPT));
			bool changed = false;
			if(part == partName)
			{
				const std::string name = mpt::ToCharset(sndFile.GetCharsetInternal(), text);
				if(name != sndFile.m_szNames[smp])
				{
					PrepareSampleUndo(smp, part, "Set Name");
					sndFile.m_szNames[smp] = name;
					changed = true;
				}
			} else if(part == partVolume && number >= 0 && number <= 64 && (itLike ? sample.nGlobalVol : sample.nVolume / 4) != number)
			{
				PrepareSampleUndo(smp, part, itLike ? "Set Global Volume" : "Set Default Volume");
				if(itLike)
				{
					sample.nGlobalVol = static_cast<uint16>(number);
					for(auto &chn : sndFile.m_PlayState.Chn)
						if(chn.pModSample == &sample)
							chn.UpdateInstrumentVolume(chn.pModSample, chn.pModInstrument);
				} else
				{
					sample.nVolume = static_cast<uint16>(number * 4);
					sample.uFlags.reset(SMP_NODEFAULTVOLUME);
				}
				strip->volumeSlider.SetPos(number);
				changed = true;
			} else if(part == partPan && number >= 0 && number <= (itLike ? 256 : 255) && sample.nPan != number)
			{
				PrepareSampleUndo(smp, part, "Set Panning");
				sample.nPan = static_cast<uint16>(number);
				if(itLike)
					sample.uFlags.set(CHN_PANNING);
				strip->mute.SetCheck(BST_CHECKED);
				strip->panSlider.SetPos(number / 4);
				changed = true;
			}
			if(changed)
			{
				doc->SetModified();
				doc->UpdateAllViews(this, SampleHint(smp).Info().Names());
			}
		}
	} else
	{
		const INSTRUMENTINDEX ins = static_cast<INSTRUMENTINDEX>(strip->item);
		if(ModInstrument *instr = sndFile.Instruments[ins]; instr != nullptr)
		{
			bool changed = false;
			if(part == partName)
			{
				const std::string name = mpt::ToCharset(sndFile.GetCharsetInternal(), text);
				if(name != instr->name)
				{
					instr->name = name;
					changed = true;
				}
			} else if(part == partVolume && number >= 0 && number <= 64 && instr->nGlobalVol != number)
			{
				instr->nGlobalVol = static_cast<uint16>(number);
				strip->volumeSlider.SetPos(number);
				changed = true;
			} else if(part == partPan && number >= 0 && number <= 256 && instr->nPan != number)
			{
				instr->nPan = static_cast<uint16>(number);
				instr->dwFlags.set(INS_SETPANNING);
				strip->mute.SetCheck(BST_CHECKED);
				strip->panSlider.SetPos(number / 4);
				changed = true;
			}
			if(changed)
			{
				doc->SetModified();
				doc->UpdateAllViews(this, InstrumentHint(ins).Info().Names());
			}
		}
	}
	UnlockControls();
}


void CViewGlobals::OnHScroll(UINT nSBCode, UINT nPos, CScrollBar *pScrollBar)
{
	if(pScrollBar && pScrollBar->m_hWnd == m_scrollBar.m_hWnd)
	{
		int first = static_cast<int>(m_first);
		const int page = static_cast<int>(m_strips.size());
		switch(nSBCode)
		{
		case SB_LINELEFT: first--; break;
		case SB_LINERIGHT: first++; break;
		case SB_PAGELEFT: first -= page; break;
		case SB_PAGERIGHT: first += page; break;
		case SB_LEFT: first = 0; break;
		case SB_RIGHT: first = static_cast<int>(ItemCount()); break;
		case SB_THUMBTRACK:
		case SB_THUMBPOSITION:
			{
				SCROLLINFO info{sizeof(info), SIF_TRACKPOS};
				m_scrollBar.GetScrollInfo(&info, SIF_TRACKPOS);
				first = info.nTrackPos;
			}
			break;
		default: return;
		}
		ScrollTo(first);
		return;
	}

	CFormView::OnHScroll(nSBCode, nPos, pScrollBar);
	CModDoc *doc = GetDocument();
	if(!doc || !pScrollBar || m_lockCount)
		return;
	UINT part = 0;
	Strip *strip = StripFromID(static_cast<UINT>(pScrollBar->GetDlgCtrlID()), part);
	if(!strip)
		return;
	if(nSBCode == TB_ENDTRACK)
		m_lastSampleEdit = 0;  // следующее движение — новый шаг отмены
	if(part == partSendSlider)
	{
		if(nSBCode == TB_ENDTRACK)
		{
			m_trackingInstrumentSend = false;
			return;
		}
		const uint8 level = static_cast<uint8>(std::clamp(strip->sendSlider.GetPos(), 0, 100));
		CSoundFile &sndFile = doc->GetSoundFile();
		if(m_mode == Mode::Channels)
		{
			if(strip->item >= sndFile.GetNumChannels())
				return;
			const auto chn = static_cast<CHANNELINDEX>(strip->item);
			auto &send = sndFile.ChnSettings[chn].sendLevels[m_sendBus];
			if(send == level)
				return;
			PrepareUndo(chn);
			send = level;
			doc->UpdateAllViews(this, GeneralHint(chn).Channels());
		} else if(m_mode == Mode::Samples)
		{
			if(sndFile.GetType() != MOD_TYPE_MPT || strip->item > sndFile.GetNumSamples())
				return;
			const auto smp = static_cast<SAMPLEINDEX>(strip->item);
			ModSample &sample = sndFile.GetSample(smp);
			if(sample.SendLevel(m_sendBus) == level)
				return;
			PrepareSampleUndo(smp, part, "Sample Send");
			{
				CriticalSection cs;
				sample.SetSendLevel(m_sendBus, level);
			}
			doc->UpdateAllViews(this, SampleHint(smp).Info());
		} else
		{
			if(sndFile.GetType() != MOD_TYPE_MPT || strip->item > sndFile.GetNumInstruments())
				return;
			const auto ins = static_cast<INSTRUMENTINDEX>(strip->item);
			auto *instrument = sndFile.Instruments[ins];
			if(!instrument || instrument->sendLevels[m_sendBus] == level)
				return;
			if(nSBCode != TB_THUMBTRACK || !m_trackingInstrumentSend)
				doc->GetInstrumentUndo().PrepareUndo(ins, "Instrument Send");
			m_trackingInstrumentSend = nSBCode == TB_THUMBTRACK;
			instrument->sendLevels[m_sendBus] = level;
			doc->UpdateAllViews(this, InstrumentHint(ins).Info());
		}
		strip->sendLabel.SetWindowText(MPT_CFORMAT("Send {}: {}%")(m_sendBus + 1, level));
		doc->SetModified();
		return;
	}
	CSliderCtrl &slider = (part == partVolumeSlider) ? strip->volumeSlider : strip->panSlider;
	const int pos = slider.GetPos();
	if(part == partVolumeSlider)
		strip->volume.SetWindowText(mpt::cfmt::val(pos));  // дальше как при вводе числа
	else if(part == partPanSlider)
	{
		// Слайдер панорамы грубее поля: не затираем точное значение, пока ползунок на месте.
		CString text;
		strip->pan.GetWindowText(text);
		if(_ttoi(text) / 4 != pos)
			strip->pan.SetWindowText(mpt::cfmt::val(pos * 4));
	}
}


BOOL CViewGlobals::OnMouseWheel(UINT, short delta, CPoint)
{
	ScrollTo(static_cast<int>(m_first) + (delta > 0 ? -1 : 1));
	return TRUE;
}


void CViewGlobals::SetMode(Mode mode)
{
	if(m_mode == mode)
		return;
	m_mode = mode;
	m_first = 0;
	m_lastEdit = CHANNELINDEX_INVALID;
	m_lastSampleEdit = 0;
	Layout();
}


void CViewGlobals::OnShowChannels() { SetMode(Mode::Channels); }
void CViewGlobals::OnShowSamples() { SetMode(Mode::Samples); }
void CViewGlobals::OnShowInstruments() { SetMode(Mode::Instruments); }


void CViewGlobals::OnPerPageChanged()
{
	const int sel = m_perPage.GetCurSel();
	if(sel < 0 || sel >= static_cast<int>(std::size(PerPageChoices)))
		return;
	TrackerSettings::Instance().generalStripsPerPage = PerPageChoices[sel];
	Layout();
}


LRESULT CViewGlobals::OnDPIChangedAfterParent(WPARAM, LPARAM)
{
	const LRESULT result = Default();
	Layout();
	return result;
}


void CViewGlobals::OnSize(UINT nType, int cx, int cy)
{
	CFormView::OnSize(nType, cx, cy);
	if((nType == SIZE_RESTORED || nType == SIZE_MAXIMIZED) && cx > 0 && cy > 0 && m_showChannels.m_hWnd)
	{
		Layout(false);
	}
}


BOOL CViewGlobals::OnScrollBy(CSize sizeScroll, BOOL doScroll)
{
	const BOOL scrolled = CFormView::OnScrollBy(sizeScroll, doScroll);
	if(scrolled && doScroll)
		Layout(false);
	return scrolled;
}


BOOL CViewGlobals::OnEraseBkgnd(CDC *dc)
{
	CRect rect;
	GetClientRect(&rect);
	dc->FillSolidRect(rect, DarkUI::Color(COLOR_BTNFACE));
	return TRUE;
}


// Рамки полосок рисуются при отрисовке, а не при стирании фона: стирание
// тёмная тема может взять на себя.
void CViewGlobals::OnDraw(CDC *dc)
{
	dc->SetViewportOrg(0, 0);  // места полосок уже учитывают прокрутку вида
	for(const auto &strip : m_strips)
	{
		if(strip->item != uint32_max)
		{
			CRect outline = strip->frame, chain;
			strip->chain.GetWindowRect(&chain);
			ScreenToClient(&chain);
			outline.bottom = chain.bottom + HighDPISupport::ScalePixels(6, m_hWnd);
			DarkUI::Panel(*dc, outline, CLR_NONE, DarkUI::Color(COLOR_BTNSHADOW));
			DrawMeter(*dc, *strip);
		}
	}
}


// Шкала уровня полоски: две строки, левый и правый канал. Уровень тот же, что у
// шкал в заголовках каналов редактора паттернов (громкость голоса, до эффектов).
void CViewGlobals::DrawMeter(CDC &dc, const Strip &strip) const
{
	const CRect &r = strip.meter;
	if(r.IsRectEmpty())
		return;
	dc.FillSolidRect(r, DarkUI::Color(COLOR_BTNFACE));
	const int rowHeight = (r.Height() - 1) / 2;
	const uint8 levels[2] = {strip.vuLeft, strip.vuRight};
	for(int row = 0; row < 2; row++)
	{
		const int top = r.top + row * (rowHeight + 1);
		const int filled = r.Width() * std::min(levels[row], uint8(127)) / 127;
		const int green = r.Width() * 70 / 100, yellow = r.Width() * 90 / 100;
		// Погасшая часть — те же цвета, только тёмные, как у главных индикаторов.
		auto part = [&](int from, int to, COLORREF color)
		{
			const int lit = std::clamp(filled, from, to);
			if(lit > from)
				dc.FillSolidRect(r.left + from, top, lit - from, rowHeight, color);
			if(to > lit)
				dc.FillSolidRect(r.left + lit, top, to - lit, rowHeight, RGB(22 + GetRValue(color) / 9, 24 + GetGValue(color) / 9, 29 + GetBValue(color) / 9));
		};
		part(0, green, RGB(78, 178, 104));
		part(green, yellow, RGB(214, 190, 82));
		part(yellow, r.Width(), RGB(222, 86, 74));
	}
}


// Уровни приходят с уведомлениями плеера. Окно, которому плеер их шлёт, может быть
// как этим видом, так и верхней панелью General: каждое пересылает другому (wParam = 1).
LRESULT CViewGlobals::OnUpdatePosition(WPARAM forwarded, LPARAM lParam)
{
	const Notification *notify = reinterpret_cast<const Notification *>(lParam);
	CModDoc *doc = GetDocument();
	if(!notify || !doc)
		return 0;
	if(!forwarded)
	{
		if(CChildFrame *frame = static_cast<CChildFrame *>(GetParentFrame()); frame != nullptr && frame->GetHwndCtrl())
			::SendMessage(frame->GetHwndCtrl(), WM_MOD_UPDATEPOSITION, 1, lParam);
	}
	const CSoundFile &sndFile = doc->GetSoundFile();
	const bool stop = notify->type[Notification::Stop];
	const bool playing = !stop && CMainFrame::GetMainFrame() && CMainFrame::GetMainFrame()->GetModPlaying() == doc;
	auto clean = [](uint32 v) { return static_cast<uint8>(v > 128 ? 0 : v); };
	CClientDC dc(this);
	for(auto &strip : m_strips)
	{
		uint8 left = 0, right = 0;
		if(playing && strip->item != uint32_max)
		{
			if(m_mode == Mode::Channels)
			{
				if(notify->type[Notification::VUMeters] && strip->item < sndFile.GetNumChannels())
				{
					left = clean(notify->pos[strip->item] >> 8);
					right = clean(notify->pos[strip->item] & 0xFF);
				}
			} else if(m_mode == Mode::Samples)
			{
				if(strip->item <= sndFile.GetNumSamples())
				{
					const ModSample *sample = &sndFile.GetSample(static_cast<SAMPLEINDEX>(strip->item));
					for(const ModChannel &chn : sndFile.m_PlayState.Chn)
					{
						if(chn.pModSample == sample)
						{
							left = std::max(left, clean(chn.nLeftVU));
							right = std::max(right, clean(chn.nRightVU));
						}
					}
				}
			} else if(strip->item <= sndFile.GetNumInstruments())
			{
				// У инструментов своих уровней нет: самый громкий из голосов, что его играют.
				const ModInstrument *ins = sndFile.Instruments[strip->item];
				for(const ModChannel &chn : sndFile.m_PlayState.Chn)
				{
					if(ins && chn.pModInstrument == ins)
					{
						left = std::max(left, clean(chn.nLeftVU));
						right = std::max(right, clean(chn.nRightVU));
					}
				}
			}
		}
		if(left != strip->vuLeft || right != strip->vuRight)
		{
			strip->vuLeft = left;
			strip->vuRight = right;
			DrawMeter(dc, *strip);
		}
	}
	return 0;
}


void CViewGlobals::OnUpdateUndo(CCmdUI *pCmdUI)
{
	CModDoc *pModDoc = GetDocument();
	if((pCmdUI) && (pModDoc))
	{
		pCmdUI->Enable(pModDoc->GetPatternUndo().CanUndoChannelSettings());
		pCmdUI->SetText(CMainFrame::GetInputHandler()->GetKeyTextFromCommand(kcEditUndo, _T("Undo ") + pModDoc->GetPatternUndo().GetUndoName()));
	}
}


void CViewGlobals::OnUpdateRedo(CCmdUI *pCmdUI)
{
	CModDoc *pModDoc = GetDocument();
	if((pCmdUI) && (pModDoc))
	{
		pCmdUI->Enable(pModDoc->GetPatternUndo().CanRedoChannelSettings());
		pCmdUI->SetText(CMainFrame::GetInputHandler()->GetKeyTextFromCommand(kcEditRedo, _T("Redo ") + pModDoc->GetPatternUndo().GetRedoName()));
	}
}


void CViewGlobals::OnEditUndo() { UndoRedo(true); }
void CViewGlobals::OnEditRedo() { UndoRedo(false); }


void CViewGlobals::UndoRedo(bool undo)
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;
	if(undo && pModDoc->GetPatternUndo().CanUndoChannelSettings())
		pModDoc->GetPatternUndo().Undo();
	else if(!undo && pModDoc->GetPatternUndo().CanRedoChannelSettings())
		pModDoc->GetPatternUndo().Redo();
}


LRESULT CViewGlobals::OnMDIDeactivate(WPARAM, LPARAM)
{
	// Create new undo point if we switch to / from other window
	m_lastEdit = CHANNELINDEX_INVALID;
	m_lastSampleEdit = 0;
	return 0;
}


LRESULT CViewGlobals::OnMidiMsg(WPARAM midiData_, LPARAM)
{
	uint32 midiData = static_cast<uint32>(midiData_);
	// Handle MIDI messages assigned to shortcuts
	CInputHandler *ih = CMainFrame::GetInputHandler();
	if(ih->HandleMIDIMessage(kCtxViewGeneral, midiData) == kcNull)
		ih->HandleMIDIMessage(kCtxAllContexts, midiData);
	return 1;
}


LRESULT CViewGlobals::OnModViewMsg(WPARAM wParam, LPARAM lParam)
{
	switch(wParam)
	{
		case VIEWMSG_SETSENDBUS:
			if(GetDocument() && lParam >= 0 && static_cast<size_t>(lParam) < GetDocument()->GetSoundFile().GetNumSendBuses())
			{
				m_sendBus = static_cast<size_t>(lParam);
				FillStrips();
			}
			return 0;
		case VIEWMSG_SETFOCUS:
		case VIEWMSG_SETACTIVE:
			GetParentFrame()->SetActiveView(this);
			if(CTrackApp::HasForeground())
				SetFocus();
			return 0;
		case VIEWMSG_VIEWSHOWN:
			// Вид снова показан после смены вкладки: значения могли измениться.
			FillStrips();
			RefreshChains();
			return 0;
		default:
			return 0;
	}
}

OPENMPT_NAMESPACE_END
