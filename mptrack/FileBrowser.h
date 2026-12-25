/*
 * FileBrowser.h
 * -------------
 * Purpose: The bar above the file list of the tree view (navigation, path, search) and the preview strip below it.
 * Authors: OpenFMT contributors
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "CImageListEx.h"

#include <atomic>
#include <memory>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CModTree;
class CSoundFile;

// Какие файлы показывать и с каким значком. Своя копия настроек: поиск по подпапкам идёт в отдельном потоке.
struct BrowserFileTypes
{
	enum { Reject = -1, Unknown = -2 };

	std::vector<const char *> modules;
	std::vector<mpt::PathString> media;
	bool files = true, folders = true, all = false;

	int Image(const mpt::PathString &fileName) const;
};


struct BrowserEntry
{
	mpt::winstring name;  // у найденного в подпапках — путь от текущей папки
	uint64 size;
	uint64 modtime;
	uint32 image;
	bool hidden;
};


// Обход подпапок. Поток отцеплен и держит только эти данные: сеть может отвечать долго, ждать его нельзя.
class BrowserSearch
{
public:
	static constexpr size_t MaxFiles = 50000;

	BrowserSearch(mpt::PathString folder, BrowserFileTypes types);
	~BrowserSearch();
	// Забрать найденное с прошлого раза; false — обход закончен.
	bool Take(std::vector<BrowserEntry> &found);

private:
	struct State;
	std::shared_ptr<State> m_state;
};


// Все слова в любом порядке, либо * и ? как в именах файлов.
class BrowserFilter
{
public:
	explicit BrowserFilter(const mpt::winstring &text);
	bool Finds(const mpt::winstring &name) const;

private:
	static mpt::winstring Lower(mpt::winstring s);
	std::vector<mpt::winstring> m_words;
	mpt::winstring m_mask;
};


class CFileBrowserBar : public CWnd
{
public:
	bool Open(CWnd &parent, CModTree &files);
	int Height() const;
	void FolderChanged();
	void FocusSearch();
	void ClearSearch();
	void EditPath();
	void ViewMenu(CPoint screen);

	static std::vector<mpt::PathString> Favorites();
	static bool IsFavorite(const mpt::PathString &folder);
	static void ToggleFavorite(const mpt::PathString &folder);
	static void AddRecent(const mpt::PathString &folder);

protected:
	enum Button { Back, Forward, Up, Places, View, Listen, NumButtons };
	enum : int { None = -1, Crumbs = 100, PathRow = 1000, ClearButton = 1001 };
	struct Crumb
	{
		CRect rect;
		CString text;
		mpt::PathString path;  // пусто — «…», за ним спрятано начало пути
	};

	CModTree *m_files = nullptr;
	CEdit m_search, m_path;
	CToolTipCtrl m_tips;
	CImageListEx m_icons;
	int m_iconSize = 0;
	bool m_hasIcons = false;
	std::vector<Crumb> m_crumbs;
	std::vector<mpt::PathString> m_hiddenParents;
	int m_hot = None, m_pressed = None;
	UINT_PTR m_timer = 0;
	bool m_tracking = false;

	int S(int pixels) const;
	CRect ButtonRect(int button) const;
	CRect PathRect() const;
	CRect SearchRect() const;
	CRect ClearRect() const;
	int HitTest(CPoint point) const;
	bool ButtonEnabled(int button) const;
	void PlaceCrumbs();
	void Layout();
	void SetHot(int hot);
	void PlacesMenu();
	void ParentsMenu();
	void Go(const mpt::PathString &path);
	void ApplySearch();
	void FinishPath(bool apply);
	void LoadIcons();

	BOOL PreTranslateMessage(MSG *msg) override;
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnSearchChanged();
	afx_msg void OnPathDone();
	afx_msg LRESULT OnDPIChanged(WPARAM, LPARAM);
	DECLARE_MESSAGE_MAP()
};


class CFilePreview : public CWnd
{
public:
	bool Open(CWnd &parent, CModTree &files);
	int Height() const;
	void Clear();
	// Файл выбран: имя, размер и время известны сразу
	void SetFile(const CString &name, const CString &details);
	// Файл загружен: форма волны и подробности о звуке
	void SetSound(const CSoundFile &sndFile);

protected:
	CModTree *m_files = nullptr;
	CString m_name, m_details, m_sound;
	std::vector<std::pair<float, float>> m_peaks;

	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnSize(UINT type, int cx, int cy);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
