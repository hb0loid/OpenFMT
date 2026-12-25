/*
 * FileBrowser.cpp
 * ---------------
 * Purpose: The bar above the file list of the tree view (navigation, path, search) and the preview strip below it.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "FileBrowser.h"
#include "DarkUI.h"
#include "FileDialog.h"
#include "HighDPISupport.h"
#include "ImageLists.h"
#include "Lang.h"
#include "Mainfrm.h"
#include "Mptrack.h"
#include "TimelineDraw.h"
#include "TrackerSettings.h"
#include "View_tre.h"
#include "resource.h"
#include "../common/misc_util.h"
#include "../soundlib/Sndfile.h"
#include "mpt/fs/fs.hpp"
#include "mpt/string/utility.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

#include <uxtheme.h>

OPENMPT_NAMESPACE_BEGIN

using TimelineDraw::Mix;

////////////////////////////////////////////////////////////////////////////////
// Какие файлы показывать

int BrowserFileTypes::Image(const mpt::PathString &fileName) const
{
	static constexpr auto instrExts = {"xi", "iti", "sfz", "sf2", "sf3", "sf4", "sbk", "dls", "mss", "pat"};
	// fui, dmp, tfi, opni — инструменты чипов (Furnace, DefleMask и др.):
	// у нас это сэмплы с патчем YM2612/YM2151 или PSG.
	static constexpr auto sampleExts = {"fui", "dmp", "tfi", "opni", "y12", "vgi", "wav", "flac", "ogg", "opus", "mp1", "mp2", "mp3", "smp", "raw", "s3i", "its", "aif", "aiff", "au", "snd", "svx", "voc", "8sv", "8svx", "16sv", "16svx", "w64", "caf", "sb0", "sb2", "sbi", "brr"};
	// Банки FM-тембров раскрываются как песня из одних тембров, которые слушаются и перетаскиваются в слот.
	static constexpr auto fmBankExts = {"opm", "gyb", "wopn"};
	// These are hidden even when "show all files" is enabled, as it would be extremely unlikely that they contain any sample data
	static constexpr auto hideFileExts = {"txt", "diz", "nfo", "doc", "ini", "pdf", "zip", "rar", "lha", "exe", "dll", "lnk", "url"};

	// Get lower-case file extension without dot.
	mpt::PathString extPS = fileName.GetFilenameExtension();
	std::string ext = extPS.ToUTF8();
	if(!ext.empty())
	{
		ext.erase(0, 1);
		ext = mpt::ToLowerCaseAscii(ext);
		extPS = mpt::PathString::FromUTF8(ext);
	}

	bool knownExtension = true;
	if(mpt::contains(fmBankExts, ext))
	{
		if(files || folders || all)
			return IMAGE_FOLDERSONG;
	} else if(mpt::contains(instrExts, ext))
	{
		if(files)
			return IMAGE_INSTRUMENTS;
	} else if(mpt::contains(sampleExts, ext))
	{
		if(files)
			return IMAGE_SAMPLES;
	} else if(mpt::contains(modules, ext))
	{
		if(folders || all)
			return IMAGE_FOLDERSONG;
	} else if(!extPS.empty() && mpt::contains(media, extPS))
	{
		if(files)
			return IMAGE_SAMPLES;
	} else
	{
		if(folders)
		{
			// Amiga-style prefix (i.e. mod.songname)
			std::string prefixExt = fileName.ToUTF8();
			const auto dotPos = prefixExt.find('.');
			if(dotPos != std::string::npos && mpt::contains(modules, prefixExt.erase(dotPos)))
				return IMAGE_FOLDERSONG;
		}
		knownExtension = false;
	}

	if(all && !mpt::contains(hideFileExts, ext))
		return IMAGE_SAMPLES;

	// Avoid marking zip files as unknown files, as Windows may try to parse those zip files in our LinkResolver.
	// Unless someone has a *very* peculiar file extension setup, these files cannot contain a link anyway, so we can speed up our directory listing.
	return (knownExtension || ext == "zip") ? Reject : Unknown;
}


////////////////////////////////////////////////////////////////////////////////
// Поиск по подпапкам

struct BrowserSearch::State
{
	std::atomic<bool> stop = false, done = false;
	std::mutex mutex;
	std::vector<BrowserEntry> found;
};


BrowserSearch::BrowserSearch(mpt::PathString folder, BrowserFileTypes types)
	: m_state{std::make_shared<State>()}
{
	std::thread([state = m_state, root = folder.WithTrailingSlash(), types = std::move(types)]
	{
		// Папки по уровням: ближние находятся раньше дальних.
		std::vector<mpt::winstring> level{mpt::winstring{}}, next;
		size_t count = 0;
		for(int depth = 0; !level.empty() && depth < 32; depth++)
		{
			for(const auto &folder : level)
			{
				std::vector<BrowserEntry> batch;
				WIN32_FIND_DATA wfd{};
				const HANDLE find = ::FindFirstFile(mpt::support_long_path((root + mpt::PathString::FromNative(folder) + P_("*.*")).AsNative()).c_str(), &wfd);
				if(find == INVALID_HANDLE_VALUE)
					continue;
				do
				{
					if(state->stop)
						break;
					const mpt::winstring name = wfd.cFileName;
					if(name == _T(".") || name == _T("..") || (wfd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_OFFLINE)))
						continue;
					const bool isFolder = (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
					// Ссылки на папки могут вести по кругу.
					if(isFolder && !(wfd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
						next.push_back(folder + name + _T("\\"));
					if(depth == 0)
						continue;  // сама папка уже показана
					const int image = isFolder ? static_cast<int>(IMAGE_FOLDER) : types.Image(mpt::PathString::FromNative(name));
					if(image < 0 || (!isFolder && !wfd.nFileSizeHigh && wfd.nFileSizeLow < 9))
						continue;
					batch.push_back({folder + name,
						wfd.nFileSizeLow | (static_cast<uint64>(wfd.nFileSizeHigh) << 32),
						wfd.ftLastWriteTime.dwLowDateTime | (static_cast<uint64>(wfd.ftLastWriteTime.dwHighDateTime) << 32),
						static_cast<uint32>(image), false});
				} while(::FindNextFile(find, &wfd));
				::FindClose(find);
				count += batch.size();
				{
					std::lock_guard<std::mutex> lock{state->mutex};
					state->found.insert(state->found.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
				}
				if(state->stop || count >= MaxFiles)
				{
					state->done = true;
					return;
				}
			}
			level = std::exchange(next, {});
		}
		state->done = true;
	}).detach();
}


BrowserSearch::~BrowserSearch() { m_state->stop = true; }


bool BrowserSearch::Take(std::vector<BrowserEntry> &found)
{
	const bool done = m_state->done;  // до чтения: иначе последняя порция потерялась бы
	std::lock_guard<std::mutex> lock{m_state->mutex};
	found = std::exchange(m_state->found, {});
	return !done;
}


mpt::winstring BrowserFilter::Lower(mpt::winstring s)
{
	if(!s.empty())
		::CharLowerBuff(s.data(), static_cast<DWORD>(s.size()));
	return s;
}


BrowserFilter::BrowserFilter(const mpt::winstring &text)
{
	if(text.find_first_of(_T("*?")) != mpt::winstring::npos)
	{
		m_mask = _T("*") + text + _T("*");
		return;
	}
	const mpt::winstring lower = Lower(text);
	for(size_t at = 0; (at = lower.find_first_not_of(_T(' '), at)) != mpt::winstring::npos;)
	{
		const size_t end = std::min(lower.find(_T(' '), at), lower.size());
		m_words.push_back(lower.substr(at, end - at));
		at = end;
	}
}


bool BrowserFilter::Finds(const mpt::winstring &name) const
{
	if(!m_mask.empty())
		return ::PathMatchSpec(name.c_str(), m_mask.c_str()) != FALSE;
	const mpt::winstring lower = Lower(name);
	return std::all_of(m_words.begin(), m_words.end(), [&](const mpt::winstring &word) { return lower.find(word) != mpt::winstring::npos; });
}


////////////////////////////////////////////////////////////////////////////////
// Избранные и недавние папки. В пути не бывает знака |, им они и разделены.

static std::vector<mpt::PathString> ReadFolders(const mpt::ustring &text)
{
	std::vector<mpt::PathString> folders;
	for(const auto &part : mpt::split(text, U_("|")))
	{
		if(!part.empty())
			folders.push_back(mpt::PathString::FromUnicode(part));
	}
	return folders;
}


static mpt::ustring WriteFolders(const std::vector<mpt::PathString> &folders)
{
	mpt::ustring text;
	for(const auto &folder : folders)
		text += (text.empty() ? U_("") : U_("|")) + folder.ToUnicode();
	return text;
}


static auto FindFolder(std::vector<mpt::PathString> &folders, const mpt::PathString &folder)
{
	return std::find_if(folders.begin(), folders.end(), [&](const mpt::PathString &other) { return !mpt::PathCompareNoCase(other, folder); });
}


std::vector<mpt::PathString> CFileBrowserBar::Favorites() { return ReadFolders(TrackerSettings::Instance().browserFavorites); }


bool CFileBrowserBar::IsFavorite(const mpt::PathString &folder)
{
	auto folders = Favorites();
	return FindFolder(folders, folder) != folders.end();
}


void CFileBrowserBar::ToggleFavorite(const mpt::PathString &folder)
{
	auto folders = Favorites();
	if(const auto at = FindFolder(folders, folder); at != folders.end())
		folders.erase(at);
	else
		folders.push_back(folder);
	TrackerSettings::Instance().browserFavorites = WriteFolders(folders);
}


void CFileBrowserBar::AddRecent(const mpt::PathString &folder)
{
	auto folders = ReadFolders(TrackerSettings::Instance().browserRecent);
	if(!folders.empty() && !mpt::PathCompareNoCase(folders.front(), folder))
		return;
	if(const auto at = FindFolder(folders, folder); at != folders.end())
		folders.erase(at);
	folders.insert(folders.begin(), folder);
	if(folders.size() > 8)
		folders.resize(8);
	TrackerSettings::Instance().browserRecent = WriteFolders(folders);
}


////////////////////////////////////////////////////////////////////////////////
// Панель над списком файлов

BEGIN_MESSAGE_MAP(CFileBrowserBar, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_RBUTTONUP()
	ON_WM_TIMER()
	ON_EN_CHANGE(1, &CFileBrowserBar::OnSearchChanged)
	ON_EN_KILLFOCUS(2, &CFileBrowserBar::OnPathDone)
	ON_MESSAGE(WM_DPICHANGED_AFTERPARENT, &CFileBrowserBar::OnDPIChanged)
END_MESSAGE_MAP()


static constexpr const TCHAR *ButtonTips[] =
{
	_T("Back"),
	_T("Forward"),
	_T("Parent Folder"),
	_T("Favorite and Recent Folders"),
	_T("Sort and Display"),
	_T("Play Files When Selected (While No Song Is Playing)"),
};


int CFileBrowserBar::S(int pixels) const { return HighDPISupport::ScalePixels(pixels, m_hWnd); }
int CFileBrowserBar::Height() const { return S(76); }


bool CFileBrowserBar::Open(CWnd &parent, CModTree &files)
{
	m_files = &files;
	if(!Create(AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, CRect(0, 0, 10, 10), &parent, 0x7001))
		return false;
	m_search.CreateEx(0, _T("EDIT"), nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, CRect(0, 0, 10, 10), this, 1);
	m_path.CreateEx(0, _T("EDIT"), nullptr, WS_CHILD | WS_CLIPSIBLINGS | WS_BORDER | ES_AUTOHSCROLL, CRect(0, 0, 10, 10), this, 2);
	for(CEdit *edit : {&m_search, &m_path})
	{
		edit->SetFont(CFont::FromHandle(CMainFrame::GetGUIFont()));
		if(DarkUI::Enabled())
			SetWindowTheme(*edit, L"DarkMode_Explorer", nullptr);
	}
	m_search.SetCueBanner(Lang::Tr(_T("Search Here and in Subfolders")), TRUE);
	m_tips.Create(this, TTS_NOPREFIX | TTS_ALWAYSTIP);
	for(int i = 0; i < NumButtons; i++)
		m_tips.AddTool(this, Lang::Tr(ButtonTips[i]), ButtonRect(i), i + 1);
	LoadIcons();
	return true;
}


void CFileBrowserBar::LoadIcons()
{
	m_icons.DeleteImageList();
	CClientDC dc(this);
	m_icons.Create(IDB_BROWSER, 16, 16, 9, 1, &dc, HighDPISupport::GetDpiForWindow(m_hWnd) / 96.0, false);
	m_hasIcons = m_icons.GetSafeHandle() && m_icons.GetImageCount() > 0;
}


LRESULT CFileBrowserBar::OnDPIChanged(WPARAM, LPARAM)
{
	LoadIcons();
	for(CEdit *edit : {&m_search, &m_path})
		edit->SetFont(CFont::FromHandle(CMainFrame::GetGUIFont()));
	Layout();
	return 0;
}


CRect CFileBrowserBar::ButtonRect(int button) const
{
	CRect client;
	GetClientRect(client);
	const int size = S(24), gap = S(1);
	// Переходы слева, настройки списка справа
	const int left = button <= Places ? S(2) + button * (size + gap) : std::max(static_cast<int>(client.right) - S(2) - (NumButtons - button) * (size + gap), S(2) + button * (size + gap));
	return CRect(left, S(1), left + size, S(1) + size);
}


CRect CFileBrowserBar::PathRect() const
{
	CRect client;
	GetClientRect(client);
	return CRect(S(2), S(27), std::max(client.right - S(2), static_cast<LONG>(S(4))), S(48));
}


CRect CFileBrowserBar::SearchRect() const
{
	CRect client;
	GetClientRect(client);
	return CRect(S(2), S(50), std::max(client.right - S(2), static_cast<LONG>(S(4))), S(73));
}


CRect CFileBrowserBar::ClearRect() const
{
	const CRect search = SearchRect();
	return CRect(search.right - S(22), search.top, search.right, search.bottom);
}


bool CFileBrowserBar::ButtonEnabled(int button) const
{
	switch(button)
	{
	case Back: return m_files->CanTravel(true);
	case Forward: return m_files->CanTravel(false);
	case Up: return m_files->BrowserLocation().ToUnicode().size() > 3;
	default: return true;
	}
}


int CFileBrowserBar::HitTest(CPoint point) const
{
	for(int i = 0; i < NumButtons; i++)
	{
		if(ButtonRect(i).PtInRect(point))
			return i;
	}
	if(m_search.GetWindowTextLength() && ClearRect().PtInRect(point))
		return ClearButton;
	for(size_t i = 0; i < m_crumbs.size(); i++)
	{
		if(m_crumbs[i].rect.PtInRect(point))
			return Crumbs + static_cast<int>(i);
	}
	return PathRect().PtInRect(point) ? static_cast<int>(PathRow) : static_cast<int>(None);
}


// Путь по частям, конец важнее начала: что не поместилось, спрятано за «…».
void CFileBrowserBar::PlaceCrumbs()
{
	m_crumbs.clear();
	m_hiddenParents.clear();
	const CString full = m_files->BrowserLocation().ToCString();
	std::vector<Crumb> parts;
	int from = 0;
	if(full.Left(2) == _T("\\\\"))
	{
		// \\компьютер\папка — неделимое начало
		from = full.Find(_T('\\'), 2);
		from = from < 0 ? full.GetLength() : full.Find(_T('\\'), from + 1);
		from = from < 0 ? full.GetLength() : from + 1;
		parts.push_back({CRect(), full.Left(from).TrimRight(_T('\\')), mpt::PathString::FromCString(full.Left(from))});
	}
	while(from < full.GetLength())
	{
		int end = full.Find(_T('\\'), from);
		const bool folder = end >= 0;
		if(!folder)
			end = full.GetLength();
		parts.push_back({CRect(), full.Mid(from, end - from), mpt::PathString::FromCString(full.Left(folder ? end + 1 : end))});
		from = end + 1;
	}
	if(parts.empty())
		return;

	CClientDC dc(this);
	auto *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	const CRect row = PathRect();
	const int pad = S(4), arrow = S(9), dots = dc.GetTextExtent(_T("...")).cx + 2 * pad;
	const auto width = [&](const Crumb &crumb) { return static_cast<int>(dc.GetTextExtent(crumb.text).cx) + 2 * pad; };
	size_t first = parts.size() - 1;
	int used = width(parts.back());
	while(first > 0)
	{
		const int more = used + width(parts[first - 1]) + arrow;
		if(more + (first > 1 ? dots + arrow : 0) > row.Width())
			break;
		used = more;
		first--;
	}
	int x = row.left;
	if(first > 0)
	{
		for(size_t i = first; i-- > 0;)
			m_hiddenParents.push_back(parts[i].path);
		m_crumbs.push_back({CRect(x, row.top, x + dots, row.bottom), _T("..."), {}});
		x += dots + arrow;
	}
	for(size_t i = first; i < parts.size(); i++)
	{
		const int right = std::min(x + width(parts[i]), static_cast<int>(row.right));
		m_crumbs.push_back({CRect(x, row.top, right, row.bottom), parts[i].text, parts[i].path});
		x = right + arrow;
	}
	dc.SelectObject(oldFont);
}


void CFileBrowserBar::Layout()
{
	if(!m_search)
		return;
	CRect search = SearchRect();
	if(m_search.GetWindowTextLength())
		search.right = std::max(ClearRect().left - S(1), search.left + S(10));
	m_search.MoveWindow(search);
	m_path.MoveWindow(PathRect());
	for(int i = 0; i < NumButtons; i++)
	{
		m_tips.DelTool(this, i + 1);
		m_tips.AddTool(this, Lang::Tr(ButtonTips[i]), ButtonRect(i), i + 1);
	}
	PlaceCrumbs();
	Invalidate(FALSE);
}


void CFileBrowserBar::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	Layout();
}


void CFileBrowserBar::FolderChanged()
{
	if(!m_hWnd)
		return;
	m_hot = m_pressed = None;
	PlaceCrumbs();
	Invalidate(FALSE);
}


void CFileBrowserBar::OnPaint()
{
	CPaintDC paint(this);
	CRect client;
	GetClientRect(client);
	CDC dc;
	CBitmap bitmap;
	dc.CreateCompatibleDC(&paint);
	bitmap.CreateCompatibleBitmap(&paint, client.Width(), client.Height());
	auto *oldBitmap = dc.SelectObject(&bitmap);
	auto *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	const COLORREF face = DarkUI::Color(COLOR_BTNFACE), text = DarkUI::Color(COLOR_BTNTEXT), dim = Mix(text, face, 55), hot = Mix(text, face, 14);
	dc.FillSolidRect(client, face);
	dc.SetBkMode(TRANSPARENT);

	const auto icon = [&](int image, const CRect &rect, bool enabled, const TCHAR *fallback)
	{
		if(m_hasIcons)
		{
			m_icons.Draw(&dc, image, rect.TopLeft() + CPoint((rect.Width() - S(16)) / 2, (rect.Height() - S(16)) / 2), ILD_TRANSPARENT);
			if(!enabled)
				TimelineDraw::Shade(dc, rect, 160, face);
		} else
		{
			CRect r = rect;
			dc.SetTextColor(enabled ? text : dim);
			dc.DrawText(fallback, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
		}
	};
	const bool listen = TrackerSettings::Instance().browserListen, favorite = IsFavorite(m_files->BrowserFolder());
	static constexpr const TCHAR *names[] = {_T("<"), _T(">"), _T("^"), _T("*"), _T("="), _T("\x266A")};
	for(int i = 0; i < NumButtons; i++)
	{
		const CRect rect = ButtonRect(i);
		const bool enabled = ButtonEnabled(i), checked = i == Listen && listen, over = m_hot == i && enabled;
		if(!DarkUI::ToolButton(dc, rect, enabled, over, m_pressed == i, checked) && (over || checked))
			dc.FillSolidRect(rect, checked ? Mix(DarkUI::Color(COLOR_HIGHLIGHT), face, 60) : hot);
		icon(i == Places && favorite ? 6 : i, rect, enabled, names[i]);
	}

	if(!m_path.IsWindowVisible())
	{
		for(size_t i = 0; i < m_crumbs.size(); i++)
		{
			CRect rect = m_crumbs[i].rect;
			const bool last = i + 1 == m_crumbs.size();
			if(m_hot == Crumbs + static_cast<int>(i))
				TimelineDraw::Fill(dc, rect, hot);
			dc.SetTextColor(last || m_hot == Crumbs + static_cast<int>(i) ? text : dim);
			rect.DeflateRect(S(4), 0);
			dc.DrawText(m_crumbs[i].text, rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
			if(!last)
			{
				CRect arrow(m_crumbs[i].rect.right, rect.top, m_crumbs[i + 1].rect.left, rect.bottom);
				dc.SetTextColor(dim);
				dc.DrawText(_T("\x203A"), arrow, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
			}
		}
	}
	if(m_search.GetWindowTextLength())
	{
		if(m_hot == ClearButton)
			TimelineDraw::Fill(dc, ClearRect(), hot);
		icon(7, ClearRect(), true, _T("x"));
	}
	paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	dc.SelectObject(oldFont);
	dc.SelectObject(oldBitmap);
}


////////////////////////////////////////////////////////////////////////////////
// Мышь и клавиши

void CFileBrowserBar::SetHot(int hot)
{
	if(m_hot == hot)
		return;
	m_hot = hot;
	Invalidate(FALSE);
}


void CFileBrowserBar::OnMouseMove(UINT, CPoint point)
{
	if(!m_tracking)
	{
		TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m_hWnd, 0};
		m_tracking = ::TrackMouseEvent(&track) != FALSE;
	}
	SetHot(HitTest(point));
}


void CFileBrowserBar::OnMouseLeave()
{
	m_tracking = false;
	SetHot(None);
}


void CFileBrowserBar::OnLButtonDown(UINT, CPoint point)
{
	m_pressed = HitTest(point);
	SetCapture();
	Invalidate(FALSE);
	// Меню открываются по нажатию, как везде
	if(m_pressed == Places || m_pressed == View)
	{
		const int button = m_pressed;
		ReleaseCapture();
		CPoint at(ButtonRect(button).left, ButtonRect(button).bottom);
		ClientToScreen(&at);
		UpdateWindow();
		if(button == Places)
			PlacesMenu();
		else
			ViewMenu(at);
		m_pressed = m_hot = None;
		Invalidate(FALSE);
	}
}


void CFileBrowserBar::OnLButtonUp(UINT, CPoint point)
{
	if(::GetCapture() == m_hWnd)
		ReleaseCapture();
	const int pressed = std::exchange(m_pressed, static_cast<int>(None));
	Invalidate(FALSE);
	if(pressed == None || pressed != HitTest(point) || (pressed < NumButtons && !ButtonEnabled(pressed)))
		return;
	switch(pressed)
	{
	case Back: m_files->Travel(true); return;
	case Forward: m_files->Travel(false); return;
	case Up: m_files->FolderUp(); return;
	case Listen:
		TrackerSettings::Instance().browserListen = !TrackerSettings::Instance().browserListen;
		if(!TrackerSettings::Instance().browserListen)
			CMainFrame::GetMainFrame()->StopPreview();
		return;
	case ClearButton: ClearSearch(); m_files->SetFocus(); return;
	case PathRow: EditPath(); return;
	}
	if(const size_t crumb = pressed - Crumbs; crumb < m_crumbs.size())
	{
		if(m_crumbs[crumb].path.empty())
			ParentsMenu();
		else if(crumb + 1 == m_crumbs.size())
			EditPath();  // уже здесь
		else
			Go(m_crumbs[crumb].path);
	}
}


void CFileBrowserBar::OnRButtonUp(UINT, CPoint point)
{
	ClientToScreen(&point);
	ViewMenu(point);
}


BOOL CFileBrowserBar::PreTranslateMessage(MSG *msg)
{
	if(m_tips)
		m_tips.RelayEvent(msg);
	if(msg->message == WM_KEYDOWN && msg->hwnd == m_path.m_hWnd && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE))
	{
		FinishPath(msg->wParam == VK_RETURN);
		return TRUE;
	}
	if(msg->message == WM_KEYDOWN && msg->hwnd == m_search.m_hWnd)
	{
		switch(msg->wParam)
		{
		case VK_ESCAPE:
			ClearSearch();
			m_files->SetFocus();
			return TRUE;
		case VK_RETURN:
			ApplySearch();
			[[fallthrough]];
		case VK_TAB:
			m_files->SetFocus();
			return TRUE;
		case VK_UP:
		case VK_DOWN:
			// Из поля поиска сразу по списку
			ApplySearch();
			m_files->SetFocus();
			m_files->SendMessage(WM_KEYDOWN, msg->wParam, msg->lParam);
			return TRUE;
		}
	}
	return CWnd::PreTranslateMessage(msg);
}


////////////////////////////////////////////////////////////////////////////////
// Поиск

void CFileBrowserBar::FocusSearch()
{
	m_search.SetFocus();
	m_search.SetSel(0, -1);
}


void CFileBrowserBar::ClearSearch()
{
	if(!m_hWnd || !m_search.GetWindowTextLength())
		return;
	m_search.SetWindowText(_T(""));
	ApplySearch();
	Layout();
}


void CFileBrowserBar::OnSearchChanged()
{
	Layout();
	if(m_timer)
		KillTimer(m_timer);
	m_timer = SetTimer(1, 150, nullptr);
}


void CFileBrowserBar::OnTimer(UINT_PTR id)
{
	if(id == m_timer)
		ApplySearch();
}


void CFileBrowserBar::ApplySearch()
{
	if(m_timer)
		KillTimer(std::exchange(m_timer, 0));
	CString text;
	m_search.GetWindowText(text);
	m_files->SetInstrumentLibraryFilter(mpt::ToWin(text.Trim()));
}


////////////////////////////////////////////////////////////////////////////////
// Переходы

void CFileBrowserBar::Go(const mpt::PathString &path)
{
	m_files->SetFullInstrumentLibraryPath(path);
}


void CFileBrowserBar::EditPath()
{
	m_path.SetWindowText(m_files->BrowserLocation().ToCString());
	m_path.ShowWindow(SW_SHOW);
	m_path.SetFocus();
	m_path.SetSel(0, -1);
}


void CFileBrowserBar::OnPathDone() { FinishPath(false); }


void CFileBrowserBar::FinishPath(bool apply)
{
	if(!m_path.IsWindowVisible())
		return;
	CString text;
	m_path.GetWindowText(text);
	const bool focused = ::GetFocus() == m_path.m_hWnd;
	m_path.ShowWindow(SW_HIDE);
	if(focused)
		m_files->SetFocus();
	Invalidate(FALSE);
	if(!apply)
		return;
	text.Trim(_T(" \t\""));
	const auto path = mpt::PathString::FromCString(text);
	if(mpt::native_fs{}.is_directory(path) || mpt::native_fs{}.is_file(path))
		Go(path);
	else if(!text.IsEmpty())
		MessageBeep(MB_ICONWARNING);
}


static CString EscapeMenu(CString text)
{
	text.Replace(_T("&"), _T("&&"));
	return text;
}


void CFileBrowserBar::ParentsMenu()
{
	CMenu menu;
	menu.CreatePopupMenu();
	for(size_t i = 0; i < m_hiddenParents.size(); i++)
		menu.AppendMenu(MF_STRING, 1 + i, EscapeMenu(m_hiddenParents[i].ToCString()));
	CPoint at(m_crumbs.front().rect.left, m_crumbs.front().rect.bottom);
	ClientToScreen(&at);
	if(const size_t id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this); id > 0 && id <= m_hiddenParents.size())
		Go(mpt::PathString{m_hiddenParents[id - 1]});
}


void CFileBrowserBar::PlacesMenu()
{
	enum : UINT { Toggle = 1, Browse, Explorer, First = 10 };
	std::vector<mpt::PathString> places;
	CMenu menu;
	menu.CreatePopupMenu();
	const auto add = [&](const mpt::PathString &path, const CString &text)
	{
		places.push_back(path);
		menu.AppendMenu(MF_STRING, First + places.size() - 1, text);
	};
	// Имя папки и где она лежит
	const auto folder = [&](const mpt::PathString &path)
	{
		CString whole = path.ToCString().TrimRight(_T('\\'));
		const int cut = whole.ReverseFind(_T('\\'));
		TCHAR parent[MAX_PATH] = _T("");
		if(cut > 0)
			::PathCompactPathEx(parent, whole.Left(cut + 1), 40, 0);
		add(path, EscapeMenu(cut > 0 ? whole.Mid(cut + 1) + _T("  \x2014  ") + parent : whole + _T("\\")));
	};
	const auto separator = [&] { menu.AppendMenu(MF_SEPARATOR); };

	const auto here = m_files->BrowserFolder();
	menu.AppendMenu(MF_STRING, Toggle, IsFavorite(here) ? _T("&Remove This Folder from Favorites") : _T("&Add This Folder to Favorites"));
	separator();
	const auto favorites = Favorites();
	for(const auto &path : favorites)
		folder(path);
	if(!favorites.empty())
		separator();
	const auto samples = TrackerSettings::Instance().PathSamples.GetDefaultDir(), instruments = TrackerSettings::Instance().PathInstruments.GetDefaultDir(), songs = TrackerSettings::Instance().PathSongs.GetDefaultDir();
	const size_t before = places.size();
	if(!songs.empty())
		add(songs, _T("S&ongs Folder"));
	if(!samples.empty())
		add(samples, _T("&Samples Folder"));
	if(!instruments.empty())
		add(instruments, _T("&Instruments Folder"));
	if(places.size() != before)
		separator();
	auto recent = ReadFolders(TrackerSettings::Instance().browserRecent);
	recent.erase(std::remove_if(recent.begin(), recent.end(), [](const mpt::PathString &path) { return IsFavorite(path); }), recent.end());
	for(const auto &path : recent)
		folder(path);
	if(!recent.empty())
		separator();
	for(DWORD drives = ::GetLogicalDrives(), letter = 0; letter < 26; letter++)
	{
		if(!(drives & (1u << letter)))
			continue;
		const TCHAR root[] = {static_cast<TCHAR>(_T('A') + letter), _T(':'), _T('\\'), 0};
		add(mpt::PathString::FromNative(root), CString(root) + (::GetDriveType(root) == DRIVE_REMOTE ? _T("\t") + Lang::Tr(_T("Network")) : CString()));
	}
	separator();
	menu.AppendMenu(MF_STRING, Browse, _T("&Browse..."));
	menu.AppendMenu(MF_STRING, Explorer, _T("Open in &Explorer"));

	CPoint at(ButtonRect(Places).left, ButtonRect(Places).bottom);
	ClientToScreen(&at);
	const UINT id = static_cast<UINT>(menu.TrackPopupMenu(TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, this));
	if(id == Toggle)
	{
		ToggleFavorite(here);
		Invalidate(FALSE);
	} else if(id == Browse)
	{
		BrowseForFolder dlg(here, _T("Select a new instrument library folder..."));
		if(dlg.Show())
			Go(dlg.GetDirectory());
	} else if(id == Explorer)
	{
		CTrackApp::OpenDirectory(m_files->BrowserLocation());
	} else if(id >= First && id - First < places.size())
	{
		const auto path = places[id - First];
		if(mpt::native_fs{}.is_directory(path))
			Go(path);
		else
			MessageBeep(MB_ICONWARNING);
	}
}


void CFileBrowserBar::ViewMenu(CPoint screen)
{
	m_files->ViewMenu(screen);
	Invalidate(FALSE);
}


////////////////////////////////////////////////////////////////////////////////
// Полоса под списком: что за файл выбран

BEGIN_MESSAGE_MAP(CFilePreview, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_SIZE()
END_MESSAGE_MAP()


bool CFilePreview::Open(CWnd &parent, CModTree &files)
{
	m_files = &files;
	return Create(AfxRegisterWndClass(0, ::LoadCursor(nullptr, IDC_ARROW)), _T(""), WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, CRect(0, 0, 10, 10), &parent, 0x7002) != FALSE;
}


int CFilePreview::Height() const { return HighDPISupport::ScalePixels(70, m_hWnd); }


void CFilePreview::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	Invalidate(FALSE);
}


void CFilePreview::Clear()
{
	if(!m_hWnd || (m_name.IsEmpty() && m_peaks.empty()))
		return;
	m_name.Empty();
	m_details.Empty();
	m_sound.Empty();
	m_peaks.clear();
	Invalidate(FALSE);
}


void CFilePreview::SetFile(const CString &name, const CString &details)
{
	if(!m_hWnd)
		return;
	m_name = name;
	m_details = details;
	m_sound.Empty();
	m_peaks.clear();
	Invalidate(FALSE);
}


void CFilePreview::SetSound(const CSoundFile &sndFile)
{
	if(!m_hWnd || m_name.IsEmpty())
		return;
	m_peaks.clear();
	m_sound.Empty();
	// У инструмента из нескольких сэмплов показываем первый непустой
	for(SAMPLEINDEX smp = 1; smp <= sndFile.GetNumSamples(); smp++)
	{
		const ModSample &sample = sndFile.GetSample(smp);
		if(!sample.HasSampleData() || !sample.nLength)
			continue;
		const uint32 rate = std::max(sample.GetSampleRate(sndFile.GetType()), uint32(1));
		m_sound.Format(Lang::Tr(sample.GetNumChannels() > 1 ? _T("%.2f s, %u Hz, %d bit, stereo") : _T("%.2f s, %u Hz, %d bit, mono")), sample.nLength / static_cast<double>(rate), rate, sample.GetElementarySampleSize() * 8);
		const size_t columns = std::min<size_t>(sample.nLength, 512), channels = sample.GetNumChannels();
		m_peaks.resize(columns);
		for(size_t i = 0; i < columns; i++)
		{
			const size_t from = static_cast<size_t>(static_cast<uint64>(sample.nLength) * i / columns), to = static_cast<size_t>(static_cast<uint64>(sample.nLength) * (i + 1) / columns);
			float low = 1, high = -1;
			for(size_t at = from * channels; at < std::max(to, from + 1) * channels; at++)
			{
				const float value = sample.uFlags[CHN_16BIT] ? sample.sample16()[at] / 32768.0f : sample.sample8()[at] / 128.0f;
				low = std::min(low, value);
				high = std::max(high, value);
			}
			m_peaks[i] = {low, high};
		}
		break;
	}
	Invalidate(FALSE);
}


void CFilePreview::OnPaint()
{
	CPaintDC paint(this);
	CRect client;
	GetClientRect(client);
	CDC dc;
	CBitmap bitmap;
	dc.CreateCompatibleDC(&paint);
	bitmap.CreateCompatibleBitmap(&paint, client.Width(), client.Height());
	auto *oldBitmap = dc.SelectObject(&bitmap);
	auto *oldFont = dc.SelectObject(CFont::FromHandle(CMainFrame::GetGUIFont()));
	const auto S = [this](int pixels) { return HighDPISupport::ScalePixels(pixels, m_hWnd); };
	const COLORREF face = DarkUI::Color(COLOR_BTNFACE), text = DarkUI::Color(COLOR_BTNTEXT), dim = Mix(text, face, 60);
	dc.FillSolidRect(client, face);
	dc.SetBkMode(TRANSPARENT);
	CRect wave(S(2), S(3), client.right - S(2), client.bottom - S(34));
	DarkUI::Panel(dc, wave, DarkUI::Color(COLOR_WINDOW), Mix(text, face, 15));
	wave.DeflateRect(S(3), S(3));
	if(!m_peaks.empty() && wave.Width() > 0 && wave.Height() > 2)
	{
		const double middle = (wave.top + wave.bottom) / 2.0, half = wave.Height() / 2.0;
		const COLORREF color = Mix(DarkUI::Color(COLOR_HOTLIGHT), text, 80);
		for(int x = 0; x < wave.Width(); x++)
		{
			const size_t from = x * m_peaks.size() / wave.Width(), to = std::max(from + 1, (x + 1) * m_peaks.size() / wave.Width());
			float low = 1, high = -1;
			for(size_t i = from; i < std::min(to, m_peaks.size()); i++)
			{
				low = std::min(low, m_peaks[i].first);
				high = std::max(high, m_peaks[i].second);
			}
			const int top = static_cast<int>(std::floor(middle - high * half)), bottom = static_cast<int>(std::ceil(middle - low * half));
			dc.FillSolidRect(wave.left + x, top, 1, std::max(bottom - top, 1), color);
		}
	}
	CRect line(S(4), client.bottom - S(32), client.right - S(4), client.bottom - S(17));
	dc.SetTextColor(text);
	dc.DrawText(m_name.IsEmpty() ? Lang::Tr(_T("No file selected")) : m_name, line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	line.OffsetRect(0, S(15));
	dc.SetTextColor(dim);
	dc.DrawText(m_sound.IsEmpty() ? m_details : m_sound, line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	dc.SelectObject(oldFont);
	dc.SelectObject(oldBitmap);
}


void CFilePreview::OnLButtonDown(UINT, CPoint)
{
	if(!m_name.IsEmpty())
		m_files->ReplaySelected();
}

OPENMPT_NAMESPACE_END
