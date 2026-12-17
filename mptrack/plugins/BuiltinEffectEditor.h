/*
 * BuiltinEffectEditor.h
 * ---------------------
 * Purpose: Window of OpenFMT's built-in effects: a graph of what the effect does and knobs.
 * Notes  : One window for all built-in effects. The view (EffectView) lists the knob groups
 *          and fills the graph; the window only draws them and turns mouse moves into values.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../AbstractVstEditor.h"
#include "../../soundlib/plugins/EffectView.h"
#include <array>
#include <memory>

OPENMPT_NAMESPACE_BEGIN

class BuiltinEffectPanel : public CWnd
{
public:
	BuiltinEffectPanel(IMixPlugin &plugin, EffectView &view) : m_plugin(plugin), m_view(view) { }
	bool Create(CWnd *parent);
	CSize ContentSize() const { return m_size; }
	void Refresh(bool force = false);
	static void DrawFrames();

protected:
	struct Knob
	{
		PlugParamIndex param;
		CRect cell, dial;
	};
	struct Group
	{
		CString name;
		CRect frame;
	};

	IMixPlugin &m_plugin;
	EffectView &m_view;
	std::vector<Knob> m_knobs;
	std::vector<Group> m_groups;
	struct Plot
	{
		CRect rect;
		EffectView::GraphData graph;
	};
	std::array<Plot, 2> m_plots;
	CRect m_meterRect;
	CSize m_size;
	ULONGLONG m_lastTempoCheck = 0;
	ULONGLONG m_graphDue = 0;
	std::vector<float> m_values;
	float m_meter = 0.0f, m_meterBar = 0.0f;
	DWORD m_meterTime = 0;
	CFont m_font, m_boldFont, m_smallFont;
	int m_dragKnob = -1;
	int m_dragPoint = -1;
	int m_dragPlot = -1;
	int m_hoverPlot = -1, m_hoverPoint = -1;
	bool m_trackingMouse = false;
	double m_lockedXMax = 0;
	CPoint m_dragStart, m_dragLast;
	double m_dragStartX = 0, m_dragStartGraphY = 0;
	float m_dragStartXValue = 0, m_dragStartYValue = 0;
	int m_dragStartY = 0;
	float m_dragStartValue = 0.0f;

	int Px(int v) const;
	void Layout();
	int KnobAt(CPoint pt) const;
	int PlotAt(CPoint pt) const;
	int GraphPointAt(const Plot &plot, CPoint pt) const;
	CRect PlotArea(const Plot &plot) const;
	float GraphY(const Plot &plot, double y) const;
	CPoint GraphPoint(const Plot &plot, const EffectView::GraphControl &control) const;
	void MoveGraphPoint(CPoint pt);
	void UpdateGraphHover(CPoint pt);
	void SetGraphHover(int plot, int point);
	void SetGraphCursor(const EffectView::GraphControl &control);
	CString GraphControlText(const EffectView::GraphControl &control);
	void SetValue(PlugParamIndex param, float value);
	void ChooseValue(const Knob &knob, const std::vector<EffectView::ParamChoice> &choices);
	CString ValueText(PlugParamIndex param);
	void DrawGraph(CDC &dc, void *graphics, int plotIndex);
	void DrawMeter(CDC &dc);
	void DrawKnob(CDC &dc, void *graphics, const Knob &knob, bool active);

	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnLButtonDown(UINT flags, CPoint pt);
	afx_msg void OnLButtonUp(UINT flags, CPoint pt);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint pt);
	afx_msg void OnMouseMove(UINT flags, CPoint pt);
	afx_msg void OnMouseLeave();
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint pt);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnDestroy();
	DECLARE_MESSAGE_MAP()
};


class BuiltinEffectEditor : public CAbstractVstEditor
{
public:
	BuiltinEffectEditor(IMixPlugin &plugin, EffectView &view, std::unique_ptr<EffectView> ownedView = nullptr);

	bool OpenEditor(CWnd *parent) override;
	bool IsResizable() const override { return false; }
	bool SetSize(int contentWidth, int contentHeight) override;
	void UpdateParamDisplays() override;
	void UpdateParam(int32 param) override;

protected:
	std::unique_ptr<EffectView> m_ownedView;  // вид для эффектов, которые сами его не задают
	BuiltinEffectPanel m_panel;
};

OPENMPT_NAMESPACE_END
