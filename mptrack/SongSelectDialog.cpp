/*
 * SongSelectDialog.cpp
 * --------------------
 * Purpose: Lets the user choose which songs of a file with many of them (.gbs) should be opened.
 * Notes  : (currently none)
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"
#include "SongSelectDialog.h"
#include "Lang.h"
#include "resource.h"
#include "../common/mptFileIO.h"
#include "mpt/io_file/inputfile.hpp"
#include "mpt/io_file_read/inputfile_filecursor.hpp"


OPENMPT_NAMESPACE_BEGIN


BEGIN_MESSAGE_MAP(SongSelectDialog, ResizableDialog)
	ON_WM_TIMER()
	ON_NOTIFY(NM_DBLCLK, IDC_LIST1, &SongSelectDialog::OnDblClick)
	ON_COMMAND(IDC_BUTTON1, &SongSelectDialog::OnSelectAll)
END_MESSAGE_MAP()


std::vector<uint8> SongSelectDialog::Choose(const mpt::PathString &filename, CWnd *parent)
{
	const std::vector<uint8> ordinary{0};
	std::vector<uint8> data;
	GBS::Header header;
	{
		mpt::IO::InputFile f(filename, false);
		if(!f.IsValid())
			return ordinary;
		FileReader file = GetFileReader(f);
		uint8 head[GBS::HeaderSize]{};
		if(!file.ReadArray(head) || !GBS::ReadHeader(head, sizeof(head), header) || header.songs < 2 || file.GetLength() > GBS::MaxFileSize)
			return ordinary;
		file.Rewind();
		data.resize(static_cast<size_t>(file.GetLength()));
		if(file.ReadRaw(mpt::as_span(data)).size() != data.size())
			return ordinary;
	}
	SongSelectDialog dlg(std::move(data), header, filename.GetFilename().ToCString(), parent);
	cancelled = dlg.DoModal() != IDOK;
	if(cancelled)
		return {};
	return dlg.m_selected;
}


SongSelectDialog::SongSelectDialog(std::vector<uint8> data, const GBS::Header &header, CString file, CWnd *parent)
	: ResizableDialog(IDD_SELECTSONGS, parent)
	, m_data{std::move(data)}
	, m_header{header}
	, m_file{std::move(file)}
	, m_measured(header.songs)
{
}


SongSelectDialog::~SongSelectDialog()
{
	StopMeasuring();
}


void SongSelectDialog::StopMeasuring()
{
	m_stop = true;
	if(m_thread.joinable())
		m_thread.join();
}


void SongSelectDialog::DoDataExchange(CDataExchange *pDX)
{
	ResizableDialog::DoDataExchange(pDX);
	DDX_Control(pDX, IDC_LIST1, m_list);
}


BOOL SongSelectDialog::OnInitDialog()
{
	ResizableDialog::OnInitDialog();
	SetDlgItemText(IDC_STATIC1, Lang::Tr(MPT_CFORMAT("{} contains {} songs. Select the ones to open:")(m_file, m_header.songs)));
	const CString song = Lang::Tr(_T("Song")), length = Lang::Tr(_T("Length")), loop = Lang::Tr(_T("Loop"));
	const CListCtrlEx::Header headers[] =
	{
		{song, 70, LVCFMT_LEFT},
		{length, 90, LVCFMT_RIGHT},
		{loop, 90, LVCFMT_RIGHT},
	};
	m_list.SetExtendedStyle(m_list.GetExtendedStyle() | LVS_EX_FULLROWSELECT);
	m_list.SetHeaders(headers);
	for(int i = 0; i < m_header.songs; i++)
		m_list.InsertItem(i, mpt::cfmt::val(i + 1));
	if(m_header.songs > m_list.GetCountPerPage())  // место под полосу прокрутки
		m_list.SetColumnWidth(0, m_list.GetColumnWidth(0) - GetSystemMetrics(SM_CXVSCROLL));
	const int first = m_header.firstSong - 1;
	m_list.SetItemState(first, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	m_list.SetSelectionMark(first);
	m_list.EnsureVisible(first, FALSE);
	m_thread = std::thread([this]
	{
		for(size_t i = 0; i < m_measured.size() && !m_stop; i++)
		{
			const GBS::Track track = GBS::Play(m_header, m_data.data() + GBS::HeaderSize, m_data.size() - GBS::HeaderSize, static_cast<uint8>(i), &m_stop);
			if(m_stop)
				break;
			m_measured[i] = {track.Seconds(), track.loops, track.audible};
			m_ready = i + 1;
		}
	});
	SetTimer(1, 100, nullptr);
	m_list.SetFocus();
	return FALSE;
}


void SongSelectDialog::OnTimer(UINT_PTR id)
{
	if(id != 1)
	{
		ResizableDialog::OnTimer(id);
		return;
	}
	const size_t ready = m_ready;
	if(m_shown == ready)
		return;
	m_list.SetRedraw(FALSE);
	for(; m_shown < ready; m_shown++)
	{
		const Measured &song = m_measured[m_shown];
		const int item = static_cast<int>(m_shown);
		if(!song.audible)
		{
			m_list.SetItemText(item, 1, Lang::Tr(_T("no sound")));
			continue;
		}
		const int seconds = std::max(1, mpt::saturate_round<int>(song.seconds));
		m_list.SetItemText(item, 1, MPT_CFORMAT("{}:{}")(seconds / 60, mpt::cfmt::dec0<2>(seconds % 60)));
		if(song.loops)
			m_list.SetItemText(item, 2, Lang::Tr(_T("Yes")));
	}
	m_list.SetRedraw(TRUE);
	m_list.Invalidate(FALSE);
	if(m_shown == m_measured.size())
		KillTimer(1);
}


void SongSelectDialog::OnDblClick(NMHDR *, LRESULT *)
{
	OnOK();
}


void SongSelectDialog::OnSelectAll()
{
	for(int i = 0; i < m_list.GetItemCount(); i++)
	{
		// Немые мелодии открывать незачем.
		const bool wanted = static_cast<size_t>(i) >= m_shown || m_measured[i].audible;
		m_list.SetItemState(i, wanted ? LVIS_SELECTED : 0, LVIS_SELECTED);
	}
	m_list.SetFocus();
}


void SongSelectDialog::OnOK()
{
	m_selected.clear();
	for(int i = m_list.GetNextItem(-1, LVNI_SELECTED); i >= 0; i = m_list.GetNextItem(i, LVNI_SELECTED))
		m_selected.push_back(static_cast<uint8>(i + 1));
	if(m_selected.empty())
		return;
	StopMeasuring();
	ResizableDialog::OnOK();
}


OPENMPT_NAMESPACE_END
