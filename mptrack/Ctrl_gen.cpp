/*
 * Ctrl_gen.cpp
 * ------------
 * Purpose: General tab, upper panel.
 * Notes  : (currently none)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "../soundlib/AudioCriticalSection.h"
#include "Ctrl_gen.h"
#include "dlg_misc.h"
#include "Globals.h"
#include "HighDPISupport.h"
#include "InputHandler.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "resource.h"
#include "TrackerSettings.h"
#include "View_gen.h"
#include "WindowMessages.h"
#include "../common/misc_util.h"
#include "../misc/mptClock.h"
#include "../soundlib/mod_specifications.h"
#include "mpt/parse/parse.hpp"


OPENMPT_NAMESPACE_BEGIN


BEGIN_MESSAGE_MAP(CCtrlGeneral, CModControlDlg)
	//{{AFX_MSG_MAP(CCtrlGeneral)
	ON_WM_VSCROLL()
	ON_WM_HSCROLL()
	ON_COMMAND(IDC_BUTTON1,              &CCtrlGeneral::OnTapTempo)
	ON_COMMAND(IDC_BUTTON_MODTYPE,       &CCtrlGeneral::OnSongProperties)
	ON_COMMAND(IDC_CHECK_LOOPSONG,       &CCtrlGeneral::OnLoopSongChanged)
	ON_EN_CHANGE(IDC_EDIT_SONGTITLE,     &CCtrlGeneral::OnTitleChanged)
	ON_EN_CHANGE(IDC_EDIT_ARTIST,        &CCtrlGeneral::OnArtistChanged)
	ON_EN_CHANGE(IDC_EDIT_TEMPO,         &CCtrlGeneral::OnTempoChanged)
	ON_EN_CHANGE(IDC_EDIT_SPEED,         &CCtrlGeneral::OnSpeedChanged)
	ON_EN_CHANGE(IDC_EDIT_GLOBALVOL,     &CCtrlGeneral::OnGlobalVolChanged)
	ON_EN_CHANGE(IDC_EDIT_RESTARTPOS,    &CCtrlGeneral::OnRestartPosChanged)
	ON_EN_CHANGE(IDC_EDIT_VSTIVOL,       &CCtrlGeneral::OnVSTiVolChanged)
	ON_EN_CHANGE(IDC_EDIT_SAMPLEPA,      &CCtrlGeneral::OnSamplePAChanged)
	ON_CONTROL_RANGE(EN_CHANGE, 0x4420, 0x4420 + ChipKinds - 1, &CCtrlGeneral::OnChipVolumeEdit)
	ON_MESSAGE(WM_MOD_UPDATEPOSITION,    &CCtrlGeneral::OnUpdatePosition)
	ON_EN_SETFOCUS(IDC_EDIT_SONGTITLE,   &CCtrlGeneral::OnEnSetfocusEditSongtitle)
	ON_EN_KILLFOCUS(IDC_EDIT_RESTARTPOS, &CCtrlGeneral::OnRestartPosDone)
	ON_CBN_SELCHANGE(0x4403,             &CCtrlGeneral::OnSendBusChanged)
	ON_BN_CLICKED(0x4404,               &CCtrlGeneral::OnAddSendBus)
	ON_CBN_SELCHANGE(IDC_COMBO1,         &CCtrlGeneral::OnResamplingChanged)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()

void CCtrlGeneral::DoDataExchange(CDataExchange* pDX)
{
	CModControlDlg::DoDataExchange(pDX);
	//{{AFX_DATA_MAP(CCtrlGeneral)
	DDX_Control(pDX, IDC_EDIT_SONGTITLE,	m_EditTitle);
	DDX_Control(pDX, IDC_EDIT_ARTIST,		m_EditArtist);
	//DDX_Control(pDX, IDC_EDIT_TEMPO,		m_EditTempo);
	DDX_Control(pDX, IDC_SPIN_TEMPO,		m_SpinTempo);
	DDX_Control(pDX, IDC_EDIT_SPEED,		m_EditSpeed);
	DDX_Control(pDX, IDC_SPIN_SPEED,		m_SpinSpeed);
	DDX_Control(pDX, IDC_EDIT_GLOBALVOL,	m_EditGlobalVol);
	DDX_Control(pDX, IDC_SPIN_GLOBALVOL,	m_SpinGlobalVol);
	DDX_Control(pDX, IDC_EDIT_VSTIVOL,		m_EditVSTiVol);
	DDX_Control(pDX, IDC_SPIN_VSTIVOL,		m_SpinVSTiVol);
	DDX_Control(pDX, IDC_EDIT_SAMPLEPA,		m_EditSamplePA);
	DDX_Control(pDX, IDC_SPIN_SAMPLEPA,		m_SpinSamplePA);
	DDX_Control(pDX, IDC_EDIT_RESTARTPOS,	m_EditRestartPos);
	DDX_Control(pDX, IDC_SPIN_RESTARTPOS,	m_SpinRestartPos);

	DDX_Control(pDX, IDC_SLIDER_SONGTEMPO,	m_SliderTempo);
	DDX_Control(pDX, IDC_SLIDER_VSTIVOL,	m_SliderVSTiVol);
	DDX_Control(pDX, IDC_SLIDER_GLOBALVOL,	m_SliderGlobalVol);
	DDX_Control(pDX, IDC_SLIDER_SAMPLEPREAMP,	m_SliderSamplePreAmp);

	DDX_Control(pDX, IDC_BUTTON_MODTYPE,	m_BtnModType);
	DDX_Control(pDX, IDC_VUMETER_LEFT,		m_VuMeterLeft);
	DDX_Control(pDX, IDC_VUMETER_RIGHT,		m_VuMeterRight);

	DDX_Control(pDX, IDC_COMBO1,			m_CbnResampling);
	//}}AFX_DATA_MAP
}


CCtrlGeneral::CCtrlGeneral(CModControlView &parent, CModDoc &document) : CModControlDlg(parent, document)
{
}


// Determine how the global volume slider should be scaled to actual global volume.
// Display range for XM / S3M should be 0...64, for other formats it's 0...256.
uint32 CCtrlGeneral::GetGlobalVolumeFactor() const
{
	return MAX_GLOBAL_VOLUME / m_sndFile.GlobalVolumeRange();
}


BOOL CCtrlGeneral::OnInitDialog()
{
	const auto &specs = m_sndFile.GetModSpecifications();
	CModControlDlg::OnInitDialog();
	// Song Title
	m_EditTitle.SetLimitText(specs.modNameLengthMax);

	m_SpinGlobalVol.SetRange(0, (short)(256 / GetGlobalVolumeFactor()));
	m_SpinSamplePA.SetRange(0, 2000);
	m_SpinVSTiVol.SetRange(0, 2000);
	m_SpinRestartPos.SetRange32(0, ORDERINDEX_MAX);
	
	m_SliderGlobalVol.SetRange(0, MAX_GLOBAL_VOLUME);
	m_SliderVSTiVol.SetRange(0, MAX_SLIDER_VSTI_VOL);
	m_SliderSamplePreAmp.SetRange(0, MAX_SLIDER_SAMPLE_VOL);

	m_SpinTempo.SetRange(-10, 10);
	m_SliderTempo.SetLineSize(1);
	m_SliderTempo.SetPageSize(10);
	m_EditTempo.SubclassDlgItem(IDC_EDIT_TEMPO, this);
	m_EditTempo.AllowNegative(false);
	
	CreateMixer();

	m_editsLocked = false;
	UpdateView(GeneralHint().ModType());
	OnActivatePage(0);
	m_initialized = true;
	
	return FALSE;
}


CRuntimeClass *CCtrlGeneral::GetAssociatedViewClass()
{
	return RUNTIME_CLASS(CViewGlobals);
}


Setting<LONG> &CCtrlGeneral::GetSplitPosRef() { return TrackerSettings::Instance().glGeneralWindowHeight; }


void CCtrlGeneral::RecalcLayout()
{
	LayoutMixer();
}


namespace
{
constexpr UINT ChipSliderID = 0x4410, ChipEditID = 0x4420, ChipSpinID = 0x4430;
// Громкость чипа в процентах: 100 — исходная, 200 — вдвое громче.
constexpr int MaxChipPercent = 200;
int ChipPercent(uint16 volume) { return (volume * 100 + ChipVolumeUnity / 2) / ChipVolumeUnity; }
uint16 ChipVolume(int percent) { return static_cast<uint16>((std::clamp(percent, 0, MaxChipPercent) * ChipVolumeUnity + 50) / 100); }
const TCHAR *ChipName(int chip)
{
	switch(chip)
	{
	case ChipOPL: return _T("OPL");
	case ChipOPN2: return _T("YM2612");
	case ChipOPM: return _T("YM2151");
	case ChipOPZ: return _T("YM2414");
	case ChipOFM8: return _T("OFM8");
	default: return _T("SN76489");
	}
}
}


static CSize DialogUnits(HWND dialog)
{
	CRect rect(0, 0, 400, 800);
	return ::MapDialogRect(dialog, rect) ? rect.Size() : CSize(0, 0);
}


// Окно перешло на экран с другим масштабом: исходные места растут вместе с диалогом
void CCtrlGeneral::OnDPIChanged()
{
	MixerGeometry &geo = m_mixerGeometry;
	const CSize units = DialogUnits(m_hWnd), before = geo.units;
	if(units != before && units.cx > 0 && units.cy > 0 && before.cx > 0 && before.cy > 0)
	{
		for(CRect *rect : {&geo.label, &geo.slider, &geo.edit, &geo.spin, &geo.group, &geo.vuLeft, &geo.vuRight, &geo.songTitle, &geo.modType, &geo.resampling})
		{
			rect->SetRect(MulDiv(rect->left, units.cx, before.cx), MulDiv(rect->top, units.cy, before.cy),
				MulDiv(rect->right, units.cx, before.cx), MulDiv(rect->bottom, units.cy, before.cy));
		}
		geo.resamplingDropHeight = MulDiv(geo.resamplingDropHeight, units.cy, before.cy);
		geo.step = MulDiv(geo.step, units.cx, before.cx);
		geo.units = units;
	}
	CModControlDlg::OnDPIChanged();
}


// Громкости чипов стоят в одной группе с главными громкостями песни и выглядят
// так же: копируются стили и размеры соседних ползунка, поля и стрелок. За ними
// мастер-эффекты, а индикатор уровня уезжает в самый конец.
void CCtrlGeneral::CreateMixer()
{
	auto rectOf = [this](CWnd &wnd) { CRect r; wnd.GetWindowRect(r); ScreenToClient(r); return r; };
	MixerGeometry &geo = m_mixerGeometry;
	geo.units = DialogUnits(m_hWnd);
	const CRect synthSlider = rectOf(m_SliderVSTiVol);
	geo.slider = rectOf(m_SliderSamplePreAmp);
	geo.edit = rectOf(m_EditSamplePA);
	geo.spin = rectOf(m_SpinSamplePA);
	geo.step = geo.slider.CenterPoint().x - synthSlider.CenterPoint().x;
	geo.vuLeft = rectOf(m_VuMeterLeft);
	geo.vuRight = rectOf(m_VuMeterRight);
	geo.songTitle = rectOf(m_EditTitle);
	geo.modType = rectOf(m_BtnModType);
	geo.resampling = rectOf(m_CbnResampling);
	CRect resamplingDrop;
	m_CbnResampling.GetDroppedControlRect(&resamplingDrop);
	geo.resamplingDropHeight = resamplingDrop.Height();

	// Подпись «Sample Volume» и рамка группы громкостей ищутся среди соседей.
	CWnd *sampleLabel = nullptr;
	for(CWnd *child = GetWindow(GW_CHILD); child != nullptr; child = child->GetWindow(GW_HWNDNEXT))
	{
		TCHAR cls[16] = {};
		::GetClassName(child->m_hWnd, cls, 16);
		const CRect r = rectOf(*child);
		if(!_tcsicmp(cls, _T("Button")) && (child->GetStyle() & BS_TYPEMASK) == BS_GROUPBOX && r.PtInRect(geo.slider.CenterPoint()))
		{
			geo.groupWnd = child->m_hWnd;
			geo.group = r;
		}
		CString text;
		child->GetWindowText(text);
		if(!_tcsicmp(cls, _T("Static")) && text == _T("Sample Volume"))
		{
			sampleLabel = child;
			geo.label = r;
		}
	}
	if(!sampleLabel)
		geo.label.SetRect(geo.slider.left - geo.step / 2, geo.slider.top - HighDPISupport::ScalePixels(16, m_hWnd), geo.slider.right + geo.step / 2, geo.slider.top - 2);

	CFont *font = GetFont();
	const DWORD child = WS_CHILD;
	for(int chip = 0; chip < ChipKinds; chip++)
	{
		m_chipLabel[chip].Create(ChipName(chip), (sampleLabel ? (sampleLabel->GetStyle() & ~WS_VISIBLE) : SS_CENTER) | child, CRect(), this);
		m_chipLabel[chip].SetFont(font);
		m_chipSlider[chip].CreateEx(m_SliderSamplePreAmp.GetExStyle(), (m_SliderSamplePreAmp.GetStyle() & ~WS_VISIBLE) | child, CRect(), this, ChipSliderID + chip);
		m_chipSlider[chip].SetRange(0, MaxChipPercent);
		m_chipSlider[chip].SetPageSize(10);
		m_chipEdit[chip].CreateEx(m_EditSamplePA.GetExStyle(), _T("EDIT"), nullptr, (m_EditSamplePA.GetStyle() & ~WS_VISIBLE) | child, CRect(), this, ChipEditID + chip);
		m_chipEdit[chip].SetFont(font);
		m_chipSpin[chip].CreateEx(m_SpinSamplePA.GetExStyle(), (m_SpinSamplePA.GetStyle() & ~(UDS_AUTOBUDDY | UDS_ALIGNRIGHT | UDS_ALIGNLEFT | WS_VISIBLE)) | child, CRect(), this, ChipSpinID + chip);
		m_chipSpin[chip].SetBuddy(&m_chipEdit[chip]);
		m_chipSpin[chip].SetRange32(0, MaxChipPercent);
	}
	m_masterLabel.Create(_T("Master effects:"), WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE, CRect(), this);
	m_masterLabel.SetFont(font);
	m_masterChain.Create(this, 0x4401);
	m_sendBus.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, CRect(), this, 0x4403);
	m_sendBus.SetFont(font);
	m_addSendBus.Create(_T("+"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, CRect(), this, 0x4404);
	m_addSendBus.SetFont(font);
	m_sendChain.Create(this, 0x4402);
	FillSendBusList();
	UpdateChipsShown();
	LayoutMixer();
}


// Чип показан, если в песне есть его инструмент. PSG и AY делят одну громкость.
bool CCtrlGeneral::UpdateChipsShown()
{
	std::array<bool, ChipKinds> used{};
	bool sn = false, ay = false;
	for(SAMPLEINDEX smp = 1; smp <= m_sndFile.GetNumSamples(); smp++)
	{
		const ModSample &sample = m_sndFile.GetSample(smp);
		// У инструментов PSG и Yamaha тот же флаг, что у OPL, поэтому OPL проверяется последним.
		if(sample.isOPN2)
		{
			used[sample.isOPZ ? ChipOPZ : (sample.isOPM ? ChipOPM : ChipOPN2)] = true;
		} else if(sample.psg)
		{
			used[ChipPSG] = true;
			(sample.psg->ay ? ay : sn) = true;
		} else if(sample.ofm8)
		{
			used[ChipOFM8] = true;
		} else if(sample.uFlags[CHN_ADLIB])
		{
			used[ChipOPL] = true;
		}
	}
	if(m_chipLabel[ChipPSG].m_hWnd)
		m_chipLabel[ChipPSG].SetWindowText(ay && sn ? _T("PSG") : (ay ? _T("AY") : _T("SN76489")));
	if(used == m_chipShown)
		return false;
	m_chipShown = used;
	return true;
}


void CCtrlGeneral::LayoutMixer()
{
	const MixerGeometry &geo = m_mixerGeometry;
	if(!m_masterChain.m_hWnd || m_layoutRunning)
		return;
	// The saved control rectangles are in unscrolled coordinates. Changing
	// the scrollbar visibility sends WM_SIZE synchronously.
	m_layoutRunning = true;
	if(m_mixerOffset)
		ScrollWindow(m_mixerOffset, 0);
	const int gap = HighDPISupport::ScalePixels(6, m_hWnd);
	const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
	CRect client;
	GetClientRect(&client);
	const int meterWidth = geo.vuRight.right - geo.vuLeft.left;
	const int minChainWidth = HighDPISupport::ScalePixels(108, m_hWnd);
	const int volumesRight = std::max(static_cast<int>(geo.spin.right), static_cast<int>(geo.label.right)) + gap;
	// В узком окне громкости чипов стоят теснее, чтобы эффекты и индикатор уровня
	// остались на виду. Первая отступает от «Sample Volume» как обычно: там длинная подпись.
	int step = geo.step;
	const int chips = static_cast<int>(std::count(m_chipShown.begin(), m_chipShown.end(), true));
	if(chips > 1)
	{
		const int others = volumesRight + geo.step + minChainWidth * 2 + meterWidth + gap * 7;
		step = std::clamp((client.Width() - others) / (chips - 1), std::min(HighDPISupport::ScalePixels(60, m_hWnd), geo.step), geo.step);
	}
	int column = 0;
	for(int chip = 0; chip < ChipKinds; chip++)
	{
		const bool show = m_chipShown[chip];
		const int dx = geo.step + step * column;
		const int center = geo.label.CenterPoint().x + dx;
		auto place = [&](CWnd &wnd, CRect r)
		{
			wnd.SetWindowPos(nullptr, r.left, r.top, r.Width(), r.Height(), flags | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
		};
		place(m_chipLabel[chip], CRect(center - step / 2, geo.label.top, center + step / 2, geo.label.bottom));
		CRect r = geo.slider; r.OffsetRect(dx, 0); place(m_chipSlider[chip], r);
		r = geo.edit; r.OffsetRect(dx, 0); place(m_chipEdit[chip], r);
		r = geo.spin; r.OffsetRect(dx, 0); place(m_chipSpin[chip], r);
		if(show)
			column++;
	}
	const int right = column
		? volumesRight + geo.step + step * (column - 1)
		: static_cast<int>(geo.group.right);
	CRect group = geo.group;
	if(geo.groupWnd)
	{
		group.right = right;
		::SetWindowPos(geo.groupWnd, nullptr, group.left, group.top, group.Width(), group.Height(), flags);
	}

	const int panelTop = geo.songTitle.top;
	const int contentRight = std::max({right, static_cast<int>(geo.modType.right), static_cast<int>(geo.resampling.right)});
	m_BtnModType.SetWindowPos(nullptr, 0, 0, contentRight - geo.modType.left, geo.modType.Height(), flags | SWP_NOMOVE);
	m_CbnResampling.SetWindowPos(nullptr, 0, 0, contentRight - geo.resampling.left, geo.resamplingDropHeight, flags | SWP_NOMOVE);
	const int left = contentRight + gap * 2;
	const int available = client.Width() - left - meterWidth - gap * 5;
	const int width = std::clamp(available / 2, minChainWidth, HighDPISupport::ScalePixels(150, m_hWnd));
	const int sendLeft = left + width + gap * 2;
	const int vuX = sendLeft + width + gap * 2;
	const int extent = vuX + meterWidth + gap;
	SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
	info.nMax = extent - 1;
	info.nPage = static_cast<UINT>(std::max(client.Width(), 1));
	info.nPos = std::clamp(m_mixerOffset, 0, std::max(0, extent - client.Width()));
	SetScrollInfo(SB_HORZ, &info);
	m_mixerOffset = info.nPos;
	GetClientRect(client);
	const int panelBottom = std::min(geo.groupWnd ? static_cast<int>(group.bottom) : static_cast<int>(geo.vuLeft.bottom), std::max<int>(geo.edit.bottom, client.bottom - 1));
	const int addWidth = HighDPISupport::ScalePixels(24, m_hWnd);
	m_sendBus.SetWindowPos(nullptr, sendLeft, panelTop, width - addWidth - gap, geo.songTitle.Height() * 10, flags);
	CRect sendBox;
	m_sendBus.GetWindowRect(&sendBox);
	const int headerHeight = std::max(geo.songTitle.Height(), sendBox.Height());
	m_addSendBus.SetWindowPos(nullptr, sendLeft + width - addWidth, panelTop, addWidth, sendBox.Height(), flags);
	m_masterLabel.SetWindowPos(nullptr, left, panelTop, width, headerHeight, flags);
	const int listTop = panelTop + headerHeight + gap;
	m_masterChain.SetPanelHeight(panelBottom - listTop);
	m_masterChain.SetWindowPos(nullptr, left, listTop, width, m_masterChain.FittedHeight(), flags);
	m_sendChain.SetPanelHeight(panelBottom - listTop);
	m_sendChain.SetWindowPos(nullptr, sendLeft, listTop, width, m_sendChain.FittedHeight(), flags);

	// Индикатор уровня — в конец ряда.
	const int meterHeight = std::max<int>(1, panelBottom - geo.vuLeft.top);
	m_VuMeterLeft.SetWindowPos(nullptr, vuX, geo.vuLeft.top, geo.vuLeft.Width(), meterHeight, flags);
	m_VuMeterRight.SetWindowPos(nullptr, vuX + (geo.vuRight.left - geo.vuLeft.left), geo.vuRight.top, geo.vuRight.Width(), meterHeight, flags);
	if(m_mixerOffset)
		ScrollWindow(-m_mixerOffset, 0);
	m_layoutRunning = false;
	Invalidate();
}


void CCtrlGeneral::ShowChipVolumes()
{
	if(!m_chipEdit[0].m_hWnd)
		return;
	LockControls();
	for(int chip = 0; chip < ChipKinds; chip++)
	{
		const int percent = std::min(ChipPercent(m_sndFile.m_chipVolume[chip]), MaxChipPercent);
		m_chipSlider[chip].SetPos(MaxChipPercent - percent);
		CString text;
		m_chipEdit[chip].GetWindowText(text);
		// Пока в поле то же число, его не трогаем, чтобы не сбить курсор.
		if(text.IsEmpty() || _ttoi(text) != percent)
			m_chipEdit[chip].SetWindowText(mpt::cfmt::val(percent));
	}
	UnlockControls();
}


void CCtrlGeneral::OnChipVolumeEdit(UINT id)
{
	if(IsLocked() || !m_initialized)
		return;
	const int chip = static_cast<int>(id - ChipEditID);
	CString text;
	m_chipEdit[chip].GetWindowText(text);
	if(text.IsEmpty())
		return;
	const int percent = std::clamp(_ttoi(text), 0, MaxChipPercent);
	const uint16 volume = ChipVolume(percent);
	if(volume == m_sndFile.m_chipVolume[chip])
		return;
	m_sndFile.m_chipVolume[chip] = volume;
	m_chipSlider[chip].SetPos(MaxChipPercent - percent);
	m_modDoc.SetModified();
	m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
}


void CCtrlGeneral::OnActivatePage(LPARAM)
{
	m_modDoc.SetNotifications(Notification::Default | Notification::VUMeters);
	m_modDoc.SetFollowWnd(m_hWnd);
	PostViewMessage(VIEWMSG_SETACTIVE, NULL);

	// Combo boxes randomly disappear without this... why?
	Invalidate();
}


void CCtrlGeneral::OnDeactivatePage()
{
	m_modDoc.SetFollowWnd(NULL);
	m_VuMeterLeft.SetVuMeter(0, true);
	m_VuMeterRight.SetVuMeter(0, true);
	m_tapTimer = nullptr;  // Reset high-precision clock if required
}


TEMPO CCtrlGeneral::TempoSliderRange() const
{
	return (TEMPO_SPLIT_THRESHOLD - m_tempoMin) + TEMPO((m_tempoMax - TEMPO_SPLIT_THRESHOLD).GetInt() / TEMPO_SPLIT_PRECISION, 0);
}


TEMPO CCtrlGeneral::SliderToTempo(int value) const
{
	if(m_tempoMax < TEMPO_SPLIT_THRESHOLD)
	{
		return m_tempoMax - TEMPO(value, 0);
	} else
	{
		const auto tempoSliderSplit = TempoToSlider(TEMPO_SPLIT_THRESHOLD);
		if(value <= tempoSliderSplit)
			return m_tempoMax - TEMPO(value * TEMPO_SPLIT_PRECISION, 0);
		else
			return m_tempoMin + TempoSliderRange() - TEMPO(value, 0);
	}
}


int CCtrlGeneral::TempoToSlider(TEMPO tempo) const
{
	if(m_tempoMax < TEMPO_SPLIT_THRESHOLD)
	{
		return (m_tempoMax - tempo).GetInt();
	} else
	{
		if(tempo < TEMPO_SPLIT_THRESHOLD)
			return (TempoSliderRange() - (std::max(m_tempoMin, tempo) - m_tempoMin)).GetInt();
		else
			return (m_tempoMax - std::min(m_tempoMax, tempo)).GetInt() / TEMPO_SPLIT_PRECISION;
	}
}


void CCtrlGeneral::OnTapTempo()
{
	using TapType = decltype(m_tapTimer->Now());
	static std::array<TapType, 32> tapTime;
	static TapType lastTap = 0;
	static uint32 numTaps = 0;

	if(m_tapTimer == nullptr)
		m_tapTimer = std::make_unique<Util::MultimediaClock>(1);

	const uint32 now = m_tapTimer->Now();
	if(now - lastTap >= 2000)
		numTaps = 0;
	lastTap = now;

	if(static_cast<size_t>(numTaps) >= tapTime.size())
	{
		// Shift back the previously recorded tap history
		// cppcheck false-positive
		// cppcheck-suppress mismatchingContainers
		std::copy(tapTime.begin() + 1, tapTime.end(), tapTime.begin());
		numTaps = static_cast<uint32>(tapTime.size() - 1);
	}
	
	tapTime[numTaps++] = now;

	if(numTaps <= 1)
		return;

	// Now apply least squares to tap history
	double sum = 0.0, weightedSum = 0.0;
	for(uint32 i = 0; i < numTaps; i++)
	{
		const double tapMs = tapTime[i] / 1000.0;
		sum += tapMs;
		weightedSum += i * tapMs;
	}

	const double lengthSum = numTaps * (numTaps - 1) / 2;
	const double lengthSumSum = lengthSum * (2 * numTaps - 1) / 3.0;
	const double secondsPerBeat = (numTaps * weightedSum - lengthSum * sum) / (lengthSumSum * numTaps - lengthSum * lengthSum);

	double newTempo = 60.0 / secondsPerBeat;
	if(m_sndFile.m_nTempoMode != TempoMode::Modern)
		newTempo *= (m_sndFile.Order().GetDefaultSpeed() * m_sndFile.m_nDefaultRowsPerBeat) / 24.0;
	if(!m_sndFile.GetModSpecifications().hasFractionalTempo)
		newTempo = std::round(newTempo);
	TEMPO t(newTempo);
	Limit(t, m_tempoMin, m_tempoMax);
	m_EditTempo.SetTempoValue(t);
}


void CCtrlGeneral::UpdateView(UpdateHint hint, CObject *pHint)
{
	if (pHint == this) return;
	if((hint.GetType()[HINT_MODTYPE] || hint.ToType<SampleHint>().GetType()[HINT_SAMPLEINFO]) && UpdateChipsShown())
		LayoutMixer();
	if(hint.ToType<GeneralHint>().GetType()[HINT_MODGENERAL | HINT_MODTYPE])
		ShowChipVolumes();
	FlagSet<HintType> hintType = hint.GetType();
	const bool updateAll = hintType[HINT_MODTYPE];

	if(m_masterChain.m_hWnd)
	{
		if(updateAll)
		{
			m_masterChain.SetTarget(m_sndFile.GetModSpecifications().supportsPlugins ? &m_modDoc : nullptr, ChainTarget::ForMaster());
			FillSendBusList();
			OnSendBusChanged();
		} else if(hint.ToType<PluginHint>().GetType()[HINT_MIXPLUGINS | HINT_PLUGINNAMES])
		{
			m_masterChain.Refresh();
			m_sendChain.Refresh();
		}
	}

	const auto resamplingModes = Resampling::AllModes();

	LockControls();
	if (hintType == HINT_MPTOPTIONS || updateAll)
	{
		CString defaultResampler;
		if(m_sndFile.m_SongFlags[SONG_ISAMIGA] && TrackerSettings::Instance().ResamplerEmulateAmiga != Resampling::AmigaFilter::Off)
			defaultResampler = _T("Amiga Resampler");
		else
			defaultResampler = CTrackApp::GetResamplingModeName(TrackerSettings::Instance().ResamplerMode, 1, false);

		m_CbnResampling.ResetContent();
		m_CbnResampling.SetItemData(m_CbnResampling.AddString(_T("Default (") + defaultResampler + _T(")")), SRCMODE_DEFAULT);
		for(auto mode : resamplingModes)
		{
			m_CbnResampling.SetItemData(m_CbnResampling.AddString(CTrackApp::GetResamplingModeName(mode, 2, true)), mode);
		}
		m_CbnResampling.Invalidate(FALSE);
	}

	if(updateAll)
	{
		const auto &specs = m_sndFile.GetModSpecifications();

		// S3M HACK: ST3 will ignore speed 255, even though it can be used with Axx.
		if(m_sndFile.GetType() == MOD_TYPE_S3M)
			m_SpinSpeed.SetRange32(1, 254);
		else
			m_SpinSpeed.SetRange32(specs.speedMin, specs.speedMax);

		m_tempoMin = specs.GetTempoMin();
		m_tempoMax = specs.GetTempoMax();
		// IT Hack: There are legacy OpenMPT-made ITs out there which use a higher default speed than 255.
		// Changing the upper tempo limit in the mod specs would break them, so do it here instead.
		if(m_sndFile.GetType() == MOD_TYPE_IT && m_sndFile.Order().GetDefaultTempo() <= TEMPO(255, 0))
			m_tempoMax.Set(255);
		// Lower resolution for BPM above 256
		if(m_tempoMax >= TEMPO_SPLIT_THRESHOLD)
			m_SliderTempo.SetRange(0, TempoSliderRange().GetInt());
		else
			m_SliderTempo.SetRange(0, m_tempoMax.GetInt() - m_tempoMin.GetInt());
		m_EditTempo.AllowFractions(specs.hasFractionalTempo);

		const BOOL bIsNotMOD = (m_sndFile.GetType() != MOD_TYPE_MOD);
		const BOOL bIsNotMOD_XM = ((bIsNotMOD) && (m_sndFile.GetType() != MOD_TYPE_XM));
		m_EditArtist.EnableWindow(specs.hasArtistName);
		m_EditTempo.EnableWindow(bIsNotMOD);
		m_SpinTempo.EnableWindow(bIsNotMOD);
		GetDlgItem(IDC_BUTTON1)->EnableWindow(bIsNotMOD);
		m_SliderTempo.EnableWindow(bIsNotMOD);
		m_EditSpeed.EnableWindow(bIsNotMOD);
		m_SpinSpeed.EnableWindow(bIsNotMOD);
		const BOOL globalVol = bIsNotMOD_XM || m_sndFile.m_nDefaultGlobalVolume != MAX_GLOBAL_VOLUME;
		m_SliderGlobalVol.EnableWindow(globalVol);
		m_EditGlobalVol.EnableWindow(globalVol);
		m_SpinGlobalVol.EnableWindow(globalVol);
		m_EditSamplePA.EnableWindow(bIsNotMOD);
		m_SpinSamplePA.EnableWindow(bIsNotMOD);
		m_SliderVSTiVol.EnableWindow(bIsNotMOD);
		m_EditVSTiVol.EnableWindow(bIsNotMOD);
		m_SpinVSTiVol.EnableWindow(bIsNotMOD);
		m_EditRestartPos.EnableWindow((specs.hasRestartPos || m_sndFile.Order().GetRestartPos() != 0));
		m_SpinRestartPos.EnableWindow(m_EditRestartPos.IsWindowEnabled());

		//Note: Sample volume slider is not disabled for MOD
		//on purpose (can be used to control play volume)
	}

	if(updateAll || (hint.GetCategory() == HINTCAT_GLOBAL && hintType[HINT_MODCHANNELS]))
	{
		// MOD Type
		mpt::ustring modType;
		switch(m_sndFile.GetType())
		{
		case MOD_TYPE_MOD:	modType = U_("MOD (ProTracker)"); break;
		case MOD_TYPE_S3M:	modType = U_("S3M (Scream Tracker)"); break;
		case MOD_TYPE_XM:	modType = U_("XM (FastTracker 2)"); break;
		case MOD_TYPE_IT:	modType = U_("IT (Impulse Tracker)"); break;
		case MOD_TYPE_MPT:	modType = m_sndFile.NeedsFmt() ? U_("FMT (OpenFMT)") : U_("MPTM (OpenMPT)"); break;
		default:			modType = MPT_UFORMAT("{} ({})")(mpt::ToUpperCaseAscii(m_sndFile.m_modFormat.type), m_sndFile.m_modFormat.formatName); break;
		}
		CString s;
		s.Format(_T("%s, %u channel%s"), mpt::ToCString(modType).GetString(), m_sndFile.GetNumChannels(), (m_sndFile.GetNumChannels() != 1) ? _T("s") : _T(""));
		m_BtnModType.SetWindowText(s);
	}

	if (updateAll || (hint.GetCategory() == HINTCAT_SEQUENCE && hintType[HINT_MODSEQUENCE | HINT_RESTARTPOS]))
	{
		// Set max valid restart position
		m_SpinRestartPos.SetRange32(0, std::max(m_sndFile.Order().GetRestartPos(), static_cast<ORDERINDEX>(m_sndFile.Order().GetLengthTailTrimmed() - 1)));
		SetDlgItemInt(IDC_EDIT_RESTARTPOS, m_sndFile.Order().GetRestartPos(), FALSE);
	}

	if(updateAll || (hint.GetCategory() == HINTCAT_GENERAL && hintType[HINT_MODGENERAL]) || (hint.GetCategory() == HINTCAT_SEQUENCE && hint.ToType<SequenceHint>().GetSequence() == SEQUENCEINDEX_INVALID))
	{
		if(!m_editsLocked)
		{
			m_EditTempo.SetTempoValue(m_sndFile.Order().GetDefaultTempo());
			SetDlgItemInt(IDC_EDIT_SPEED, m_sndFile.Order().GetDefaultSpeed(), FALSE);
		}
		m_SliderTempo.SetPos(TempoToSlider(m_sndFile.Order().GetDefaultTempo()));
	}

	if (updateAll || (hint.GetCategory() == HINTCAT_GENERAL && hintType[HINT_MODGENERAL]))
	{
		if (!m_editsLocked)
		{
			m_EditTitle.SetWindowText(mpt::ToCString(m_sndFile.GetCharsetInternal(), m_sndFile.GetTitle()));
			m_EditArtist.SetWindowText(mpt::ToCString(m_sndFile.m_songArtist));
			SetDlgItemInt(IDC_EDIT_GLOBALVOL, m_sndFile.m_nDefaultGlobalVolume / GetGlobalVolumeFactor(), FALSE);
			SetDlgItemInt(IDC_EDIT_VSTIVOL, m_sndFile.m_nVSTiVolume, FALSE);
			SetDlgItemInt(IDC_EDIT_SAMPLEPA, m_sndFile.m_nSamplePreAmp, FALSE);
		}

		m_SliderGlobalVol.SetPos(MAX_GLOBAL_VOLUME - m_sndFile.m_nDefaultGlobalVolume);
		m_SliderVSTiVol.SetPos(MAX_SLIDER_VSTI_VOL - m_sndFile.m_nVSTiVolume);
		m_SliderSamplePreAmp.SetPos(MAX_SLIDER_SAMPLE_VOL - m_sndFile.m_nSamplePreAmp);
	}

	if(updateAll || hintType == HINT_MPTOPTIONS || (hint.GetCategory() == HINTCAT_GENERAL && hintType[HINT_MODGENERAL]))
	{
		for(int i = 0; i < m_CbnResampling.GetCount(); ++i)
		{
			if(m_sndFile.m_nResampling == static_cast<ResamplingMode>(m_CbnResampling.GetItemData(i)))
			{
				m_CbnResampling.SetCurSel(i);
				break;
			}
		}
	}

	CheckDlgButton(IDC_CHECK_LOOPSONG, (TrackerSettings::Instance().gbLoopSong) ? TRUE : FALSE);
	if (hintType[HINT_MPTOPTIONS])
	{
		m_VuMeterLeft.InvalidateRect(NULL, FALSE);
		m_VuMeterRight.InvalidateRect(NULL, FALSE);
	}
	UnlockControls();
}


void CCtrlGeneral::OnHScroll(UINT code, UINT pos, CScrollBar *bar)
{
	if(bar)
	{
		CModControlDlg::OnHScroll(code, pos, bar);
		return;
	}
	SCROLLINFO info{sizeof(info)};
	if(!GetScrollInfo(SB_HORZ, &info, SIF_ALL))
		return;
	const int line = HighDPISupport::ScalePixels(32, m_hWnd);
	const int page = static_cast<int>(info.nPage);
	int next = m_mixerOffset;
	switch(code)
	{
	case SB_LEFT: next = 0; break;
	case SB_RIGHT: next = info.nMax; break;
	case SB_LINELEFT: next -= line; break;
	case SB_LINERIGHT: next += line; break;
	case SB_PAGELEFT: next -= page; break;
	case SB_PAGERIGHT: next += page; break;
	case SB_THUMBPOSITION:
	case SB_THUMBTRACK: next = info.nTrackPos; break;
	default: return;
	}
	next = std::clamp(next, 0, std::max(0, info.nMax + 1 - page));
	if(next == m_mixerOffset)
		return;
	SetScrollPos(SB_HORZ, next);
	ScrollWindow(m_mixerOffset - next, 0);
	m_mixerOffset = next;
}


void CCtrlGeneral::OnVScroll(UINT code, UINT pos, CScrollBar *pscroll)
{
	CModControlDlg::OnVScroll(code, pos, pscroll);

	if (m_initialized)
	{
		CWnd* pSlider = static_cast<CWnd*>(pscroll);

		for(int chip = 0; chip < ChipKinds; chip++)
		{
			if(pSlider != &m_chipSlider[chip])
				continue;
			const int percent = MaxChipPercent - m_chipSlider[chip].GetPos();
			const uint16 volume = ChipVolume(percent);
			if(volume != m_sndFile.m_chipVolume[chip])
			{
				m_sndFile.m_chipVolume[chip] = volume;
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				LockControls();
				m_chipEdit[chip].SetWindowText(mpt::cfmt::val(percent));
				UnlockControls();
			}
		}

		if (pSlider == &m_SliderTempo)
		{
			const TEMPO tempo = SliderToTempo(m_SliderTempo.GetPos());
			if ((tempo >= m_sndFile.GetModSpecifications().GetTempoMin()) && (tempo <= m_sndFile.GetModSpecifications().GetTempoMax()) && (tempo != m_sndFile.Order().GetDefaultTempo()))
			{
				m_sndFile.Order().SetDefaultTempo(m_sndFile.m_PlayState.m_nMusicTempo = tempo);
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				m_EditTempo.SetTempoValue(tempo);
			}
		}

		else if (pSlider == &m_SliderGlobalVol)
		{
			const UINT gv = MAX_GLOBAL_VOLUME - m_SliderGlobalVol.GetPos();
			if ((gv >= 0) && (gv <= MAX_GLOBAL_VOLUME) && (gv != m_sndFile.m_nDefaultGlobalVolume))
			{
				m_sndFile.m_PlayState.m_nGlobalVolume = gv;
				m_sndFile.m_nDefaultGlobalVolume = gv;
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				SetDlgItemInt(IDC_EDIT_GLOBALVOL, m_sndFile.m_nDefaultGlobalVolume / GetGlobalVolumeFactor(), FALSE);
			}
		}

		else if (pSlider == &m_SliderSamplePreAmp)
		{
			const UINT spa = MAX_SLIDER_SAMPLE_VOL - m_SliderSamplePreAmp.GetPos();
			if ((spa >= 0) && (spa <= MAX_SLIDER_SAMPLE_VOL) && (spa != m_sndFile.m_nSamplePreAmp))
			{
				m_sndFile.m_nSamplePreAmp = spa;
				if(m_sndFile.GetType() != MOD_TYPE_MOD)
					m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				SetDlgItemInt(IDC_EDIT_SAMPLEPA, m_sndFile.m_nSamplePreAmp, FALSE);
			}
		}

		else if (pSlider == &m_SliderVSTiVol)
		{
			const UINT vv = MAX_SLIDER_VSTI_VOL - m_SliderVSTiVol.GetPos();
			if ((vv >= 0) && (vv <= MAX_SLIDER_VSTI_VOL) && (vv != m_sndFile.m_nVSTiVolume))
			{
				m_sndFile.m_nVSTiVolume = vv;
				m_sndFile.RecalculateGainForAllPlugs();
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				SetDlgItemInt(IDC_EDIT_VSTIVOL, m_sndFile.m_nVSTiVolume, FALSE);
			}
		}

		else if(pSlider == (CSliderCtrl*)&m_SpinTempo)
		{
			int pos32 = m_SpinTempo.GetPos32();
			if(pos32 != 0)
			{
				pos32 *= TEMPO::fractFact;
				if(m_sndFile.GetModSpecifications().hasFractionalTempo)
				{
					if(CInputHandler::CtrlPressed())
						pos32 /= 100;
					else if(CInputHandler::ShiftPressed())
						pos32 /= 10;
				}
				TEMPO newTempo;
				newTempo.SetRaw(pos32);
				newTempo += m_sndFile.Order().GetDefaultTempo();
				Limit(newTempo, m_tempoMin, m_tempoMax);
				m_sndFile.Order().SetDefaultTempo(m_sndFile.m_PlayState.m_nMusicTempo = newTempo);
				m_modDoc.SetModified();
				LockControls();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				UnlockControls();
				m_SliderTempo.SetPos(TempoToSlider(newTempo));
				m_EditTempo.SetTempoValue(newTempo);
			}
			m_SpinTempo.SetPos(0);
		}
	}
}


void CCtrlGeneral::OnTitleChanged()
{
	if (!m_EditTitle.m_hWnd || !m_EditTitle.GetModify()) return;

	CString title;
	m_EditTitle.GetWindowText(title);
	if(m_sndFile.SetTitle(mpt::ToCharset(m_sndFile.GetCharsetInternal(), title)))
	{
		m_EditTitle.SetModify(FALSE);
		m_modDoc.SetModified();
		m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
	}
}


void CCtrlGeneral::OnArtistChanged()
{
	if (!m_EditArtist.m_hWnd || !m_EditArtist.GetModify()) return;

	mpt::ustring artist = mpt::ToUnicode(GetWindowTextString(m_EditArtist));
	if(artist != m_sndFile.m_songArtist)
	{
		m_EditArtist.SetModify(FALSE);
		m_sndFile.m_songArtist = artist;
		m_modDoc.SetModified();
		m_modDoc.UpdateAllViews(NULL, GeneralHint().General(), this);
	}
}


void CCtrlGeneral::OnTempoChanged()
{
	if (m_initialized && m_EditTempo.GetWindowTextLength() > 0 && !IsLocked())
	{
		TEMPO tempo = m_EditTempo.GetTempoValue();
		Limit(tempo, m_tempoMin, m_tempoMax);
		if(!m_sndFile.GetModSpecifications().hasFractionalTempo) tempo.Set(tempo.GetInt());
		if (tempo != m_sndFile.Order().GetDefaultTempo())
		{
			m_editsLocked = true;
			m_EditTempo.SetModify(FALSE);
			m_sndFile.Order().SetDefaultTempo(tempo);
			m_sndFile.m_PlayState.m_nMusicTempo = tempo;
			m_modDoc.SetModified();
			m_modDoc.UpdateAllViews(nullptr, GeneralHint().General());
			m_editsLocked = false;
		}
	}
}


void CCtrlGeneral::OnSpeedChanged()
{
	TCHAR s[16];
	if(m_initialized)
	{
		m_EditSpeed.GetWindowText(s, mpt::saturate_cast<int>(std::size(s)));
		if (s[0])
		{
			UINT n = mpt::parse<UINT>(s);
			n = Clamp(n, m_sndFile.GetModSpecifications().speedMin, m_sndFile.GetModSpecifications().speedMax);
			if (n != m_sndFile.Order().GetDefaultSpeed())
			{
				m_editsLocked = true;
				m_EditSpeed.SetModify(FALSE);
				m_sndFile.Order().SetDefaultSpeed(n);
				m_sndFile.m_PlayState.m_nMusicSpeed = n;
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				// Update envelope grid view
				m_modDoc.UpdateAllViews(nullptr, InstrumentHint().Envelope(), this);
				m_editsLocked = false;
			}
		}
	}
}


void CCtrlGeneral::OnVSTiVolChanged()
{
	TCHAR s[16];
	if (m_initialized)
	{
		m_EditVSTiVol.GetWindowText(s, mpt::saturate_cast<int>(std::size(s)));
		if (s[0])
		{
			uint32 n = mpt::parse<uint32>(s);
			Limit(n, uint32(0), MAX_PREAMP);
			if (n != m_sndFile.m_nVSTiVolume)
			{
				m_editsLocked = true;
				m_sndFile.m_nVSTiVolume = n;
				m_sndFile.RecalculateGainForAllPlugs();
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				UpdateView(GeneralHint().General());
				m_editsLocked = false;
			}
		}
	}
}

void CCtrlGeneral::OnSamplePAChanged()
{
	TCHAR s[16];
	if(m_initialized)
	{
		m_EditSamplePA.GetWindowText(s, mpt::saturate_cast<int>(std::size(s)));
		if (s[0])
		{
			uint32 n = mpt::parse<uint32>(s);
			Limit(n, uint32(0), MAX_PREAMP);
			if (n != m_sndFile.m_nSamplePreAmp)
			{
				m_editsLocked = true;
				m_sndFile.m_nSamplePreAmp = n;
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				UpdateView(GeneralHint().General());
				m_editsLocked = false;
			}
		}
	}
}

void CCtrlGeneral::OnGlobalVolChanged()
{
	TCHAR s[16];
	if(m_initialized)
	{
		m_EditGlobalVol.GetWindowText(s, mpt::saturate_cast<int>(std::size(s)));
		if (s[0])
		{
			UINT n = mpt::parse<ORDERINDEX>(s) * GetGlobalVolumeFactor();
			Limit(n, 0u, 256u);
			if (n != m_sndFile.m_nDefaultGlobalVolume)
			{ 
				m_editsLocked = true;
				m_EditGlobalVol.SetModify(FALSE);
				m_sndFile.m_nDefaultGlobalVolume = n;
				m_sndFile.m_PlayState.m_nGlobalVolume = n;
				m_modDoc.SetModified();
				m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
				UpdateView(GeneralHint().General());
				m_editsLocked = false;
			}
		}
	}
}


void CCtrlGeneral::OnRestartPosChanged()
{
	if(!m_initialized)
		return;
	TCHAR s[32];
	m_EditRestartPos.GetWindowText(s, mpt::saturate_cast<int>(std::size(s)));
	if(!s[0])
		return;

	ORDERINDEX n = mpt::parse<ORDERINDEX>(s);
	LimitMax(n, m_sndFile.Order().GetLastIndex());
	while(n > 0 && n < m_sndFile.Order().GetLastIndex() && !m_sndFile.Order().IsValidPat(n))
		n++;

	if(n == m_sndFile.Order().GetRestartPos())
		return;
	
	m_EditRestartPos.SetModify(FALSE);
	m_sndFile.Order().SetRestartPos(n);
	m_modDoc.SetModified();
	m_modDoc.UpdateAllViews(nullptr, SequenceHint(m_sndFile.Order.GetCurrentSequenceIndex()).RestartPos(), this);
}


void CCtrlGeneral::OnRestartPosDone()
{
	if(m_initialized)
		SetDlgItemInt(IDC_EDIT_RESTARTPOS, m_sndFile.Order().GetRestartPos());
}


void CCtrlGeneral::OnSongProperties()
{
	m_modDoc.OnSongProperties();
}


void CCtrlGeneral::OnLoopSongChanged()
{
	m_modDoc.SetLoopSong(IsDlgButtonChecked(IDC_CHECK_LOOPSONG) != BST_UNCHECKED);
}


LRESULT CCtrlGeneral::OnUpdatePosition(WPARAM wParam, LPARAM lParam)
{
	Notification *pnotify = (Notification *)lParam;
	if(pnotify && !wParam && m_hWndView)
		::SendMessage(m_hWndView, WM_MOD_UPDATEPOSITION, 1, lParam);  // уровни полосок внизу
	if (pnotify)
	{
		m_VuMeterLeft.SetVuMeter(pnotify->masterVUout[0] & (~Notification::ClipVU), pnotify->type[Notification::Stop]);
		m_VuMeterRight.SetVuMeter(pnotify->masterVUout[1] & (~Notification::ClipVU), pnotify->type[Notification::Stop]);
	}
	return 0;
}


CString CCtrlGeneral::GetToolTipText(UINT uId, HWND) const
{
	CString s;
	if(uId)
	{
		const TCHAR moreRecentMixModeNote[] = _T("Use a more recent mixmode to see dB offsets.");
		const bool displayDBValues = m_sndFile.GetPlayConfig().getDisplayDBValues();
		const CWnd *wnd = GetDlgItem(uId);
		const bool isEnabled = wnd ? (wnd->IsWindowEnabled() != FALSE) : true;  // nullptr check is for a Wine bug workaround (https://bugs.openmpt.org/view.php?id=1553)
		CString notAvailable;
		if(!isEnabled)
			notAvailable = MPT_CFORMAT("Feature is not available in the {} format.")(mpt::ToWin(m_sndFile.GetModSpecifications().GetFileExtensionUpper()));

		if(uId >= ChipSliderID && uId < ChipSliderID + ChipKinds)
			return CModDoc::LinearToDecibelsString(static_cast<double>(m_sndFile.m_chipVolume[uId - ChipSliderID]), static_cast<double>(ChipVolumeUnity));
		if(uId >= ChipEditID && uId < ChipEditID + ChipKinds)
			return CModDoc::LinearToDecibelsString(static_cast<double>(m_sndFile.m_chipVolume[uId - ChipEditID]), static_cast<double>(ChipVolumeUnity));
		switch(uId)
		{
		case IDC_BUTTON_MODTYPE:
			s = _T("Song Properties");
			{
				const auto keyText = CMainFrame::GetInputHandler()->m_activeCommandSet->GetKeyTextFromCommand(kcViewSongProperties, 0);
				if (!keyText.IsEmpty())
					s +=  MPT_CFORMAT(" ({})")(keyText);
			}
			break;
		case IDC_BUTTON1:
			if(isEnabled)
				s = _T("Click button multiple times to tap in the desired tempo.");
			else
				s = notAvailable;
			break;
		case IDC_SLIDER_SAMPLEPREAMP:
			s = displayDBValues ? CModDoc::LinearToDecibelsString(static_cast<float>(m_sndFile.m_nSamplePreAmp), m_sndFile.GetPlayConfig().getNormalSamplePreAmp()).GetString() : moreRecentMixModeNote;
			break;
		case IDC_SLIDER_VSTIVOL:
			if(isEnabled)
				s = displayDBValues ? CModDoc::LinearToDecibelsString(static_cast<float>(m_sndFile.m_nVSTiVolume), m_sndFile.GetPlayConfig().getNormalVSTiVol()).GetString() : moreRecentMixModeNote;
			else
				s = notAvailable;
			break;
		case IDC_SLIDER_GLOBALVOL:
			if(isEnabled)
				s = displayDBValues ? CModDoc::LinearToDecibelsString(static_cast<float>(m_sndFile.m_PlayState.m_nGlobalVolume), m_sndFile.GetPlayConfig().getNormalGlobalVol()).GetString() : moreRecentMixModeNote;
			else
				s = notAvailable;
			break;
		case IDC_SLIDER_SONGTEMPO:
		case IDC_EDIT_ARTIST:
		case IDC_EDIT_TEMPO:
		case IDC_EDIT_SPEED:
		case IDC_EDIT_RESTARTPOS:
		case IDC_EDIT_GLOBALVOL:
		case IDC_EDIT_VSTIVOL:
			if(isEnabled)
				break;
			s = notAvailable;
			break;
		}
	}
	return s;
	
}


void CCtrlGeneral::OnEnSetfocusEditSongtitle()
{
	m_EditTitle.SetLimitText(m_sndFile.GetModSpecifications().modNameLengthMax);
}


void CCtrlGeneral::FillSendBusList()
{
	const int previous = m_sendBus.GetCurSel();
	m_sendBus.ResetContent();
	const bool extended = m_sndFile.GetType() == MOD_TYPE_MPT;
	const auto count = extended ? m_sndFile.GetNumSendBuses() : size_t{1};
	for(size_t bus = 0; bus < count; bus++)
		m_sendBus.AddString(MPT_CFORMAT("Send bus {}")(bus + 1));
	m_sendBus.SetCurSel(std::clamp(previous, 0, static_cast<int>(count) - 1));
	m_sendBus.EnableWindow(extended);
	m_addSendBus.EnableWindow(extended && count < MaxSendBuses);
}


void CCtrlGeneral::OnAddSendBus()
{
	const auto count = m_sndFile.GetNumSendBuses();
	if(m_sndFile.GetType() != MOD_TYPE_MPT || count >= MaxSendBuses)
		return;
	{
		CriticalSection lock;
		++m_sndFile.m_sendBusCount;
	}
	m_modDoc.SetModified();
	FillSendBusList();
	m_sendBus.SetCurSel(static_cast<int>(count));
	OnSendBusChanged();
}


void CCtrlGeneral::OnSendBusChanged()
{
	const auto bus = static_cast<uint32>(std::max(0, m_sendBus.GetCurSel()));
	m_sendChain.SetTarget(m_sndFile.GetModSpecifications().supportsPlugins ? &m_modDoc : nullptr, ChainTarget::ForSend(bus));
	PostViewMessage(VIEWMSG_SETSENDBUS, bus);
}


void CCtrlGeneral::OnResamplingChanged()
{
	int sel = m_CbnResampling.GetCurSel();
	if(sel >= 0)
	{
		m_sndFile.m_nResampling = static_cast<ResamplingMode>(m_CbnResampling.GetItemData(sel));
		if(m_sndFile.GetModSpecifications().hasDefaultResampling)
		{
			m_modDoc.SetModified();
			m_modDoc.UpdateAllViews(nullptr, GeneralHint().General(), this);
		}
	}
}


////////////////////////////////////////////////////////////////////////////////
//
// CVuMeter
//

BEGIN_MESSAGE_MAP(CVuMeter, CWnd)
	ON_WM_PAINT()
END_MESSAGE_MAP()


void CVuMeter::OnPaint()
{
	CRect rect;
	CPaintDC dc(this);
	GetClientRect(&rect);
	dc.FillSolidRect(rect.left, rect.top, rect.Width(), rect.Height(), RGB(0,0,0));
	m_lastDisplayedLevel = -1;
	DrawVuMeter(dc, true);
}


void CVuMeter::SetVuMeter(int level, bool force)
{
	level >>= 8;
	if (level != m_lastLevel)
	{
		DWORD curTime = timeGetTime();
		if(curTime - m_lastVuUpdateTime >= TrackerSettings::Instance().VuMeterUpdateInterval || force)
		{
			m_lastLevel = level;
			CClientDC dc(this);
			DrawVuMeter(dc);
			m_lastVuUpdateTime = curTime;
		}
	}
}


void CVuMeter::DrawVuMeter(CDC &dc, bool redraw)
{
	CRect rect;
	GetClientRect(&rect);
	int vu = (m_lastLevel * (rect.bottom-rect.top)) >> 8;
	const int shown = (m_lastDisplayedLevel * (rect.bottom - rect.top)) >> 8;
	int cy = rect.bottom - rect.top;
	if (cy < 1) cy = 1;
	for (int ry=rect.bottom-1; ry>=rect.top; ry--)
	{
		int y0 = rect.bottom - ry;
		// Полоска уже такая, какая нужна
		if(!redraw && m_lastDisplayedLevel >= 0 && (vu < y0) == (shown < y0))
			continue;
		int n = Clamp((y0 * NUM_VUMETER_PENS) / cy, 0, NUM_VUMETER_PENS - 1);
		if (vu < y0)
			n += NUM_VUMETER_PENS;
		dc.FillSolidRect(rect.left, ry, rect.Width(), 1, CMainFrame::gcolrefVuMeter[n]);
	}
	m_lastDisplayedLevel = m_lastLevel;
}


OPENMPT_NAMESPACE_END
