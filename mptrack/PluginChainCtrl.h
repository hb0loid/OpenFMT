/*
 * PluginChainCtrl.h
 * -----------------
 * Purpose: A column of effect slots: one row per effect of a chain and a row to add one.
 * Notes  : Click opens the effect, the lamp on the left bypasses it, dragging a row
 *          reorders the chain, the right button has everything else.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "PluginChain.h"
#include <vector>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;

class PluginChainCtrl final : public CWnd
{
public:
	bool Create(CWnd *parent, UINT id);
	void SetTarget(CModDoc *doc, ChainTarget target);
	void Refresh();
	int RowHeight() const;
	// Высота, при которой видны все эффекты и строка добавления.
	int FullHeight() const;
	int FittedHeight() const;
	void SetHeightLimit(int height) { m_heightLimit = std::max(0, height); }
	void SetPanelHeight(int height) { SetHeightLimit(height); m_fillHeight = true; }

protected:
	CModDoc *m_doc = nullptr;
	ChainTarget m_target;
	std::vector<PLUGINDEX> m_chain;
	int m_heightLimit = 0;
	bool m_fillHeight = false;
	int m_scroll = 0;  // первая видимая строка
	int m_hover = -1;
	int m_dragRow = -1;
	int m_dropRow = -1;
	int m_wetRow = -1;     // чью долю обработанного звука тянут
	double m_wet = 0;      // без округления
	int m_wetX = 0;
	bool m_hoverWet = false;
	CPoint m_dragStart;
	bool m_dragging = false;
	bool m_tracking = false;

	int Rows() const { return static_cast<int>(m_chain.size()) + 1; }
	int RowAt(CPoint point) const;
	CRect RowRect(int row) const;
	CRect PanelAddRect() const;
	CRect LampRect(int row) const;
	// Ползунок доли обработанного звука; в узком списке его нет.
	CRect WetRect(int row) const;
	void DragWet(CPoint point);
	void ShowMenu(int row, CPoint screen);
	void OpenEditor(int row);

	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg LRESULT OnMouseLeave(WPARAM, LPARAM);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
