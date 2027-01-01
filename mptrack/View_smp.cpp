/*
 * View_smp.cpp
 * ------------
 * Purpose: Sample tab, lower panel.
 * Notes  : (currently none)
 * Authors: Olivier Lapicque
 *          OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "DarkUI.h"
#include "TempoDetect.h"
#include "TimelineDraw.h"
#include "View_smp.h"
#include "Childfrm.h"
#include "Clipboard.h"
#include "Ctrl_smp.h"
#include "dlg_misc.h"  // CInputDlg
#include "Dlsbank.h"
#include "Globals.h"
#include "HighDPISupport.h"
#include "ImageLists.h"
#include "InputHandler.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "MouseConfigDlg.h"
#include "Moddoc.h"
#include "Mptrack.h"
#include "MPTrackUtil.h"
#include "OPLInstrDlg.h"
#include "PSGInstrDlg.h"
#include "OFM8InstrDlg.h"
#include "FTInstrDlg.h"
#include "Reporting.h"
#include "../soundlib/FMVoice.h"
#include "../soundlib/FMToOPL.h"
#include "../soundlib/FMToOFM8.h"
#include "../soundlib/OPL4ToFM.h"
#include "resource.h"
#include "SampleEditorDialogs.h"
#include "WindowMessages.h"
#include "../common/FileReader.h"
#include "../soundlib/MIDIEvents.h"
#include "../soundlib/mod_specifications.h"
#include "../soundlib/S3MTools.h"
#include "../soundlib/SampleCopy.h"
#include "../soundlib/WAVTools.h"
#include "../tracklib/SampleEdit.h"
#include "mpt/io/base.hpp"
#include "mpt/io/io.hpp"
#include "mpt/io/io_span.hpp"
#include "mpt/io/io_stdstream.hpp"
#include "mpt/io/io_virtual_wrapper.hpp"

OPENMPT_NAMESPACE_BEGIN


// Non-client toolbar
#define SMP_LEFTBAR_CY    HighDPISupport::ScalePixels(29, m_hWnd)
#define SMP_LEFTBAR_CXSEP HighDPISupport::ScalePixels(14, m_hWnd)
#define SMP_LEFTBAR_CXSPC HighDPISupport::ScalePixels(3, m_hWnd)
#define SMP_LEFTBAR_CXBTN HighDPISupport::ScalePixels(24, m_hWnd)
#define SMP_LEFTBAR_CYBTN HighDPISupport::ScalePixels(22, m_hWnd)
static constexpr int TIMELINE_HEIGHT = 26;

static int TimelineHeight(HWND hwnd)
{
	auto height = HighDPISupport::ScalePixels(TIMELINE_HEIGHT, hwnd);
	if(height % 2)
		height++;  // Avoid weird-looking triangles if timeline is scaled to odd height
	return height;
}


static constexpr int MIN_ZOOM = -6;
static constexpr int MAX_ZOOM = 10;

// Defines the minimum length for selection for which
// trimming will be done. This is the minimum value for
// selection difference, so the minimum length of result
// of trimming is nTrimLengthMin + 1.
static constexpr SmpLength MIN_TRIM_LENGTH = 4;

static constexpr UINT cLeftBarButtons[SMP_LEFTBAR_BUTTONS] =
{
	ID_SAMPLE_ZOOMUP,
	ID_SAMPLE_ZOOMDOWN,
		ID_SEPARATOR,
	ID_SAMPLE_DRAW,
	ID_SAMPLE_ADDSILENCE,
		ID_SEPARATOR,
	ID_SAMPLE_GRID,
		ID_SEPARATOR,
};


IMPLEMENT_SERIAL(CViewSample, CModScrollView, 0)

BEGIN_MESSAGE_MAP(CViewSample, CModScrollView)
	//{{AFX_MSG_MAP(CViewSample)
	ON_WM_ERASEBKGND()
	ON_WM_SETFOCUS()
	ON_WM_SIZE()
	ON_WM_TIMER()
	ON_WM_NCCALCSIZE()
	ON_WM_NCHITTEST()
	ON_WM_NCPAINT()
	ON_WM_MOUSEMOVE()
	ON_WM_NCMOUSEMOVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_NCLBUTTONDOWN()
	ON_WM_NCLBUTTONUP()
	ON_WM_NCLBUTTONDBLCLK()
	ON_WM_RBUTTONUP()
	ON_WM_CHAR()
	ON_WM_DROPFILES()
	ON_WM_MOUSEWHEEL()
	ON_WM_XBUTTONUP()
	ON_WM_SETCURSOR()

	ON_COMMAND(ID_EDIT_UNDO,				&CViewSample::OnEditUndo)
	ON_COMMAND(ID_EDIT_REDO,				&CViewSample::OnEditRedo)
	ON_COMMAND(ID_EDIT_SELECT_ALL,			&CViewSample::OnEditSelectAll)
	ON_COMMAND(ID_EDIT_CUT,					&CViewSample::OnEditCut)
	ON_COMMAND(ID_EDIT_COPY,				&CViewSample::OnEditCopy)
	ON_COMMAND(ID_EDIT_PASTE,				&CViewSample::OnEditPaste)
	ON_COMMAND(ID_EDIT_MIXPASTE,			&CViewSample::OnEditMixPaste)
	ON_COMMAND(ID_EDIT_PUSHFORWARDPASTE,	&CViewSample::OnEditInsertPaste)
	ON_COMMAND(ID_SAMPLE_SETLOOP,			&CViewSample::OnSetLoop)
	ON_COMMAND(ID_SAMPLE_SETSUSTAINLOOP,	&CViewSample::OnSetSustainLoop)
	ON_COMMAND(ID_SAMPLE_8BITCONVERT,		&CViewSample::On8BitConvert)
	ON_COMMAND(ID_SAMPLE_16BITCONVERT,		&CViewSample::On16BitConvert)
	ON_COMMAND(ID_SAMPLE_MONOCONVERT,		&CViewSample::OnMonoConvertMix)
	ON_COMMAND(ID_SAMPLE_MONOCONVERT_LEFT,	&CViewSample::OnMonoConvertLeft)
	ON_COMMAND(ID_SAMPLE_MONOCONVERT_RIGHT,	&CViewSample::OnMonoConvertRight)
	ON_COMMAND(ID_SAMPLE_MONOCONVERT_SPLIT,	&CViewSample::OnMonoConvertSplit)
	ON_COMMAND(ID_SAMPLE_STEREOCONVERT,		&CViewSample::OnStereoConvert)
	ON_COMMAND(ID_SAMPLE_TRIM,				&CViewSample::OnSampleTrim)
	ON_COMMAND(ID_PREVINSTRUMENT,			&CViewSample::OnPrevInstrument)
	ON_COMMAND(ID_NEXTINSTRUMENT,			&CViewSample::OnNextInstrument)
	ON_COMMAND(ID_SAMPLE_ZOOMONSEL,			&CViewSample::OnZoomOnSel)
	ON_COMMAND(ID_SAMPLE_SETLOOPSTART,		&CViewSample::OnSetLoopStart)
	ON_COMMAND(ID_SAMPLE_SETLOOPEND,		&CViewSample::OnSetLoopEnd)
	ON_COMMAND(ID_CONVERT_PINGPONG_LOOP,	&CViewSample::OnConvertPingPongLoop)
	ON_COMMAND(ID_CONVERT_NORMAL_TO_SUSTAIN, &CViewSample::OnConvertNormalLoopToSustain)
	ON_COMMAND(ID_SAMPLE_SETSUSTAINSTART,	&CViewSample::OnSetSustainStart)
	ON_COMMAND(ID_SAMPLE_SETSUSTAINEND,		&CViewSample::OnSetSustainEnd)
	ON_COMMAND(ID_CONVERT_PINGPONG_SUSTAIN,	&CViewSample::OnConvertPingPongSustain)
	ON_COMMAND(ID_CONVERT_SUSTAIN_TO_NORMAL, &CViewSample::OnConvertSustainLoopToNormal)
	ON_COMMAND(ID_SAMPLE_ZOOMUP,			&CViewSample::OnZoomUp)
	ON_COMMAND(ID_SAMPLE_ZOOMDOWN,			&CViewSample::OnZoomDown)
	ON_COMMAND(ID_SAMPLE_DRAW,				&CViewSample::OnDrawingToggle)
	ON_COMMAND(ID_SAMPLE_ADDSILENCE,		&CViewSample::OnAddSilence)
	ON_COMMAND(ID_SAMPLE_GRID,				&CViewSample::OnChangeGridSize)
	ON_COMMAND(ID_SAMPLE_QUICKFADE,			&CViewSample::OnQuickFade)
	ON_COMMAND(ID_SAMPLE_SLICE,				&CViewSample::OnSampleSliceCuePoints)
	ON_COMMAND(ID_SAMPLE_SLICE_GRID,		&CViewSample::OnSampleSliceGrid)
	ON_COMMAND_RANGE(ID_SAMPLE_KIT_LOUD, ID_SAMPLE_KIT_QUIET, &CViewSample::OnSampleToKit)
	ON_COMMAND(ID_SAMPLE_INSERT_CUEPOINT,	&CViewSample::OnSampleInsertCuePoint)
	ON_COMMAND(ID_SAMPLE_DELETE_CUEPOINT,	&CViewSample::OnSampleDeleteCuePoint)
	ON_COMMAND(ID_SAMPLE_SEND_TO_NEW_SLOT,	&CViewSample::OnSendSelectionToNewSlot)
	ON_COMMAND(ID_SAMPLE_TIMELINE_SECONDS,	&CViewSample::OnTimelineFormatSeconds)
	ON_COMMAND(ID_SAMPLE_TIMELINE_SAMPLES,	&CViewSample::OnTimelineFormatSamples)
	ON_COMMAND(ID_SAMPLE_TIMELINE_SAMPLES_POW2, &CViewSample::OnTimelineFormatSamplesPow2)
	ON_COMMAND_RANGE(ID_SAMPLE_CUE_1, ID_SAMPLE_CUE_9, &CViewSample::OnSetCuePoint)
	ON_UPDATE_COMMAND_UI(ID_EDIT_UNDO,		&CViewSample::OnUpdateUndo)
	ON_UPDATE_COMMAND_UI(ID_EDIT_REDO,		&CViewSample::OnUpdateRedo)
	ON_MESSAGE(WM_MOD_MIDIMSG,				&CViewSample::OnMidiMsg)
	ON_MESSAGE(WM_MOD_KEYCOMMAND,			&CViewSample::OnCustomKeyMsg) //rewbs.customKeys
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()


///////////////////////////////////////////////////////////////
// CViewSample operations

CViewSample::CViewSample()
	: m_timelineHeight{TIMELINE_HEIGHT}
{
	MemsetZero(m_NcButtonState);
	m_dwNotifyPos.fill(Notification::PosInvalid);
}


void CViewSample::OnInitialUpdate()
{
	CModScrollView::OnInitialUpdate();
	m_dwBeginSel = m_dwEndSel = 0;
	m_dwStatus.reset(SMPSTATUS_DRAWING);
	ModifyStyleEx(0, WS_EX_ACCEPTFILES);
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	// Вид, созданный заранее скрытым, не трогает строку состояния текущей вкладки.
	if (pMainFrm && IsWindowVisible())
	{
		pMainFrm->SetInfoText(_T(""));
		pMainFrm->SetXInfoText(_T(""));
	}
	UpdateOPLEditor();
	UpdateScrollSize();
	UpdateNcButtonState();
	EnableToolTips();
	SchedulePrepareChipEditors();
}


// updateAll: Update all views including this one. Otherwise, only update update other views.
void CViewSample::SetModified(SAMPLEINDEX smp, SampleHint hint, bool updateAll, bool waveformModified)
{
	CModDoc *pModDoc = GetDocument();
	pModDoc->SetModified();

	if(waveformModified)
	{
		// Update on-disk sample status in tree
		ModSample &sample = pModDoc->GetSoundFile().GetSample(smp);
		if(sample.uFlags[SMP_KEEPONDISK] && !sample.uFlags[SMP_MODIFIED])
			hint.Names();
		sample.uFlags.set(SMP_MODIFIED);
	}
	pModDoc->UpdateAllViews(nullptr, hint.SetData(smp), updateAll ? nullptr : this);
}


void CViewSample::UpdateScrollSize(int newZoom, bool forceRefresh, SmpLength centeredSample)
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc == nullptr || (newZoom == m_nZoom && !forceRefresh))
	{
		return;
	}

	const int oldZoom = m_nZoom;
	m_nZoom = newZoom;

	GetClientRect(&m_rcClient);

	if(IsFTEditorShown())
	{
		m_ftEditor->SetWindowPos(nullptr, 0, 0, m_rcClient.Width(), m_rcClient.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		SetScrollSizes(MM_TEXT, CSize(1, 1));
		return;
	}
	if(m_psgEditor && m_psgEditor->IsWindowVisible())
	{
		LayoutChipEditor();
		SetScrollSizes(MM_TEXT, m_psgEditor->GetMinimumSize());
		return;
	}
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible())
	{
		LayoutChipEditor();
		SetScrollSizes(MM_TEXT, m_ofm8Editor->GetMinimumSize());
		return;
	}
	if(m_oplEditor && IsOPLInstrument())
	{
		LayoutChipEditor();
		SetScrollSizes(MM_TEXT, m_oplEditor->GetMinimumSize());
		return;
	}

	const CSoundFile &sndFile = pModDoc->GetSoundFile();
	SIZE sizePage, sizeLine;
	SmpLength dwLen = 0;
	uint32 sampleRate = 8363;

	if((m_nSample > 0) && (m_nSample <= sndFile.GetNumSamples()))
	{
		const ModSample &sample = sndFile.GetSample(m_nSample);
		if(sample.HasSampleData())
			dwLen = sample.nLength;
		sampleRate = sample.GetSampleRate(sndFile.GetType());
	}
	// Compute scroll size in pixels
	if (newZoom == 0)		// Fit to display
		m_sizeTotal.cx = m_rcClient.Width();
	else if(newZoom == 1)	// 1:1
		m_sizeTotal.cx = dwLen;
	else if(newZoom > 1)	// Zoom out
		m_sizeTotal.cx = (dwLen + (1 << (newZoom - 1)) - 1) >> (newZoom - 1);
	else					// Zoom in - here, we don't compute the real number of visible pixels so that the scroll bar doesn't grow unnecessarily long. The scrolling code in OnScrollBy() compensates for this.
		m_sizeTotal.cx = dwLen + m_rcClient.Width() - (m_rcClient.Width() >> (-newZoom - 1));

	m_sizeTotal.cy = 1;
	sizeLine.cx = (m_rcClient.right / 16) + 1;
	if(newZoom < 0)
		sizeLine.cx >>= (-newZoom - 1);
	sizeLine.cy = 1;
	sizePage.cx = sizeLine.cx * 4;
	sizePage.cy = 1;

	SetScrollSizes(MM_TEXT, m_sizeTotal, sizePage, sizeLine);

	if(oldZoom != newZoom) // After zoom change, keep the view position.
	{
		if(centeredSample != SmpLength(-1))
		{
			ScrollToSample(centeredSample, false);
		} else
		{
			const SmpLength nOldPos = ScrollPosToSamplePos(oldZoom);
			const float fPosFraction = (dwLen > 0) ? static_cast<float>(nOldPos) / dwLen : 0;
			SetScrollPos(SB_HORZ, static_cast<int>(fPosFraction * GetScrollLimit(SB_HORZ)));
		}
	}

	// Choose optimal timeline interval for this zoom level
	if(m_sizeTotal.cx == 0 || dwLen == 0)
		return;

	const TimelineFormat format = TrackerSettings::Instance().sampleEditorTimelineFormat;
	double timelineInterval = MulDiv(150, m_dpi, 96);  // Timeline interval should be around 150 pixels
	if(m_nZoom > 0)
		timelineInterval *= 1 << (m_nZoom - 1);
	else if(m_nZoom < 0)
		timelineInterval /= 1 << (-m_nZoom - 1);
	else if(m_sizeTotal.cx != 0)
		timelineInterval = timelineInterval * dwLen / m_sizeTotal.cx;
	if(format == TimelineFormat::Seconds)
		timelineInterval *= 1000.0 / sampleRate;
	if(timelineInterval < 1)
		timelineInterval = 1;

	const double power = (format == TimelineFormat::SamplesPow2) ? 2.0 : 10.0;
	m_timelineUnit = mpt::saturate_round<int>(std::log(static_cast<double>(timelineInterval)) / std::log(power));
	if(m_timelineUnit < 1)
		m_timelineUnit = 0;
	m_timelineUnit = mpt::saturate_trunc<int>(std::pow(power, m_timelineUnit));
	timelineInterval = std::max(1.0, std::round(timelineInterval / m_timelineUnit)) * m_timelineUnit;
	if(format == TimelineFormat::Seconds)
		timelineInterval *= sampleRate / 1000.0;

	if(m_nZoom > 0)
		timelineInterval /= 1 << (m_nZoom - 1);
	else if(m_nZoom < 0)
		timelineInterval *= 1 << (-m_nZoom - 1);
	else
		timelineInterval = timelineInterval * m_sizeTotal.cx / dwLen;
	m_timelineInterval = mpt::saturate_round<int>(timelineInterval);

	m_cachedSampleRate = sampleRate;
}


void CViewSample::ScrollToSample(SmpLength sample, bool refresh, ScrollTarget target)
{
	int scrollToSample = sample >> (std::max(1, m_nZoom) - 1);
	if(target != ScrollTarget::Left)
		scrollToSample -= (m_rcClient.Width() / ((target == ScrollTarget::Right) ? 1 : 2)) >> (-std::min(-1, m_nZoom) - 1);

	Limit(scrollToSample, 0, GetScrollLimit(SB_HORZ));
	if(GetScrollPos(SB_HORZ) != scrollToSample)
	{
		SetScrollPos(SB_HORZ, scrollToSample);
		if(refresh)
			InvalidateSample();
	}
}


int CViewSample::CalcScroll(int &currentPos, int amount, int style, int bar)
{
	// Don't scroll if there is no valid scroll range (ie. no scroll bar)
	const CScrollBar *pBar = GetScrollBarCtrl(bar);
	DWORD dwStyle = GetStyle();
	if((pBar != nullptr && !pBar->IsWindowEnabled())
		|| (pBar == nullptr && !(dwStyle & style)))
	{
		// Scroll bar not enabled
		amount = 0;
	}

	// Adjust current position
	int orig = GetScrollPos(bar);
	currentPos = Clamp(orig + amount, 0, GetScrollLimit(bar));

	return -(currentPos - orig);
}


BOOL CViewSample::OnScrollBy(CSize sizeScroll, BOOL bDoScroll)
{
	int x = 0, y = 0;
	int scrollByX = CalcScroll(x, sizeScroll.cx, WS_HSCROLL, SB_HORZ);
	int scrollByY = CalcScroll(y, sizeScroll.cy, WS_VSCROLL, SB_VERT);

	if(!scrollByX && !scrollByY)
	{
		// Nothing changed!
		return FALSE;
	}

	if (bDoScroll)
	{
		// Don't allow to scroll into the middle of a sampling point
		if(m_nZoom < 0 && !IsOPLInstrument())
		{
			scrollByX *= (1 << (-m_nZoom - 1));
		}

		ScrollWindow(scrollByX, scrollByY);
		if(scrollByX) SetScrollPos(SB_HORZ, x);
		if(scrollByY) SetScrollPos(SB_VERT, y);
		m_forceRedrawWaveform  = true;
		m_scrolledSinceLastMouseMove = true;
	}
	return TRUE;
}


void CViewSample::SetCurrentSample(SAMPLEINDEX nSmp)
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;
	if(nSmp < 1 || nSmp > pModDoc->GetNumSamples())
		return;
	pModDoc->SetNotifications(Notification::Sample, nSmp);
	pModDoc->SetFollowWnd(m_hWnd);
	if(nSmp == m_nSample)
		return;
	m_dwBeginSel = m_dwEndSel = 0;
	m_dwStatus.reset(SMPSTATUS_DRAWING);
	if(CMainFrame *pMainFrm = CMainFrame::GetMainFrame(); pMainFrm)
		pMainFrm->SetInfoText(_T(""));
	const bool wasOPL = IsOPLInstrument();
	// Редактор чипа при смене сэмпла может создаваться или меняться на другой.
	if(CFrameWnd *frame = GetParentFrame())
		theApp.LockUpdateUntilIdle(frame->m_hWnd);
	m_nSample = nSmp;
	m_dwNotifyPos.fill(Notification::PosInvalid);
	if(!wasOPL && IsOPLInstrument())
		SetScrollPos(SB_HORZ, 0);
	UpdateOPLEditor();
	UpdateScrollSize();
	UpdateNcButtonState();
	InvalidateSample();
}


void CViewSample::ConvertFMInstrument(int target)
{
	CModDoc *modDoc = GetDocument();
	CSoundFile &sndFile = modDoc->GetSoundFile();
	if(m_nSample < 1 || m_nSample > sndFile.GetNumSamples())
		return;
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(target == 5)
	{
		if(sndFile.GetType() != MOD_TYPE_MPT)
			return;
		if(!FMToOFM8::CanConvert(sample))
		{
			Reporting::Information(_T("This instrument plays a single operator of YM2612 channel 3 and cannot be moved on its own."), _T("Convert to OFM8"));
			return;
		}
		modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Convert to OFM8");
		{
			CriticalSection cs;
			FMToOFM8::Convert(sample, sndFile.m_chipVolume);
		}
		modDoc->UpdateOPLInstrument(m_nSample);
		SetModified(SampleHint().Info().Data(), true, false);
		UpdateOPLEditor();
		UpdateScrollSize();
		return;
	}
	if(target == 4)
	{
		if(sndFile.GetType() != MOD_TYPE_MPT)
			return;
		if(!FMToOPL::CanConvert(sample))
		{
			Reporting::Information(_T("This instrument plays a single operator of YM2612 channel 3 and cannot be moved on its own."), _T("Convert to OPL3"));
			return;
		}
		CWaitCursor wait;
		const auto result = FMToOPL::Convert(sample, FMToOPL::LouderDb(sample, sndFile.m_chipVolume, sndFile.m_chipVolume[ChipOPL]));
		modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Convert to OPL3");
		{
			CriticalSection cs;
			FMToOPL::Apply(sample, result);
		}
		modDoc->UpdateOPLInstrument(m_nSample);
		SetModified(SampleHint().Info().Data(), true, false);
		UpdateOPLEditor();
		UpdateScrollSize();
		CString message;
		if(result.lost & FMToOPL::LostAlgorithm)
			message += _T("The OPL3 does not have this operator layout: the closest sound was fitted.\n");
		if(result.lost & FMToOPL::LostRatios)
			message += _T("Frequency ratios the OPL3 does not have were approximated.\n");
		if(result.lost & FMToOPL::LostDetune)
			message += _T("Operator detune was dropped: the OPL3 does not have it.\n");
		if(!message.IsEmpty())
			Reporting::Information(message, _T("Convert to OPL3"));
		return;
	}
	if(target != 0)
	{
		if(!sample.uFlags[CHN_ADLIB] || sample.isOPN2 || sample.psg || sample.ofm8 || sndFile.GetType() != MOD_TYPE_MPT)
			return;
		const bool opz = target == 3, opm = target >= 2;
		modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, opz ? "Convert OPL to YM2414" : opm ? "Convert OPL to YM2151" : "Convert OPL to YM2612");
		// Подбор голоса небыстрый: считаем на копии, звук не блокируем.
		ModSample converted = sample;
		const uint8 lost = OPL4ToFM::ConvertOPLSample(converted, opm, opz);
		{
			CriticalSection cs;
			sample = converted;
		}
		modDoc->UpdateOPLInstrument(m_nSample);
		SetModified(SampleHint().Info().Data(), true, false);
		UpdateOPLEditor();
		UpdateScrollSize();
		CString message;
		if(lost & FMVoice::LostAlgorithm)
			message += _T("The YM has no such operator layout: the closest sounding one was chosen.\n");
		if(lost & FMVoice::LostWaveform)
			message += opz ? _T("The YM2414 has the OPL half sine and both double-speed waveforms; the other OPL waveforms were approximated.\n")
				: _T("The YM2612 and YM2151 only have sine waves: other OPL waveforms were approximated.\n");
		if(lost & FMVoice::LostRatio)
			message += _T("Some harmonics require frequency ratios that the YM cannot represent and were approximated with the nearest available ratio.\n");
		if(lost & FMVoice::LostKSL)
			message += _T("Key scale level (quieter towards the top) has no counterpart: its level in the middle of the keyboard was added to the operator.\n");
		if(!message.IsEmpty())
			Reporting::Information(message, opz ? _T("Convert to YM2414") : opm ? _T("Convert to YM2151") : _T("Convert to YM2612"));
		return;
	}
	if(!sample.isOPN2)
		return;
	const bool toOPM = !sample.isOPM;
	modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, toOPM ? "Convert to YM2151" : "Convert to YM2612");
	uint8 lost;
	{
		CriticalSection cs;
		lost = FMConvert::ConvertSample(sample, toOPM);
	}
	modDoc->UpdateOPLInstrument(m_nSample);
	SetModified(SampleHint().Info().Data(), true, false);
	UpdateOPLEditor();
	UpdateScrollSize();
	if(lost & FMConvert::LostDetune2)
		Reporting::Information(_T("The YM2612 only has whole frequency multipliers: the others were approximated, and the sample tuning may have changed to match."), _T("Convert to YM2612"));
	if(lost & FMConvert::LostSSGEG)
		Reporting::Information(_T("The YM2151 has no SSG-EG: the operators that used it got the closest plain envelope."), _T("Convert to YM2151"));
}


bool CViewSample::IsFTSample() const
{
	const CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr)
		return false;
	const CSoundFile &sndFile = modDoc->GetSoundFile();
	if(!sndFile.m_famiTracker || m_nSample < 1 || m_nSample > FamiTracker::MaxInstruments || m_nSample > sndFile.GetNumSamples())
		return false;
	const ModSample &sample = sndFile.GetSample(m_nSample);
	// Сэмпл со звуком или патчем другого чипа остаётся обычным сэмплом.
	return !sample.HasSampleData() && !sample.uFlags[CHN_ADLIB];
}


bool CViewSample::IsFTEditorShown() const
{
	return m_ftEditor && m_ftEditor->IsWindowVisible();
}


void CViewSample::UpdateFTEditor()
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || !m_hWnd)
		return;
	if(!IsFTSample())
	{
		if(IsFTEditorShown())
		{
			m_ftEditor->ShowWindow(SW_HIDE);
			SetFocus();
		}
		return;
	}
	CSoundFile &sndFile = modDoc->GetSoundFile();
	if(!m_ftEditor)
	{
		try
		{
			FTInstrDlg::Callbacks callbacks;
			callbacks.apply = [this](std::shared_ptr<const FamiTracker::Instrument> inst)
			{
				CModDoc *doc = GetDocument();
				CSoundFile &file = doc->GetSoundFile();
				doc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Edit FamiTracker Instrument");
				const bool created = inst && file.m_famiTracker && !file.m_famiTracker->instruments[m_nSample - 1];
				ReplaceFamiTrackerInstrument(file, m_nSample, std::move(inst));
				// Новый инструмент FT сразу можно ставить в узор: инструмент OpenMPT на него.
				if(created && LinkFamiTrackerSample(file, m_nSample))
					doc->UpdateAllViews(nullptr, InstrumentHint().Info().Names(), this);
				SetModified(SampleHint().Info(), false, false);
			};
			callbacks.setSamples = [this](std::vector<std::shared_ptr<const FamiTracker::DSample>> samples)
			{
				ReplaceFamiTrackerSamples(GetDocument()->GetSoundFile(), std::move(samples));
				SetModified(SampleHint().Info(), false, false);
			};
			callbacks.rename = [this](const std::string &name)
			{
				GetDocument()->GetSoundFile().m_szNames[m_nSample] = name;
				SetModified(SampleHint().Info().Names(), true, false);
			};
			m_ftEditor = std::make_unique<FTInstrDlg>(*this, std::move(callbacks));
		} catch(mpt::out_of_memory e)
		{
			mpt::delete_out_of_memory(e);
			return;
		}
	}
	m_ftEditor->SetInstrument(sndFile, m_nSample);
	CRect client;
	GetClientRect(client);
	m_ftEditor->SetWindowPos(nullptr, 0, 0, client.Width(), client.Height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}


bool CViewSample::IsOPLInstrument() const
{
	return m_nSample >= 1 && m_nSample <= GetDocument()->GetNumSamples() && GetDocument()->GetSoundFile().GetSample(m_nSample).uFlags[CHN_ADLIB];
}


void CViewSample::UpdateOPLEditor()
{
	UpdateFTEditor();
	if(!IsOPLInstrument())
	{
		// Фокус из скрываемого редактора уводит сам SetEnabled, чужой не трогаем.
		if(m_oplEditor && m_oplEditor->IsWindowVisible())
			m_oplEditor->SetEnabled(false);
		if(m_psgEditor && m_psgEditor->IsWindowVisible())
			m_psgEditor->SetEnabled(false);
		if(m_ofm8Editor)
			m_ofm8Editor->SetEnabled(false);
		return;
	}
	CSoundFile &sndFile = GetDocument()->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(sample.ofm8)
	{
		if(m_oplEditor)
			m_oplEditor->SetEnabled(false);
		if(m_psgEditor)
			m_psgEditor->SetEnabled(false);
		if(!m_ofm8Editor)
		{
			m_ofm8Editor = std::make_unique<OFM8InstrDlg>(*this);
			// Advanced открывает ещё две рамки справа.
			m_ofm8Editor->m_resized = [this]() { UpdateScrollSize(); };
		}
		m_ofm8Editor->SetPatch(sample.ofm8, sample.fmOpMute);
		m_ofm8Editor->SetEnabled(true);
		LayoutChipEditor();
		return;
	}
	if(m_ofm8Editor)
		m_ofm8Editor->SetEnabled(false);
	if(sample.psg)
	{
		// У PSG свой редактор: чип ведут макросы, а не огибающая, поэтому
		// слайдеры операторов тут не годятся.
		if(m_oplEditor)
			m_oplEditor->SetEnabled(false);
		if(!m_psgEditor)
		{
			try
			{
				m_psgEditor = std::make_unique<PSGInstrDlg>(*this, sndFile);
			} catch(mpt::out_of_memory e)
			{
				mpt::delete_out_of_memory(e);
				return;
			}
		}
		m_psgEditor->SetPatch(sample.psg);
		m_psgEditor->SetEnabled(true);
		LayoutChipEditor();
		return;
	}
	if(m_psgEditor)
		m_psgEditor->SetEnabled(false);
	if(m_oplEditor && m_oplEditor->IsOPN2() != sample.isOPN2)
	{
		m_oplEditor->SetEnabled(false);
		std::swap(m_oplEditor, m_spareOplEditor);
	}
	if(!m_oplEditor)
	{
		try
		{
			m_oplEditor = std::make_unique<OPLInstrDlg>(*this, sndFile, sample.isOPN2);
		} catch(mpt::out_of_memory e)
		{
			mpt::delete_out_of_memory(e);
			return;
		}
	}
	if(sample.isOPN2)
		m_oplEditor->SetPatch(sample.opn2, sample.isOPM, sample.fmLfo, &sample.fmOpMute, sample.isOPZ ? &sample.opz : nullptr, &sample.opzTrack, &sample.fmOpLock);
	else
		m_oplEditor->SetPatch(sample.adlib, &sample.oplPair, &sample.oplExtra, &sample.fmOpMute, &sample.fmOpLock);
	m_oplEditor->SetEnabled(true);
	LayoutChipEditor();
}


// Первое создание редактора чипа — 150–350 мс (сотни окон в тёмной теме), и при первом
// переходе на такой сэмпл это заметное ожидание. Поэтому редакторы, которые нужны песне
// (OPL, YM, PSG), создаются заранее, скрытыми, по одному: только когда человек ничего не
// трогает (нет ввода 1 с) и песня не играет — чтобы короткая пауза никому не мешала.
void CViewSample::SchedulePrepareChipEditors()
{
	if(m_hWnd)
		SetTimer(PrepareEditorsTimer, 1000, nullptr);
}


void CViewSample::OnTimer(UINT_PTR id)
{
	if(id != PrepareEditorsTimer)
	{
		CModScrollView::OnTimer(id);
		return;
	}
	const CMainFrame *mainFrm = CMainFrame::GetMainFrame();
	if(mainFrm == nullptr || !mainFrm->IdleForBackgroundWork())
		return;  // таймер остаётся, попробуем позже
	if(!PrepareChipEditors())
		KillTimer(PrepareEditorsTimer);
}


// Создаёт один недостающий редактор; false — создавать больше нечего.
bool CViewSample::PrepareChipEditors()
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr)
		return false;
	const CSoundFile &sndFile = modDoc->GetSoundFile();
	bool needOPL = false, needOPN2 = false, needPSG = false;
	for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
	{
		const ModSample &sample = sndFile.GetSample(smp);
		if(!sample.uFlags[CHN_ADLIB])
			continue;
		if(sample.psg)
			needPSG = true;
		else if(sample.ofm8)
			continue;  // Одно окно, создаётся мгновенно
		else if(sample.isOPN2)
			needOPN2 = true;
		else
			needOPL = true;
	}
	const auto hasFM = [this](bool opn2)
	{
		return (m_oplEditor && m_oplEditor->IsOPN2() == opn2) || (m_spareOplEditor && m_spareOplEditor->IsOPN2() == opn2);
	};
	GetClientRect(&m_rcClient);  // для ChipEditorSize
	try
	{
		for(const bool opn2 : {false, true})
		{
			if(!(opn2 ? needOPN2 : needOPL) || hasFM(opn2))
				continue;
			auto editor = std::make_unique<OPLInstrDlg>(*this, sndFile, opn2);
			editor->SetEnabled(false);
			// Сразу нужного размера: раскладка (~150 окон) тоже делается сейчас, а не при показе.
			const CSize size = ChipEditorSize(editor->GetMinimumSize(), editor->GetPreferredSize());
			editor->SetWindowPos(nullptr, -m_nScrollPosX, -m_nScrollPosY, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
			// Свободное место: основной слот, если он пуст, иначе запасной
			// (в основном тогда редактор другого вида).
			if(!m_oplEditor)
				m_oplEditor = std::move(editor);
			else if(!m_spareOplEditor)
				m_spareOplEditor = std::move(editor);
			return true;
		}
		if(needPSG && !m_psgEditor)
		{
			m_psgEditor = std::make_unique<PSGInstrDlg>(*this, sndFile);
			m_psgEditor->SetEnabled(false);
			const CSize size = ChipEditorSize(m_psgEditor->GetMinimumSize(), m_psgEditor->GetPreferredSize());
			m_psgEditor->SetWindowPos(nullptr, -m_nScrollPosX, -m_nScrollPosY, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
			return true;
		}
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
	}
	return false;
}


// Ступени масштаба редакторов чипов; 0 — «на всё окно».
static constexpr double ChipEditorZoomLevels[] = {0.8, 1.0, 1.25, 1.5, 2.0, 2.5, 3.0, 0.0};


bool CViewSample::IsChipEditorShown() const
{
	return (m_psgEditor && m_psgEditor->IsWindowVisible()) || (m_ofm8Editor && m_ofm8Editor->IsWindowVisible()) || (m_oplEditor && IsOPLInstrument());
}


CSize CViewSample::ChipEditorSize(CSize minimum, CSize preferred) const
{
	const int level = std::clamp<int>(TrackerSettings::Instance().chipEditorZoom, 0, static_cast<int>(std::size(ChipEditorZoomLevels)) - 1);
	const double scale = ChipEditorZoomLevels[level];
	CSize size(m_rcClient.right, m_rcClient.bottom);
	if(scale > 0.0)
	{
		size.cx = std::min<LONG>(size.cx, mpt::saturate_round<LONG>(preferred.cx * scale));
		size.cy = std::min<LONG>(size.cy, mpt::saturate_round<LONG>(preferred.cy * scale));
	}
	return CSize(std::max(size.cx, minimum.cx), std::max(size.cy, minimum.cy));
}


void CViewSample::LayoutChipEditor()
{
	GetClientRect(&m_rcClient);
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible())
	{
		const CSize size = ChipEditorSize(m_ofm8Editor->GetMinimumSize(), m_ofm8Editor->GetPreferredSize());
		m_ofm8Editor->SetWindowPos(nullptr, -m_nScrollPosX, -m_nScrollPosY, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
	} else if(m_psgEditor && m_psgEditor->IsWindowVisible())
	{
		const CSize size = ChipEditorSize(m_psgEditor->GetMinimumSize(), m_psgEditor->GetPreferredSize());
		m_psgEditor->SetWindowPos(nullptr, -m_nScrollPosX, -m_nScrollPosY, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
	} else if(m_oplEditor && IsOPLInstrument())
	{
		const CSize size = ChipEditorSize(m_oplEditor->GetMinimumSize(), m_oplEditor->GetPreferredSize());
		m_oplEditor->SetWindowPos(nullptr, -m_nScrollPosX, -m_nScrollPosY, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	// Место вокруг редактора закрашивается фоном вида.
	Invalidate(TRUE);
}


// cppcheck-suppress duplInheritedMember
void CViewSample::OnSetFocus(CWnd *pOldWnd)
{
	CModScrollView::OnSetFocus(pOldWnd);
	SetCurrentSample(m_nSample);
}


void CViewSample::SetZoom(int nZoom, SmpLength centeredSample)
{

	if(nZoom == m_nZoom && centeredSample == SmpLength(-1))
		return;
	if(nZoom > MAX_ZOOM)
		return;

#ifdef OPENFMT_QT
	// Сколько отсчётов в точке и какой у левого края
	const auto view = [this]
	{
		const CSoundFile &sndFile = GetDocument()->GetSoundFile();
		const double length = (m_nSample > 0 && m_nSample <= sndFile.GetNumSamples()) ? sndFile.GetSample(m_nSample).nLength : 0;
		const double step = m_nZoom > 0 ? std::exp2(m_nZoom - 1) : m_nZoom < 0 ? std::exp2(m_nZoom + 1) : length / std::max<double>(m_sizeTotal.cx, 1);
		return std::pair{step, m_nZoom ? static_cast<double>(ScrollPosToSamplePos()) : 0.0};
	};
	const bool wave = GetDocument() && !IsOPLInstrument() && !IsFTEditorShown();
	const auto was = wave ? view() : std::pair{0.0, 0.0};
	if(was.first > 0)
		QS_GlideFrom(m_hWnd, nullptr);
#endif
	UpdateScrollSize(nZoom, true, centeredSample);
	InvalidateSample();
#ifdef OPENFMT_QT
	if(was.first > 0)
	{
		const auto now = view();
		QS_GlideTo(m_hWnd, now.first / was.first, 1, (now.second - was.second) / was.first, 0);
	}
#endif
}


double CViewSample::GetGridSegmentSize(const ModSample &sample, const CSoundFile &sndFile) const
{
	switch(m_gridMode)
	{
	case SampleGridMode::NoGrid:
		return 0.0;
	case SampleGridMode::DivideIntoSegments:
		if(m_gridSegments > 1.0 && m_gridSegments < sample.nLength)
			return static_cast<double>(sample.nLength) / m_gridSegments;
		break;
	case SampleGridMode::DivideEveryN:
		if(m_gridSpacing > 0.0)
		{
			if(m_gridUnit == SampleLengthUnit::Milliseconds)
			{
				uint32 sampleRate = sample.GetSampleRate(sndFile.GetType());
				if(!sampleRate)
					sampleRate = 8363;
				return m_gridSpacing * sampleRate * (1.0 / 1000.0);
			}
			return m_gridSpacing;
		}
		break;
	}
	return 0.0;
}


SmpLength CViewSample::SnapToGrid(const SmpLength pos) const
{
	if(m_gridMode == SampleGridMode::NoGrid || GetDocument() == nullptr)
		return pos;
	const CSoundFile &sndFile = GetDocument()->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);
	const double samplesPerSegment = GetGridSegmentSize(sample, sndFile);
	if(samplesPerSegment <= 1.0)
		return pos;
	SmpLength snapped = mpt::saturate_round<SmpLength>(mpt::round(pos / samplesPerSegment) * samplesPerSegment);
	// Also consider the sample end as a snap point, so that a short final segment in "divide every N" mode remains selectable
	SmpLength distToGrid = (snapped > pos) ? (snapped - pos) : (pos - snapped);
	SmpLength distToEnd = (sample.nLength > pos) ? (sample.nLength - pos) : (pos - sample.nLength);
	if(distToEnd < distToGrid)
		snapped = sample.nLength;
	return snapped;
}


void CViewSample::SetCurSel(SmpLength begin, SmpLength end, SampleChannelSelection channelSel)
{
	if(GetDocument() == nullptr)
		return;

	CSoundFile &sndFile = GetDocument()->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);

	begin = SnapToGrid(begin);
	end = SnapToGrid(end);

	if(begin > end)
		std::swap(begin, end);

	if(channelSel == SampleChannelSelection::None)
		end = begin;

	if(begin == m_dwBeginSel && end == m_dwEndSel && channelSel == m_channelSelection)
		return;

	SmpLength updateBegin = m_dwBeginSel, updateEnd = m_dwEndSel;
	if(m_dwBeginSel >= m_dwEndSel)
	{
		// There was no active selection
		updateBegin = begin;
		updateEnd = end;
	}
	if(begin == updateBegin && updateEnd != end)
	{
		// Extend existing selection to the right
		updateBegin = updateEnd;
		updateBegin = std::min(updateBegin, end);
		updateEnd = std::max(updateEnd, end);
	} else if(end == updateEnd && updateBegin != begin)
	{
		// Extend existing selection to the left
		updateEnd = updateBegin;
		updateBegin = std::min(updateBegin, begin);
		updateEnd = std::max(updateEnd, begin);
	} else
	{
		// Extend in both directions
		updateBegin = std::min(updateBegin, begin);
		updateEnd = std::max(updateEnd, end);
	}

	SampleChannelSelection updateChannels = channelSel;
	if(channelSel != m_channelSelection)
	{
		updateChannels = SampleChannelSelection::Both;
		updateBegin = std::min(updateBegin, begin);
		updateEnd = std::max(updateEnd, end);
	}

	m_dwBeginSel = begin;
	m_dwEndSel = end;
	m_channelSelection = channelSel;

	CRect rect{std::max(0, SampleToScreen(updateBegin)), m_timelineHeight, std::min(static_cast<int>(m_rcClient.right), SampleToScreen(updateEnd) + 1), m_rcClient.bottom};
	const int halfHeight = WaveformHeight() / 2;
	if(updateChannels == SampleChannelSelection::Left)
		rect.bottom = m_timelineHeight + halfHeight;
	else if(updateChannels == SampleChannelSelection::Right)
		rect.top = m_timelineHeight + halfHeight;
	if(rect.right > rect.left)
		InvalidateRect(&rect, FALSE);

	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	if(!pMainFrm)
		return;

	mpt::ustring s;
	if(HasSelection())
	{
		const SmpLength selLength = m_dwEndSel - m_dwBeginSel;

		mpt::ustring channelStr;
		if(m_channelSelection == SampleChannelSelection::Left)
			channelStr = UL_(" L");
		else if(m_channelSelection == SampleChannelSelection::Right)
			channelStr = UL_(" R");

		mpt::ustring (*fmt)(unsigned int, mpt::ustring, const SmpLength &) = &mpt::ufmt::dec<SmpLength>;
		if(TrackerSettings::Instance().cursorPositionInHex)
			fmt = &mpt::ufmt::HEX<SmpLength>;
		s = MPT_UFORMAT("[{}-{}{}] ({} sample{}, ")(fmt(3, U_(","), m_dwBeginSel), fmt(3, U_(","), m_dwEndSel), channelStr, fmt(3, U_(","), selLength), (selLength == 1) ? U_("") : U_("s"));

		// Length in seconds
		auto sampleRate = sample.GetSampleRate(sndFile.GetType());
		if(sampleRate <= 0) sampleRate = 8363;
		double sec = selLength / static_cast<double>(sampleRate);
		if(sec < 1)
			s += MPT_UFORMAT("{}ms")(mpt::ufmt::flt(sec * 1000.0, 3));
		else
			s += MPT_UFORMAT("{}s")(mpt::ufmt::flt(sec, 3));

		// Length in beats
		double beats = selLength;
		if(sndFile.m_nTempoMode == TempoMode::Modern)
		{
			beats *= sndFile.m_PlayState.m_nMusicTempo.ToDouble() * (1.0 / 60.0) / sampleRate;
		} else
		{
			sndFile.RecalculateSamplesPerTick();
			beats *= sndFile.GetSampleRate() / static_cast<double>(Util::mul32to64_unsigned(sndFile.m_PlayState.m_nCurrentRowsPerBeat, sndFile.m_PlayState.m_nMusicSpeed) * Util::mul32to64_unsigned(sndFile.m_PlayState.m_nSamplesPerTick, sampleRate));
		}
		s += MPT_UFORMAT(", {} beats)")(mpt::ufmt::flt(beats, 5));
	}
	pMainFrm->SetInfoText(mpt::ToCString(s));
}


SampleChannelSelection CViewSample::GetChannelSelectionFromPoint(const CPoint &point, const ModSample &sample) const
{
	if(!sample.uFlags[CHN_STEREO])
		return SampleChannelSelection::Both;
	const int waveformHeight = WaveformHeight();
	if(waveformHeight <= 0)
		return SampleChannelSelection::Both;
	const int y = point.y - m_timelineHeight;
	if(y < waveformHeight / 4)
		return SampleChannelSelection::Left;
	if(y >= waveformHeight * 3 / 4)
		return SampleChannelSelection::Right;
	return SampleChannelSelection::Both;
}


SampleChannelSelection CViewSample::GetChannelFromPoint(const CPoint &point, const ModSample &sample) const
{
	if(!sample.uFlags[CHN_STEREO])
		return SampleChannelSelection::Left;
	const int waveformHeight = WaveformHeight();
	if(waveformHeight <= 0)
		return SampleChannelSelection::Left;
	const int y = point.y - m_timelineHeight;
	if(y < waveformHeight / 2)
		return SampleChannelSelection::Left;
	return SampleChannelSelection::Right;
}


int32 CViewSample::SampleToScreen(SmpLength pos, bool ignoreScrollPos) const
{
	CModDoc *pModDoc = GetDocument();
	if((pModDoc) && (m_nSample <= pModDoc->GetNumSamples()))
	{
		SmpLength nLen = pModDoc->GetSoundFile().GetSample(m_nSample).nLength;
		if(!nLen)
			return 0;

		const SmpLength scrollPos = ignoreScrollPos ? 0 : m_nScrollPosX;
		if(m_nZoom > 0)
			return (pos >> (m_nZoom - 1)) - scrollPos;
		else if(m_nZoom < 0)
			return (pos - scrollPos) << (-m_nZoom - 1);
		else
			return Util::muldiv(pos, m_sizeTotal.cx, nLen);
	}
	return 0;
}


SmpLength CViewSample::ScreenToSample(int32 x, bool ignoreSampleLength) const
{
	const CModDoc *pModDoc = GetDocument();
	SmpLength n = 0;

	if((pModDoc) && (m_nSample <= pModDoc->GetNumSamples()))
	{
		SmpLength smpLen = pModDoc->GetSoundFile().GetSample(m_nSample).nLength;
		if(!smpLen)
			return 0;

		if(m_nZoom > 0)
			n = std::max(0, m_nScrollPosX + x) << (m_nZoom - 1);
		else if(m_nZoom < 0)
			n = std::max(0, m_nScrollPosX + mpt::rshift_signed(x, (-m_nZoom - 1)));
		else
		{
			if(x < 0)
				x = 0;
			if(m_sizeTotal.cx)
				n = Util::muldiv(x, smpLen, m_sizeTotal.cx);
		}
		if(!ignoreSampleLength)
			LimitMax(n, smpLen);
	}
	return n;
}


int32 CViewSample::SecondsToScreen(double x) const
{
	const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample);
	const auto sampleRate = sample.GetSampleRate(GetDocument()->GetModType());
	if(sampleRate == 0 || sample.nLength == 0)
		return 0;

	x *= sampleRate;
	// This is essentially duplicated from SampleToScreen but carried out in double precision to avoid rounding errors at very high zoom levels
	if(m_nZoom > 0)
		x = x / (1 << (m_nZoom - 1)) - m_nScrollPosX;
	else if(m_nZoom < 0)
		x = (x - m_nScrollPosX) * (1 << (-m_nZoom - 1));
	else
		x = x * m_sizeTotal.cx / sample.nLength;

	return mpt::saturate_round<int32>(x);
}


double CViewSample::ScreenToSeconds(int32 x, bool ignoreSampleLength) const
{
	const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample);
	const auto sampleRate = sample.GetSampleRate(GetDocument()->GetModType());
	if(sampleRate == 0)
		return 0;
	return ScreenToSample(x, ignoreSampleLength) / static_cast<double>(sampleRate);
}


static bool HitTest(int pointX, int objX, int marginL, int marginR, int top, int bottom, CRect *rect)
{
	if(!mpt::is_in_range(pointX, objX - marginL, objX + marginR))
		return false;
	if(rect)
		*rect = CRect{objX - marginL, top, objX + marginR + 1, bottom};
	return true;
}

std::pair<CViewSample::HitTestItem, SmpLength> CViewSample::PointToItem(CPoint point, CRect *rect) const
{
	if(IsOPLInstrument())
		return {HitTestItem::Nothing, MAX_SAMPLE_LENGTH};

	const bool inTimeline = point.y < m_timelineHeight;
	const CSoundFile &sndFile = GetDocument()->GetSoundFile();
	if(m_nSample > sndFile.GetNumSamples())
	{
		if(inTimeline)
			return {HitTestItem::Nothing, MAX_SAMPLE_LENGTH};
		else
			return {HitTestItem::SampleData, ScreenToSample(point.x)};
	}
	const ModSample &sample = sndFile.GetSample(m_nSample);

	if(inTimeline)
	{
		if(sample.nSustainStart < sample.nSustainEnd && sample.nSustainStart < sample.nLength)
		{
			if(HitTest(point.x, SampleToScreen(sample.nSustainEnd), m_timelineHeight / 2, 0, 0, m_timelineHeight, rect))
				return {HitTestItem::SustainEnd, sample.nSustainEnd};
			if(HitTest(point.x, SampleToScreen(sample.nSustainStart), 0, m_timelineHeight / 2, 0, m_timelineHeight, rect))
				return {HitTestItem::SustainStart, sample.nSustainStart};
		}
		if (sample.nLoopStart < sample.nLoopEnd && sample.nLoopStart < sample.nLength)
		{
			if(HitTest(point.x, SampleToScreen(sample.nLoopEnd), m_timelineHeight / 2, 0, 0, m_timelineHeight, rect))
				return {HitTestItem::LoopEnd, sample.nLoopEnd};
			if(HitTest(point.x, SampleToScreen(sample.nLoopStart), 0, m_timelineHeight / 2, 0, m_timelineHeight, rect))
				return {HitTestItem::LoopStart, sample.nLoopStart };
		}
		for(size_t i = 0; i < std::size(sample.cues); i++)
		{
			size_t cue = std::size(sample.cues) - 1 - i;  // If two cues overlap visually, the cue with the higher ID is drawn on top, so pick it first
			if(sample.cues[cue] < sample.nLength && HitTest(point.x, SampleToScreen(sample.cues[cue]), m_timelineHeight / 2, m_timelineHeight / 2, 0, m_timelineHeight, rect))
				return {static_cast<HitTestItem>(static_cast<size_t>(HitTestItem::CuePointFirst) + cue), sample.cues[cue]};
		}
		return {HitTestItem::Nothing, MAX_SAMPLE_LENGTH};
	} else
	{
		if(HasSelection() && !m_dwStatus[SMPSTATUS_DRAWING])
		{
			// Only one channel selected? Limit vertical range of selection marker
			int yMin = m_timelineHeight, yMax = m_rcClient.bottom, yCenter = m_timelineHeight + WaveformHeight() / 2;
			if(sample.GetNumChannels() == 2)
			{
				if(m_channelSelection == SampleChannelSelection::Left)
					yMax = yCenter;
				else if(m_channelSelection == SampleChannelSelection::Right)
					yMin = yCenter;
			}

			if(mpt::is_in_range(point.y, yMin, yMax))
			{
				const int margin = HighDPISupport::ScalePixels(5, m_hWnd);
				if(HitTest(point.x, SampleToScreen(m_dwBeginSel), margin, margin, yMin, yMax, rect))
					return {HitTestItem::SelectionStart, m_dwBeginSel};
				if(HitTest(point.x, SampleToScreen(m_dwEndSel), margin, margin, yMin, yMax, rect))
					return {HitTestItem::SelectionEnd, m_dwEndSel};
			}
		}
		return {HitTestItem::SampleData, ScreenToSample(point.x)};
	}
}


void CViewSample::InvalidateSample(bool invalidateWaveform)
{
	if(invalidateWaveform)
		m_forceRedrawWaveform = true;
	InvalidateRect(nullptr, FALSE);
}


void CViewSample::InvalidateTimeline()
{
	auto rect = m_rcClient;
	rect.bottom = m_timelineHeight;
	InvalidateRect(rect, FALSE);
}


LRESULT CViewSample::OnModViewMsg(WPARAM wParam, LPARAM lParam)
{
	switch(wParam)
	{
	case VIEWMSG_SETCURRENTSAMPLE:
		SetZoom(static_cast<int>(lParam) >> 16);
		SetCurrentSample(lParam & 0xFFFF);
		break;

	case VIEWMSG_LOADSTATE:
		if (lParam)
		{
			SampleViewState *pState = (SampleViewState *)lParam;
			if (pState->nSample == m_nSample)
			{
				SetCurSel(pState->dwBeginSel, pState->dwEndSel, pState->channelSelection);
				SetScrollPos(SB_HORZ, pState->dwScrollPos);
				UpdateScrollSize();
				InvalidateSample();
			}
		}
		break;

	case VIEWMSG_SAVESTATE:
		if (lParam)
		{
			SampleViewState *pState = (SampleViewState *)lParam;
			pState->dwScrollPos = m_nScrollPosX;
			pState->dwBeginSel = m_dwBeginSel;
			pState->dwEndSel = m_dwEndSel;
			pState->channelSelection = m_channelSelection;
			pState->nSample = m_nSample;
		}
		break;

	case VIEWMSG_SETMODIFIED:
		// Update from OPL editor
		SetModified(UpdateHint::FromLPARAM(lParam).ToType<SampleHint>(), false, true);
		GetDocument()->UpdateOPLInstrument(m_nSample);
		break;

	case VIEWMSG_PREPAREUNDO:
		{
			const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample);
			const char *name = "Edit OPL Patch";
			if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible())
				name = "Edit OFM8 Patch";
			else if(m_psgEditor && m_psgEditor->IsWindowVisible())
				name = "Edit PSG Patch";
			else if(sample.isOPZ)
				name = "Edit YM2414 Patch";
			else if(sample.isOPM)
				name = "Edit YM2151 Patch";
			else if(sample.isOPN2)
				name = "Edit YM2612 Patch";
			GetDocument()->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, name);
		}
		break;

	case VIEWMSG_CHIPEDITORSIZE:
		UpdateScrollSize();
		break;

	case VIEWMSG_UPDATEFM:
		GetDocument()->UpdateOPLInstrument(m_nSample);
		break;

	case VIEWMSG_CONVERTFM:
		ConvertFMInstrument(static_cast<int>(lParam));
		break;

	case VIEWMSG_VIEWSHOWN:
		// Вид снова показан после смены вкладки: за это время песня могла измениться.
		UpdateOPLEditor();
		UpdateScrollSize();
		UpdateNcButtonState();
		InvalidateSample();
		SchedulePrepareChipEditors();
		break;

	default:
		return CModScrollView::OnModViewMsg(wParam, lParam);
	}
	return 0;
}


///////////////////////////////////////////////////////////////
// CViewSample drawing

void CViewSample::UpdateView(UpdateHint hint, CObject *pObj)
{
	if(pObj == this)
	{
		return;
	}
	auto modDoc = GetDocument();
	auto &sndFile = modDoc->GetSoundFile();

	const SampleHint sampleHint = hint.ToType<SampleHint>();
	FlagSet<HintType> hintType = sampleHint.GetType();
	const SAMPLEINDEX updateSmp = sampleHint.GetSample();
	if(hintType[HINT_MPTOPTIONS | HINT_MODTYPE]
		|| (hintType[HINT_SAMPLEDATA] && (m_nSample == updateSmp || updateSmp == 0)))
	{
		UpdateOPLEditor();
		UpdateScrollSize();
		UpdateNcButtonState();
		InvalidateSample();
	}
	if(hintType[HINT_SAMPLEINFO])
	{
		// Sample rate change may imply redrawing of timeline
		if(m_nSample <= sndFile.GetNumSamples() && m_cachedSampleRate != sndFile.GetSample(m_nSample).GetSampleRate(sndFile.GetType()))
		{
			UpdateScrollSize();
			InvalidateTimeline();
		}
		if(m_nSample > sndFile.GetNumSamples() || !sndFile.GetSample(m_nSample).HasSampleData())
		{
			// Disable sample drawing if we cannot actually draw anymore.
			m_dwStatus.reset(SMPSTATUS_DRAWING);
			UpdateNcButtonState();
		}
		if(m_nSample == updateSmp || updateSmp == 0)
			InvalidateSample(false);
	}
}

#define YCVT(n, bits)		(ymed - (((n) * yrange) >> (bits)))


// Draw one channel of sample data, 1:1 ratio or higher (zoomed in)
template <typename Tsample>
void CViewSample::DrawSampleData1(HDC hdc, int ymed, int cx, int cy, SmpLength len, SampleFlags uFlags, const Tsample *psample, SmoothWave::Edges &wave)
{
	int yrange = cy/2;
	int y0 = 0;

	const int numChannels = (uFlags & CHN_STEREO) ? 2 : 1;
	MPT_ASSERT(sizeof(Tsample) == ((uFlags & CHN_16BIT) ? 2 : 1));

	if (uFlags & CHN_16BIT)
	{
		y0 = YCVT(*(psample-numChannels),15);
	} else
	{
		y0 = YCVT(*(psample-numChannels),7);
	}

	SmpLength numDrawSamples, loopDiv = 0;
	int loopShift = 0;
	if (m_nZoom == 1)
	{
		// Linear 1:1 scale
		numDrawSamples = cx;
	} else if(m_nZoom < 0)
	{
		// 2:1, 4:1, etc... zoom
		loopShift = (-m_nZoom - 1);
		// Round up
		numDrawSamples = (cx + (1 << loopShift) - 1) >> loopShift;
	} else
	{
		// Stretch to screen
		ASSERT(!m_nZoom);
		numDrawSamples = len;
		loopDiv = numDrawSamples;
	}
	LimitMax(numDrawSamples, len);

	if(SmoothWave::Available)
	{
		// По прямой между отсчётами
		const double step = loopDiv ? static_cast<double>(cx) / loopDiv : static_cast<double>(1 << loopShift);
		m_waveIsCurve = step >= 4.0;
		const double scale = static_cast<double>(yrange) / ((uFlags & CHN_16BIT) ? 32768 : 128);
		const auto height = [&](SmpLength n) { return ymed + 0.5 - psample[static_cast<size_t>(std::min(n, len - 1)) * numChannels] * scale; };
		wave.clear();
		if(m_waveIsCurve)
		{
			for(SmpLength n = 0; n < len; n++)
			{
				wave.push_back(static_cast<float>(n * step));
				wave.push_back(static_cast<float>(height(n) - 0.5));
				if(n * step > cx)
					break;
			}
			return;
		}
		for(int x = 0; x < cx && x <= (len - 1) * step; x++)
		{
			const double at = x / step;
			const SmpLength n = static_cast<SmpLength>(at);
			const float y = static_cast<float>(height(n) + (height(n + 1) - height(n)) * (at - n));
			SmoothWave::Add(wave, y, y);
		}
		return;
	}

	const int x0 = loopDiv ? -static_cast<int>(cx / loopDiv) : (-1 << loopShift);
	::MoveToEx(hdc, x0, y0, nullptr);

	if (uFlags & CHN_16BIT)
	{
		// 16-Bit
		for (SmpLength n = 0; n <= numDrawSamples; n++)
		{
			int x = loopDiv ? ((n * cx) / loopDiv) : (n << loopShift);
			int y = *psample;
			::LineTo(hdc, x, YCVT(y, 15));
			psample += numChannels;
		}
	} else
	{
		// 8-bit
		for (SmpLength n = 0; n <= numDrawSamples; n++)
		{
			int x = loopDiv ? ((n * cx) / loopDiv) : (n << loopShift);
			int y = *psample;
			::LineTo(hdc, x, YCVT(y, 7));
			psample += numChannels;
		}
	}
}


// Draw one channel of zoomed-out sample data
template <typename Tsample>
void CViewSample::DrawSampleData2(HDC hdc, int ymed, int cx, int cy, SmpLength len, SampleFlags uFlags, const Tsample *psample, SmoothWave::Edges &wave)
{
	int oldsmin, oldsmax;
	int yrange = cy/2;
	int32 y0 = 0, xmax;
	SmpLength poshi;
	uint64 posincr, posfrac;	// Increments have 16-bit fractional part

	if (len <= 0) return;
	const int numChannels = (uFlags & CHN_STEREO) ? 2 : 1;
	MPT_ASSERT(sizeof(Tsample) == ((uFlags & CHN_16BIT) ? 2 : 1));

	if (uFlags & CHN_16BIT)
	{
		y0 = YCVT(*(psample-numChannels), 15);
	} else
	{
		y0 = YCVT(*(psample-numChannels), 7);
	}
	oldsmin = oldsmax = y0;
	if (m_nZoom > 0)
	{
		xmax = len>>(m_nZoom-1);
		if (xmax > cx) xmax = cx;
		posincr = (uint64(1) << (m_nZoom-1+16));
	} else
	{
		xmax = cx;
		//posincr = Util::muldiv(len, 0x10000, cx);
		posincr = uint64(len) * uint64(0x10000) / uint64(cx);
	}
	const auto exact = [&](int value) { return static_cast<float>(ymed + 0.5 - static_cast<double>(value) * yrange / ((uFlags & CHN_16BIT) ? 32768 : 128)); };
	wave.clear();
	::MoveToEx(hdc, 0, ymed, nullptr);
	posfrac = 0;
	poshi = 0;
	for (int x=0; x<xmax; x++)
	{
		//int smin, smax, scanlen;
		int smin, smax;
		SmpLength scanlen;

		posfrac += posincr;
		scanlen = static_cast<int32>((posfrac+0xffff) >> 16);
		if (poshi >= len) poshi = len-1;
		if (poshi + scanlen > len) scanlen = len-poshi;
		if (scanlen < 1) scanlen = 1;
		// 16-bit
		if (uFlags & CHN_16BIT)
		{
			const Tsample *p = psample + poshi * numChannels;
			auto minMax = SampleEdit::FindMinMax(p, scanlen, numChannels);
			if(SmoothWave::Available)
				SmoothWave::Add(wave, exact(minMax.first), exact(minMax.second));
			smin = YCVT(minMax.first, 15);
			smax = YCVT(minMax.second, 15);
		} else
		// 8-bit
		{
			const Tsample *p = psample + poshi * numChannels;
			auto minMax = SampleEdit::FindMinMax(p, scanlen, numChannels);
			if(SmoothWave::Available)
				SmoothWave::Add(wave, exact(minMax.first), exact(minMax.second));
			smin = YCVT(minMax.first, 7);
			smax = YCVT(minMax.second, 7);
		}
		if(SmoothWave::Available)
		{
			poshi += static_cast<int32>(posfrac >> 16);
			posfrac &= 0xffff;
			continue;
		}
		if (smin > oldsmax)
		{
			::MoveToEx(hdc, x-1, oldsmax - 1, NULL);
			::LineTo(hdc, x, smin);
		}
		if (smax < oldsmin)
		{
			::MoveToEx(hdc, x-1, oldsmin, NULL);
			::LineTo(hdc, x, smax);
		}
		::MoveToEx(hdc, x, smax-1, NULL);
		::LineTo(hdc, x, smin);
		oldsmin = smin;
		oldsmax = smax;
		poshi += static_cast<int32>(posfrac>>16);
		posfrac &= 0xffff;
	}
}


static void DrawTriangleHorz(CDC &dc, int x, int width, int height, COLORREF color)
{
	const POINT points[] =
	{
		{x, 0},
		{x, height},
		{x + width, height / 2},
	};
	dc.SetDCPenColor(RGB(GetRValue(color) / 2, GetGValue(color) / 2, GetBValue(color) / 2));
	dc.SetDCBrushColor(color);
	dc.Polygon(points, static_cast<int>(std::size(points)));
}

static void DrawTriangleVert(CDC &dc, int x, int width, int height, COLORREF color)
{
	const POINT points[] =
	{
		{x - width, height / 2},
		{x + width, height / 2},
		{x, height},
	};
	dc.SetDCPenColor(RGB(GetRValue(color) / 2, GetGValue(color) / 2, GetBValue(color) / 2));
	dc.SetDCBrushColor(color);
	dc.Polygon(points, static_cast<int>(std::size(points)));
}


void CViewSample::OnDraw(CDC *pDC)
{
	const CModDoc *pModDoc = GetDocument();
	if ((!pModDoc) || (!pDC)) return;
	if(IsFTEditorShown())
		return;  // весь вид занят редактором инструмента FT

	const CRect rcClient = m_rcClient;
	CRect rect, rc;
	const auto &colors = TrackerSettings::Instance().rgbCustomColors;
	const CSoundFile &sndFile = pModDoc->GetSoundFile();
	const ModSample &sample = sndFile.GetSample((m_nSample <= sndFile.GetNumSamples()) ? m_nSample : 0);
	const SmpLength smpScrollPos = std::min(ScrollPosToSamplePos(), sample.nLength);
	if(sample.uFlags[CHN_ADLIB])
	{
		// Редактор чипа теперь занимает не весь вид, а столько, сколько задал
		// масштаб. Остальное место закрашивается фоном диалога, иначе там
		// оставались куски прежней картинки — волны или другого редактора.
		// Сам редактор из заливки вырезаем: он рисует себя сам.
		for(CWnd *editor : {static_cast<CWnd *>(m_oplEditor.get()), static_cast<CWnd *>(m_psgEditor.get()), static_cast<CWnd *>(m_ofm8Editor.get())})
		{
			if(editor != nullptr && editor->IsWindowVisible())
			{
				CRect area;
				editor->GetWindowRect(area);
				ScreenToClient(area);
				pDC->DPtoLP(area);
				pDC->ExcludeClipRect(area);
			}
		}
		CRect clip;
		pDC->GetClipBox(clip);
		pDC->FillSolidRect(clip, ::GetSysColor(COLOR_BTNFACE));
		return;
	}
	LimitMax(m_dwBeginSel, sample.nLength);
	LimitMax(m_dwEndSel, sample.nLength);

	// Create off-screen image and timeline font
	if(!m_offScreenDC.m_hDC)
	{
		m_offScreenDC.CreateCompatibleDC(pDC);
		m_offScreenBitmap.CreateCompatibleBitmap(pDC, m_rcClient.Width(), m_rcClient.Height());
		m_offScreenDC.SelectObject(m_offScreenBitmap);

		NONCLIENTMETRICS metrics;
		metrics.cbSize = sizeof(metrics);
		metrics.cbSize = sizeof(metrics);
		HighDPISupport::SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, m_hWnd);
		metrics.lfMessageFont.lfHeight = mpt::saturate_round<int>(metrics.lfMessageFont.lfHeight * 0.8);
		metrics.lfMessageFont.lfWidth = mpt::saturate_round<int>(metrics.lfMessageFont.lfWidth * 0.8);
		m_timelineFont.DeleteObject();
		m_timelineFont.CreateFontIndirect(&metrics.lfMessageFont);
	}
	if(!m_waveformDC.m_hDC)
	{
		m_waveformDC.CreateCompatibleDC(pDC);
		m_waveformBitmap.CreateCompatibleBitmap(pDC, m_rcClient.Width(), m_rcClient.Height());
		m_waveformDC.SelectObject(m_waveformBitmap);
		m_forceRedrawWaveform = true;
	}

	const auto oldPen = m_offScreenDC.SelectObject(CMainFrame::penDarkGray);
	const auto oldBrush = m_offScreenDC.SelectStockObject(DC_BRUSH);
	const auto oldFont = m_offScreenDC.SelectObject(m_timelineFont);

	// Draw timeline
	const int timelineHeight = TimelineHeight(m_hWnd);
	if(timelineHeight != m_timelineHeight)
	{
		m_timelineHeight = timelineHeight;
		m_forceRedrawWaveform = true;
	}

	{
		const TimelineFormat format = TrackerSettings::Instance().sampleEditorTimelineFormat;
		CRect timeline = rcClient;
		timeline.bottom = timeline.top + timelineHeight + 1;
		if(DarkUI::Enabled())
		{
			m_offScreenDC.FillSolidRect(timeline, DarkUI::Color(COLOR_BTNFACE));
			m_offScreenDC.FillSolidRect(timeline.left, timeline.bottom - 1, timeline.Width(), 1, DarkUI::Color(COLOR_BTNSHADOW));
		} else
		{
			m_offScreenDC.DrawEdge(timeline, EDGE_ETCHED, BF_MIDDLE | BF_BOTTOM);
		}
		m_offScreenDC.SetTextColor(DarkUI::Color(COLOR_BTNTEXT));
		m_offScreenDC.SetBkMode(TRANSPARENT);
		if(!m_timelineUnit)
			m_timelineUnit = 1;

		if(m_timelineInterval && sample.nLength)
		{
			rc = timeline;
			const auto sampleRate = sample.GetSampleRate(sndFile.GetType());
			const int textOffset = HighDPISupport::ScalePixels(4, m_hWnd);
			// Метка в начале деления закрывала бы его подпись: подпись встаёт правее метки
			std::vector<int> markers;
			if(sample.nLoopEnd > sample.nLoopStart)
				markers.push_back(SampleToScreen(sample.nLoopStart));
			if(sample.nSustainEnd > sample.nSustainStart)
				markers.push_back(SampleToScreen(sample.nSustainStart));
			for(const SmpLength cue : sample.cues)
			{
				if(cue < sample.nLength)
					markers.push_back(SampleToScreen(cue));
			}
			std::sort(markers.begin(), markers.end());
			mpt::tstring text;
			for(int x = -(SampleToScreen(ScrollPosToSamplePos(), true) % m_timelineInterval); x < m_rcClient.right + m_timelineInterval; x += m_timelineInterval)
			{
				text.clear();
				if(format == TimelineFormat::Seconds && sampleRate)
				{
					const int64 time = mpt::saturate_round<int64>(std::round(ScreenToSeconds(x, true) * 1000.0 / m_timelineUnit) * m_timelineUnit);
					
					rc.left = SecondsToScreen(time / 1000.0);
					if(rc.left >= m_rcClient.right)
						break;

					const bool showSeconds = time >= 1000 || (time == 0 && m_timelineUnit >= 1000);
					const auto secMs = std::div(time, int64(1000));
					if(showSeconds)
					{
						const auto minSec = std::div(secMs.quot, int64(60));
						const bool showMinutes = minSec.quot != 0 || (time == 0 && m_timelineUnit >= 60000);
						if(showMinutes)
							text += mpt::tfmt::dec(3, _T(","), minSec.quot) + _T("mn");
						if(minSec.rem || !showMinutes)
							text += mpt::tfmt::dec(3, _T(","), minSec.rem) + _T("s");
					}
					if(secMs.rem || !showSeconds)
					{
						text += mpt::tfmt::val(secMs.rem) + _T("ms");
					}
				} else
				{
					const SmpLength smp = mpt::saturate_round<SmpLength>(std::round(ScreenToSample(x, true) / static_cast<double>(m_timelineUnit)) * m_timelineUnit);

					rc.left = SampleToScreen(smp);
					if(rc.left >= m_rcClient.right)
						break;

					text += mpt::tfmt::dec(3, _T(","), smp) + _T(" smp");
				}

				rc.bottom = timelineHeight;
				for(int i = 0; i < 10; i++)
				{
					rect = rc;
					rect.left += i * m_timelineInterval / 10;
					if(i == 0)
						rect.top = 0;
					else if(i == 5)
						rect.top = timelineHeight / 2;
					else
						rect.top = timelineHeight - timelineHeight / 4;
					if(DarkUI::Enabled())
					{
						// Вдавленный край Windows рисует белым — на тёмном слишком ярко.
						m_offScreenDC.FillSolidRect(rect.left, rect.top, 1, rect.Height(), DarkUI::Color(i == 0 ? COLOR_GRAYTEXT : COLOR_BTNSHADOW));
					} else
					{
						m_offScreenDC.DrawEdge(rect, EDGE_ETCHED, BF_LEFT);
					}
				}
				rc.bottom = timelineHeight / 2;
				rc.left += textOffset;
				for(const int marker : markers)
				{
					if(marker <= rc.left && marker + timelineHeight / 2 > rc.left)
						rc.left = marker + timelineHeight / 2 + textOffset / 2;
				}
				m_offScreenDC.DrawText(text.c_str(), rc, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
			}

			// Cues
			m_offScreenDC.SelectStockObject(DC_PEN);
			m_offScreenDC.SetTextColor(RGB(0, 0, 0));
			const int arrowWidth = timelineHeight / 2;
			for(size_t i = 0; i < std::size(sample.cues); i++)
			{
				if(sample.cues[i] >= sample.nLength)
					continue;
				int xl = SampleToScreen(sample.cues[i]);
				if((xl >= -arrowWidth) && (xl < rcClient.right))
				{
					DrawTriangleVert(m_offScreenDC, xl, arrowWidth, timelineHeight, colors[MODCOLOR_SAMPLE_CUEPOINT]);
					rc.SetRect(xl - arrowWidth, timelineHeight / 2 - 1, xl + arrowWidth, timelineHeight);
					m_offScreenDC.DrawText(mpt::tfmt::val(i + 1).c_str(), rc, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
				}
			}

			// Loop Start/End
			if(sample.nLoopEnd > sample.nLoopStart)
			{
				int xl = SampleToScreen(sample.nLoopStart);
				if((xl >= -arrowWidth) && (xl <= rcClient.right + arrowWidth))
					DrawTriangleHorz(m_offScreenDC, xl, arrowWidth, timelineHeight, colors[MODCOLOR_SAMPLE_LOOPMARKER]);

				xl = SampleToScreen(sample.nLoopEnd);
				if((xl >= -arrowWidth) && (xl <= rcClient.right + arrowWidth))
					DrawTriangleHorz(m_offScreenDC, xl, -timelineHeight / 2, timelineHeight, colors[MODCOLOR_SAMPLE_LOOPMARKER]);
			}

			// Sustain Loop Start/End
			if(sample.nSustainEnd > sample.nSustainStart)
			{
				int xl = SampleToScreen(sample.nSustainStart);
				if((xl >= -arrowWidth) && (xl <= rcClient.right + arrowWidth))
					DrawTriangleHorz(m_offScreenDC, xl, timelineHeight / 2, timelineHeight, colors[MODCOLOR_SAMPLE_SUSTAINMARKER]);

				xl = SampleToScreen(sample.nSustainEnd);
				if((xl >= -arrowWidth) && (xl <= rcClient.right + arrowWidth))
					DrawTriangleHorz(m_offScreenDC, xl, -timelineHeight / 2, timelineHeight, colors[MODCOLOR_SAMPLE_SUSTAINMARKER]);
			}
		}
	}

	rect = rcClient;
	rect.top = timelineHeight;
	if((rcClient.bottom > rcClient.top) && (rcClient.right > rcClient.left))
	{
		const int ymed = mpt::midpoint(rect.top, rect.bottom);
		const int yrange = (rect.Height()) / 2;

		// Erase background
		if ((m_dwBeginSel < m_dwEndSel) && (m_dwEndSel > smpScrollPos))
		{
			rc = rect;
			if (m_dwBeginSel > smpScrollPos)
			{
				rc.right = SampleToScreen(m_dwBeginSel);
				if (rc.right > rcClient.right) rc.right = rcClient.right;
				if (rc.right > rc.left) m_offScreenDC.FillSolidRect(&rc, colors[MODCOLOR_BACKSAMPLE]);
				rc.left = rc.right;
			}
			if (rc.left < 0) rc.left = 0;
			rc.right = SampleToScreen(m_dwEndSel) + 1;
			if (rc.right > rcClient.right) rc.right = rcClient.right;
			if(rc.right > rc.left)
			{
				if(SampleEdit::IsSingleChannel(sample, m_channelSelection))
				{
					CRect rcLeft = rc, rcRight = rc;
					rcLeft.bottom = ymed;
					rcRight.top = ymed;
					m_offScreenDC.FillSolidRect(&rcLeft, m_channelSelection == SampleChannelSelection::Left ? colors[MODCOLOR_SAMPLESELECTED] : colors[MODCOLOR_BACKSAMPLE]);
					m_offScreenDC.FillSolidRect(&rcRight, m_channelSelection == SampleChannelSelection::Right ? colors[MODCOLOR_SAMPLESELECTED] : colors[MODCOLOR_BACKSAMPLE]);
				} else
				{
					m_offScreenDC.FillSolidRect(&rc, colors[MODCOLOR_SAMPLESELECTED]);
				}
			}
			rc.left = rc.right;
			if (rc.left < 0) rc.left = 0;
			rc.right = rcClient.right;
			if(rc.right > rc.left)
				m_offScreenDC.FillSolidRect(&rc, colors[MODCOLOR_BACKSAMPLE]);
		} else
		{
			m_offScreenDC.FillSolidRect(&rect, colors[MODCOLOR_BACKSAMPLE]);
		}
		// Участки петель слегка подкрашены цветом своих меток.
		const auto shadeLoop = [&](SmpLength start, SmpLength end, COLORREF color)
		{
			if(end <= start || end <= smpScrollPos || !sample.HasSampleData())
				return;
			const int left = std::max(SampleToScreen(start), 0), right = std::min(SampleToScreen(end), static_cast<int>(rcClient.right));
			TimelineDraw::Shade(m_offScreenDC, CRect(left, rect.top, right, rect.bottom), 16, color);
		};
		shadeLoop(sample.nLoopStart, sample.nLoopEnd, colors[MODCOLOR_SAMPLE_LOOPMARKER]);
		shadeLoop(sample.nSustainStart, sample.nSustainEnd, colors[MODCOLOR_SAMPLE_SUSTAINMARKER]);
		m_offScreenDC.SelectObject(CMainFrame::penDarkGray);
		if (sample.uFlags[CHN_STEREO])
		{
			m_offScreenDC.MoveTo(0, ymed - yrange / 2);
			m_offScreenDC.LineTo(rcClient.right, ymed - yrange / 2);
			m_offScreenDC.MoveTo(0, ymed + yrange / 2);
			m_offScreenDC.LineTo(rcClient.right, ymed + yrange / 2);
		} else
		{
			m_offScreenDC.MoveTo(0, ymed);
			m_offScreenDC.LineTo(rcClient.right, ymed);
		}
		// Drawing sample
		if(sample.HasSampleData() && yrange && (sample.nLength > 1) && (rect.right > 1))
		{
			// Loop Start/End
			if ((sample.nLoopEnd > smpScrollPos) && (sample.nLoopEnd > sample.nLoopStart))
			{
				int xl = SampleToScreen(sample.nLoopStart);
				if ((xl >= 0) && (xl < rcClient.right))
				{
					m_offScreenDC.MoveTo(xl, rect.top);
					m_offScreenDC.LineTo(xl, rect.bottom);
				}

				xl = SampleToScreen(sample.nLoopEnd);
				if((xl >= 0) && (xl < rcClient.right))
				{
					m_offScreenDC.MoveTo(xl, rect.top);
					m_offScreenDC.LineTo(xl, rect.bottom);
				}
			}
			// Sustain Loop Start/End
			if ((sample.nSustainEnd > smpScrollPos) && (sample.nSustainEnd > sample.nSustainStart))
			{
				m_offScreenDC.SetBkMode(OPAQUE);
				m_offScreenDC.SetBkColor(RGB(0xFF, 0xFF, 0xFF));
				m_offScreenDC.SelectObject(CMainFrame::penHalfDarkGray);
				int xl = SampleToScreen(sample.nSustainStart);
				if ((xl >= 0) && (xl < rcClient.right))
				{
					m_offScreenDC.MoveTo(xl, rect.top);
					m_offScreenDC.LineTo(xl, rect.bottom);
				}

				xl = SampleToScreen(sample.nSustainEnd);
				if ((xl >= 0) && (xl < rcClient.right))
				{
					m_offScreenDC.MoveTo(xl, rect.top);
					m_offScreenDC.LineTo(xl, rect.bottom);
				}
			}
			// Active cue point
			if(IsCuePoint(m_dragItem))
			{
				m_offScreenDC.SetBkMode(TRANSPARENT);
				m_offScreenDC.SelectObject(CMainFrame::penHalfDarkGray);
				int xl = SampleToScreen(sample.cues[CuePointFromItem(m_dragItem)]);
				if((xl >= 0) && (xl < rcClient.right))
				{
					m_offScreenDC.MoveTo(xl, rect.top);
					m_offScreenDC.LineTo(xl, rect.bottom);
				}
			}

			// Drawing Sample Data
			const auto backgroundCol = ~colors[MODCOLOR_SAMPLE];
			if(m_forceRedrawWaveform)
			{
				m_forceRedrawWaveform = false;
				m_waves[0].clear();
				m_waves[1].clear();
				m_waveIsCurve = false;
				m_waveformDC.SelectStockObject(DC_PEN);
				m_waveformDC.FillSolidRect(rect, backgroundCol);
				m_waveformDC.SetDCPenColor(colors[MODCOLOR_SAMPLE]);
				if(m_nZoom == 1 || m_nZoom < 0 || ((!m_nZoom) && (sample.nLength <= (SmpLength)rect.Width())))
				{
					// Draw sample data in 1:1 ratio or higher (zoom in)
					SmpLength len = sample.nLength - smpScrollPos;
					if(sample.uFlags[CHN_16BIT])
					{
						const int16 *psample = sample.sample16() + smpScrollPos * sample.GetNumChannels();
						if(sample.uFlags[CHN_STEREO])
						{
							DrawSampleData1(m_waveformDC, ymed - yrange / 2, rect.right, yrange, len, sample.uFlags, psample, m_waves[0]);
							DrawSampleData1(m_waveformDC, ymed + yrange / 2, rect.right, yrange, len, sample.uFlags, psample + 1, m_waves[1]);
						} else
						{
							DrawSampleData1(m_waveformDC, ymed, rect.right, yrange * 2, len, sample.uFlags, psample, m_waves[0]);
						}
					} else
					{
						const int8 *psample = sample.sample8() + smpScrollPos * sample.GetNumChannels();
						if(sample.uFlags[CHN_STEREO])
						{
							DrawSampleData1(m_waveformDC, ymed - yrange / 2, rect.right, yrange, len, sample.uFlags, psample, m_waves[0]);
							DrawSampleData1(m_waveformDC, ymed + yrange / 2, rect.right, yrange, len, sample.uFlags, psample + 1, m_waves[1]);
						} else
						{
							DrawSampleData1(m_waveformDC, ymed, rect.right, yrange * 2, len, sample.uFlags, psample, m_waves[0]);
						}
					}
				} else
				{
					// Draw zoomed-out saple data
					SmpLength len = sample.nLength;
					int xscroll = 0;
					if(m_nZoom > 0)
					{
						xscroll = smpScrollPos;
						len -= smpScrollPos;
					}
					if(sample.uFlags[CHN_16BIT])
					{
						const int16 *psample = sample.sample16() + xscroll * sample.GetNumChannels();
						if(sample.uFlags[CHN_STEREO])
						{
							DrawSampleData2(m_waveformDC, ymed - yrange / 2, rect.right, yrange, len, sample.uFlags, psample, m_waves[0]);
							DrawSampleData2(m_waveformDC, ymed + yrange / 2, rect.right, yrange, len, sample.uFlags, psample + 1, m_waves[1]);
						} else
						{
							DrawSampleData2(m_waveformDC, ymed, rect.right, yrange * 2, len, sample.uFlags, psample, m_waves[0]);
						}
					} else
					{
						const int8 *psample = sample.sample8() + xscroll * sample.GetNumChannels();
						if(sample.uFlags[CHN_STEREO])
						{
							DrawSampleData2(m_waveformDC, ymed - yrange / 2, rect.right, yrange, len, sample.uFlags, psample, m_waves[0]);
							DrawSampleData2(m_waveformDC, ymed + yrange / 2, rect.right, yrange, len, sample.uFlags, psample + 1, m_waves[1]);
						} else
						{
							DrawSampleData2(m_waveformDC, ymed, rect.right, yrange * 2, len, sample.uFlags, psample, m_waves[0]);
						}
					}
				}
			}
			if(SmoothWave::Available)
			{
				const bool lines = m_nZoom == 1 || m_nZoom < 0 || (!m_nZoom && sample.nLength <= static_cast<SmpLength>(rect.Width()));
				const int saved = m_offScreenDC.SaveDC();
				m_offScreenDC.IntersectClipRect(rect);
				for(const auto &wave : m_waves)
				{
					if(m_waveIsCurve)
						SmoothWave::DrawCurve(m_offScreenDC, wave, HighDPISupport::ScalePixels(1, m_hWnd) + 0.4f, colors[MODCOLOR_SAMPLE]);
					else
						SmoothWave::Draw(m_offScreenDC, 0, wave, lines ? HighDPISupport::ScalePixels(1, m_hWnd) + 0.4f : 1.0f, colors[MODCOLOR_SAMPLE]);
				}
				m_offScreenDC.RestoreDC(saved);
			} else
				m_offScreenDC.TransparentBlt(rect.left, rect.top, rect.Width(), rect.Height(), &m_waveformDC, rect.left, rect.top, rect.Width(), rect.Height(), backgroundCol);
		}
	}

	if(m_gridMode != SampleGridMode::NoGrid && sample.nLength != 0)
	{
		// Draw sample grid
		const double samplesPerSegment = GetGridSegmentSize(sample, sndFile);
		if(samplesPerSegment >= 1.0)
		{
			m_offScreenDC.SetBkColor(TrackerSettings::Instance().rgbCustomColors[MODCOLOR_BACKSAMPLE]);
			m_offScreenDC.SelectObject(CMainFrame::penHalfDarkGray);
			const uint32 leftSegment = std::max(uint32(1), mpt::saturate_round<uint32>(ScreenToSample(rect.left) / samplesPerSegment));
			const uint32 rightSegment = mpt::saturate_round<uint32>(ScreenToSample(rect.right) / samplesPerSegment);
			int lastScreenPos = -1;
			for(uint32 i = leftSegment; i <= rightSegment; i++)
			{
				SmpLength samplePos = mpt::saturate_round<SmpLength>(samplesPerSegment * i);
				if(samplePos >= sample.nLength)
					break;
				int screenPos = SampleToScreen(samplePos);
				if(screenPos <= lastScreenPos)
					continue;
				m_offScreenDC.MoveTo(screenPos, rect.top);
				m_offScreenDC.LineTo(screenPos, rect.bottom);
				lastScreenPos = screenPos + 1;  // Leave at least one empty pixel row between lines, otherwise this makes no sense visually
			}
		}
	}

	DrawPositionMarks();

	BitBlt(pDC->m_hDC, m_rcClient.left, m_rcClient.top, m_rcClient.Width(), m_rcClient.Height(), m_offScreenDC, 0, 0, SRCCOPY);

	if(oldFont)
		m_offScreenDC.SelectObject(oldFont);
	if(oldBrush)
		m_offScreenDC.SelectObject(oldBrush);
	if(oldPen)
		m_offScreenDC.SelectObject(oldPen);
}


void CViewSample::DrawPositionMarks()
{
	const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
	{
		return;
	}
	CRect rect;
	for(auto pos : m_dwNotifyPos) if (pos != Notification::PosInvalid)
	{
		rect.top = m_timelineHeight;
		rect.left = SampleToScreen(pos);
		rect.right = rect.left + 1;
		rect.bottom = m_rcClient.bottom + 1;
		if ((rect.right >= 0) && (rect.right < m_rcClient.right)) m_offScreenDC.InvertRect(&rect);
	}
}


LRESULT CViewSample::OnPlayerNotify(Notification *pnotify)
{
	CModDoc *pModDoc = GetDocument();
	if ((!pnotify) || (!pModDoc)) return 0;
	const bool silent = pnotify->type[Notification::Stop] || pnotify->item != m_nSample;
	const FMOperatorStates states = silent ? FMOperatorStates{} : pnotify->operatorStates;
	if(m_ofm8Editor)
		m_ofm8Editor->SetActivity(silent ? std::array<uint8, 8>{} : pnotify->operatorActivity, states);
	if(m_oplEditor)
		m_oplEditor->SetOperatorStates(states);
	if(m_spareOplEditor)
		m_spareOplEditor->SetOperatorStates({});
	if (pnotify->type[Notification::Stop])
	{
		bool invalidate = false;
		for(auto &pos : m_dwNotifyPos)
		{
			if(pos != Notification::PosInvalid)
			{
				pos = Notification::PosInvalid;
				invalidate = true;
			}
		}
		if(invalidate)
			InvalidateSample(false);
	} else if (pnotify->type[Notification::Sample] && pnotify->item == m_nSample && !IsOPLInstrument())
	{
		if(m_dwNotifyPos != pnotify->pos)
		{
			std::vector<int> columns;
			const auto collect = [&]
			{
				for(const auto pos : m_dwNotifyPos)
				{
					if(pos != Notification::PosInvalid)
						columns.push_back(SampleToScreen(pos));
				}
			};
			DrawPositionMarks();	// Erase old marks...
			collect();
			m_dwNotifyPos = pnotify->pos;

			if(m_nZoom != 0 && TrackerSettings::Instance().m_followSamplePlayCursor != FollowSamplePlayCursor::DoNotFollow)
			{
				// Scroll sample into view if it's not in the visible range
				const CHANNELINDEX previewChannel = GetPreviewChannel();
				if(previewChannel != CHANNELINDEX_INVALID)
				{
					const SmpLength scrollToPos = m_dwNotifyPos[previewChannel];
					const auto screenPos = SampleToScreen(scrollToPos);
					const bool alwaysCenter = (TrackerSettings::Instance().m_followSamplePlayCursor == FollowSamplePlayCursor::FollowCentered);
					if(alwaysCenter || screenPos < m_rcClient.left || screenPos >= m_rcClient.right)
					{
						ScrollTarget target = ScrollTarget::Left;
						if(alwaysCenter)
							target = ScrollTarget::Center;
						else if(GetDocument()->GetSoundFile().m_PlayState.Chn[previewChannel].dwFlags[CHN_PINGPONGFLAG])  // TODO: this should be taken via notification, not directly from player state
							target = ScrollTarget::Right;
						ScrollToSample(scrollToPos, true, target);
					}
				}
			}

			DrawPositionMarks();	// ...and draw new ones
			collect();
			ShowColumns(m_offScreenDC, columns);
		}
	}
	return 0;
}


CHANNELINDEX CViewSample::GetPreviewChannel() const
{
	size_t count = 0;
	CHANNELINDEX channel = CHANNELINDEX_INVALID;
	const auto &playChns = GetDocument()->GetSoundFile().m_PlayState.Chn;
	for(CHANNELINDEX chn = 0; chn < MAX_CHANNELS; chn++)
	{
		if(m_dwNotifyPos[chn] == Notification::PosInvalid)
			continue;

		// Only update based on notes triggered by this view
		if(!playChns[chn].isPreviewNote)
			continue;
		if(!ModCommand::IsNote(playChns[chn].nNewNote) || m_noteChannel[playChns[chn].nNewNote - NOTE_MIN] != chn)
			continue;

		count++;
		if(count > 1)
			return CHANNELINDEX_INVALID;
		channel = chn;
	}
	return channel;
}


bool CViewSample::GetNcButtonRect(UINT button, CRect &rect) const
{
	rect.left = 4;
	rect.top = 3;
	rect.bottom = rect.top + SMP_LEFTBAR_CYBTN;
	if(button >= SMP_LEFTBAR_BUTTONS) return false;
	for(UINT i = 0; i < button; i++)
	{
		if(cLeftBarButtons[i] == ID_SEPARATOR)
			rect.left += SMP_LEFTBAR_CXSEP;
		else
			rect.left += SMP_LEFTBAR_CXBTN + SMP_LEFTBAR_CXSPC;
	}
	if(cLeftBarButtons[button] == ID_SEPARATOR)
	{
		rect.left += SMP_LEFTBAR_CXSEP/2 - 2;
		rect.right = rect.left + 2;
		return false;
	} else
	{
		rect.right = rect.left + SMP_LEFTBAR_CXBTN;
	}
	return true;
}


UINT CViewSample::GetNcButtonAtPoint(CPoint point, CRect *outRect) const
{
	CRect rect, rcWnd;
	UINT button = uint32_max;
	GetWindowRect(&rcWnd);
	for(UINT i = 0; i < SMP_LEFTBAR_BUTTONS; i++)
	{
		if(!(m_NcButtonState[i] & NCBTNS_DISABLED) && GetNcButtonRect(i, rect))
		{
			rect.OffsetRect(rcWnd.left, rcWnd.top);
			if(rect.PtInRect(point))
			{
				button = i;
				break;
			}
		}
	}
	if(outRect)
		*outRect = rect;
	return button;
}


void CViewSample::DrawNcButton(CDC *pDC, UINT nBtn)
{
	CRect rect;
	COLORREF crHi = DarkUI::Color(COLOR_3DHILIGHT);
	COLORREF crDk = DarkUI::Color(COLOR_3DSHADOW);
	COLORREF crFc = DarkUI::Color(COLOR_3DFACE);
	COLORREF c1, c2;

	const bool flat = (TrackerSettings::Instance().patternSetup & PatternSetup::FlatToolbarButtons);
	if(GetNcButtonRect(nBtn, rect))
	{
		DWORD dwStyle = m_NcButtonState[nBtn];
		COLORREF c3, c4;
		int xofs = 0, yofs = 0, nImage = 0;

		c1 = c2 = c3 = c4 = crFc;
		if(!flat)
		{
			c1 = c3 = crHi;
			c2 = crDk;
			c4 = RGB(0,0,0);
		}
		if(dwStyle & (NCBTNS_PUSHED | NCBTNS_CHECKED))
		{
			c1 = crDk;
			c2 = crHi;
			if(!flat)
			{
				c4 = crHi;
				c3 = (dwStyle & NCBTNS_PUSHED) ? RGB(0,0,0) : crDk;
			}
			xofs = yofs = 1;
		} else
		if((dwStyle & NCBTNS_MOUSEOVER) && flat)
		{
			c1 = crHi;
			c2 = crDk;
		}
		switch(cLeftBarButtons[nBtn])
		{
		case ID_SAMPLE_ZOOMUP:		nImage = SIMAGE_ZOOMUP; break;
		case ID_SAMPLE_ZOOMDOWN:	nImage = SIMAGE_ZOOMDOWN; break;
		case ID_SAMPLE_DRAW:		nImage = SIMAGE_DRAW; break;
		case ID_SAMPLE_ADDSILENCE:	nImage = SIMAGE_RESIZE; break;
		case ID_SAMPLE_GRID:		nImage = SIMAGE_GRID; break;
		}
		CRect button = rect;
		button.InflateRect(1, 1);
		if(DarkUI::ToolButton(*pDC, button, !(dwStyle & NCBTNS_DISABLED), (dwStyle & NCBTNS_MOUSEOVER) != 0, (dwStyle & NCBTNS_PUSHED) != 0, (dwStyle & NCBTNS_CHECKED) != 0))
		{
			// Выключенная кнопка бледнее
			::ImageList_DrawEx(CMainFrame::GetMainFrame()->m_SampleIcons.GetSafeHandle(), nImage, *pDC, rect.left + 1, rect.top + 1, 0, 0, CLR_NONE, crFc, (dwStyle & NCBTNS_DISABLED) ? ILD_BLEND50 : ILD_NORMAL);
			return;
		}
		pDC->Draw3dRect(rect.left-1, rect.top-1, SMP_LEFTBAR_CXBTN+2, SMP_LEFTBAR_CYBTN+2, c3, c4);
		pDC->Draw3dRect(rect.left, rect.top, SMP_LEFTBAR_CXBTN, SMP_LEFTBAR_CYBTN, c1, c2);
		rect.DeflateRect(1, 1);
		pDC->FillSolidRect(&rect, crFc);
		rect.left += xofs;
		rect.top += yofs;
		if(dwStyle & NCBTNS_CHECKED)
			CMainFrame::GetMainFrame()->m_SampleIcons.Draw(pDC, SIMAGE_CHECKED, rect.TopLeft(), ILD_NORMAL);
		CMainFrame::GetMainFrame()->m_SampleIcons.Draw(pDC, nImage, rect.TopLeft(), ILD_NORMAL);
	} else
	{
		c1 = c2 = crFc;
		if(flat)
		{
			c1 = crDk;
			c2 = crHi;
		}
		pDC->Draw3dRect(rect.left, rect.top, 2, SMP_LEFTBAR_CYBTN, c1, c2);
	}
}


void CViewSample::OnNcPaint()
{
	RECT rect;

	CModScrollView::OnNcPaint();
	GetWindowRect(&rect);
	// Assumes there is no other non-client items
	rect.bottom = SMP_LEFTBAR_CY;
	rect.right -= rect.left;
	rect.left = 0;
	rect.top = 0;
	if ((rect.left < rect.right) && (rect.top < rect.bottom))
	{
		CDC *pDC = GetWindowDC();
		{
			// Shadow
			auto shadowRect = rect;
			shadowRect.top = shadowRect.bottom - 1;
			pDC->FillSolidRect(&shadowRect, DarkUI::Color(COLOR_BTNSHADOW));
		}
		rect.bottom--;
		if(rect.top < rect.bottom)
			pDC->FillSolidRect(&rect, DarkUI::Color(COLOR_BTNFACE));
		if(rect.top + 2 < rect.bottom)
		{
			for (UINT i=0; i<SMP_LEFTBAR_BUTTONS; i++)
			{
				DrawNcButton(pDC, i);
			}
		}
		ReleaseDC(pDC);
	}
}


void CViewSample::UpdateNcButtonState()
{
	CModDoc *pModDoc = GetDocument();
	CDC *pDC = NULL;

	if (!pModDoc) return;
	for (UINT i=0; i<SMP_LEFTBAR_BUTTONS; i++) if (cLeftBarButtons[i] != ID_SEPARATOR)
	{
		DWORD dwStyle = 0;

		if (m_nBtnMouseOver == i)
		{
			dwStyle |= NCBTNS_MOUSEOVER;
			if(m_dwStatus[SMPSTATUS_NCLBTNDOWN]) dwStyle |= NCBTNS_PUSHED;
		}

		switch(cLeftBarButtons[i])
		{
			case ID_SAMPLE_DRAW:
				if(m_dwStatus[SMPSTATUS_DRAWING]) dwStyle |= NCBTNS_CHECKED;
				if(m_nSample > pModDoc->GetNumSamples() || IsOPLInstrument())
				{
					dwStyle |= NCBTNS_DISABLED;
				}
				break;
			case ID_SAMPLE_ZOOMUP:
			case ID_SAMPLE_ZOOMDOWN:
				// У инструментов чипов лупы меняют размер их редактора.
				break;
			case ID_SAMPLE_GRID:
				if(IsOPLInstrument()) dwStyle |= NCBTNS_DISABLED;
				break;
		}

		if (dwStyle != m_NcButtonState[i])
		{
			m_NcButtonState[i] = dwStyle;
			if (!pDC) pDC = GetWindowDC();
			DrawNcButton(pDC, i);
		}
	}
	if (pDC) ReleaseDC(pDC);
}


///////////////////////////////////////////////////////////////
// CViewSample messages

void CViewSample::OnSize(UINT nType, int cx, int cy)
{
	CModScrollView::OnSize(nType, cx, cy);

	m_offScreenBitmap.DeleteObject();
	m_offScreenDC.DeleteDC();
	m_waveformBitmap.DeleteObject();
	m_waveformDC.DeleteDC();

	if (((nType == SIZE_RESTORED) || (nType == SIZE_MAXIMIZED)) && (cx > 0) && (cy > 0))
	{
		UpdateScrollSize();
	}
}


void CViewSample::OnNcCalcSize(BOOL bCalcValidRects, NCCALCSIZE_PARAMS* lpncsp)
{
	CModScrollView::OnNcCalcSize(bCalcValidRects, lpncsp);
	if (lpncsp)
	{
		lpncsp->rgrc[0].top += SMP_LEFTBAR_CY;
		if (lpncsp->rgrc[0].bottom < lpncsp->rgrc[0].top) lpncsp->rgrc[0].top = lpncsp->rgrc[0].bottom;
	}
}


void CViewSample::ScrollToPosition(int x)    // logical coordinates
{
	CPoint pt;
	// now in device coordinates - limit if out of range
	int xMax = GetScrollLimit(SB_HORZ);
	pt.x = x;
	pt.y = 0;
	if (pt.x < 0)
		pt.x = 0;
	else if (pt.x > xMax)
		pt.x = xMax;
	ScrollToDevicePosition(pt);
}


template<class T>
T CViewSample::GetSampleValueFromPoint(const ModSample &smp, const CPoint &point) const
{
	static_assert(sizeof(T) < sizeof(int));
	const int channelHeight = WaveformHeight() / smp.GetNumChannels();
	const int yPos = point.y - m_drawChannel * channelHeight - m_timelineHeight;

	const int value = std::numeric_limits<T>::max() - (std::numeric_limits<T>::max() - std::numeric_limits<T>::min()) * yPos / channelHeight;
	return mpt::saturate_cast<T>(value);
}


template<class T>
void CViewSample::SetInitialDrawPoint(ModSample &smp, const CPoint &point)
{
	if(const auto waveformHeight = WaveformHeight(); waveformHeight > 0)
		m_drawChannel = (point.y - m_timelineHeight) * smp.GetNumChannels() / waveformHeight;
	else
		m_drawChannel = 0;
	Limit(m_drawChannel, 0, static_cast<int>(smp.GetNumChannels() - 1));

	T *data = static_cast<T *>(smp.samplev()) + m_drawChannel;
	data[m_dwEndDrag * smp.GetNumChannels()] = GetSampleValueFromPoint<T>(smp, point);
}


template<class T>
void CViewSample::SetSampleData(ModSample &smp, const CPoint &point, const SmpLength old)
{
	SmpLength x1 = old, x2 = m_dwEndDrag;
	T *data = static_cast<T *>(smp.samplev()) + m_drawChannel + x1 * smp.GetNumChannels();
	T v1 = *data, v2 = GetSampleValueFromPoint<T>(smp, point);
	if(x1 > x2)
	{
		data -= (x1 - x2) * smp.GetNumChannels();
		std::swap(x1, x2);
		std::swap(v1, v2);
	}

	const uint8 ptrInc = smp.GetNumChannels();
	for(SmpLength length = x2 - x1, remain = length; remain != 0; remain--, data += ptrInc)
	{
		*data = static_cast<T>(v2 + Util::muldivr(v1 - v2, remain, length));
	}
	*data = v2;
}


void CViewSample::OnMouseMove(UINT flags, CPoint point)
{
	CModDoc *pModDoc = GetDocument();

	if(m_nBtnMouseOver < SMP_LEFTBAR_BUTTONS || m_dwStatus[SMPSTATUS_NCLBTNDOWN])
	{
		m_dwStatus.reset(SMPSTATUS_NCLBTNDOWN);
		m_nBtnMouseOver = 0xFFFF;
		UpdateNcButtonState();
		CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
		if (pMainFrm) pMainFrm->SetHelpText(_T(""));
	}
	if(!pModDoc)
		return;
	CSoundFile &sndFile = pModDoc->GetSoundFile();
	if(m_nSample > sndFile.GetNumSamples())
		return;
	auto &sample = sndFile.GetSample(m_nSample);

	if (m_rcClient.PtInRect(point))
	{
		const SmpLength x = ScreenToSample(point.x);
		CString(*fmt)(unsigned int, CString, const SmpLength &) = &mpt::cfmt::dec<SmpLength>;
		if(TrackerSettings::Instance().cursorPositionInHex)
			fmt = &mpt::cfmt::HEX<SmpLength>;
		UpdateIndicator(MPT_CFORMAT("Cursor: {}")(fmt(3, _T(","), x)));

		CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
		if(pMainFrm && !HasSelection())
		{
			// Show cursor position as offset effect if no selection is made.
			if(m_nSample > 0 && sample.HasSampleData() && x < sample.nLength)
			{
				const SmpLength xLow = (x / 0x100) % 0x100;
				const SmpLength xHigh = x / 0x10000;

				const char offsetChar = sndFile.GetModSpecifications().GetEffectLetter(CMD_OFFSET);
				const bool hasHighOffset = (sndFile.GetType() & (MOD_TYPE_S3M | MOD_TYPE_IT | MOD_TYPE_MPT | MOD_TYPE_XM));
				const char highOffsetChar = sndFile.GetModSpecifications().GetEffectLetter(static_cast<ModCommand::COMMAND>(sndFile.GetModSpecifications().HasCommand(CMD_S3MCMDEX) ? CMD_S3MCMDEX : CMD_XFINEPORTAUPDOWN));

				CString s;
				if(xHigh == 0)
					s.Format(_T("Offset: %c%02X"), offsetChar, xLow);
				else if(hasHighOffset && xHigh < 0x10)
					s.Format(_T("Offset: %c%02X, %cA%X"), offsetChar, xLow, highOffsetChar, xHigh);
				else
					s = _T("Beyond offset range");
				pMainFrm->SetInfoText(s);

				double linear;
				SmpLength offset = x * sample.GetNumChannels() + (point.y - m_timelineHeight) * sample.GetNumChannels() / std::max(1, WaveformHeight());
				if(sample.uFlags[CHN_16BIT])
					linear = sample.sample16()[offset] / 32768.0;
				else
					linear = sample.sample8()[offset] / 128.0;
				pMainFrm->SetXInfoText(MPT_TFORMAT("Value At Cursor: {}% / {}")(mpt::tfmt::fix(linear * 100.0, 3), CModDoc::LinearToDecibelsString(std::abs(linear), 1.0)).c_str());
			} else
			{
				pMainFrm->SetInfoText(_T(""));
				pMainFrm->SetXInfoText(_T(""));
			}
		}
	} else
	{
		UpdateIndicator(nullptr);
	}

	if(m_dwStatus[SMPSTATUS_MOUSEDRAG])
	{
		if(!m_dwStatus[SMPSTATUS_MOUSEMOVED] && m_startDragPoint == point)
			return;

		m_dwStatus.set(SMPSTATUS_MOUSEMOVED);
		const SmpLength len = sndFile.GetSample(m_nSample).nLength;
		if(!len)
			return;
		SmpLength old = m_dwEndDrag;
		if(m_nZoom)
		{
			if(point.x < 0)
			{
				CPoint pt;
				pt.x = point.x;
				pt.y = 0;
				if(OnScrollBy(pt))
				{
					UpdateWindow();
				}
				point.x = 0;
			}
			if (point.x > m_rcClient.right)
			{
				CPoint pt;
				pt.x = point.x - m_rcClient.right;
				pt.y = 0;
				if (OnScrollBy(pt))
				{
					UpdateWindow();
				}
				point.x = m_rcClient.right;
			}
		}

		// Note: point.x might have changed in if block above in case we're scrolling.
		SmpLength x;
		const bool dragItemIsInWaveform = (m_dragItem == HitTestItem::SampleData || m_dragItem == HitTestItem::SelectionStart || m_dragItem == HitTestItem::SelectionEnd);
		const bool zoomIn = (m_nZoom < 0 || (m_nZoom == 0 && sample.nLength < static_cast<SmpLength>(m_rcClient.Width())));
		if(m_dwStatus[SMPSTATUS_DRAWING])
		{
			// Do not snap to grid and adjust for mouse-down position when drawing
			x = ScreenToSample(point.x);
		} else if(m_fineDrag && !zoomIn)
		{
			x = m_startDragValue + (point.x - m_startDragPoint.x) / HighDPISupport::ScalePixels(2, m_hWnd);
		} else if(dragItemIsInWaveform && zoomIn)
		{
			// Don't adjust selection to mouse down point when zooming into the sample
			x = SnapToGrid(ScreenToSample(point.x));
		} else
		{
			x = SnapToGrid(ScreenToSample(SampleToScreen(m_startDragValue) + point.x - m_startDragPoint.x));
		}
		
		if((flags & MK_SHIFT) && !m_fineDrag)
		{
			m_fineDrag = true;
			m_startDragPoint = point;
			m_startDragValue = x;
		} else if(!(flags & MK_SHIFT) && (m_fineDrag || m_scrolledSinceLastMouseMove))
		{
			m_fineDrag = false;
			m_startDragPoint = point;
			m_startDragValue = ScreenToSample(point.x);
		}

		const bool moveLoop = (flags & MK_CONTROL);
		bool update = false;
		SmpLength *updateLoopPoint = nullptr;
		const char *updateLoopDesc = nullptr;
		SmpLength loopLength = 0;
		switch(m_dragItem)
		{
		case HitTestItem::SelectionStart:
		case HitTestItem::SelectionEnd:
			{
				// If the selection originated from only one stereo channel, switch to selecting both channels
				// when the cursor crosses into the other channel's half, and switch back if the cursor crosses
				// back into the starting channel's region.
				SampleChannelSelection newChannelSelection = m_startDragChannelSelection;
				if(SampleEdit::IsSingleChannel(sample, m_startDragChannelSelection))
				{
					if(m_startDragChannelSelection != GetChannelFromPoint(point, sample))
						newChannelSelection = SampleChannelSelection::Both;
				}
				if(m_dwEndDrag != x || newChannelSelection != m_channelSelection)
				{
					m_dwEndDrag = x;
					SetCurSel(m_dwBeginDrag, m_dwEndDrag, newChannelSelection);
					update = true;
				}
			}
			break;
		case HitTestItem::LoopStart:
			if(moveLoop)
			{
				updateLoopPoint = &sample.nLoopStart;
				updateLoopDesc = "Move Loop";
				loopLength = sample.nLoopEnd - sample.nLoopStart;
			} else if(x < sample.nLoopEnd)
			{
				updateLoopPoint = &sample.nLoopStart;
				updateLoopDesc = "Set Loop Start";
			}
			break;
		case HitTestItem::LoopEnd:
			if(moveLoop)
			{
				updateLoopPoint = &sample.nLoopStart;
				updateLoopDesc = "Move Loop";
				loopLength = sample.nLoopEnd - sample.nLoopStart;
				x = (x > loopLength) ? x - loopLength : 0;
			} else if(x > sample.nLoopStart)
			{
				updateLoopPoint = &sample.nLoopEnd;
				updateLoopDesc = "Set Loop End";
			}
			break;
		case HitTestItem::SustainStart:
			if(moveLoop)
			{
				updateLoopPoint = &sample.nSustainStart;
				updateLoopDesc = "Move Sustain Loop";
				loopLength = sample.nSustainEnd - sample.nSustainStart;
			} else if(x < sample.nSustainEnd)
			{
				updateLoopPoint = &sample.nSustainStart;
				updateLoopDesc = "Set Sustain Start";
			}
			break;
		case HitTestItem::SustainEnd:
			if(moveLoop)
			{
				updateLoopPoint = &sample.nSustainStart;
				updateLoopDesc = "Move Loop";
				loopLength = sample.nSustainEnd - sample.nSustainStart;
				x = (x > loopLength) ? x - loopLength : 0;
			} else if(x > sample.nSustainStart)
			{
				updateLoopPoint = &sample.nSustainEnd;
				updateLoopDesc = "Set Sustain End";
			}
			break;
		default:
			if(IsCuePoint(m_dragItem))
			{
				int cue = CuePointFromItem(m_dragItem);
				updateLoopPoint = &sample.cues[cue];
				updateLoopDesc ="Set Cue Point";
			}
			break;
		}

		if(loopLength)
			LimitMax(x, sample.nLength - loopLength);

		if(updateLoopPoint && updateLoopDesc && *updateLoopPoint != x)
		{
			if(!m_dragPreparedUndo)
				pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, updateLoopDesc);
			m_dragPreparedUndo = true;
			update = true;
			*updateLoopPoint = x;
			if(loopLength && updateLoopPoint == &sample.nLoopStart)
				sample.nLoopEnd = sample.nLoopStart + loopLength;
			else if(loopLength && updateLoopPoint == &sample.nSustainStart)
				sample.nSustainEnd = sample.nSustainStart + loopLength;
			sample.PrecomputeLoops(sndFile, true);
			SetModified(SampleHint().Info(), true, false);
		}

		if(m_dwStatus[SMPSTATUS_DRAWING] && m_dragItem == HitTestItem::SampleData)
		{
			m_dwEndDrag = x;
			if(m_dwEndDrag < len)
			{
				// Shift = draw horizontal lines
				if(flags & MK_SHIFT)
				{
					if(m_lastDrawPoint.y != -1)
						point.y = m_lastDrawPoint.y;
					m_lastDrawPoint = point;
				} else
				{
					m_lastDrawPoint.SetPoint(-1, -1);
				}

				LimitMax(old, sample.nLength);
				if(sample.GetElementarySampleSize() == 2)
					SetSampleData<int16>(sample, point, old);
				else if(sample.GetElementarySampleSize() == 1)
					SetSampleData<int8>(sample, point, old);

				sample.PrecomputeLoops(sndFile, false);

				InvalidateSample();
				SetModified(SampleHint().Data(), false, true);
			}
		} else if(update)
		{
			UpdateWindow();
		}
	}
	m_scrolledSinceLastMouseMove = false;
}


BOOL CViewSample::OnSetCursor(CWnd *pWnd, UINT nHitTest, UINT message)
{
	// Update mouse cursor if we are close to a selection point
	if(nHitTest == HTCLIENT && (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN))
	{
		CPoint point;
		GetCursorPos(&point);
		ScreenToClient(&point);
		const auto item = PointToItem(point).first;
		if(item != HitTestItem::Nothing && item != HitTestItem::SampleData)
		{
			SetCursor(CMainFrame::curVSplit);
			return TRUE;
		}
	}
	
	return CModScrollView::OnSetCursor(pWnd, nHitTest, message);
}


void CViewSample::OnLButtonDown(UINT flags, CPoint point)
{
	CModDoc *pModDoc = GetDocument();

	if(m_dwStatus[SMPSTATUS_MOUSEDRAG] || (!pModDoc)) return;
	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);

	if (!sample.nLength)
		return;

	m_dwStatus.set(SMPSTATUS_MOUSEDRAG);
	m_dwStatus.reset(SMPSTATUS_MOUSEMOVED);
	SetFocus();
	SetCapture();
	SampleChannelSelection newSelection = m_channelSelection;
	bool oldsel = (m_dwBeginSel != m_dwEndSel);

	// shift + click = update selection
	const auto [item, itemPos] = PointToItem(point);
	if(!m_dwStatus[SMPSTATUS_DRAWING] && (flags & MK_SHIFT) && item == HitTestItem::SampleData)
	{
		oldsel = true;
		m_dwEndDrag = itemPos;

		// Extend single-channel selection into both channels if the shift-clicked point is inside the other channel region
		SampleChannelSelection newChannelSelection = m_channelSelection;
		if(SampleEdit::IsSingleChannel(sample, m_channelSelection))
		{
			if(m_channelSelection != GetChannelFromPoint(point, sample))
				newChannelSelection = SampleChannelSelection::Both;
		}

		SetCurSel(m_dwBeginDrag, m_dwEndDrag, newChannelSelection);
	} else
	{
		m_dragItem = item;
		m_startDragPoint = point;
		m_startDragValue = itemPos;
		m_fineDrag = (flags & MK_SHIFT);
		m_dragPreparedUndo = false;
		m_scrolledSinceLastMouseMove = false;

		switch(m_dragItem)
		{
		case HitTestItem::SampleData:
			m_dwBeginDrag = m_dwEndDrag = ScreenToSample(point.x);
			if(!m_dwStatus[SMPSTATUS_DRAWING])
				m_dragItem = HitTestItem::SelectionEnd;
			m_startDragChannelSelection = newSelection = GetChannelSelectionFromPoint(point, sample);
			oldsel = true;
			break;
		case HitTestItem::SelectionStart:
			m_dwBeginDrag = m_dwEndSel;
			m_dwEndDrag = itemPos;
			if(m_channelSelection == SampleChannelSelection::Both)
				m_startDragChannelSelection = GetChannelSelectionFromPoint(point, sample);
			else
				m_startDragChannelSelection = m_channelSelection;  // Continue dragging just this channel even if mouse is now in the "both channels" area
			break;
		case HitTestItem::SelectionEnd:
			m_dwBeginDrag = m_dwBeginSel;
			m_dwEndDrag = itemPos;
 			if(m_channelSelection == SampleChannelSelection::Both)
 				m_startDragChannelSelection = GetChannelSelectionFromPoint(point, sample);
 			else
				m_startDragChannelSelection = m_channelSelection;  // Continue dragging just this channel even if mouse is now in the "both channels" area
			break;
		default:
			if(IsCuePoint(m_dragItem))
				InvalidateSample(false);
			break;
		}
	}
	if(oldsel || newSelection != m_channelSelection)
		SetCurSel(m_dwBeginDrag, m_dwEndDrag, newSelection);

	// set initial point for sample drawing
	if (m_dwStatus[SMPSTATUS_DRAWING] && m_dragItem == HitTestItem::SampleData)
	{
		m_lastDrawPoint = point;
		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Draw Sample");
		if(sample.GetElementarySampleSize() == 2)
			SetInitialDrawPoint<int16>(sample, point);
		else if(sample.GetElementarySampleSize() == 1)
			SetInitialDrawPoint<int8>(sample, point);

		sndFile.GetSample(m_nSample).PrecomputeLoops(sndFile, false);

		InvalidateSample();
		SetModified(SampleHint().Data(), false, true);
	} else
	{
		// ctrl + click = play from cursor pos
		if((flags & MK_CONTROL) && point.y >= m_timelineHeight)
			PlayNote(NOTE_MIDDLEC, ScreenToSample(point.x));
	}
}


void CViewSample::OnLButtonUp(UINT, CPoint)
{
	if(m_dwStatus[SMPSTATUS_MOUSEDRAG])
	{
		m_dwStatus.reset(SMPSTATUS_MOUSEDRAG);
		ReleaseCapture();
	}
	if(IsCuePoint(m_dragItem))
		InvalidateSample(false);
	m_dragItem = HitTestItem::Nothing;
	m_startDragValue = MAX_SAMPLE_LENGTH;
	m_lastDrawPoint.SetPoint(-1, -1);
}


void CViewSample::OnLButtonDblClk(UINT, CPoint pt)
{
	CModDoc *modDoc = GetDocument();
	if(!modDoc)
		return;

	auto &sample = modDoc->GetSoundFile().GetSample(m_nSample);
	if(pt.y < m_timelineHeight)
	{
		const auto item = PointToItem(pt).first;
		const char *undoName = "";
		CString name;
		SmpLength minVal = 0, maxVal = sample.nLength;
		SmpLength *target = nullptr;
		switch(item)
		{
		case HitTestItem::LoopStart:
			undoName = "Set Loop Start";
			name = _T("Loop Start");
			target = &sample.nLoopStart;
			if(sample.uFlags[CHN_LOOP])
				maxVal = sample.nLoopEnd;
			break;
		case HitTestItem::LoopEnd:
			undoName = "Set Loop End";
			name = _T("Loop End");
			if(sample.uFlags[CHN_LOOP])
				minVal = sample.nLoopStart;
			target = &sample.nLoopEnd;
			break;
		case HitTestItem::SustainStart:
			undoName = "Set Sustain Loop Start";
			name = _T("Sustain Loop Start");
			target = &sample.nSustainStart;
			if(sample.uFlags[CHN_SUSTAINLOOP])
				maxVal = sample.nSustainEnd;
			break;
		case HitTestItem::SustainEnd:
			undoName = "Set Sustain Loop End";
			name = _T("Sustain Loop End");
			target = &sample.nSustainEnd;
			if(sample.uFlags[CHN_SUSTAINLOOP])
				minVal = sample.nSustainStart;
			break;
		default:
			if(IsCuePoint(item))
			{
				undoName = "Set Cue Point";
				name.Format(_T("Cue Point %d"), CuePointFromItem(item) + 1);
				target = &sample.cues[CuePointFromItem(item)];
				maxVal = sample.nLength - 1u;
			}
			break;
		}
		
		if(!target)
			return;

		CInputDlg dlg{this, _T("Enter new position of ") + name, static_cast<int32>(minVal), static_cast<int32>(maxVal), static_cast<int32>(*target)};
		if(dlg.DoModal() == IDOK)
		{
			modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, undoName);
			*target = dlg.resultAsInt;
			switch(item)
			{
			case HitTestItem::LoopStart:
				if(!sample.uFlags[CHN_LOOP] && sample.nLoopEnd <= sample.nLoopStart)
					sample.nLoopEnd = sample.nLength;
				break;
			case HitTestItem::LoopEnd:
				if(!sample.uFlags[CHN_LOOP] && sample.nLoopEnd <= sample.nLoopStart)
					sample.nLoopStart = 0;
				break;
			case HitTestItem::SustainStart:
				if(!sample.uFlags[CHN_SUSTAINLOOP] && sample.nSustainEnd <= sample.nSustainStart)
					sample.nSustainEnd = sample.nLength;
				break;
			case HitTestItem::SustainEnd:
				if(!sample.uFlags[CHN_SUSTAINLOOP] && sample.nSustainEnd <= sample.nSustainStart)
					sample.nSustainStart = 0;
				break;
			default:
				break;
			}
			sample.PrecomputeLoops(modDoc->GetSoundFile());
			SetModified(SampleHint().Info(), true, false);
		}
	} else
	{
		SmpLength len = sample.nLength;
		if(len && !m_dwStatus[SMPSTATUS_DRAWING])
			SetCurSel(0, len, GetChannelSelectionFromPoint(pt, sample));
	}
}


void CViewSample::OnRButtonUp(UINT, CPoint pt)
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc)
	{
		const CSoundFile &sndFile = pModDoc->GetSoundFile();
		const ModSample &sample = sndFile.GetSample(m_nSample);
		HMENU hMenu = ::CreatePopupMenu();
		CInputHandler* ih = CMainFrame::GetInputHandler();
		if(!hMenu)
			return;

		TCHAR s[256];

		if(pt.y < m_timelineHeight)
		{
			const auto item = PointToItem(pt).first;
			if(IsCuePoint(item))
			{
				m_dwMenuParam = CuePointFromItem(item);
				wsprintf(s, _T("&Delete Cue Point %d"), 1 + static_cast<int>(m_dwMenuParam));
				::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_DELETE_CUEPOINT, s);
				::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
			} else
			{
				if(*std::max_element(sample.cues.begin(), sample.cues.end()) >= sample.nLength)
				{
					m_dwMenuParam = ScreenToSample(pt.x);
					wsprintf(s, _T("&Insert Cue Point at %s"), mpt::cfmt::dec(3, _T(","), m_dwMenuParam).GetString());
					::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_INSERT_CUEPOINT, s);
					::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
				}
			}

			auto fmt = TrackerSettings::Instance().sampleEditorTimelineFormat.Get();
			::AppendMenu(hMenu, MF_STRING | (fmt == TimelineFormat::Seconds ? MF_CHECKED : 0), ID_SAMPLE_TIMELINE_SECONDS, _T("&Seconds"));
			::AppendMenu(hMenu, MF_STRING | (fmt == TimelineFormat::Samples ? MF_CHECKED : 0), ID_SAMPLE_TIMELINE_SAMPLES, _T("S&amples"));
			::AppendMenu(hMenu, MF_STRING | (fmt == TimelineFormat::SamplesPow2 ? MF_CHECKED : 0), ID_SAMPLE_TIMELINE_SAMPLES_POW2, _T("Samples (&Power of 2)"));
			ClientToScreen(&pt);
			::TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hWnd, NULL);
			::DestroyMenu(hMenu);
			return;
		}

		if (sample.HasSampleData() && !sample.uFlags[CHN_ADLIB])
		{
			m_menuChannelSelection = GetChannelSelectionFromPoint(pt, sample);
			if(m_dwEndSel >= m_dwBeginSel + 4)
			{
				::AppendMenu(hMenu, MF_STRING | (CanZoomSelection() ? 0 : MF_GRAYED), ID_SAMPLE_ZOOMONSEL, ih->GetKeyTextFromCommand(kcSampleZoomSelection, _T("&Zoom")));
				::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_SETLOOP, _T("Set As &Loop"));
				if (sndFile.GetType() & (MOD_TYPE_IT|MOD_TYPE_MPT))
					::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_SETSUSTAINLOOP, _T("Set As &Sustain Loop"));
				::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_SEND_TO_NEW_SLOT, ih->GetKeyTextFromCommand(kcSampleSendSelectionToNew, _T("Send to &New Sample Slot")));
				::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
			} else
			{
				SmpLength dwPos = ScreenToSample(pt.x);
				CString pos = mpt::cfmt::dec(3, _T(","), dwPos);
				if (dwPos <= sample.nLength)
				{
					//Set loop points
					SmpLength loopEnd = (sample.nLoopEnd > 0) ? sample.nLoopEnd : sample.nLength;
					wsprintf(s, _T("Set &Loop Start to:\t%s"), pos.GetString());
					::AppendMenu(hMenu, MF_STRING | (dwPos + 4 <= loopEnd ? 0 : MF_GRAYED),
						ID_SAMPLE_SETLOOPSTART, s);
					wsprintf(s, _T("Set &Loop End to:\t%s"), pos.GetString());
					::AppendMenu(hMenu, MF_STRING | (dwPos >= sample.nLoopStart + 4 ? 0 : MF_GRAYED),
						ID_SAMPLE_SETLOOPEND, s);
					if(sample.HasPingPongLoop())
						::AppendMenu(hMenu, MF_STRING, ID_CONVERT_PINGPONG_LOOP, ih->GetKeyTextFromCommand(kcSampleConvertPingPongLoop, _T("Convert to Unidirectional Loop")));
					if(sample.HasLoop() && (sndFile.GetType() & (MOD_TYPE_IT | MOD_TYPE_MPT)))
						::AppendMenu(hMenu, MF_STRING, ID_CONVERT_NORMAL_TO_SUSTAIN, ih->GetKeyTextFromCommand(kcSampleConvertNormalLoopToSustain, _T("Convert to Sustain Loop")));

					if (sndFile.GetType() & (MOD_TYPE_IT|MOD_TYPE_MPT))
					{
						//Set sustain loop points
						SmpLength sustainEnd = (sample.nSustainEnd > 0) ? sample.nSustainEnd : sample.nLength;
						::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
						wsprintf(s, _T("Set &Sustain Start to:\t%s"), pos.GetString());
						::AppendMenu(hMenu, MF_STRING | (dwPos + 4 <= sustainEnd ? 0 : MF_GRAYED),
							ID_SAMPLE_SETSUSTAINSTART, s);
						wsprintf(s, _T("Set &Sustain End to:\t%s"), pos.GetString());
						::AppendMenu(hMenu, MF_STRING | (dwPos >= sample.nSustainStart + 4 ? 0 : MF_GRAYED),
							ID_SAMPLE_SETSUSTAINEND, s);
						if(sample.HasPingPongSustainLoop())
							::AppendMenu(hMenu, MF_STRING, ID_CONVERT_PINGPONG_SUSTAIN, ih->GetKeyTextFromCommand(kcSampleConvertPingPongSustain, _T("Convert to Unidirectional Sustain Loop")));
						if(sample.HasSustainLoop())
							::AppendMenu(hMenu, MF_STRING, ID_CONVERT_SUSTAIN_TO_NORMAL, ih->GetKeyTextFromCommand(kcSampleConvertSustainLoopToNormal, _T("Convert to Normal Loop")));
					}

					//if(sndFile.GetModSpecifications().HasVolCommand(VOLCMD_OFFSET))
					{
						// Sample cues
						::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
						HMENU hCueMenu = ::CreatePopupMenu();
						bool hasValidCues = false;
						for(std::size_t i = 0; i < std::size(sample.cues); i++)
						{
							const SmpLength cue = sample.cues[i];
							wsprintf(s, _T("Cue &%d: %s"), 1 + static_cast<int>(i),
								cue < sample.nLength ? mpt::cfmt::dec(3, _T(","), cue).GetString() : _T("unused"));
							::AppendMenu(hCueMenu, MF_STRING, ID_SAMPLE_CUE_1 + i, s);
							if(cue > 0 && cue < sample.nLength) hasValidCues = true;
						}
						wsprintf(s, _T("Set Sample Cu&e to:\t%s"), pos.GetString());
						::AppendMenu(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hCueMenu), s);
						::AppendMenu(hMenu, MF_STRING | (hasValidCues ? 0 : MF_GRAYED), ID_SAMPLE_SLICE, ih->GetKeyTextFromCommand(kcSampleSliceCuePoints, _T("Slice at cue points")));
						if(m_gridMode != SampleGridMode::NoGrid)
							::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_SLICE_GRID, ih->GetKeyTextFromCommand(kcSampleSliceGrid, _T("Slice at grid")));
						if(sndFile.GetModSpecifications().instrumentsMax > 0)
						{
							// Сколько сэмплов выйдет, видно сразу — если считать недолго.
							const TCHAR *names[] = {_T("At &Loud Hits Only"), _T("At &Hits"), _T("At &Quiet Hits Too")};
							HMENU hKitMenu = ::CreatePopupMenu();
							for(int i = 0; i < 3; i++)
							{
								CString text = names[i];
								SmpLength from = 0, to = sample.nLength;
								bool some = true;
								if((HasSelection() ? m_dwEndSel - m_dwBeginSel : sample.nLength) < 4000000)
								{
									const size_t hits = FindSampleHits(i + 1, from, to).size();
									some = hits > 0;
									if(some)
										text.AppendFormat(_T("\t%u"), static_cast<unsigned>(hits + 1));
								}
								::AppendMenu(hKitMenu, MF_STRING | (some ? 0 : MF_GRAYED), ID_SAMPLE_KIT_LOUD + i, text);
							}
							::AppendMenu(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hKitMenu), _T("Turn into an Instrument"));
						}
					}

					::AppendMenu(hMenu, MF_SEPARATOR, 0, _T(""));
					m_dwMenuParam = dwPos;
				}
			}

			if(sample.GetElementarySampleSize() > 1) ::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_8BITCONVERT, ih->GetKeyTextFromCommand(kcSample8Bit, _T("Convert to &8-bit")));
			else ::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_16BITCONVERT, ih->GetKeyTextFromCommand(kcSample8Bit, _T("Convert to &16-bit")));
			if(sample.GetNumChannels() > 1)
			{
				HMENU hMonoMenu = ::CreatePopupMenu();
				::AppendMenu(hMonoMenu, MF_STRING, ID_SAMPLE_MONOCONVERT, ih->GetKeyTextFromCommand(kcSampleMonoMix, _T("&Mix Channels")));
				::AppendMenu(hMonoMenu, MF_STRING, ID_SAMPLE_MONOCONVERT_LEFT, ih->GetKeyTextFromCommand(kcSampleMonoLeft, _T("&Left Channel")));
				::AppendMenu(hMonoMenu, MF_STRING, ID_SAMPLE_MONOCONVERT_RIGHT, ih->GetKeyTextFromCommand(kcSampleMonoRight, _T("&Right Channel")));
				::AppendMenu(hMonoMenu, MF_STRING, ID_SAMPLE_MONOCONVERT_SPLIT, ih->GetKeyTextFromCommand(kcSampleMonoSplit, _T("&Split Sample")));
				::AppendMenu(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hMonoMenu), _T("Convert to &Mono"));
			} else
			{
				::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_STEREOCONVERT, ih->GetKeyTextFromCommand(kcSampleStereo, _T("Convert to Stere&o")));
			}

			// "Trim" menu item is responding differently if there's no selection,
			// but a loop present: "trim around loop point"! (jojo in topic 2258)
			CString trimMenuText = _T("Tr&im");
			bool isGrayed = (!HasSelection() || (m_dwEndSel - m_dwBeginSel < MIN_TRIM_LENGTH)
								|| (m_dwEndSel - m_dwBeginSel == sample.nLength));

			if ((m_dwBeginSel == m_dwEndSel) && (sample.nLoopStart < sample.nLoopEnd))
			{
				// no selection => use loop points
				trimMenuText += _T(" around loop points");
				// Check whether trim menu item can be enabled (loop not too short or long for trimming).
				if( (sample.nLoopEnd <= sample.nLength) &&
					(sample.nLoopEnd - sample.nLoopStart >= MIN_TRIM_LENGTH) &&
					(sample.nLoopEnd - sample.nLoopStart < sample.nLength) )
					isGrayed = false;
			}

			::AppendMenu(hMenu, MF_STRING | (isGrayed ? MF_GRAYED : 0), ID_SAMPLE_TRIM, ih->GetKeyTextFromCommand(kcSampleTrim, trimMenuText));
			if((m_dwBeginSel == 0 && m_dwEndSel != 0) || (m_dwBeginSel < sample.nLength && m_dwEndSel == sample.nLength))
			{
				::AppendMenu(hMenu, MF_STRING, ID_SAMPLE_QUICKFADE, ih->GetKeyTextFromCommand(kcSampleQuickFade, _T("Quick &Fade")));
			}
			::AppendMenu(hMenu, MF_STRING, ID_EDIT_CUT, ih->GetKeyTextFromCommand(kcEditCut, _T("Cu&t")));
			::AppendMenu(hMenu, MF_STRING, ID_EDIT_COPY, ih->GetKeyTextFromCommand(kcEditCopy, _T("&Copy")));
		}

		const UINT clipboardFlag = (IsClipboardFormatAvailable(CF_WAVE) ? 0 : MF_GRAYED);
		CString paste = _T("Paste");
		if(m_menuChannelSelection == SampleChannelSelection::Left)
			paste += _T(" into Left channel");
		else if(m_menuChannelSelection == SampleChannelSelection::Right)
			paste += _T(" into Right channel");
		::AppendMenu(hMenu, MF_STRING | clipboardFlag, ID_EDIT_PASTE, ih->GetKeyTextFromCommand(kcEditPaste, _T("&Paste (Replace)")));
		::AppendMenu(hMenu, MF_STRING | clipboardFlag, ID_EDIT_PUSHFORWARDPASTE, ih->GetKeyTextFromCommand(kcEditPushForwardPaste, paste + _T(" (&Insert)")));
		::AppendMenu(hMenu, MF_STRING | clipboardFlag, ID_EDIT_MIXPASTE, ih->GetKeyTextFromCommand(kcEditMixPaste, _T("Mi&x " + paste)));

		::AppendMenu(hMenu, MF_STRING | (pModDoc->GetSampleUndo().CanUndo(m_nSample) ? 0 : MF_GRAYED), ID_EDIT_UNDO, ih->GetKeyTextFromCommand(kcEditUndo, _T("&Undo ") + mpt::ToCString(pModDoc->GetSoundFile().GetCharsetInternal(), pModDoc->GetSampleUndo().GetUndoName(m_nSample))));
		::AppendMenu(hMenu, MF_STRING | (pModDoc->GetSampleUndo().CanRedo(m_nSample) ? 0 : MF_GRAYED), ID_EDIT_REDO, ih->GetKeyTextFromCommand(kcEditRedo, _T("&Redo ") + mpt::ToCString(pModDoc->GetSoundFile().GetCharsetInternal(), pModDoc->GetSampleUndo().GetRedoName(m_nSample))));

		ClientToScreen(&pt);
		::TrackPopupMenu(hMenu, TPM_LEFTALIGN|TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hWnd, NULL);
		::DestroyMenu(hMenu);
	}
}


void CViewSample::OnNcMouseMove(UINT nHitTest, CPoint point)
{
	const auto button = GetNcButtonAtPoint(point);
	if(button != m_nBtnMouseOver)
	{
		CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
		if(pMainFrm)
		{
			CString strText;
			if(button < SMP_LEFTBAR_BUTTONS && cLeftBarButtons[button] != ID_SEPARATOR)
			{
				strText = LoadResourceString(cLeftBarButtons[button]);
			}
			pMainFrm->SetHelpText(strText);
		}
		m_nBtnMouseOver = button;
		UpdateNcButtonState();
	}
	CModScrollView::OnNcMouseMove(nHitTest, point);
}


void CViewSample::OnNcLButtonDown(UINT uFlags, CPoint point)
{
	if (m_nBtnMouseOver < SMP_LEFTBAR_BUTTONS)
	{
		m_dwStatus.set(SMPSTATUS_NCLBTNDOWN);
		if (cLeftBarButtons[m_nBtnMouseOver] != ID_SEPARATOR)
		{
			PostMessage(WM_COMMAND, cLeftBarButtons[m_nBtnMouseOver]);
			UpdateNcButtonState();
		}
	}
	CModScrollView::OnNcLButtonDown(uFlags, point);
}


void CViewSample::OnNcLButtonUp(UINT uFlags, CPoint point)
{
	if(m_dwStatus[SMPSTATUS_NCLBTNDOWN])
	{
		m_dwStatus.reset(SMPSTATUS_NCLBTNDOWN);
		UpdateNcButtonState();
	}
	CModScrollView::OnNcLButtonUp(uFlags, point);
}


void CViewSample::OnNcLButtonDblClk(UINT uFlags, CPoint point)
{
	OnNcLButtonDown(uFlags, point);
}


LRESULT CViewSample::OnNcHitTest(CPoint point)
{
	CRect rect;
	GetWindowRect(&rect);
	rect.bottom = rect.top + SMP_LEFTBAR_CY;
	if (rect.PtInRect(point))
	{
		return HTBORDER;
	}
	return CModScrollView::OnNcHitTest(point);
}


void CViewSample::OnPrevInstrument()
{
	SendCtrlMessage(CTRLMSG_SMP_PREVINSTRUMENT);
}


void CViewSample::OnNextInstrument()
{
	SendCtrlMessage(CTRLMSG_SMP_NEXTINSTRUMENT);
}


void CViewSample::OnSetLoop()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if ((m_dwEndSel > m_dwBeginSel + 15) && (m_dwEndSel <= sample.nLength))
		{
			if ((sample.nLoopStart != m_dwBeginSel) || (sample.nLoopEnd != m_dwEndSel))
			{
				pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Loop");
				sample.SetLoop(m_dwBeginSel, m_dwEndSel, true, sample.uFlags[CHN_PINGPONGLOOP], sndFile);
				SetModified(SampleHint().Info(), true, false);
			}
		}
	}
}


void CViewSample::OnSetSustainLoop()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if ((m_dwEndSel > m_dwBeginSel + 15) && (m_dwEndSel <= sample.nLength))
		{
			if ((sample.nSustainStart != m_dwBeginSel) || (sample.nSustainEnd != m_dwEndSel))
			{
				pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Sustain Loop");
				sample.SetSustainLoop(m_dwBeginSel, m_dwEndSel, true, sample.uFlags[CHN_PINGPONGSUSTAIN], sndFile);
				SetModified(SampleHint().Info(), true, false);
			}
		}
	}
}


void CViewSample::OnEditSelectAll()
{
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(kcEditSelectAll))
		return;
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		SmpLength len = pModDoc->GetSoundFile().GetSample(m_nSample).nLength;
		if(len)
			SetCurSel(0, len, SampleChannelSelection::Both);
	}
}


void CViewSample::OnEditDelete()
{
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(kcSampleDelete))
		return;
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;

	SampleHint updateHint;
	updateHint.Info().Data();

	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData())
		return;

	LimitMax(m_dwEndSel, sample.nLength);
	if(m_dwBeginSel >= m_dwEndSel ||
		(!SampleEdit::IsSingleChannel(sample, m_channelSelection) && (m_dwEndSel - m_dwBeginSel + 4 >= sample.nLength)))
	{
		if(Reporting::Confirm("Remove this sample?", "Remove Sample", true) != cnfYes)
			return;
		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Delete Sample");
		sndFile.DestroySampleThreadsafe(m_nSample);
		updateHint.Names();
	} else
	{
		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_delete, "Delete Selection", m_dwBeginSel, m_dwEndSel, m_channelSelection);

		CriticalSection cs;
		SampleEdit::RemoveRange(sample, m_dwBeginSel, m_dwEndSel, m_channelSelection, sndFile);
	}
	SetCurSel(0, 0);
	SetModified(updateHint, true, true);
}


void CViewSample::OnEditCut()
{
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(kcEditCut))
		return;
	OnEditCopy();
	OnEditDelete();
}


void CViewSample::OnEditCopy()
{
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(kcEditCopy))
		return;
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	if(pMainFrm == nullptr || GetDocument() == nullptr)
	{
		return;
	}

	const CSoundFile &sndFile = GetDocument()->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);

	if(sample.uFlags[CHN_ADLIB])
	{
		// Тембр остальных чипов в заголовок S3M не влезает
		if(sample.isOPN2 || sample.psg || sample.ofm8 || sample.oplPair || sample.oplExtra != NoOPLVoiceExtra)
		{
			std::ostringstream stream;
			if(!sndFile.SaveITSSample(m_nSample, stream))
				return;
			const std::string data = stream.str();
			Clipboard clipboard(CF_WAVE, data.size());
			if(auto target = clipboard.Get(); target.data())
				std::memcpy(target.data(), data.data(), data.size());
			return;
		}
		// We cannot store an OPL patch in a Wave file...
		Clipboard clipboard(CF_WAVE, sizeof(S3MSampleHeader));
		if(clipboard.IsValid())
		{
			S3MSampleHeader sampleHeader;
			MemsetZero(sampleHeader);
			sampleHeader.ConvertToS3M(sample);
			mpt::String::WriteBuf(mpt::String::nullTerminated, sampleHeader.name) = sndFile.m_szNames[m_nSample];
			mpt::String::WriteBuf(mpt::String::maybeNullTerminated, sampleHeader.reserved2) = mpt::ToCharset(mpt::Charset::UTF8, Version::Current().GetOpenMPTVersionString());
			clipboard = sampleHeader;
		}
		return;
	}

	SmpLength rangeStart = 0, rangeEnd = sample.nLength;
	SampleChannelSelection channelSel = SampleChannelSelection::Both;

	// First things first: Calculate sample size, taking partial selections into account.
	LimitMax(m_dwEndSel, sample.nLength);
	if(HasSelection())
	{
		rangeStart = m_dwBeginSel;
		rangeEnd = m_dwEndSel;
		channelSel = m_channelSelection;
	}

	const bool singleChannel = SampleEdit::IsSingleChannel(sample, channelSel);
	const uint8 writeNumChannels = singleChannel ? uint8(1) : sample.GetNumChannels();
	const SmpLength rangeLength = rangeEnd - rangeStart;
	const size_t sampleDataSize = rangeLength * sample.GetElementarySampleSize() * writeNumChannels;

	// Ok, now calculate size of the resulting WAV file.
	size_t memSize = sizeof(RIFFHeader)                    // RIFF Header
		+ sizeof(RIFFChunk) + sizeof(WAVFormatChunk)       // Sample format
		+ sizeof(RIFFChunk) + ((sampleDataSize + 1) & ~1)  // Sample data
		+ sizeof(RIFFChunk) + sizeof(WAVExtraChunk)        // Sample metadata
		+ MAX_SAMPLENAME + MAX_SAMPLEFILENAME;             // Sample name
	static_assert((sizeof(WAVExtraChunk) % 2u) == 0);
	static_assert((MAX_SAMPLENAME % 2u) == 0);
	static_assert((MAX_SAMPLEFILENAME % 2u) == 0);

	// We want to store some loop metadata as well.
	memSize += sizeof(RIFFChunk) + sizeof(WAVSampleInfoChunk) + 2 * sizeof(WAVSampleLoop);
	// ...and cue points, too.
	memSize += sizeof(RIFFChunk) + sizeof(uint32) + std::size(sample.cues) * sizeof(WAVCuePoint);

	MPT_ASSERT((memSize % 2u) == 0);

	BeginWaitCursor();
	Clipboard clipboard(CF_WAVE, memSize);
	if(auto data = clipboard.Get(); data.data())
	{
		std::pair<mpt::byte_span, mpt::IO::Offset> mf(data, 0);
		mpt::IO::OFile<std::pair<mpt::byte_span, mpt::IO::Offset>> ff(mf);
		WAVSampleWriter file(ff);

		// Write sample format
		file.WriteFormat(sample.GetSampleRate(sndFile.GetType()), sample.GetElementarySampleSize() * 8, writeNumChannels, WAVFormatChunk::fmtPCM);

		// Write sample data
		file.StartChunk(RIFFChunk::iddata);
		
		std::byte *sampleData = data.data() + ff.TellWrite();
		const uint8 selectedChn = SampleEdit::SelectedChannel(channelSel);
		const uint8 srcChannels = sample.GetNumChannels();
		switch(sample.GetElementarySampleSize())
		{
		case 1:
			EncodeSample<SC::EncodeChain<SC::EncodeEndian<mpt::endian::little, uint8>, SC::Convert<uint8, int8>>>(sampleData, rangeLength * (singleChannel ? 1 : srcChannels), 1, sample.sample8() + rangeStart * srcChannels + selectedChn, rangeLength * sample.GetBytesPerSample(), singleChannel ? srcChannels : 1);
			break;
		case 2:
			EncodeSample<SC::EncodeEndian<mpt::endian::little, int16>>(sampleData, rangeLength * (singleChannel ? 1 : srcChannels), 1, sample.sample16() + rangeStart * srcChannels + selectedChn, rangeLength * sample.GetBytesPerSample(), singleChannel ? srcChannels : 1);
			break;
		}
		ff.SeekRelative(sampleDataSize);

		file.WriteLoopInformation(sample, rangeStart, rangeEnd);
		file.WriteCueInformation(sample, rangeStart, rangeEnd);
		file.WriteExtraInformation(sample, sndFile.GetType(), sndFile.GetSampleName(m_nSample));

		mpt::IO::Offset totalSize = file.Finalize();
		MPT_ASSERT(totalSize <= static_cast<mpt::IO::Offset>(memSize));
		MPT_UNUSED_VARIABLE(totalSize);

		clipboard.Close();
	}
	EndWaitCursor();
}


void CViewSample::OnEditPaste()
{
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(kcEditPaste))
		return;
	DoPaste(PasteMode::Replace);
}


void CViewSample::OnEditMixPaste()
{
	CMixSampleDlg::sampleOffset = m_dwMenuParam;
	DoPaste(PasteMode::MixPaste);
}


void CViewSample::OnEditInsertPaste()
{
	m_dwBeginSel = m_dwEndSel = m_dwBeginDrag = m_dwEndDrag = m_dwMenuParam;
	DoPaste(PasteMode::Insert);
}


template<typename Tsrc>
static void MixSampleLoop(SmpLength numSamples, const Tsrc *src, uint8 srcInc, double amplify, int32 *dst, uint8 dstInc)
{
	SC::Convert<int16, Tsrc> conv;  // Mixing 16-bit data into 32-bit accumulation buffer
	while(numSamples--)
	{
		*dst += mpt::saturate_round<int32>(conv(*src) * amplify);
		src += srcInc;
		dst += dstInc;
	}
}


static void MixSampleOnto(const ModSample &sample, SmpLength srcStart, SmpLength srcLen, double amplify, uint8 srcChn, uint8 dstChn, uint8 dstStride, int32 *dst)
{
	uint8 numChannels = sample.GetNumChannels();
	srcLen = std::min(srcLen, sample.nLength - srcStart);
	switch(sample.GetElementarySampleSize())
	{
	case 1:
		MixSampleLoop(srcLen, sample.sample8() + srcStart * numChannels + (srcChn % numChannels), numChannels, amplify / 100.0, dst + dstChn, dstStride);
		break;
	case 2:
		MixSampleLoop(srcLen, sample.sample16() + srcStart * numChannels + (srcChn % numChannels), numChannels, amplify / 100.0, dst + dstChn, dstStride);
		break;
	default:
		MPT_ASSERT_NOTREACHED();
	}
}


void CViewSample::DoPaste(PasteMode pasteMode)
{
	CModDoc *pModDoc = GetDocument();
	BeginWaitCursor();
	Clipboard clipboard(CF_WAVE);
	if(auto data = clipboard.Get(); data.data())
	{
		SmpLength selBegin = 0, selEnd = 0;
		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Paste");

		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		const auto parentIns = pModDoc->GetParentInstrumentWithSameName(m_nSample);

		if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
			pasteMode = PasteMode::Replace;
		// Show mix paste dialog
		if(pasteMode == PasteMode::MixPaste)
		{
			CMixSampleDlg dlg(this, sample.GetSampleRate(sndFile.GetType()));
			if(dlg.DoModal() != IDOK)
			{
				EndWaitCursor();
				return;
			}
		}

		// Save old data for mixpaste
		ModSample oldSample = sample;
		std::string oldSampleName = sndFile.m_szNames[m_nSample];
		mpt::PathString oldSamplePath = sndFile.GetSamplePath(m_nSample);

		if(pasteMode != PasteMode::Replace)
		{
			sample.pData.pSample = nullptr;  // prevent old sample from being deleted.
		}

		FileReader file(data);
		CriticalSection cs;
		bool ok = sndFile.ReadSampleFromFile(m_nSample, file, TrackerSettings::Instance().m_MayNormalizeSamplesOnLoad);
		clipboard.Close();
		if(sample.uFlags[CHN_ADLIB] != oldSample.uFlags[CHN_ADLIB] && pasteMode != PasteMode::Replace)
		{
			// Cannot mix PCM with FM
			pasteMode = PasteMode::Replace;
			oldSample.FreeSample();
		}
		if (!sndFile.m_szNames[m_nSample][0] || pasteMode != PasteMode::Replace)
		{
			sndFile.m_szNames[m_nSample] = oldSampleName;
		}
		if (!sample.filename[0])
		{
			sample.filename = oldSample.filename;
		}

		const bool singleChannel = pasteMode != PasteMode::Replace && SampleEdit::IsSingleChannel(oldSample, m_menuChannelSelection);
		const uint8 targetChn = SampleEdit::SelectedChannel(m_menuChannelSelection);
		if(pasteMode == PasteMode::MixPaste && ok)
		{
			// Mix new sample (stored in the actual sample slot) and old sample (stored in oldSample)
			SmpLength newLength = std::max(oldSample.nLength, mpt::saturate_cast<SmpLength>(CMixSampleDlg::sampleOffset + sample.nLength));
			// When pasting into a single channel, the result keeps the old channel count;
			// otherwise pick the wider of the two samples.
			const uint8 newNumChannels = singleChannel ? oldSample.GetNumChannels() : std::max(oldSample.GetNumChannels(), sample.GetNumChannels());

			// Result is at least 9 bits (when mixing two 8-bit samples), so always enforce 16-bit resolution
			int16 *pNewSample = static_cast<int16 *>(ModSample::AllocateSample(newLength, 2u * newNumChannels));
			if(pNewSample == nullptr)
			{
				cs.Leave();
				ErrorBox(IDS_ERR_OUTOFMEMORY, this);
				ok = false;
			} else
			{
				selBegin = mpt::saturate_cast<SmpLength>(CMixSampleDlg::sampleOffset);
				selEnd = selBegin + sample.nLength;

				static constexpr SmpLength chunkSize = 4096;
				std::vector<int32> mixBuffer;
				const int64 mixOffset = CMixSampleDlg::sampleOffset;
				const uint8 srcChannels = sample.GetNumChannels();

				for(SmpLength pos = 0; pos < newLength; pos += chunkSize)
				{
					const SmpLength chunkLen = std::min(chunkSize, newLength - pos);
					mixBuffer.assign(chunkLen * newNumChannels, 0);

					// Mix old sample
					if(pos < oldSample.nLength)
					{
						SmpLength oldChunk = std::min(chunkLen, oldSample.nLength - pos);
						for(uint8 chn = 0; chn < newNumChannels; chn++)
							MixSampleOnto(oldSample, pos, oldChunk, CMixSampleDlg::amplifyOriginal, chn, chn, newNumChannels, mixBuffer.data());
					}

					// Mix pasted sample
					if(pos + chunkLen > mixOffset && pos < mixOffset + sample.nLength)
					{
						SmpLength srcStart = static_cast<SmpLength>(std::max(static_cast<int64>(pos), mixOffset) - mixOffset);
						SmpLength dstStart = static_cast<SmpLength>(std::max(mixOffset, static_cast<int64>(pos)) - pos);
						SmpLength srcChunk = std::min(chunkLen - dstStart, sample.nLength - srcStart);
						int32 *chunkDst = mixBuffer.data() + dstStart * newNumChannels;

						if(singleChannel)
						{
							for(uint8 srcChn = 0; srcChn < srcChannels; srcChn++)
								MixSampleOnto(sample, srcStart, srcChunk, CMixSampleDlg::amplifyMix / static_cast<int>(srcChannels), srcChn, targetChn, newNumChannels, chunkDst);
						} else
						{
							for(uint8 chn = 0; chn < newNumChannels; chn++)
								MixSampleOnto(sample, srcStart, srcChunk, CMixSampleDlg::amplifyMix, chn, chn, newNumChannels, chunkDst);
						}
					}

					int16 *out = pNewSample + pos * newNumChannels;
					for(SmpLength i = 0; i < chunkLen * newNumChannels; i++)
						out[i] = mpt::saturate_cast<int16>(mixBuffer[i]);
				}

				sndFile.DestroySample(m_nSample);
				sample = oldSample;
				sample.uFlags.set(CHN_16BIT);
				sample.uFlags.set(CHN_STEREO, newNumChannels == 2);
				sample.ReplaceWaveform(pNewSample, newLength, sndFile);
			}
		} else if(pasteMode == PasteMode::Insert && ok)
		{
			// Insert / replace selection
			SmpLength oldLength = oldSample.nLength;
			SmpLength selLength = m_dwEndSel - m_dwBeginSel;
			if(HasSelection())
			{
				// Replace selection with pasted data
				if(selLength >= sample.nLength)
					ok = true;
				else
					ok = SampleEdit::InsertSilence(oldSample, sample.nLength - selLength, m_dwBeginSel, singleChannel ? m_menuChannelSelection : SampleChannelSelection::Both, sndFile) > oldLength;
			} else
			{
				m_dwBeginSel = m_dwBeginDrag;
				ok = SampleEdit::InsertSilence(oldSample, sample.nLength, m_dwBeginSel, singleChannel ? m_menuChannelSelection : SampleChannelSelection::Both, sndFile) > oldLength;
			}
			if(ok && !singleChannel && sample.GetNumChannels() > oldSample.GetNumChannels())
			{
				// Keep channel configuration with higher channel count
				ok = ctrlSmp::ConvertToStereo(oldSample, sndFile);
			}
			if(ok && sample.GetElementarySampleSize() > oldSample.GetElementarySampleSize())
			{
				// Keep higher bit depth of the two samples
				ok = SampleEdit::ConvertTo16Bit(oldSample, sndFile);
			}
			if(ok)
			{
				selBegin = m_dwBeginSel;
				selEnd = selBegin + sample.nLength;
				uint8 numChannels = oldSample.GetNumChannels();
				SmpLength offset = m_dwBeginSel * numChannels;
				if(singleChannel)
				{
					// Paste into a single channel, mixing stereo source to mono
					uint8 srcChannels = sample.GetNumChannels();
					if(oldSample.GetElementarySampleSize() == 2)
					{
						SC::Convert<int16, int16> conv16;
						SC::Convert<int16, int8> conv8;
						int16 *dst = oldSample.sample16() + offset + targetChn;
						for(SmpLength i = 0; i < sample.nLength; i++, dst += numChannels)
						{
							int32 mix = 0;
							for(uint8 srcChn = 0; srcChn < srcChannels; srcChn++)
							{
								if(sample.GetElementarySampleSize() == 2)
									mix += conv16(sample.sample16()[i * srcChannels + srcChn]);
								else
									mix += conv8(sample.sample8()[i * srcChannels + srcChn]);
							}
							*dst = mpt::saturate_cast<int16>(mix / static_cast<int>(srcChannels));
						}
					} else
					{
						SC::Convert<int8, int8> conv8;
						int8 *dst = oldSample.sample8() + offset + targetChn;
						for(SmpLength i = 0; i < sample.nLength; i++, dst += numChannels)
						{
							int32 mix = 0;
							for(uint8 srcChn = 0; srcChn < srcChannels; srcChn++)
								mix += conv8(sample.sample8()[i * srcChannels + srcChn]);
							*dst = mpt::saturate_cast<int8>(mix / static_cast<int>(srcChannels));
						}
					}
				} else
				{
					for(uint8 chn = 0; chn < numChannels; chn++)
					{
						uint8 newChn = chn % sample.GetNumChannels();
						if(oldSample.GetElementarySampleSize() == 1 && sample.GetElementarySampleSize() == 1)
						{
							CopySample(oldSample.sample8() + offset + chn, sample.nLength, numChannels, sample.sample8() + newChn, sample.GetSampleSizeInBytes(), sample.GetNumChannels(), SC::Convert<int8, int8>());
						} else if(oldSample.GetElementarySampleSize() == 2 && sample.GetElementarySampleSize() == 1)
						{
							CopySample(oldSample.sample16() + offset + chn, sample.nLength, numChannels, sample.sample8() + newChn, sample.GetSampleSizeInBytes(), sample.GetNumChannels(), SC::Convert<int16, int8>());
						} else if(oldSample.GetElementarySampleSize() == 2 && sample.GetElementarySampleSize() == 2)
						{
							CopySample(oldSample.sample16() + offset + chn, sample.nLength, numChannels, sample.sample16() + newChn, sample.GetSampleSizeInBytes(), sample.GetNumChannels(), SC::Convert<int16, int16>());
						} else
						{
							MPT_ASSERT_NOTREACHED();
						}
					}
				}
			} else
			{
				ErrorBox(IDS_ERR_OUTOFMEMORY, this);
			}
			sndFile.DestroySample(m_nSample);
			sample = oldSample;
		}

		if(ok)
		{
			SetCurSel(selBegin, selEnd, singleChannel ? m_menuChannelSelection : SampleChannelSelection::Both);
			sample.PrecomputeLoops(sndFile, true);
			cs.Leave();
			SetModified(SampleHint().Info().Data().Names(), true, false);
			if(pasteMode == PasteMode::Replace)
			{
				sndFile.ResetSamplePath(m_nSample);

				if(parentIns <= sndFile.GetNumInstruments())
				{
					if(auto instr = sndFile.Instruments[parentIns]; instr != nullptr)
					{
						pModDoc->GetInstrumentUndo().PrepareUndo(parentIns, "Set Name");
						instr->name = sndFile.m_szNames[m_nSample];
						pModDoc->UpdateAllViews(this, InstrumentHint(parentIns).Names(), this);
					}
				}
			} else
			{
				sndFile.SetSamplePath(m_nSample, std::move(oldSamplePath));
			}
		} else
		{
			if(pasteMode == PasteMode::MixPaste)
				ModSample::FreeSample(oldSample.samplev());
			pModDoc->GetSampleUndo().Undo(m_nSample);
			sndFile.m_szNames[m_nSample] = oldSampleName;
		}
	}
	EndWaitCursor();
}


void CViewSample::OnEditUndo()
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc == nullptr) return;
	if(pModDoc->GetSampleUndo().Undo(m_nSample))
	{
		SetModified(SampleHint().Info().Data().Names(), true, false);
	}
}


void CViewSample::OnEditRedo()
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc == nullptr) return;
	if(pModDoc->GetSampleUndo().Redo(m_nSample))
	{
		SetModified(SampleHint().Info().Data().Names(), true, false);
	}
}


void CViewSample::On8BitConvert()
{
	Convert8Bit(CInputHandler::ShiftPressed());
}


void CViewSample::Convert8Bit(bool allSamples)
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;

	if(allSamples && Reporting::Confirm(_T("This will convert all samples to 8-bit. Continue?"), _T("8-Bit Conversion")) == cnfNo)
		return;

	BeginWaitCursor();
	CSoundFile &sndFile = pModDoc->GetSoundFile();
	SAMPLEINDEX minSample = m_nSample, maxSample = m_nSample;
	if(allSamples)
	{
		minSample = 1;
		maxSample = sndFile.GetNumSamples();
	}
	for(SAMPLEINDEX smp = minSample; smp <= maxSample; smp++)
	{
		ModSample &sample = sndFile.GetSample(smp);
		if(sample.uFlags[CHN_16BIT] && !sample.uFlags[CHN_ADLIB] && sample.HasSampleData())
		{
			MPT_ASSERT(sample.GetElementarySampleSize() == 2);
			pModDoc->GetSampleUndo().PrepareUndo(smp, sundo_replace, "8-Bit Conversion");

			CriticalSection cs;
			SampleEdit::ConvertTo8Bit(sample, sndFile);
			cs.Leave();

			SetModified(smp, SampleHint().Info().Data(), smp == m_nSample, true);
		}
	}
	EndWaitCursor();
}


void CViewSample::On16BitConvert()
{
	CModDoc *pModDoc = GetDocument();
	BeginWaitCursor();
	if ((pModDoc) && (m_nSample <= pModDoc->GetNumSamples()))
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if(!sample.uFlags[CHN_16BIT] && !sample.uFlags[CHN_ADLIB] && sample.HasSampleData())
		{
			MPT_ASSERT(sample.GetElementarySampleSize() == 1);
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "16-Bit Conversion");
			if(!SampleEdit::ConvertTo16Bit(sample, sndFile))
			{
				pModDoc->GetSampleUndo().RemoveLastUndoStep(m_nSample);
			} else
			{
				SetModified(SampleHint().Info().Data(), true, true);
			}
		}
	}
	EndWaitCursor();
}


void CViewSample::OnMonoConvert(ctrlSmp::StereoToMonoMode convert)
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc == nullptr || m_nSample > pModDoc->GetNumSamples())
		return;

	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(sample.uFlags[CHN_ADLIB] || !sample.HasSampleData() || sample.GetNumChannels() != 2)
		return;

	BeginWaitCursor();
	bool success = false;
	if(sample.GetNumChannels() > 1)
	{
		SAMPLEINDEX rightSmp = SAMPLEINDEX_INVALID;
		if(convert == ctrlSmp::splitSample)
		{
			// Split sample into two slots
			rightSmp = pModDoc->InsertSample();
			if(rightSmp == SAMPLEINDEX_INVALID)
			{
				EndWaitCursor();
				return;
			}
		}

		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Mono Conversion");

		if(convert == ctrlSmp::splitSample)
		{
			ModSample &right = sndFile.GetSample(rightSmp);
			success = ctrlSmp::SplitStereo(sample, sample, right, sndFile);

			// Try to create a new instrument as well which maps to the right sample.
			if(success)
			{
				INSTRUMENTINDEX ins = pModDoc->FindSampleParent(m_nSample);
				if(ins != INSTRUMENTINDEX_INVALID)
				{
					INSTRUMENTINDEX rightIns = pModDoc->InsertInstrument(0, ins);
					if(rightIns != INSTRUMENTINDEX_INVALID)
					{
						for(auto &smp : sndFile.Instruments[rightIns]->Keyboard)
						{
							if(smp == m_nSample)
								smp = rightSmp;
						}
					}
					pModDoc->UpdateAllViews(this, InstrumentHint(rightIns).Info().Envelope().Names(), this);
				}

				// Finally, adjust sample panning
				if(sndFile.GetType() & (MOD_TYPE_IT | MOD_TYPE_MPT | MOD_TYPE_XM))
				{
					sample.uFlags.set(CHN_PANNING);
					sample.nPan = 0;
					right.uFlags.set(CHN_PANNING);
					right.nPan = 256;
				}
				pModDoc->UpdateAllViews(this, SampleHint(rightSmp).Info().Data().Names(), this);
			}
		} else
		{
			success = ctrlSmp::ConvertToMono(sample, sndFile, convert);
		}
	}

	if(success)
		SetModified(SampleHint().Info().Data().Names(), true, true);
	else
		pModDoc->GetSampleUndo().RemoveLastUndoStep(m_nSample);

	EndWaitCursor();
}


void CViewSample::OnStereoConvert()
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc == nullptr || m_nSample > pModDoc->GetNumSamples())
		return;
	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(sample.uFlags[CHN_ADLIB] || !sample.HasSampleData() || sample.GetNumChannels() != 1)
		return;

	BeginWaitCursor();
	pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Stereo Conversion");
	if(ctrlSmp::ConvertToStereo(sample, sndFile))
		SetModified(SampleHint().Info().Data().Names(), true, true);
	else
		pModDoc->GetSampleUndo().RemoveLastUndoStep(m_nSample);
	EndWaitCursor();
}


void CViewSample::OnSendSelectionToNewSlot()
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	CSoundFile &sndFile = modDoc->GetSoundFile();
	const ModSample &sourceSmp = sndFile.GetSample(m_nSample);
	LimitMax(m_dwBeginSel, sourceSmp.nLength);
	LimitMax(m_dwEndSel, sourceSmp.nLength);
	if(!sourceSmp.HasSampleData() || sourceSmp.uFlags[CHN_ADLIB] || !HasSelection())
		return;

	const SAMPLEINDEX newSample = modDoc->InsertSample();
	if(newSample == SAMPLEINDEX_INVALID)
		return;

	CriticalSection cs;
	modDoc->GetSampleUndo().PrepareUndo(newSample, sundo_replace, "Send Selection to New Sample Slot");
	ModSample &targetSmp = sndFile.GetSample(newSample);
	targetSmp = sourceSmp;
	targetSmp.nLoopStart = targetSmp.nLoopEnd = 0;
	targetSmp.nSustainStart = targetSmp.nSustainEnd = 0;
	targetSmp.uFlags.reset(CHN_LOOP | CHN_SUSTAINLOOP | CHN_PINGPONGLOOP | CHN_PINGPONGSUSTAIN | SMP_KEEPONDISK);
	targetSmp.RemoveAllCuePoints();
	if(!targetSmp.CopyWaveform(sourceSmp, m_dwBeginSel, m_dwEndSel))
	{
		targetSmp.pData.pSample = nullptr;
		targetSmp.nLength = 0;
	}
	targetSmp.PrecomputeLoops(sndFile, false);
	sndFile.m_szNames[newSample] = sndFile.m_szNames[m_nSample];
	cs.Leave();
	modDoc->SetModified();
	modDoc->UpdateAllViews(nullptr, SampleHint(newSample).Info().Data().Names());
}


void CViewSample::TrimSample(bool trimToLoopEnd)
{
	CModDoc *pModDoc = GetDocument();
	//nothing loaded or invalid sample slot.
	if(!pModDoc || m_nSample > pModDoc->GetNumSamples() || IsOPLInstrument()) return;

	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);

	if(trimToLoopEnd)
	{
		m_dwBeginSel = 0;
		m_dwEndSel = sample.nLoopEnd;
	} else if(m_dwBeginSel == m_dwEndSel)
	{
		// Trim around loop points if there's no selection
		m_dwBeginSel = sample.nLoopStart;
		m_dwEndSel = sample.nLoopEnd;
	}

	if (m_dwBeginSel >= m_dwEndSel) return; // invalid selection

	BeginWaitCursor();
	SmpLength nStart = m_dwBeginSel;
	SmpLength nEnd = m_dwEndSel - m_dwBeginSel;

	if(sample.HasSampleData() && (nStart + nEnd <= sample.nLength) && (nEnd >= MIN_TRIM_LENGTH))
	{
		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Trim");

		CriticalSection cs;

		// Note: Sample is overwritten in-place! Unused data is not deallocated!
		memmove(sample.sampleb(), sample.sampleb() + nStart * sample.GetBytesPerSample(), nEnd * sample.GetBytesPerSample());

		for(SmpLength &point : SampleEdit::GetCuesAndLoops(sample))
		{
			if(point >= nStart)
				point -= nStart;
			else
				point = sample.nLength;
		}
		sample.nLength = nEnd;
		sample.PrecomputeLoops(sndFile);
		cs.Leave();

		SetCurSel(0, 0);
		SetModified(SampleHint().Info().Data(), true, true);
	}
	EndWaitCursor();
}


void CViewSample::OnChar(UINT /*nChar*/, UINT, UINT /*nFlags*/)
{
}


void CViewSample::PlayNote(ModCommand::NOTE note, const SmpLength nStartPos, int volume)
{
	CMainFrame *pMainFrm = CMainFrame::GetMainFrame();
	CModDoc *pModDoc = GetDocument();
	if ((pModDoc) && (pMainFrm))
	{
		if (note >= NOTE_MIN_SPECIAL)
		{
			pModDoc->NoteOff(0, (note == NOTE_NOTECUT));
		} else
		{
			if(m_dwStatus[SMPSTATUS_KEYDOWN])
				pModDoc->NoteOff(note, true, INSTRUMENTINDEX_INVALID, m_noteChannel[note - NOTE_MIN]);
			else
				pModDoc->NoteOff(0, true);

			const CSoundFile &sndFile = pModDoc->GetSoundFile();
			const ModSample &sample = sndFile.GetSample(m_nSample);

			SmpLength loopstart = m_dwBeginSel, loopend = m_dwEndSel;
			// If selection is too small -> no loop
			if((m_nZoom >= 0 && loopend - loopstart < (SmpLength)(4 << m_nZoom))
				|| (m_nZoom < 0 && loopend - loopstart < 4)
				|| (loopstart >= sample.nLength))
			{
				loopend = loopstart = 0;
			}

			PlayNoteParam params = PlayNoteParam(note).Sample(m_nSample).Volume(volume).LoopStart(loopstart).LoopEnd(loopend).Offset(nStartPos);
			if(loopend > loopstart && SampleEdit::IsSingleChannel(sample, m_channelSelection))
				params.Panning(SampleEdit::SelectedChannel(m_channelSelection) * 256);
			pModDoc->PlayNote(params, &m_noteChannel);

			m_dwStatus.set(SMPSTATUS_KEYDOWN);

			uint32 freq = sndFile.GetFreqFromPeriod(sndFile.GetPeriodFromNote(note + (sndFile.GetType() == MOD_TYPE_XM ? sample.RelativeTone : 0), sample.nFineTune, sample.nC5Speed), sample.nC5Speed, 0);

			pMainFrm->SetInfoText(MPT_CFORMAT("{} ({}.{} Hz)")(
				mpt::ToCString(sndFile.GetNoteName((ModCommand::NOTE)note)),
				freq >> FREQ_FRACBITS,
				mpt::cfmt::dec0<2>(Util::muldiv(freq & ((1 << FREQ_FRACBITS) - 1), 100, 1 << FREQ_FRACBITS))));
		}
	}
}


void CViewSample::NoteOff(ModCommand::NOTE note)
{
	CSoundFile &sndFile = GetDocument()->GetSoundFile();
	ModChannel &chn = sndFile.m_PlayState.Chn[m_noteChannel[note - NOTE_MIN]];
	sndFile.KeyOff(chn);
	chn.dwFlags.set(CHN_NOTEFADE);
	m_noteChannel[note - NOTE_MIN] = CHANNELINDEX_INVALID;
}


// Drop files from Windows
void CViewSample::OnDropFiles(HDROP hDropInfo)
{
	const UINT nFiles = ::DragQueryFile(hDropInfo, (UINT)-1, NULL, 0);
	CMainFrame::GetMainFrame()->SetForegroundWindow();
	for(UINT f = 0; f < nFiles; f++)
	{
		UINT size = ::DragQueryFile(hDropInfo, f, nullptr, 0) + 1;
		std::vector<TCHAR> fileName(size, _T('\0'));
		if(::DragQueryFile(hDropInfo, f, fileName.data(), size))
		{
			const mpt::PathString file = mpt::PathString::FromNative(fileName.data());
			if(SendCtrlMessage(CTRLMSG_SMP_OPENFILE, (LPARAM)&file) && f < nFiles - 1)
			{
				// Insert more sample slots
				if(!SendCtrlMessage(CTRLMSG_SMP_NEWSAMPLE))
					break;
			}
		}
	}
	::DragFinish(hDropInfo);
}


void CViewSample::OnZoomOnSel()
{
	int zoom = 0;
	SmpLength selLength = (m_dwEndSel - m_dwBeginSel);
	if (selLength > 0 && m_rcClient.right > 0)
	{
		zoom = GetZoomLevel(selLength);
		if(zoom < 0)
		{
			zoom++;
			if(zoom >= -1)
				zoom = 1;
			else if(zoom < MIN_ZOOM)
				zoom = MIN_ZOOM;
		} else if(zoom > MAX_ZOOM)
		{
			zoom = 0;
		}
	}

	if(zoom)
	{
		SetZoom(zoom, m_dwBeginSel + selLength / 2);
	}
	SendCtrlMessage(CTRLMSG_SMP_SETZOOM, zoom);
}


SmpLength CViewSample::ScrollPosToSamplePos(int nZoom) const
{
	if(nZoom < 0)
		return m_nScrollPosX;
	else if(nZoom > 0)
		return m_nScrollPosX << (nZoom - 1);
	else
		return 0;
}


void CViewSample::OnSetLoopStart()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		SmpLength loopEnd = (sample.nLoopEnd > 0) ? sample.nLoopEnd : sample.nLength;
		if ((m_dwMenuParam + 4 <= loopEnd) && (sample.nLoopStart != m_dwMenuParam))
		{
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Loop Start");
			sample.SetLoop(m_dwMenuParam, loopEnd, true, sample.uFlags[CHN_PINGPONGLOOP], sndFile);
			SetModified(SampleHint().Info(), true, false);
		}
	}
}


void CViewSample::OnSetLoopEnd()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if ((m_dwMenuParam >= sample.nLoopStart + 4) && (sample.nLoopEnd != m_dwMenuParam))
		{
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Loop End");
			sample.SetLoop(sample.nLoopStart, m_dwMenuParam, true, sample.uFlags[CHN_PINGPONGLOOP], sndFile);
			SetModified(SampleHint().Info(), true, false);
		}
	}
}


void CViewSample::OnConvertPingPongLoop()
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if(!sample.HasPingPongLoop())
			return;

		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Convert Bidi Loop");
		if(SampleEdit::ConvertPingPongLoop(sample, sndFile, false))
			SetModified(SampleHint().Info().Data(), true, true);
		else
			pModDoc->GetSampleUndo().RemoveLastUndoStep(m_nSample);
	}
}


void CViewSample::OnConvertNormalLoopToSustain()
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;
	
	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasLoop())
		return;
	pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Convert Normal Loop To Sustain");
	const auto origStart = sample.nLoopStart, origEnd = sample.nLoopEnd;
	const bool origPingPong = sample.uFlags[CHN_PINGPONGLOOP];
	// Swap them
	if(sample.HasSustainLoop())
		sample.SetLoop(sample.nSustainStart, sample.nSustainEnd, true, sample.uFlags[CHN_PINGPONGSUSTAIN], sndFile);
	else
		sample.uFlags.reset(CHN_LOOP | CHN_PINGPONGLOOP);
	sample.SetSustainLoop(origStart, origEnd, true, origPingPong, sndFile);
	SetModified(SampleHint().Info().Data(), true, true);
}


void CViewSample::OnSetSustainStart()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		SmpLength sustainEnd = (sample.nSustainEnd > 0) ? sample.nSustainEnd : sample.nLength;
		if ((m_dwMenuParam + 4 <= sustainEnd) && (sample.nSustainStart != m_dwMenuParam))
		{
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Sustain Start");
			sample.SetSustainLoop(m_dwMenuParam, sustainEnd, true, sample.uFlags[CHN_PINGPONGSUSTAIN], sndFile);
			SetModified(SampleHint().Info(), true, false);
		}
	}
}


void CViewSample::OnSetSustainEnd()
{
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if ((m_dwMenuParam >= sample.nSustainStart + 4) && (sample.nSustainEnd != m_dwMenuParam))
		{
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Sustain End");
			sample.SetSustainLoop(sample.nSustainStart, m_dwMenuParam, true, sample.uFlags[CHN_PINGPONGSUSTAIN], sndFile);
			SetModified(SampleHint().Info(), true, false);
		}
	}
}


void CViewSample::OnConvertPingPongSustain()
{
	CModDoc *pModDoc = GetDocument();
	if(pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);
		if(!sample.HasPingPongSustainLoop())
			return;

		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Convert Bidi Sustain Loop");
		if(SampleEdit::ConvertPingPongLoop(sample, sndFile, true))
			SetModified(SampleHint().Info().Data(), true, true);
		else
			pModDoc->GetSampleUndo().RemoveLastUndoStep(m_nSample);
	}
}


void CViewSample::OnConvertSustainLoopToNormal()
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return;

	CSoundFile &sndFile = pModDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSustainLoop())
		return;
	pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Convert Sustain Loop To Normal");
	const auto origStart = sample.nSustainStart, origEnd = sample.nSustainEnd;
	const bool origPingPong = sample.uFlags[CHN_PINGPONGSUSTAIN];
	// Swap them
	if(sample.HasLoop())
		sample.SetSustainLoop(sample.nLoopStart, sample.nLoopEnd, true, sample.uFlags[CHN_PINGPONGLOOP], sndFile);
	else
		sample.uFlags.reset(CHN_SUSTAINLOOP | CHN_PINGPONGSUSTAIN);
	sample.SetLoop(origStart, origEnd, true, origPingPong, sndFile);
	SetModified(SampleHint().Info().Data(), true, true);
}


void CViewSample::OnSetCuePoint(UINT nID)
{
	nID -= ID_SAMPLE_CUE_1;
	CModDoc *pModDoc = GetDocument();
	if (pModDoc)
	{
		CSoundFile &sndFile = pModDoc->GetSoundFile();
		ModSample &sample = sndFile.GetSample(m_nSample);

		pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Cue Point");
		sample.cues[nID] = m_dwMenuParam;
		SetModified(SampleHint().Info(), true, false);
	}
}


void CViewSample::OnZoomUp()
{
	DoZoom(1);
}


void CViewSample::OnZoomDown()
{
	DoZoom(-1);
}


void CViewSample::OnDrawingToggle()
{
	const CModDoc *pModDoc = GetDocument();
	if(!pModDoc) return;
	const CSoundFile &sndFile = pModDoc->GetSoundFile();

	const ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData())
	{
		OnAddSilence();
		if(!sample.HasSampleData())
		{
			return;
		}
	}

	m_dwStatus.flip(SMPSTATUS_DRAWING);
	UpdateNcButtonState();
}


void CViewSample::OnAddSilence()
{
	CModDoc *pModDoc = GetDocument();
	if (!pModDoc) return;
	CSoundFile &sndFile = pModDoc->GetSoundFile();

	ModSample &sample = sndFile.GetSample(m_nSample);

	const SmpLength oldLength = IsOPLInstrument() ? 0 : sample.nLength;

	AddSilenceDlg dlg(this, oldLength, sample.GetSampleRate(sndFile.GetType()), sndFile.SupportsOPL());
	if (dlg.DoModal() != IDOK) return;

	if(dlg.m_editOption == AddSilenceDlg::kOPLInstrument)
	{
		SendCtrlMessage(CTRLMSG_SMP_INITOPL);
		return;
	}

	if(MAX_SAMPLE_LENGTH - oldLength < dlg.m_numSamples && dlg.m_editOption != AddSilenceDlg::kResize)
	{
		CString str; str.Format(_T("Cannot add silence because the new sample length would exceed maximum sample length %u."), MAX_SAMPLE_LENGTH);
		Reporting::Information(str);
		return;
	}

	BeginWaitCursor();

	if(sample.nLength == 0 && sample.nVolume == 0)
	{
		sample.nVolume = 256;
	}
	if(dlg.m_editOption == AddSilenceDlg::kResize)
	{
		// resize - dlg.m_nSamples = new size
		if(dlg.m_numSamples == 0)
		{
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_replace, "Delete Sample");
			sndFile.DestroySampleThreadsafe(m_nSample);
		} else if(dlg.m_numSamples != sample.nLength)
		{
			CriticalSection cs;

			if(dlg.m_numSamples < sample.nLength)	// make it shorter!
				pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_delete, "Resize", dlg.m_numSamples, sample.nLength);
			else	// make it longer!
				pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_insert, "Add Silence", sample.nLength, dlg.m_numSamples);
			sample.SetAdlib(false);
			SampleEdit::ResizeSample(sample, dlg.m_numSamples, sndFile);
		}
	} else
	{
		// add silence - dlg.m_nSamples = amount of bytes to be added
		if(dlg.m_numSamples > 0)
		{
			CriticalSection cs;

			SmpLength nStart = (dlg.m_editOption == AddSilenceDlg::kSilenceAtEnd) ? sample.nLength : 0;
			pModDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_insert, "Add Silence", nStart, nStart + dlg.m_numSamples);
			sample.SetAdlib(false);
			SampleEdit::InsertSilence(sample, dlg.m_numSamples, nStart, SampleChannelSelection::Both, sndFile);
		}
	}

	EndWaitCursor();

	if(oldLength != sample.nLength)
	{
		SetCurSel(0, 0);
		SetModified(SampleHint().Info().Data().Names(), true, true);
	}
}

LRESULT CViewSample::OnMidiMsg(WPARAM midiDataParam, LPARAM)
{
	const uint32 midiData = static_cast<uint32>(midiDataParam);
	static uint8 midiVolume = 127;

	CModDoc *pModDoc = GetDocument();
	const uint8 midiByte1 = MIDIEvents::GetDataByte1FromEvent(midiData);
	const uint8 midiByte2 = MIDIEvents::GetDataByte2FromEvent(midiData);
	const uint8 channel = MIDIEvents::GetChannelFromEvent(midiData);

	CSoundFile *pSndFile = (pModDoc) ? &pModDoc->GetSoundFile() : nullptr;
	if (!pSndFile) return 0;

	uint8 nNote = midiByte1 + NOTE_MIN;
	int nVol = midiByte2;
	MIDIEvents::EventType event  = MIDIEvents::GetTypeFromEvent(midiData);
	if(event == MIDIEvents::evNoteOn && !nVol)
		event = MIDIEvents::evNoteOff;	//Convert event to note-off if req'd

	// Handle MIDI messages assigned to shortcuts
	CInputHandler *ih = CMainFrame::GetInputHandler();
	if(ih->HandleMIDIMessage(kCtxViewSamples, midiData) != kcNull
		|| ih->HandleMIDIMessage(kCtxAllContexts, midiData) != kcNull)
	{
		// Mapped to a command, no need to pass message on.
		return 1;
	}

	switch(event)
	{
	case MIDIEvents::evNoteOff: // Note Off
		if(m_midiSustainActive[channel])
		{
			m_midiSustainBuffer[channel].push_back(midiData);
			return 1;
		}
		[[fallthrough]];
	case MIDIEvents::evNoteOn: // Note On
		LimitMax(nNote, NOTE_MAX);
		pModDoc->NoteOff(nNote, true);
		if(event != MIDIEvents::evNoteOff)
		{
			nVol = CMainFrame::ApplyVolumeRelatedSettings(midiData, midiVolume);
			PlayNote(nNote, 0, nVol);
		}
		break;

	case MIDIEvents::evControllerChange: // Controller change
		switch(midiByte1)
		{
		case MIDIEvents::MIDICC_Volume_Coarse: // Volume
			midiVolume = midiByte2;
			break;

		case MIDIEvents::MIDICC_HoldPedal_OnOff:
			m_midiSustainActive[channel] = (midiByte2 >= 0x40);
			if(!m_midiSustainActive[channel])
			{
				// Release all notes
				for(const auto offEvent : m_midiSustainBuffer[channel])
				{
					OnMidiMsg(offEvent, 0);
				}
				m_midiSustainBuffer[channel].clear();
			}
			break;
		}
		break;

	case MIDIEvents::evPitchBend:
		for(CHANNELINDEX chn : m_noteChannel)
		{
			if(chn != CHANNELINDEX_INVALID)
				pSndFile->m_PlayState.Chn[chn].SetMIDIPitchBend(midiByte2, midiByte1);
		}
		break;

	default:
		break;
	}

	return 1;
}

BOOL CViewSample::PreTranslateMessage(MSG *pMsg)
{
	if (pMsg)
	{
		//We handle keypresses before Windows has a chance to handle them (for alt etc..)
		if ((pMsg->message == WM_SYSKEYUP)   || (pMsg->message == WM_KEYUP) ||
			(pMsg->message == WM_SYSKEYDOWN) || (pMsg->message == WM_KEYDOWN))
		{
			CInputHandler *ih = CMainFrame::GetInputHandler();
			const auto event = ih->Translate(*pMsg);
			if (ih->KeyEvent(kCtxViewSamples, event) != kcNull)
				return true; // Mapped to a command, no need to pass message on.
		}

	}

	return CModScrollView::PreTranslateMessage(pMsg);
}

LRESULT CViewSample::OnCustomKeyMsg(WPARAM wParam, LPARAM lParam)
{
	CModDoc *pModDoc = GetDocument();
	if(!pModDoc)
		return kcNull;
	CSoundFile &sndFile = pModDoc->GetSoundFile();

	switch(wParam)
	{
		case kcContextMenu: OnRButtonUp(0, CPoint(0, TimelineHeight(m_hWnd))); return wParam;

		case kcSampleTrim:			TrimSample(false); return wParam;
		case kcSampleTrimToLoopEnd:	TrimSample(true); return wParam;
		case kcSampleZoomUp:		OnZoomUp(); return wParam;
		case kcSampleZoomDown:		OnZoomDown(); return wParam;
		case kcSampleZoomSelection:	OnZoomOnSel(); return wParam;
		case kcSampleCenterSampleStart:
		case kcSampleCenterSampleEnd:
		case kcSampleCenterLoopStart:
		case kcSampleCenterLoopEnd:
		case kcSampleCenterSustainStart:
		case kcSampleCenterSustainEnd:
			{
				SmpLength point = 0;
				ModSample &sample = sndFile.GetSample(m_nSample);
				switch(wParam)
				{
				case kcSampleCenterSampleStart:		point = 0; break;
				case kcSampleCenterSampleEnd:		point = sample.nLength; break;
				case kcSampleCenterLoopStart:		point = sample.nLoopStart; break;
				case kcSampleCenterLoopEnd:			point = sample.nLoopEnd; break;
				case kcSampleCenterSustainStart:	point = sample.nSustainStart; break;
				case kcSampleCenterSustainEnd:		point = sample.nSustainEnd; break;
				}
				if(!m_nZoom)
					SendCtrlMessage(CTRLMSG_SMP_SETZOOM, 1);
				ScrollToSample(point);
			}
			return wParam;
		case kcPrevInstrument:	OnPrevInstrument(); return wParam;
		case kcNextInstrument:	OnNextInstrument(); return wParam;
		case kcEditSelectAll:
		case kcSampleDelete:
		case kcEditCut:
		case kcEditCopy:
		case kcEditPaste:
			// В редакторе OFM8 эти клавиши работают с узлами схемы.
			if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && m_ofm8Editor->NodeCommand(static_cast<int>(wParam)))
				return wParam;
			break;
		}
		switch(wParam)
		{
		case kcEditSelectAll:	OnEditSelectAll(); return wParam;
		case kcSampleDelete:	OnEditDelete(); return wParam;
		case kcEditCut:			OnEditCut(); return wParam;
		case kcEditCopy:		OnEditCopy(); return wParam;
		case kcEditPaste:		OnEditPaste(); return wParam;
		case kcEditMixPasteITStyle:
		case kcEditMixPaste:	m_menuChannelSelection = SelectedChannel(); DoPaste(PasteMode::MixPaste); return wParam;
		case kcEditPushForwardPaste: m_menuChannelSelection = SelectedChannel(); DoPaste(PasteMode::Insert); return wParam;
		case kcEditUndo:		OnEditUndo(); return wParam;
		case kcEditRedo:		OnEditRedo(); return wParam;
		case kcSampleConvertPingPongLoop: OnConvertPingPongLoop(); return wParam;
		case kcSampleConvertPingPongSustain: OnConvertPingPongSustain(); return wParam;
		case kcSample8Bit:		if(sndFile.GetSample(m_nSample).uFlags[CHN_16BIT])
									Convert8Bit(false);
								else
									On16BitConvert();
								return wParam;
		case kcSample8BitAll:	Convert8Bit(true); return wParam;
		case kcSampleMonoMix:	OnMonoConvertMix(); return wParam;
		case kcSampleMonoLeft:	OnMonoConvertLeft(); return wParam;
		case kcSampleMonoRight:	OnMonoConvertRight(); return wParam;
		case kcSampleMonoSplit:	OnMonoConvertSplit(); return wParam;
		case kcSampleStereo: OnStereoConvert(); return wParam;
		case kcSampleSendSelectionToNew: OnSendSelectionToNewSlot(); return wParam;

		case kcSampleSliceCuePoints:	OnSampleSliceCuePoints(); return wParam;
		case kcSampleSliceGrid:			OnSampleSliceGrid(); return wParam;
		case kcSampleToggleDrawing:		OnDrawingToggle(); return wParam;
		case kcSampleResize:			OnAddSilence(); return wParam;
		case kcSampleGrid:				OnChangeGridSize(); return wParam;

		// Those don't seem to work.
		case kcNoteOff:			PlayNote(NOTE_KEYOFF); return wParam;
		case kcNoteCut:			PlayNote(NOTE_NOTECUT); return wParam;

		case kcSampleToggleFollowPlayCursor:
			TrackerSettings::Instance().m_followSamplePlayCursor = static_cast<FollowSamplePlayCursor>(
				(static_cast<int>(TrackerSettings::Instance().m_followSamplePlayCursor.Get()) + 1) % int(FollowSamplePlayCursor::MaxOptions));
			switch(TrackerSettings::Instance().m_followSamplePlayCursor.Get())
			{
			case FollowSamplePlayCursor::DoNotFollow:
				CMainFrame::GetMainFrame()->SetHelpText(_T("Follow Sample Play Cursor: Do not follow"));
				break;
			case FollowSamplePlayCursor::Follow:
				CMainFrame::GetMainFrame()->SetHelpText(_T("Follow Sample Play Cursor: Follow"));
				break;
			case FollowSamplePlayCursor::FollowCentered:
				CMainFrame::GetMainFrame()->SetHelpText(_T("Follow Sample Play Cursor: Follow centered"));
				break;
			case FollowSamplePlayCursor::MaxOptions:
				MPT_ASSERT_NOTREACHED();
				break;
			}
			return wParam;
	}

	if(wParam >= kcSampStartNotes && wParam <= kcSampEndNotes)
	{
		const ModCommand::NOTE note = pModDoc->GetNoteWithBaseOctave(static_cast<int>(wParam - kcSampStartNotes), 0);
		if(ModCommand::IsNote(note))
		{
			switch(TrackerSettings::Instance().sampleEditorKeyBehaviour)
			{
			case seNoteOffOnKeyRestrike:
				if(m_noteChannel[note - NOTE_MIN] != CHANNELINDEX_INVALID)
				{
					NoteOff(note);
					break;
				}
				[[fallthrough]];
			default:
				PlayNote(note);
			}
			return wParam;
		}
	} else if(wParam >= kcSampStartNoteStops && wParam <= kcSampEndNoteStops)
	{
		const ModCommand::NOTE note = pModDoc->GetNoteWithBaseOctave(static_cast<int>(wParam - kcSampStartNoteStops), 0);
		if(ModCommand::IsNote(note))
		{
			switch(TrackerSettings::Instance().sampleEditorKeyBehaviour)
			{
			case seNoteOffOnNewKey:
				m_dwStatus.reset(SMPSTATUS_KEYDOWN);
				if(m_noteChannel[note - NOTE_MIN] != CHANNELINDEX_INVALID)
				{
					// Release sustain loop on key up
					sndFile.KeyOff(sndFile.m_PlayState.Chn[m_noteChannel[note - NOTE_MIN]]);
				}
				break;
			case seNoteOffOnKeyUp:
				if(m_noteChannel[note - NOTE_MIN] != CHANNELINDEX_INVALID)
				{
					NoteOff(note);
				}
				break;
			case seNoteOffOnKeyRestrike:
				break;
			}
			return wParam;
		}
	} else if(wParam >= kcStartSampleCues && wParam <= kcEndSampleCues)
	{
		PlayOrSetCuePoint(wParam - kcStartSampleCues);
		return wParam;
	}

	// Pass on to CCtrlSamples
	return GetControlDlg()->SendMessage(WM_MOD_KEYCOMMAND, wParam, lParam);
}


void CViewSample::PlayOrSetCuePoint(size_t cue)
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr)
		return;
	CSoundFile &sndFile = modDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	SmpLength offset = sample.cues[cue];
	if(offset < sample.nLength)
	{
		PlayNote(NOTE_MIDDLEC, offset);
		return;
	}

	const CHANNELINDEX previewChannel = GetPreviewChannel();
	if(previewChannel == CHANNELINDEX_INVALID)
		return;
	modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Set Cue Point");
	sample.cues[cue] = m_dwNotifyPos[previewChannel];
	SetModified(SampleHint().Info(), true, false);
}


void CViewSample::OnSampleSliceCuePoints()
{
	const CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	const ModSample &sample = modDoc->GetSoundFile().GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
		return;

	// Sort cue points and add two fake cue points to make things easier below...
	constexpr size_t NUM_CUES = mpt::array_size<decltype(sample.cues)>::size;
	std::array<SmpLength, NUM_CUES + 2> cues;
	bool hasValidCues = false;  // Any cues in ]0, length[
	for(std::size_t i = 0; i < std::size(sample.cues); i++)
	{
		cues[i] = sample.cues[i];
		if(cues[i] == 0 || cues[i] >= sample.nLength)
			cues[i] = sample.nLength;
		else
			hasValidCues = true;
	}
	// Nothing to slice?
	if(!hasValidCues)
		return;

	cues[NUM_CUES] = 0;
	cues[NUM_CUES + 1] = sample.nLength;
	std::sort(cues.begin(), cues.end());
	OnSampleSlice(mpt::as_span(cues));
}


void CViewSample::OnSampleSliceGrid()
{
	const CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples() || m_gridMode == SampleGridMode::NoGrid)
		return;
	const CSoundFile &sndFile = modDoc->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
		return;

	const double samplesPerSegment = GetGridSegmentSize(sample, sndFile);
	if(samplesPerSegment <= 1.0)
		return;

	std::vector<SmpLength> slicePoints;
	slicePoints.reserve(2 + static_cast<size_t>(sample.nLength / samplesPerSegment));
	slicePoints.push_back(0);
	for(SmpLength i = 1; ; i++)
	{
		SmpLength pos = mpt::saturate_round<SmpLength>(samplesPerSegment * i);
		if(pos >= sample.nLength)
			break;
		slicePoints.push_back(pos);
	}
	slicePoints.push_back(sample.nLength);
	OnSampleSlice(mpt::as_span(slicePoints));
}


void CViewSample::OnSampleSlice(mpt::span<SmpLength> cues)
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	CSoundFile &sndFile = modDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
		return;

	// Now slice the sample at each cue point
	for(size_t i = 1; i < cues.size() - 1; i++)
	{
		const SmpLength cue  = cues[i];
		if(cue > cues[i - 1] && cue < cues[i + 1])
		{
			SAMPLEINDEX nextSmp = modDoc->InsertSample();
			if(nextSmp == SAMPLEINDEX_INVALID)
				break;

			ModSample &newSample = sndFile.GetSample(nextSmp);
			newSample = sample;
			newSample.RemoveAllCuePoints();
			newSample.uFlags.reset(SMP_KEEPONDISK);
			newSample.pData.pSample = nullptr;
			sndFile.m_szNames[nextSmp] = sndFile.m_szNames[m_nSample];
			if(newSample.CopyWaveform(sample, cues[i], cues[i + 1]))
			{
				Util::DeleteRange(SmpLength(0), cues[i] - SmpLength(1), newSample.nLoopStart, newSample.nLoopEnd);
				Util::DeleteRange(SmpLength(0), cues[i] - SmpLength(1), newSample.nSustainStart, newSample.nSustainEnd);
				newSample.PrecomputeLoops(sndFile, false);

				if(sndFile.GetNumInstruments() > 0)
				{
					if(auto instr = modDoc->InsertInstrument(nextSmp); instr != INSTRUMENTINDEX_INVALID)
						sndFile.Instruments[instr]->name = sndFile.m_szNames[nextSmp];
				}
			}
		}
	}
	
	modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_delete, "Slice Sample", cues[1], sample.nLength);
	SampleEdit::ResizeSample(sample, cues[1], sndFile);
	sample.PrecomputeLoops(sndFile, true);
	sample.uFlags.reset(SMP_KEEPONDISK);
	SetModified(SampleHint().Info().Data().Names(), true, true);
	modDoc->UpdateAllViews(this, SampleHint().Info().Data().Names(), this);
	modDoc->UpdateAllViews(this, InstrumentHint().Info().Envelope().Names(), this);
}


// Удары в выделенном куске, а без выделения — во всём сэмпле; места — от его начала.
std::vector<SmpLength> CViewSample::FindSampleHits(int sensitivity, SmpLength &from, SmpLength &to) const
{
	const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample);
	from = HasSelection() ? std::min(m_dwBeginSel, sample.nLength) : 0;
	to = HasSelection() ? std::min(m_dwEndSel, sample.nLength) : sample.nLength;
	std::vector<SmpLength> cuts;
	for(const size_t hit : FindHits(to - from, sample.GetSampleRate(GetDocument()->GetModType()), SampleReader(sample, from), sensitivity))
		cuts.push_back(static_cast<SmpLength>(hit));
	return cuts;
}


// Сэмпл остаётся как был: куски становятся новыми сэмплами одного инструмента, по клавише на каждый.
void CViewSample::OnSampleToKit(UINT id)
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	const CSoundFile &sndFile = modDoc->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB])
		return;
	INSTRUMENTINDEX index = INSTRUMENTINDEX_INVALID;
	{
		CWaitCursor wait;
		SmpLength from, to;
		std::vector<uint8> keys;
		const auto cuts = FindSampleHits(static_cast<int>(id - ID_SAMPLE_KIT_LOUD) + 1, from, to);
		if(cuts.empty())
			Reporting::Information(_T("There are no hits to split at."));
		else
		{
			std::string name = sndFile.m_szNames[m_nSample];
			if(name.empty())
				name = mpt::ToCharset(sndFile.GetCharsetInternal(), Lang::Tr(MPT_CFORMAT("Sample {}")(m_nSample)));
			index = modDoc->CreateKit(sample, name, from, to, cuts, keys);
		}
	}
	if(index == INSTRUMENTINDEX_INVALID)
		return;
	// Куски видно на клавишах, а не на огибающей.
	TrackerSettings::Instance().instrumentKeys = true;
	modDoc->ViewInstrument(index);
}


void CViewSample::OnSampleInsertCuePoint()
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	CSoundFile &sndFile = modDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB] || m_dwMenuParam >= sample.nLength)
		return;

	for(auto &pt : sample.cues)
	{
		if(pt >= sample.nLength)
		{
			modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Insert Cue Point");
			pt = m_dwMenuParam;
			SetModified(SampleHint().Info().Data(), true, false);
			break;
		}
	}
}


void CViewSample::OnSampleDeleteCuePoint()
{
	CModDoc *modDoc = GetDocument();
	if(modDoc == nullptr || m_nSample > modDoc->GetNumSamples())
		return;
	CSoundFile &sndFile = modDoc->GetSoundFile();
	ModSample &sample = sndFile.GetSample(m_nSample);
	if(!sample.HasSampleData() || sample.uFlags[CHN_ADLIB] || m_dwMenuParam >= std::size(sample.cues))
		return;

	modDoc->GetSampleUndo().PrepareUndo(m_nSample, sundo_none, "Delete Cue Point");
	sample.cues[m_dwMenuParam] = MAX_SAMPLE_LENGTH;
	SetModified(SampleHint().Info().Data(), true, false);
}


bool CViewSample::CanZoomSelection() const
{
	return GetZoomLevel(m_dwEndSel - m_dwBeginSel) <= MAX_ZOOM;
}


// Returns auto-zoom level compared to other zoom levels.
// Result is not limited to MIN_ZOOM...MAX_ZOOM range.
int CViewSample::GetZoomLevel(SmpLength length) const
{
	if(m_rcClient.Width() == 0 || length == 0)
		return MAX_ZOOM + 1;

	// When m_nZoom > 0, 2^(m_nZoom - 1) = samplesPerPixel  [1]
	// With auto-zoom setting the whole sample is fitted to screen:
	// ViewScreenWidthInPixels * samplesPerPixel = sampleLength (approximately)  [2].
	// Solve samplesPerPixel from [2], then "m_nZoom" from [1].
	double zoom = static_cast<double>(length) / m_rcClient.Width();
	zoom = 1 + (std::log10(zoom) / std::log10(2.0));
	if(zoom <= 0) zoom -= 2;

	return static_cast<int>(zoom + mpt::signum(zoom));
}


void CViewSample::DoZoom(int direction, const CPoint &zoomPoint)
{
	// У инструментов чипов волны нет: лупы меняют размер их редактора.
	if(IsChipEditorShown())
	{
		const int levels = static_cast<int>(std::size(ChipEditorZoomLevels));
		TrackerSettings::Instance().chipEditorZoom = std::clamp<int>(TrackerSettings::Instance().chipEditorZoom + (direction > 0 ? 1 : -1), 0, levels - 1);
		LayoutChipEditor();
		return;
	}
	const CSoundFile &sndFile = GetDocument()->GetSoundFile();
	// zoomOrder: Biggest to smallest zoom order.
	std::array<int, (-MIN_ZOOM - 1) + (MAX_ZOOM + 1)> zoomOrder;
	for(int i = 2; i < -MIN_ZOOM + 1; ++i)
		zoomOrder[i - 2] = MIN_ZOOM + i - 2;	// -6, -5, -4, -3...

	for(int i = 1; i <= MAX_ZOOM; ++i)
		zoomOrder[i - 1 + (-MIN_ZOOM - 1)] = i; // 1, 2, 3...
	zoomOrder.back() = 0;
	const int autoZoomLevel = std::max(MIN_ZOOM, GetZoomLevel(sndFile.GetSample(m_nSample).nLength));

	// Move auto-zoom index (=zero) to the right position in the zoom order according to its real zoom strength.
	if (autoZoomLevel < MAX_ZOOM + 1)
	{
		auto p = std::find(zoomOrder.begin(), zoomOrder.end(), autoZoomLevel);
		if(p != zoomOrder.end())
		{
			std::move(p, zoomOrder.end() - 1, p + 1);
			*p = 0;
		}
		else
			MPT_ASSERT_NOTREACHED();
	}
	const std::ptrdiff_t nPos = std::distance(zoomOrder.begin(), std::find(zoomOrder.begin(), zoomOrder.end(), m_nZoom));

	int newZoom;
	if(direction > 0 && nPos > 0)  // Zoom in
		newZoom = zoomOrder[nPos - 1];
	else if(direction < 0 && nPos + 1 < static_cast<std::ptrdiff_t>(zoomOrder.size()))
		newZoom = zoomOrder[nPos + 1];
	else
		return;

	if(m_rcClient.PtInRect(zoomPoint))
	{
		SetZoom(newZoom, ScreenToSample(zoomPoint.x));
	} else
	{
		SetZoom(newZoom);
	}
	SendCtrlMessage(CTRLMSG_SMP_SETZOOM, newZoom);
}


// cppcheck-suppress duplInheritedMember
BOOL CViewSample::OnMouseWheel(UINT nFlags, short zDelta, CPoint pt)
{
	if(IsFTEditorShown() && m_ftEditor->WheelStep(zDelta, pt))
		return TRUE;
	if(m_oplEditor && IsOPLInstrument() && !(nFlags & MK_CONTROL) && Wheel::MayChange(m_oplEditor.get(), pt) && m_oplEditor->WheelStep(zDelta, pt, (nFlags & MK_SHIFT) != 0))
		return TRUE;
	if(m_ofm8Editor && m_ofm8Editor->IsWindowVisible() && !(nFlags & MK_CONTROL) && Wheel::MayChange(m_ofm8Editor.get(), pt) && m_ofm8Editor->WheelStep(zDelta, pt, (nFlags & MK_SHIFT) != 0))
		return TRUE;
	// Над редактором PSG колесо перебирает числа в его полях, а не прокручивает
	// вид: иначе над диалогом оно работало бы только после щелчка по полю.
	if(m_psgEditor && m_psgEditor->IsWindowVisible())
	{
		CPoint inEditor = pt;
		m_psgEditor->ScreenToClient(&inEditor);
		CRect editorRect;
		m_psgEditor->GetClientRect(editorRect);
		if(editorRect.PtInRect(inEditor) && Wheel::MayChange(m_psgEditor.get(), pt) && m_psgEditor->WheelStep(zDelta, pt))
			return TRUE;
	}

	const auto action = Wheel::Get(Wheel::Place::Samples, nFlags);
	if(action == Wheel::Action::Vertical)
		return CModScrollView::OnMouseWheel(0, zDelta, pt);
	const int steps = WheelSteps(zDelta);
	// One scroll direction zooms in and the other zooms out.
	// This behaviour is different from what would happen if simply scrolling
	// the zoom levels in the zoom combobox.
	if(action == Wheel::Action::Zoom && GetDocument())
	{
		ScreenToClient(&pt);
		for(int i = std::abs(steps); i > 0; i--)
			DoZoom(steps, pt);
	} else if(action == Wheel::Action::Item)
	{
		for(int i = std::abs(steps); i > 0; i--)
			steps > 0 ? OnPrevInstrument() : OnNextInstrument();
	}
	return TRUE;
}


void CViewSample::OnXButtonUp(UINT nFlags, UINT nButton, CPoint point)
{
	if(nButton == XBUTTON1) OnPrevInstrument();
	else if(nButton == XBUTTON2) OnNextInstrument();
	CModScrollView::OnXButtonUp(nFlags, nButton, point);
}


void CViewSample::OnChangeGridSize()
{
	const CSoundFile &sndFile = GetDocument()->GetSoundFile();
	const ModSample &sample = sndFile.GetSample(m_nSample);
	CSampleGridDlg dlg{this, m_gridMode, m_gridSegments, m_gridSpacing, m_gridUnit, sample.nLength, sample.GetSampleRate(sndFile.GetType())};
	if(dlg.DoModal() == IDOK)
	{
		m_gridMode = dlg.m_mode;
		switch(m_gridMode)
		{
		case SampleGridMode::NoGrid:
			break;
		case SampleGridMode::DivideIntoSegments:
			m_gridSegments = dlg.m_segments;
			break;
		case SampleGridMode::DivideEveryN:
			m_gridSpacing = dlg.m_spacing;
			m_gridUnit = dlg.m_unit;
			break;
		}
		InvalidateSample(false);
	}
}


void CViewSample::OnQuickFade()
{
	PostCtrlMessage(IDC_SAMPLE_QUICKFADE);
}


void CViewSample::SetTimelineFormat(TimelineFormat fmt)
{
	TrackerSettings::Instance().sampleEditorTimelineFormat = fmt;
	UpdateScrollSize();
	InvalidateTimeline();
}


void CViewSample::OnUpdateUndo(CCmdUI *pCmdUI)
{
	CModDoc *pModDoc = GetDocument();
	if ((pCmdUI) && (pModDoc))
	{
		pCmdUI->Enable(pModDoc->GetSampleUndo().CanUndo(m_nSample));
		pCmdUI->SetText(CMainFrame::GetInputHandler()->GetKeyTextFromCommand(kcEditUndo, _T("Undo ") + mpt::ToCString(pModDoc->GetSoundFile().GetCharsetInternal(), pModDoc->GetSampleUndo().GetUndoName(m_nSample))));
	}
}


void CViewSample::OnUpdateRedo(CCmdUI *pCmdUI)
{
	CModDoc *pModDoc = GetDocument();
	if ((pCmdUI) && (pModDoc))
	{
		pCmdUI->Enable(pModDoc->GetSampleUndo().CanRedo(m_nSample));
		pCmdUI->SetText(CMainFrame::GetInputHandler()->GetKeyTextFromCommand(kcEditRedo, _T("Redo ") + mpt::ToCString(pModDoc->GetSoundFile().GetCharsetInternal(), pModDoc->GetSampleUndo().GetRedoName(m_nSample))));
	}
}


INT_PTR CViewSample::OnToolHitTest(CPoint point, TOOLINFO *pTI) const
{
	CString text;
	CRect ncRect;
	CPoint screenPoint = point;
	ClientToScreen(&screenPoint);
	const auto ncButton = GetNcButtonAtPoint(screenPoint, &ncRect);
	int buttonID = 0;
	if(ncButton != uint32_max)
	{
		buttonID = cLeftBarButtons[ncButton];
		ScreenToClient(&ncRect);

		text = LoadResourceString(buttonID);

		CommandID cmd = kcNull;
		switch(buttonID)
		{
		case ID_SAMPLE_ZOOMUP: cmd = kcSampleZoomUp; break;
		case ID_SAMPLE_ZOOMDOWN: cmd = kcSampleZoomDown; break;
		case ID_SAMPLE_DRAW: cmd = kcSampleToggleDrawing; break;
		case ID_SAMPLE_ADDSILENCE: cmd = kcSampleResize; break;
		case ID_SAMPLE_GRID: cmd = kcSampleGrid; break;
		}
		if(cmd != kcNull)
		{
			auto keyText = CMainFrame::GetInputHandler()->m_activeCommandSet->GetKeyTextFromCommand(cmd, 0);
			if(!keyText.IsEmpty())
				text += MPT_CFORMAT(" ({})")(keyText);
		}
	} else
	{
		const ModSample &sample = GetDocument()->GetSoundFile().GetSample(m_nSample <= GetDocument()->GetNumSamples() ? m_nSample : 0);
		auto [item, pos] = PointToItem(point, &ncRect);
		switch(item)
		{
		case HitTestItem::LoopStart:
			text = _T("Loop Start");
			break;
		case HitTestItem::LoopEnd:
			text = _T("Loop End");
			break;
		case HitTestItem::SustainStart:
			text = _T("Sustain Start");
			break;
		case HitTestItem::SustainEnd:
			text = _T("Sustain End");
			break;
		default:
			if(!IsCuePoint(item))
				return CModScrollView::OnToolHitTest(point, pTI);
			auto cue = CuePointFromItem(item);
			text = MPT_CFORMAT("Cue Point {}")(cue + 1);
		}
		if(pos <= sample.nLength)
			text += _T(": ") + mpt::cfmt::dec(3, _T(","), pos);
		buttonID = static_cast<int>(item) + 1;
	}

	pTI->hwnd = m_hWnd;
	pTI->uId = buttonID;
	pTI->rect = ncRect;

	// MFC will free() the text
	auto size = text.GetLength() + 1;
	TCHAR *textP = static_cast<TCHAR *>(calloc(size, sizeof(TCHAR)));
	std::copy(text.GetString(), text.GetString() + size, textP);
	pTI->lpszText = textP;

	return buttonID;
}


OPENMPT_NAMESPACE_END
