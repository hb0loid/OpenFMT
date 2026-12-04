/*
 * EffectView.h
 * ------------
 * Purpose: What the effect window shows: knob groups and a graph of what the effect does.
 * Notes  : OpenFMT's own effects describe themselves; the other built-in effects get a view
 *          from mptrack/plugins/EffectViews.cpp without changes to their processing.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#ifdef MODPLUG_TRACKER

#include "PlugInterface.h"

#include <vector>

OPENMPT_NAMESPACE_BEGIN

class EffectView
{
public:
	struct EditorGroup
	{
		const char *name;
		std::vector<PlugParamIndex> params;
	};
	struct GraphControl
	{
		PlugParamIndex frequency, gain, wheel;
		double frequencyMin, frequencyMax;
		double gainMin, gainMax;
		bool enabled = true;
	};
	struct GraphData
	{
		enum Style { None, Lines, Stems };
		Style style = None;
		double xMin = 0, xMax = 1, yMin = -1, yMax = 1;
		bool xLog = false;
		const char *xUnit = "";
		const char *yUnit = "";
		std::vector<double> xGrid, yGrid;
		// Точки равномерно от xMin до xMax (по логарифму, если xLog).
		// Lines: вторая кривая бледнее. Stems: первая вверх от середины, вторая вниз.
		std::vector<float> curves[2];
		std::vector<GraphControl> controls;
		CString caption;
	};

	virtual ~EffectView() = default;

	virtual std::vector<EditorGroup> EditorGroups() const = 0;
	virtual void FillGraph(GraphData &) const { }
	// Число шагов у ступенчатого параметра (0 — плавный).
	virtual int ParamSteps(PlugParamIndex) const { return 0; }
	// Ручка от середины (усиление с нулём посередине).
	virtual bool IsBipolar(PlugParamIndex) const { return false; }
	virtual float DefaultValue(PlugParamIndex) const { return 0.0f; }
	// Короткое имя ручки вместо имени параметра (nullptr — имя параметра).
	virtual const char *ParamName(PlugParamIndex) const { return nullptr; }
	// Шкала справа от графика (ослабление компрессора), дБ <= 0.
	virtual bool HasMeter() const { return false; }
	virtual float Meter() const { return 0.0f; }
	// График зависит от темпа: пересчитывать раз в секунду, а не только при смене ручек.
	virtual bool FollowsTempo() const { return false; }
};

OPENMPT_NAMESPACE_END

#endif // MODPLUG_TRACKER
