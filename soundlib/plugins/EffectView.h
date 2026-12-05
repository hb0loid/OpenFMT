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

#include <cmath>
#include <functional>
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
	static constexpr PlugParamIndex NoParameter = static_cast<PlugParamIndex>(-1);
	struct ParamChoice
	{
		const TCHAR *label;
		float value;
	};
	struct GraphAxisControl
	{
		PlugParamIndex param = NoParameter;
		double position = 0;
		std::function<float(double)> valueAt;

		static GraphAxisControl Fixed(double position) { return {NoParameter, position, {}}; }
		static GraphAxisControl Linear(PlugParamIndex param, float value, double min, double max)
		{
			return {param, min + value * (max - min), [=](double position) { return static_cast<float>((position - min) / (max - min)); }};
		}
		static GraphAxisControl Log(PlugParamIndex param, float value, double min, double max)
		{
			const double ratio = std::log(max / min);
			return {param, min * std::exp(value * ratio), [=](double position) { return static_cast<float>(std::log(position / min) / ratio); }};
		}
	};
	struct GraphControl
	{
		GraphAxisControl x, y;
		PlugParamIndex wheel = NoParameter;
		bool enabled = true;
		const char *label = "";
		enum Trace { Primary, Secondary, Neutral } trace = Primary;
	};
	struct GraphData
	{
		enum Style { None, Lines, Stems };
		Style style = None;
		double xMin = 0, xMax = 1, yMin = -1, yMax = 1;
		double lockedXMax = 0;
		bool xLog = false;
		bool secondarySignal = false;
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
	virtual bool HasControlGraph() const { return false; }
	virtual void FillControlGraph(GraphData &) const { }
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
	// Recalculate measured previews after control updates settle.
	virtual uint32 GraphRefreshDelay() const { return 0; }
	virtual const std::vector<ParamChoice> *ParamChoices(PlugParamIndex) const { return nullptr; }
};

OPENMPT_NAMESPACE_END

#endif // MODPLUG_TRACKER
