/*
 * BuiltinEffectEditor.h
 * ---------------------
 * Purpose: Window of OpenFMT's built-in effects: a graph of what the effect does and knobs.
 * Notes  : One window for all built-in effects. The effect lists its knob groups and fills
 *          the graph; the window only draws them and turns mouse moves into parameter values.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../AbstractVstEditor.h"
#include "../../soundlib/plugins/BuiltinEffect.h"

OPENMPT_NAMESPACE_BEGIN

class BuiltinEffectPanel : public CWnd
{
public:
	explicit BuiltinEffectPanel(BuiltinEffect &effect) : m_effect(effect) { }
	bool Create(CWnd *parent);
	CSize ContentSize() const { return m_size; }
	void Refresh();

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

	BuiltinEffect &m_effect;
	std::vector<Knob> m_knobs;
	std::vector<Group> m_groups;
	CRect m_graphRect, m_meterRect;
	CSize m_size;
	BuiltinEffect::GraphData m_graph;
	std::vector<float> m_values;
	float m_meter = 0.0f;
	CFont m_font, m_boldFont, m_smallFont;
	int m_dragKnob = -1;
	int m_dragStartY = 0;
	float m_dragStartValue = 0.0f;

	int Px(int v) const;
	void Layout();
	int KnobAt(CPoint pt) const;
	void SetValue(PlugParamIndex param, float value);
	CString ValueText(PlugParamIndex param);
	void DrawGraph(CDC &dc, void *graphics);
	void DrawMeter(CDC &dc);
	void DrawKnob(CDC &dc, void *graphics, const Knob &knob, bool active);

	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnLButtonDown(UINT flags, CPoint pt);
	afx_msg void OnLButtonUp(UINT flags, CPoint pt);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint pt);
	afx_msg void OnMouseMove(UINT flags, CPoint pt);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint pt);
	afx_msg void OnCaptureChanged(CWnd *wnd);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnDestroy();
	DECLARE_MESSAGE_MAP()
};


class BuiltinEffectEditor : public CAbstractVstEditor
{
public:
	explicit BuiltinEffectEditor(BuiltinEffect &effect);

	bool OpenEditor(CWnd *parent) override;
	bool IsResizable() const override { return false; }
	bool SetSize(int contentWidth, int contentHeight) override;
	void UpdateParamDisplays() override;
	void UpdateParam(int32 param) override;

protected:
	BuiltinEffectPanel m_panel;
};

OPENMPT_NAMESPACE_END
