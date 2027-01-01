/*
 * Timeline.cpp
 * ------------
 * Purpose: Song timeline: data, storage and playback of piano roll parts.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "Timeline.h"
#include "Sndfile.h"
#include "mod_specifications.h"
#include "MIDIEvents.h"
#include "OFM8Patch.h"
#include "OPL.h"
#include "Nanowarp.h"
#include "RubberBand.h"
#include "plugins/PlugInterface.h"
#include "mpt/io/io.hpp"
#include "mpt/io/io_stdstream.hpp"
#include "../common/FileReader.h"

#include <atomic>
#include <cmath>
#include <istream>
#include <limits>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#ifdef MODPLUG_TRACKER
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#endif

// Без библиотеки в путях сборки сэмпл просто меняет высоту вместе со скоростью.
#if __has_include(<SignalsmithStretch/signalsmith-stretch.h>)
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4244 4267 4305)
#endif
#include <SignalsmithStretch/signalsmith-stretch.h>
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif
#define TIMELINE_STRETCH
#endif

OPENMPT_NAMESPACE_BEGIN

namespace Timeline
{

bool Data::IsAudible(size_t track) const
{
	if(track >= tracks.size() || IsMuted(track))
		return false;
	if(std::none_of(tracks.begin(), tracks.end(), [](const Track &t) { return t.solo; }))
		return true;
	const int folder = Folder(track);
	return tracks[track].solo || (folder >= 0 && tracks[folder].solo);
}


int Data::Folder(size_t track) const
{
	if(track >= tracks.size() || !tracks[track].nested)
		return -1;
	while(track > 0)
		if(!tracks[--track].nested)
			return static_cast<int>(track);
	return -1;
}


size_t Data::GroupEnd(size_t track) const
{
	size_t end = track + 1;
	if(IsFolder(track))
		while(end < tracks.size() && tracks[end].nested)
			end++;
	return end;
}


bool Data::IsMuted(size_t track) const
{
	const int folder = Folder(track);
	return tracks[track].mute || (folder >= 0 && tracks[folder].mute);
}


std::pair<float, float> Data::Gain(size_t track) const
{
	std::pair<float, float> gain{tracks[track].volume, tracks[track].pan};
	if(const int folder = Folder(track); folder >= 0)
	{
		gain.first *= tracks[folder].volume;
		gain.second = std::clamp(gain.second + tracks[folder].pan, -1.0f, 1.0f);
	}
	return gain;
}


PLUGINDEX Data::EffectStart(size_t track) const
{
	const int folder = Folder(track);
	return (tracks[track].plugin || folder < 0) ? tracks[track].plugin : tracks[folder].plugin;
}


void Data::ReorderTracks(const std::vector<int> &order)
{
	std::vector<Track> sorted;
	std::vector<int> place(tracks.size());
	for(const int from : order)
	{
		place[from] = static_cast<int>(sorted.size());
		sorted.push_back(tracks[from]);
	}
	tracks = std::move(sorted);
	RemapTargets(&Target::IsTrack, [&](uint16 index) { return index < place.size() ? place[index] : static_cast<int>(index); });
	for(Clip &clip : clips)
		clip.track = static_cast<uint16>(place[clip.track]);
}


void Data::InsertTracks(size_t at, const std::vector<Track> &added)
{
	at = std::min(at, tracks.size());
	tracks.insert(tracks.begin() + at, added.begin(), added.end());
	RemapTargets(&Target::IsTrack, [&](uint16 index) { return static_cast<int>(index >= at ? index + added.size() : index); });
	for(Clip &clip : clips)
		if(clip.track >= at)
			clip.track = static_cast<uint16>(clip.track + added.size());
}


bool Data::UsesInstrument(INSTRUMENTINDEX instr) const
{
	return std::any_of(parts.begin(), parts.end(), [instr](const Part &p) { return p.UsesInstrument(instr); });
}


int32 Data::LastEnd() const
{
	int32 end = 0;
	for(const Clip &clip : clips)
		if(!parts[clip.part].IsGraph())
			end = std::max(end, clip.start + clip.length);
	return end;
}


void Pen::Scale(double time, double value)
{
	inTime = static_cast<float>(inTime * time);
	outTime = static_cast<float>(outTime * time);
	inValue = static_cast<float>(inValue * value);
	outValue = static_cast<float>(outValue * value);
}


static bool Holds(const Point &p) { return p.hold; }
static bool Holds(const Bend &) { return false; }

// Кривая высоты без точки в начале идёт от самой ноты.
static const Point *Origin(const std::vector<Point> &, Point &) { return nullptr; }
static const Bend *Origin(const std::vector<Bend> &line, Bend &origin)
{
	if(line.empty() || line.front().time <= 0)
		return nullptr;
	origin.smooth = line.front().smooth;
	return &origin;
}


// Наклон плавной линии в точке — между наклонами соседних отрезков, на вершинах и по краям ноль:
// кривая проходит через все точки и нигде не выскакивает за них (монотонный кубический сплайн).
template<typename T>
static double Tangent(const T *before, const T &at, const T *after)
{
	if(!before || !after || Holds(*before) || Holds(at) || before->time >= at.time || at.time >= after->time)
		return 0.0;
	const double h0 = static_cast<double>(at.time) - before->time, h1 = static_cast<double>(after->time) - at.time;
	const double left = (static_cast<double>(at.value) - before->value) / h0, right = (static_cast<double>(after->value) - at.value) / h1;
	if(left * right <= 0)
		return 0.0;
	const double w0 = 2 * h1 + h0, w1 = h1 + 2 * h0;
	return (w0 + w1) / (w0 / left + w1 / right);
}


template<typename T>
static Pen PenOf(const T *before, const T &at, const T *after, bool automatic)
{
	if(at.pen.on && !automatic)
		return at.pen;
	Pen pen;
	const double slope = Tangent(before, at, after);
	if(before && !Holds(*before) && (automatic || before->smooth))
	{
		pen.inTime = static_cast<float>((static_cast<double>(before->time) - at.time) / 3);
		pen.inValue = static_cast<float>(pen.inTime * slope);
	}
	if(after && !Holds(at) && (automatic || at.smooth))
	{
		pen.outTime = static_cast<float>((static_cast<double>(after->time) - at.time) / 3);
		pen.outValue = static_cast<float>(pen.outTime * slope);
	}
	return pen;
}


template<typename T>
Pen PenOf(const std::vector<T> &line, size_t index, bool automatic)
{
	T origin;
	return PenOf(index ? &line[index - 1] : Origin(line, origin), line[index], index + 1 < line.size() ? &line[index + 1] : nullptr, automatic);
}


template<typename T>
bool IsPenned(const T &a, const T &b)
{
	return !Holds(a) && ((a.pen.on && a.pen.HasOut()) || (b.pen.on && b.pen.HasIn()) || (a.smooth && (a.pen.on || b.pen.on)));
}


// Отрезок Безье: четыре точки и место на нём, где время — заданное.
struct Bezier
{
	double x[4], y[4];

	Bezier(double x0, double y0, const Pen &a, double x3, double y3, const Pen &b)
	{
		// Усы не длиннее отрезка, тогда время по кривой только растёт.
		const double length = x3 - x0, out = std::max<double>(a.outTime, 0), in = std::max<double>(-b.inTime, 0);
		const double shrinkOut = out > length ? length / out : 1.0, shrinkIn = in > length ? length / in : 1.0;
		x[0] = x0; x[1] = x0 + out * shrinkOut; x[2] = x3 - in * shrinkIn; x[3] = x3;
		y[0] = y0; y[1] = y0 + a.outValue * shrinkOut; y[2] = y3 + b.inValue * shrinkIn; y[3] = y3;
	}
	static double At(const double (&p)[4], double s)
	{
		const double r = 1 - s;
		return p[0] * r * r * r + 3 * s * r * (p[1] * r + p[2] * s) + p[3] * s * s * s;
	}
	double Find(double time) const
	{
		double low = 0, high = 1;
		for(int i = 0; i < 32; i++)
		{
			const double middle = (low + high) / 2;
			(At(x, middle) < time ? low : high) = middle;
		}
		return (low + high) / 2;
	}
};


template<typename T>
static float ValueBetween(const T *before, const T &a, const T &b, const T *after, double time)
{
	const double x = (time - a.time) / (static_cast<double>(b.time) - a.time);
	if(!IsPenned(a, b) && !a.smooth)
		return a.value + (b.value - a.value) * Part::Shape(x, a.curve);
	const Bezier line(a.time, a.value, PenOf(before, a, &b, false), b.time, b.value, PenOf(&a, b, after, false));
	// Собственные усы плавной линии — ровно в треть отрезка: время идёт по кривой равномерно.
	return static_cast<float>(Bezier::At(line.y, IsPenned(a, b) ? line.Find(time) : std::clamp(x, 0.0, 1.0)));
}


// Разрезанный отрезок: его начало, точка на линии и конец. Обе половины вместе идут как целый.
template<typename T>
struct Cut
{
	T a, middle, b;

	Cut(const std::vector<T> &line, size_t index, int32 time) : a(line[index]), middle(a), b(line[index + 1])
	{
		if(time <= a.time)
			return;
		if(time >= b.time)
		{
			middle = b;
			return;
		}
		middle.time = time;
		middle.pen = {};
		if(Holds(a))
			return;
		if(!IsPenned(a, b) && !a.smooth)
		{
			// Часть экспоненты — тоже экспонента.
			const float x = static_cast<float>((static_cast<double>(time) - a.time) / (static_cast<double>(b.time) - a.time));
			middle.value = a.value + (b.value - a.value) * Part::Shape(x, a.curve);
			middle.curve = a.curve * (1 - x);
			a.curve *= x;
			return;
		}
		a.pen = PenOf(line, index);
		b.pen = PenOf(line, index + 1);
		const Bezier whole(a.time, a.value, a.pen, b.time, b.value, b.pen);
		const double s = whole.Find(time);
		const auto split = [s](const double (&p)[4], double (&q)[5])
		{
			const auto mix = [s](double from, double to) { return from + (to - from) * s; };
			const double centre = mix(p[1], p[2]);
			q[0] = mix(p[0], p[1]);
			q[4] = mix(p[2], p[3]);
			q[1] = mix(q[0], centre);
			q[3] = mix(centre, q[4]);
			q[2] = mix(q[1], q[3]);
		};
		double x[5], y[5];
		split(whole.x, x);
		split(whole.y, y);
		middle.value = static_cast<float>(y[2]);
		middle.pen = {static_cast<float>(x[1] - x[2]), static_cast<float>(y[1] - y[2]), static_cast<float>(x[3] - x[2]), static_cast<float>(y[3] - y[2]), true};
		a.pen.outTime = static_cast<float>(x[0] - whole.x[0]);
		a.pen.outValue = static_cast<float>(y[0] - whole.y[0]);
		b.pen.inTime = static_cast<float>(x[4] - whole.x[3]);
		b.pen.inValue = static_cast<float>(y[4] - whole.y[3]);
		a.pen.on = b.pen.on = true;
	}
};


template<typename T>
void InsertOnLine(std::vector<T> &line, size_t index, int32 time)
{
	const Cut<T> cut(line, index, time);
	line[index] = cut.a;
	line[index + 1] = cut.b;
	line.insert(line.begin() + index + 1, cut.middle);
}


// Сколько места по времени у уса до соседней точки.
template<typename T>
static double Room(const std::vector<T> &line, size_t index, bool out)
{
	if(out)
		return index + 1 < line.size() && !Holds(line[index]) ? static_cast<double>(line[index + 1].time) - line[index].time : 0.0;
	T origin;
	const T *before = index ? &line[index - 1] : Origin(line, origin);
	return before && !Holds(*before) ? static_cast<double>(line[index].time) - before->time : 0.0;
}


template<typename T>
void PullPen(std::vector<T> &line, size_t index, bool out, double time, double value, Pull pull, double aspect, float low, float high)
{
	T &at = line[index];
	Pen pen = PenOf(line, index);
	pen.on = true;
	const auto set = [&](bool side, double x, double y)
	{
		// Ус укорачивается, а не меняет направление.
		const double room = Room(line, index, side), space = y > 0 ? static_cast<double>(high) - at.value : static_cast<double>(at.value) - low;
		double k = room > 0 ? 1.0 : 0.0;
		if(std::abs(x) > room)
			k = std::min(k, room / std::abs(x));
		if(std::abs(y) > space)
			k = std::min(k, std::max(space, 0.0) / std::abs(y));
		(side ? pen.outTime : pen.inTime) = static_cast<float>(x * k);
		(side ? pen.outValue : pen.inValue) = static_cast<float>(y * k);
	};
	const double ax = pen.inTime * aspect, ay = pen.inValue, bx = pen.outTime * aspect, by = pen.outValue;
	const double a = std::hypot(ax, ay), b = std::hypot(bx, by), length = std::hypot(time * aspect, value);
	const bool straight = a > 0 && b > 0 && ax * bx + ay * by < 0 && std::abs(ax * by - ay * bx) < 0.03 * a * b;
	time = out ? std::max(time, 0.0) : std::min(time, 0.0);
	if(pull == Pull::Both)
		set(!out, -time, -value);
	else if(pull == Pull::Turn && straight && length > 0)
		set(!out, -time * (out ? a : b) / length, -value * (out ? a : b) / length);
	// Ус под мышью идёт за ней: мимо соседней точки или края — вдоль них.
	const double room = Room(line, index, out);
	(out ? pen.outTime : pen.inTime) = static_cast<float>(std::clamp(time, -room, room));
	(out ? pen.outValue : pen.inValue) = room > 0 ? static_cast<float>(std::clamp<double>(value, static_cast<double>(low) - at.value, static_cast<double>(high) - at.value)) : 0.0f;
	at.pen = pen;
}


void BendLine(std::vector<Point> &line, size_t index, float value)
{
	Point &a = line[index], &b = line[index + 1];
	const Pen from = PenOf(line, index), to = PenOf(line, index + 1);
	a.pen = from;
	b.pen = to;
	a.pen.on = b.pen.on = true;
	// Середина кубической кривой — три четверти среднего двух усов.
	a.pen.outValue = std::clamp(from.outValue + value * 4 / 3, -a.value, 1.0f - a.value);
	b.pen.inValue = std::clamp(to.inValue + value * 4 / 3, -b.value, 1.0f - b.value);
}


static void TidyPen(Pen &pen, float most)
{
	if(!pen.on)
	{
		pen = {};
		return;
	}
	const auto limit = [](float &v, float low, float high) { v = std::isfinite(v) ? std::clamp(v, low, high) : 0.0f; };
	limit(pen.inTime, -1e9f, 0.0f);
	limit(pen.outTime, 0.0f, 1e9f);
	limit(pen.inValue, -most, most);
	limit(pen.outValue, -most, most);
}


template Pen PenOf(const std::vector<Point> &, size_t, bool);
template Pen PenOf(const std::vector<Bend> &, size_t, bool);
template bool IsPenned(const Point &, const Point &);
template bool IsPenned(const Bend &, const Bend &);
template void InsertOnLine(std::vector<Point> &, size_t, int32);
template void InsertOnLine(std::vector<Bend> &, size_t, int32);
template void PullPen(std::vector<Point> &, size_t, bool, double, double, Pull, double, float, float);
template void PullPen(std::vector<Bend> &, size_t, bool, double, double, Pull, double, float, float);


void HoldValue(std::vector<Point> &line, int32 from, int32 to, float value)
{
	if(line.empty() || to <= from)
		return;
	const auto first = [&](int32 time) { return static_cast<size_t>(std::lower_bound(line.begin(), line.end(), time, [](const Point &p, int32 t) { return p.time < t; }) - line.begin()); };
	const auto split = [&](int32 time)
	{
		const size_t at = first(time);
		if(at < line.size() && line[at].time == time)
			return;
		if(at && at < line.size() && !line[at - 1].hold)
			return InsertOnLine(line, at - 1, time);
		Point still;
		still.time = time;
		still.value = at ? line[at - 1].value : line.front().value;
		still.hold = true;
		line.insert(line.begin() + at, still);
	};
	if(from > 0 && !first(from))
		split(0);
	split(from);
	if(to != int32_max)
		split(to);
	size_t start = first(from), end = to == int32_max ? line.size() : first(to);
	// На самом краю действует последняя из точек.
	while(end + 1 < line.size() && line[end + 1].time == to)
		end++;
	// Линия слева доходит до своего прежнего места.
	if(start && !line[start - 1].hold)
	{
		line[start].pen.outTime = line[start].pen.outValue = 0.0f;
		start++;
	}
	Point held;
	held.time = from;
	held.value = value;
	held.hold = true;
	line.erase(line.begin() + start, line.begin() + end);
	line.insert(line.begin() + start, held);
}


float Note::BendAt(double time) const
{
	if(bend.empty())
		return 0.0f;
	const auto next = std::upper_bound(bend.begin(), bend.end(), time, [](double t, const Bend &b) { return t < b.time; });
	Bend origin;
	const Bend *start = Origin(bend, origin);
	const Bend *a = next != bend.begin() ? &*(next - 1) : start;
	if(!a)
		return next->value;
	if(next == bend.end() || next->time <= a->time)
		return a->value;
	const Bend *before = next == bend.begin() ? nullptr : next - 1 != bend.begin() ? &*(next - 2) : start;
	return std::clamp(ValueBetween(before, *a, *next, next + 1 != bend.end() ? &*(next + 1) : nullptr, time), -MaxBend, MaxBend);
}


bool Command::IsShift() const { return command == CMD_VOLUME8 || (command == CMD_PANNING8 && time >= 0); }


void Note::Stretch(double factor)
{
	const auto scale = [factor](int32 v) { return static_cast<int32>(std::llround(std::min(v * factor, 2e8))); };
	length = std::max(scale(length), int32(1));
	glide = std::max(scale(glide), std::min(glide, int32(1)));
	vibratoDelay = scale(vibratoDelay);
	for(Bend &b : bend)
	{
		b.time = scale(b.time);
		b.pen.Scale(factor, 1);
	}
	for(Command &command : commands)
		if(command.time > 0)
			command.time = scale(command.time);
}


std::vector<Bend> Note::CutBend(int32 from, int32 to) const
{
	if(bend.empty())
		return {};
	auto line = bend;
	Bend origin;
	if(Origin(bend, origin))
		line.insert(line.begin(), origin);
	for(const int32 time : {from, to})
	{
		const auto next = std::upper_bound(line.begin(), line.end(), time, [](int32 t, const Bend &b) { return t < b.time; });
		if(next != line.begin() && next != line.end() && (next - 1)->time < time)
			InsertOnLine(line, next - line.begin() - 1, time);
	}
	const auto after = std::upper_bound(line.begin(), line.end(), from, [](int32 t, const Bend &b) { return t < b.time; });
	Bend first = after != line.begin() ? *(after - 1) : line.front();
	first.time = 0;
	std::vector<Bend> result{first};
	for(auto it = after; it != line.end() && it->time <= to; ++it)
	{
		result.push_back(*it);
		result.back().time -= from;
	}
	return result;
}


Note Note::Piece(int32 from, int32 to) const
{
	Note piece = *this;
	piece.start += from;
	piece.length = to - from;
	// Последнему куску достаётся и то, что играет на затухании.
	const bool last = to >= length;
	piece.bend = CutBend(from, last ? std::max(to, PitchEnd()) : to);
	// Что держалось к началу куска — его настройка, остальное — в своё время.
	piece.commands.clear();
	for(auto command : commands)
	{
		if((!last && command.time >= to) || (command.time < from && command.command == CMD_FM_KEYOFF))
			continue;
		const bool setup = command.time <= from && command.command != CMD_FM_KEYOFF;
		if(setup && from > 0 && command.IsShift())
			piece.commands.erase(std::remove_if(piece.commands.begin(), piece.commands.end(), [&](const auto &c) { return c.command == command.command; }), piece.commands.end());
		command.time = setup ? Command::Setup : command.time - from;
		piece.commands.push_back(command);
	}
	return piece;
}


void Note::TidySlides()
{
	// Слайд стоит на первом тике строки, а в паттерне его часто пишут через строку. Такая полка — след строк, а не мелодия:
	// она короче обоих соседних подъёмов либо не длиннее их, а сами подъёмы идут в одну сторону и мельче полутона.
	bool rows = false;
	for(size_t i = 1; i + 2 < bend.size();)
	{
		const auto length = [&](size_t k) { return static_cast<int64>(bend[k + 1].time) - bend[k].time; };
		const auto rise = [&](size_t k) { return bend[k + 1].value - bend[k].value; };
		const float before = rise(i - 1), after = rise(i + 1);
		const int64 shelf = length(i), slides = std::min(length(i - 1), length(i + 1));
		const bool steady = before * after > 0 && std::max(std::abs(before), std::abs(after)) < 0.75f;
		if(std::abs(rise(i)) < 0.02f && std::abs(before) >= 0.02f && std::abs(after) >= 0.02f && (shelf * 4 <= slides * 3 || (steady && shelf * 10 <= slides * 11)))
		{
			// Линия идёт через середину полки.
			bend[i].time = static_cast<int32>(bend[i].time + shelf / 2);
			bend.erase(bend.begin() + i + 1);
			rows = true;
		}
		i++;
	}
	if(!rows)
		return;
	// Ровный слайд через много строк — одна линия: точки, лежащие почти на ней, не нужны.
	std::vector<Bend> kept{bend.front()};
	for(size_t from = 0; from + 1 < bend.size();)
	{
		size_t to = from + 1;
		for(size_t next = to + 1; next < bend.size() && bend[next].time > bend[from].time; to = next++)
		{
			bool straight = true;
			for(size_t k = from + 1; k < next && straight; k++)
			{
				const float line = bend[from].value + (bend[next].value - bend[from].value) * (static_cast<float>(bend[k].time - bend[from].time) / (bend[next].time - bend[from].time));
				const float step = std::min(std::abs(bend[k].value - bend[k - 1].value), std::abs(bend[k + 1].value - bend[k].value));
				straight = std::abs(line - bend[k].value) <= step * 0.35f + 0.01f;
			}
			if(!straight)
				break;
		}
		kept.push_back(bend[to]);
		from = to;
	}
	bend = std::move(kept);
}


void Note::SmoothBend(bool on)
{
	if(on)
		TidySlides();
	for(Bend &b : bend)
	{
		b.smooth = on;
		b.curve = 0.0f;
		b.pen = {};
	}
}


bool Part::UsesInstrument(INSTRUMENTINDEX instr) const
{
	return instrument == instr || (instr && std::any_of(notes.begin(), notes.end(), [instr](const Note &n) { return n.instrument == instr; }));
}


// Строки без повторов, и у каждой ноты — своя.
bool Note::Transpose(int cents, bool keepNote)
{
	int key = note + cents / 100, tune = fine;
	if(const int rest = cents % 100; rest)
	{
		tune += rest;
		if(!keepNote)
		{
			// Дальше половины полутона ближе соседняя нота.
			const int carry = tune > 50 ? (tune + 49) / 100 : tune < -50 ? -((49 - tune) / 100) : 0;
			key += carry;
			tune -= carry * 100;
		}
	}
	if(key < NOTE_MIN || key > NOTE_MAX || tune < -1200 || tune > 1200)
		return false;
	note = static_cast<uint8>(key);
	fine = static_cast<int16>(tune);
	return true;
}


void Part::CompleteDrums()
{
	if(drums.empty())
		return;
	std::vector<DrumRow> rows;
	const auto add = [&](const DrumRow &row) { if(row.instrument && row.note >= NOTE_MIN && row.note <= NOTE_MAX && std::find(rows.begin(), rows.end(), row) == rows.end()) rows.push_back(row); };
	for(const DrumRow &row : drums)
		add(row);
	const auto own = static_cast<std::ptrdiff_t>(rows.size());
	for(const Note &note : notes)
		add(RowOf(note));
	std::sort(rows.begin() + own, rows.end(), [](const DrumRow &a, const DrumRow &b) { return a.instrument != b.instrument ? a.instrument < b.instrument : a.note < b.note; });
	drums = std::move(rows);
}


void Part::CompleteStrip()
{
	if(strip.empty())
		return;
	std::vector<DrumRow> rows;
	const auto add = [&](const DrumRow &row)
	{
		// Инструмент — либо сэмпл партии, либо удар.
		if(row.instrument && (row.note == NOTE_NONE ? !IsHit(strip, row.instrument) : row.note >= NOTE_MIN && row.note <= NOTE_MAX) && std::find(rows.begin(), rows.end(), row) == rows.end())
			rows.push_back(row);
	};
	for(const DrumRow &row : strip)
		add(row);
	const auto own = static_cast<std::ptrdiff_t>(rows.size());
	for(const Note &note : notes)
		add({InstrumentOf(note), IsHit(strip, InstrumentOf(note)) ? note.note : static_cast<uint8>(NOTE_NONE)});
	std::sort(rows.begin() + own, rows.end(), [](const DrumRow &a, const DrumRow &b) { return a.instrument != b.instrument ? a.instrument < b.instrument : a.note < b.note; });
	// Один сэмпл выбирать не из чего.
	if(rows.size() == 1 && rows[0].note == NOTE_NONE)
		rows.clear();
	strip = std::move(rows);
}


std::vector<DrumRow> Part::StripRows() const
{
	return strip.empty() ? AutoStrip() : strip;
}


std::vector<DrumRow> Part::AutoStrip() const
{
	struct Use { uint8 low = NOTE_MAX, high = NOTE_MIN; bool together = false; };
	std::map<INSTRUMENTINDEX, Use> uses;
	for(size_t i = 0; i < notes.size();)
	{
		size_t end = i;
		bool together = false;
		for(; end < notes.size() && notes[end].start == notes[i].start; end++)
			together |= InstrumentOf(notes[end]) != InstrumentOf(notes[i]);
		for(; i < end; i++)
		{
			if(!InstrumentOf(notes[i]))
				continue;
			Use &use = uses[InstrumentOf(notes[i])];
			use.low = std::min(use.low, notes[i].note);
			use.high = std::max(use.high, notes[i].note);
			use.together |= together;
		}
	}
	if(uses.size() < 2)
		return {};
	// Сэмплы одной партии сменяют друг друга. Кто бьёт вместе с другими и всегда на одной ноте — ударный,
	// а в партии с ударными таковы и остальные на одной ноте.
	const bool kit = std::any_of(uses.begin(), uses.end(), [](const auto &u) { return u.second.together && u.second.low == u.second.high; });
	std::vector<DrumRow> rows;
	for(const auto &[instr, use] : uses)
		rows.push_back({instr, kit && use.low == use.high ? use.low : static_cast<uint8>(NOTE_NONE)});
	std::stable_partition(rows.begin(), rows.end(), [this](const DrumRow &row) { return row.instrument == instrument; });
	return rows;
}


void Part::ReplaceInstrument(INSTRUMENTINDEX instr)
{
	const INSTRUMENTINDEX was = std::exchange(instrument, instr);
	for(auto *rows : {&drums, &strip})
		for(DrumRow &row : *rows)
			if(was && row.instrument == was)
				row.instrument = instr;
}


int Part::Previous(size_t index) const
{
	const INSTRUMENTINDEX instr = InstrumentOf(notes[index]);
	const int32 start = notes[index].start;
	const auto fits = [&](const Note &n) { return InstrumentOf(n) == instr && (!notes[index].line || n.line == notes[index].line); };
	// Какая она по высоте среди начавшихся вместе с ней.
	size_t rank = 0, first = index;
	while(first > 0 && notes[first - 1].start == start)
		first--;
	for(size_t i = first; i < index; i++)
		if(fits(notes[i]) && notes[i].slide != Slide::None)
			rank++;
	int found = -1;
	size_t group = 0;
	for(size_t i = first; i-- > 0;)
	{
		if(!fits(notes[i]))
			continue;
		if(found >= 0 && notes[i].start != notes[found].start)
			break;
		found = static_cast<int>(i);
		group++;
	}
	// Ноты лежат снизу вверх; found — нижняя нота предыдущего аккорда.
	for(rank = std::min(rank, group - std::min(group, size_t(1))); rank > 0 && found >= 0; rank--)
		do found++; while(!fits(notes[found]));
	return found;
}


int FMLevel(const ModSample &sample, uint32 op)
{
	if(sample.ofm8)
		return op < OFM8Patch::Operators ? sample.ofm8->ops[op].level : -1;
	if(sample.isOPN2)
		return op < 4 ? sample.opn2[1 + op * 7 + 1] & 127 : -1;
	if(sample.psg || !sample.uFlags[CHN_ADLIB])
		return -1;
	if(op < 2)
		return sample.adlib[2 + op] & 63;
	return (op < 4 && sample.oplPair) ? (*sample.oplPair)[op] & 63 : -1;
}


int FMLevelRange(const ModSample &sample) { return (sample.ofm8 || sample.isOPN2) ? 127 : 63; }


FMLfoParam FMLfoOf(const ModSample &sample, TargetType type)
{
	const bool vibrato = type == TargetType::FMVibrato, tremolo = type == TargetType::FMTremolo;
	if(sample.ofm8)
	{
		const auto &p = *sample.ofm8;
		const double value = vibrato ? p.pitchLfoDepth / 10.0 : tremolo ? p.ampLfoDepth / 100.0 : p.pitchLfoRate / 100.0;
		return {value, std::max(value, vibrato ? 200.0 : tremolo ? 24.0 : 20.0), false};
	}
	if(!sample.isOPN2)
		return {};
	const auto &lfo = sample.fmLfo;
	if(vibrato)
		return {static_cast<double>(lfo[FMLfoFMS] & 7), 7, true};
	if(tremolo)
		return {static_cast<double>(lfo[FMLfoAMS] & 3), 3, true};
	const bool opm = sample.isOPM && !(lfo[FMLfoFlags] & FMLfoFollowOPN2);
	const int rate = (lfo[FMLfoFlags] & FMLfoSetChip) ? lfo[FMLfoRate] : 0;
	return {static_cast<double>(opm ? rate : rate & 7), opm ? 255.0 : 7.0, true};
}


float Part::Shape(double x, float curve)
{
	x = std::clamp(x, 0.0, 1.0);
	const double k = curve * 8.0;
	return static_cast<float>(std::abs(k) < 0.01 ? x : std::expm1(k * x) / std::expm1(k));
}


float Part::Value(double time, bool before) const
{
	if(points.empty())
		return 0.0f;
	const auto next = before
		? std::lower_bound(points.begin(), points.end(), time, [](const Point &p, double t) { return p.time < t; })
		: std::upper_bound(points.begin(), points.end(), time, [](double t, const Point &p) { return t < p.time; });
	if(next == points.begin())
		return points.front().value;
	const Point &a = *(next - 1);
	if(next == points.end() || a.hold || next->time <= a.time)
		return a.value;
	return std::clamp(ValueBetween(next - 1 != points.begin() ? &*(next - 2) : nullptr, a, *next, next + 1 != points.end() ? &*(next + 1) : nullptr, time), 0.0f, 1.0f);
}


// Целая запись, растянутая заранее. map связывает её отсчёты с отсчётами результата; высоту потом
// задаёт микшер шагом по буферу, поэтому она уже учтена в длине.
class Render
{
public:
	static constexpr int Back = 32, Ahead = 64;  // тишина по краям для интерполяции
	static constexpr double MaxFrames = 1 << 27;

	const void *const sample;
	const SmpLength length;
	const uint32 rate;
	const int channels;
	const bool wide;     // 16 бит
	const bool smooth;   // считает Rubber Band, а не Nanowarp
	const bool reverse;  // задом наперёд
	const uint64 print;  // отпечаток содержимого
	const std::vector<Nanowarp::Point> map;

	Render(const ModSample &smp, bool smooth, bool reverse, uint64 print, std::vector<Nanowarp::Point> &&points)
		: sample{smp.samplev()}, length{smp.nLength}, rate{smp.nC5Speed}, channels{smp.GetNumChannels()}, wide{smp.uFlags[CHN_16BIT]}, smooth{smooth}, reverse{reverse}, print{print}, map{std::move(points)}
		, m_source(static_cast<const std::byte *>(smp.samplev()), static_cast<const std::byte *>(smp.samplev()) + smp.GetSampleSizeInBytes())
	{
	}

	static uint64 Print(const ModSample &smp)
	{
		const auto *data = static_cast<const uint8 *>(smp.samplev());
		const size_t size = smp.GetSampleSizeInBytes(), step = std::max(size_t(1), size / 65521);
		uint64 hash = 14695981039346656037ull;
		for(size_t i = 0; i < size; i += step)
			hash = (hash ^ data[i]) * 1099511628211ull;
		return hash;
	}

	bool Matches(const ModSample &smp) const
	{
		return sample == smp.samplev() && length == smp.nLength && rate == smp.nC5Speed && channels == smp.GetNumChannels() && wide == smp.uFlags[CHN_16BIT];
	}

	// Карты расходятся меньше, чем на пару миллисекунд.
	bool Near(const std::vector<Nanowarp::Point> &other) const
	{
		const double limit = rate * 0.003;
		return std::all_of(other.begin(), other.end(), [&](const auto &p) { return std::abs(Convert(map, p.in, true) - p.out) < limit; })
			&& std::all_of(map.begin(), map.end(), [&](const auto &p) { return std::abs(Convert(other, p.in, true) - p.out) < limit; });
	}

	double In(double out) const { return Convert(map, out, false); }
	double Out(double in) const { return Convert(map, in, true); }

	void Run()
	{
		State expected = State::Waiting;
		if(!m_state.compare_exchange_strong(expected, State::Running))
			return;
		bool ok = false;
		if(!m_abort) try
		{
			const size_t frames = static_cast<size_t>(std::llround(map.back().out));
			m_data.reserve((frames + Back + Ahead) * channels);
			m_data.assign(static_cast<size_t>(Back) * channels, 0);
			const auto *data8 = reinterpret_cast<const int8 *>(m_source.data());
			const auto *data16 = reinterpret_cast<const int16 *>(m_source.data());
			const auto read = [&](int channel, int64 from, int count, float *out)
			{
				for(int i = 0; i < count; i++)
				{
					const int64 at = reverse ? length - 1 - from - i : from + i;
					if(at < 0 || at >= static_cast<int64>(length))
						out[i] = 0;
					else
						out[i] = wide ? data16[at * channels + channel] / 32768.0f : data8[at * channels + channel] / 128.0f;
				}
			};
			// Половина шкалы — запас, как и у растяжения на ходу.
			const auto write = [&](const float *data, int count)
			{
				for(int i = 0; i < count * channels; i++)
					m_data.push_back(mpt::saturate_round<int16>(data[i] * 16384.0f));
			};
			ok = (smooth ? RubberBandStretch::Stretch : Nanowarp::Stretch)(channels, std::clamp(rate, uint32(8000), uint32(192000)), map, read, write, m_progress, m_abort);
			m_data.resize(m_data.size() + static_cast<size_t>(Ahead) * channels, 0);
		} catch(...)
		{
		}
		if(!ok)
			m_data = {};
		m_source = {};
		m_state = ok ? State::Done : State::Failed;
	}

	// Ждёт готовности; если за дело ещё не взялись — считает сам.
	void Wait()
	{
		Run();
#ifdef MODPLUG_TRACKER
		while(m_state == State::Running)
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
#endif
	}

	void Abort() { m_abort = true; }
	bool Ready() const { return m_state == State::Done; }
	bool Failed() const { return m_state == State::Failed; }
	float Progress() const { return m_progress; }
	const int16 *Data() const { return m_data.data(); }
	SmpLength Length() const { return static_cast<SmpLength>(m_data.size() / channels) - Ahead; }

private:
	enum class State { Waiting, Running, Done, Failed };

	std::vector<std::byte> m_source;
	std::vector<int16> m_data;
	std::atomic<State> m_state{State::Waiting};
	std::atomic<float> m_progress{0.0f};
	std::atomic<bool> m_abort{false};

	static double Convert(const std::vector<Nanowarp::Point> &map, double at, bool forward)
	{
		const auto from = [&](const Nanowarp::Point &p) { return forward ? p.in : p.out; };
		const auto to = [&](const Nanowarp::Point &p) { return forward ? p.out : p.in; };
		size_t i = 1;
		while(i + 1 < map.size() && from(map[i]) <= at)
			i++;
		const auto &a = map[i - 1], &b = map[i];
		return to(a) + (at - from(a)) * (to(b) - to(a)) / (from(b) - from(a));
	}
};


#ifdef MODPLUG_TRACKER

// Считает растяжения по очереди в своём потоке.
class Renderer
{
public:
	~Renderer()
	{
		{
			std::lock_guard<std::mutex> lock{m_mutex};
			m_stop = true;
			for(auto &render : m_queue)
				render->Abort();
			if(m_current)
				m_current->Abort();
		}
		m_wake.notify_all();
		if(m_thread.joinable())
			m_thread.join();
	}

	void Add(const std::shared_ptr<Render> &render)
	{
		{
			std::lock_guard<std::mutex> lock{m_mutex};
			m_queue.push_back(render);
		}
		if(!m_thread.joinable())
			m_thread = std::thread{[this] { Work(); }};
		m_wake.notify_all();
	}

private:
	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::deque<std::shared_ptr<Render>> m_queue;
	std::shared_ptr<Render> m_current;
	std::thread m_thread;
	bool m_stop = false;

	void Work()
	{
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		std::unique_lock<std::mutex> lock{m_mutex};
		while(true)
		{
			m_wake.wait(lock, [this] { return m_stop || !m_queue.empty(); });
			if(m_stop)
				return;
			m_current = std::move(m_queue.front());
			m_queue.pop_front();
			lock.unlock();
			m_current->Run();
			lock.lock();
			m_current.reset();
		}
	}
};

#else

class Renderer { };

#endif


// Лишние точки убираем, пока отклонение не больше tolerance по оси результата.
static void Simplify(const std::vector<Nanowarp::Point> &points, size_t from, size_t to, double tolerance, std::vector<Nanowarp::Point> &out)
{
	const auto &a = points[from], &b = points[to];
	double worst = tolerance;
	size_t split = 0;
	for(size_t i = from + 1; i < to; i++)
	{
		const double off = std::abs(a.out + (points[i].in - a.in) * (b.out - a.out) / (b.in - a.in) - points[i].out);
		if(off > worst)
		{
			worst = off;
			split = i;
		}
	}
	if(split)
	{
		Simplify(points, from, split, tolerance, out);
		Simplify(points, split, to, tolerance, out);
	} else
	{
		out.push_back(b);
	}
}


#ifdef TIMELINE_STRETCH

// Растяжение одного голоса на ходу. Библиотека меняет только время, на частоте самого сэмпла; высоту
// точно задаёт микшер шагом по готовому буферу. На каждом тике в буфер добавляется ровно столько,
// сколько микшер сыграл, поэтому скорость может меняться от тика к тику.
class LiveStretcher
{
public:
	// rate — отсчётов сэмпла на отсчёт звука, step — во сколько раз высота сэмпла выше частоты микшера.
	LiveStretcher(const ModSample &sample, double place, double rate, double step, bool reverse, float boost)
		: m_stretch{1}, m_channels{sample.GetNumChannels()}
		, m_place{place}, m_level{16384.0f * boost}, m_reverse{reverse}
	{
		Tune(step);
		m_ahead = static_cast<int>(1024 * std::max(1.0, m_step)) + Back;
		m_stretch.presetDefault(m_channels, static_cast<float>(std::clamp(sample.nC5Speed, uint32(8000), uint32(192000))));
		// Первый нужный отсчёт — на Back раньше начала; до него алгоритму нужен разгон.
		const double ratio = rate / m_step;
		m_fed = std::llround(place - Back * ratio) + m_stretch.inputLatency();
		const int roll = m_stretch.blockSamples() + m_stretch.intervalSamples();
		Load(sample, m_fed - roll, roll);
		m_stretch.seek(m_in, roll, ratio);
		Produce(sample, m_stretch.outputLatency(), place - Back * ratio, ratio);
		m_data.clear();
		Produce(sample, Back + m_ahead, place + m_ahead * ratio, ratio);
	}

	void Render(const ModSample &sample, int frames, double rate, double step)
	{
		m_data.erase(m_data.begin(), m_data.begin() + static_cast<size_t>(m_played) * m_channels);
		Tune(step);
		const double ratio = rate / m_step, end = m_offset + frames * m_step;
		m_start = m_offset;
		m_played = static_cast<int>(end);
		m_offset = end - m_played;
		m_place += frames * rate;
		Produce(sample, m_played, m_place + (m_ahead - m_offset) * ratio, ratio);
	}

	// Откуда микшеру играть этот тик и с каким шагом.
	double Start() const { return Back + m_start; }
	double Step() const { return m_step; }
	const int16 *Data() const { return m_data.data(); }
	int Channels() const { return m_channels; }
	SmpLength Length() const { return static_cast<SmpLength>(m_data.size() / m_channels); }
	// Место в сэмпле на конец последнего тика.
	double Place() const { return m_place; }

private:
	static constexpr int Back = 32;  // запас слева для интерполяции

	signalsmith::stretch::SignalsmithStretch<float> m_stretch;
	std::vector<float> m_in[2], m_out[2];
	std::vector<int16> m_data;
	int m_channels, m_played = 0, m_ahead = 0;  // m_ahead — запас справа: интерполяция и затухание после конца сегмента
	double m_place, m_step = 1, m_start = 0, m_offset = 0;
	int64 m_fed = 0;
	// Половина шкалы — запас: после растяжения пики бывают выше исходных.
	float m_level;
	bool m_reverse;

	// Сильный подъём микшером потребовал бы растягивать во много раз больше звука: остаток поднимает библиотека.
	void Tune(double step)
	{
		m_step = std::min(step, 4.0);
		m_stretch.setTransposeFactor(static_cast<float>(step / m_step));
	}

	void Load(const ModSample &sample, int64 from, int count)
	{
		const float scale = sample.uFlags[CHN_16BIT] ? 1.0f / 32768 : 1.0f / 128;
		for(int c = 0; c < m_channels; c++)
		{
			m_in[c].assign(count, 0.0f);
			const int64 first = std::max(int64(0), -from), last = std::min(int64(count), static_cast<int64>(sample.nLength) - from);
			for(int64 i = first; i < last; i++)
			{
				const size_t at = static_cast<size_t>((m_reverse ? sample.nLength - 1 - from - i : from + i) * m_channels + c);
				m_in[c][static_cast<size_t>(i)] = scale * (sample.uFlags[CHN_16BIT] ? sample.sample16()[at] : sample.sample8()[at]);
			}
		}
	}

	// end — какое место сэмпла должно оказаться сразу за последним отданным отсчётом.
	void Produce(const ModSample &sample, int frames, double end, double rate)
	{
		const int64 target = std::llround(end + m_stretch.outputLatency() * rate) + m_stretch.inputLatency();
		const int count = static_cast<int>(std::clamp(target - m_fed, int64(0), int64(1) << 24));
		Load(sample, m_fed, count);
		m_fed += count;
		for(int c = 0; c < m_channels; c++)
			m_out[c].assign(frames, 0.0f);
		m_stretch.process(m_in, count, m_out, frames);
		const size_t start = m_data.size();
		m_data.resize(start + static_cast<size_t>(frames) * m_channels);
		for(int c = 0; c < m_channels; c++)
			for(int i = 0; i < frames; i++)
				m_data[start + static_cast<size_t>(i) * m_channels + c] = mpt::saturate_round<int16>(m_out[c][i] * m_level);
	}
};

#else

class LiveStretcher
{
public:
	LiveStretcher(const ModSample &, double, double, double, bool, float) { }
	double Start() const { return 0; }
	double Step() const { return 1; }
	void Render(const ModSample &, int, double, double) { }
	const int16 *Data() const { return nullptr; }
	int Channels() const { return 0; }
	SmpLength Length() const { return 0; }
	double Place() const { return 0; }
};

#endif


// Кусок звука на один тик: задом наперёд или громче исходного. Пики выше шкалы срезаются здесь —
// микшер от такой громкости переполнился бы.
class Window
{
public:
	static constexpr int Ahead = 1024;  // отсчётов звука после тика: голос затихает

	// place — откуда играет тик, span — сколько отсчётов займёт. За краями записи держится её крайний отсчёт, как в самом сэмпле.
	void Fill(const void *source, bool wide, int channels, SmpLength length, bool reverse, float gain, double place, double span)
	{
		const int64 from = static_cast<int64>(place) - Back, end = static_cast<int64>(std::min(place + span, static_cast<double>(length)));
		m_channels = channels;
		m_start = place - from;
		m_length = static_cast<SmpLength>(std::max(end - from, int64(0)));
		m_data.resize(static_cast<size_t>(m_length + Back) * channels);
		auto *out = m_data.data();
		for(int64 i = from; i < from + m_length + Back; i++)
		{
			const int64 inside = std::clamp(i, int64(0), static_cast<int64>(length) - 1);
			const size_t at = static_cast<size_t>(reverse ? length - 1 - inside : inside) * channels;
			for(int c = 0; c < channels; c++)
				*out++ = mpt::saturate_round<int16>((wide ? static_cast<const int16 *>(source)[at + c] : static_cast<const int8 *>(source)[at + c] * 256) * gain);
		}
	}

	double Start() const { return m_start; }
	SmpLength Length() const { return m_length; }
	int Channels() const { return m_channels; }
	const int16 *Data() const { return m_data.data(); }

private:
	static constexpr int Back = 32;  // запас для интерполяции

	std::vector<int16> m_data;
	double m_start = 0;
	SmpLength m_length = 0;
	int m_channels = 0;
};


// Звук одного голоса, которого нет в самом сэмпле: растянутый на ходу или заранее, задом наперёд, нормализованный.
class Stretcher
{
public:
	Stretcher(const ModSample &sample, double place, double rate, double step, bool reverse, float boost)
		: m_live{std::in_place, sample, place, rate, step, reverse, boost} { }
	Stretcher(std::shared_ptr<Timeline::Render> render, double place, float boost)
		: m_render{std::move(render)}, m_place{place}, m_boost{boost}
	{
		m_next = m_start = std::max(0.0, m_render->Out(place));
		if(boost != 1.0f)
			m_window.emplace();
	}
	// Без растяжения.
	Stretcher(double place, bool reverse, float boost)
		: m_window{std::in_place}, m_place{place}, m_at{SamplePosition::FromDouble(place)}, m_boost{boost}, m_reverse{reverse} { }

	void Render(const ModSample &sample, int frames, double rate, double step)
	{
		if(m_live)
			return m_live->Render(sample, frames, rate, step);
		if(!m_render)
		{
			// Место считается так же, как у микшера.
			m_step = rate;
			m_start = m_at.ToDouble();
			m_window->Fill(sample.samplev(), sample.uFlags[CHN_16BIT], sample.GetNumChannels(), sample.nLength, m_reverse, m_boost, m_start, (frames + Window::Ahead) * rate);
			m_at += SamplePosition::FromDouble(rate) * frames;
			m_place = m_at.ToDouble();
			return;
		}
		m_step = step;
		m_start = m_next;
		m_next = std::min(m_start + frames * step, static_cast<double>(m_render->Length() - Timeline::Render::Back));
		m_place = m_render->In(m_next);
		if(m_window)
			m_window->Fill(m_render->Data(), true, m_render->channels, m_render->Length(), false, m_boost, Timeline::Render::Back + m_start, (frames + Window::Ahead) * step);
	}

	// Откуда микшеру играть этот тик и с каким шагом.
	double Start() const { return m_live ? m_live->Start() : m_window ? m_window->Start() : Timeline::Render::Back + m_start; }
	double Step() const { return m_live ? m_live->Step() : m_step; }
	const int16 *Data() const { return m_live ? m_live->Data() : m_window ? m_window->Data() : m_render->Data(); }
	int Channels() const { return m_live ? m_live->Channels() : m_window ? m_window->Channels() : m_render->channels; }
	SmpLength Length() const { return m_live ? m_live->Length() : m_window ? m_window->Length() : m_render->Length(); }
	// У растянутого звука половина шкалы — запас.
	float Level() const { return m_live || m_render ? 2.0f : 1.0f; }
	// Место в сэмпле на конец последнего тика.
	double Place() const { return m_live ? m_live->Place() : m_place; }
	// И на его начало; только без растяжения.
	double From() const { return m_start; }
	const Timeline::Render *Source() const { return m_render.get(); }
	// Где на самом деле играет готовый звук к концу последнего тика, в его отсчётах.
	double Reached() const { return m_next; }

private:
	std::optional<LiveStretcher> m_live;
	std::shared_ptr<Timeline::Render> m_render;
	std::optional<Window> m_window;
	double m_place = 0, m_start = 0, m_next = 0, m_step = 1;
	SamplePosition m_at;
	float m_boost = 1.0f;
	bool m_reverse = false;
};

double Part::AudioRate(const ModSample &sample, double secondsPerBeat) const
{
	if(FitsBeats())
		return sample.nLength / std::max(1e-6, static_cast<double>(length) / TicksPerBeat * secondsPerBeat);
	return sample.nC5Speed * (KeepsPitch() ? speed : std::exp2(pitch / 12.0));
}


double FadeCurve(double x, FadeShape shape)
{
	constexpr double pi = 3.14159265358979323846;
	x = std::clamp(x, 0.0, 1.0);
	switch(shape)
	{
	case FadeShape::Fast: return std::sin(x * pi / 2);
	case FadeShape::Slow: return 1.0 - std::cos(x * pi / 2);
	case FadeShape::Smooth: return 0.5 - 0.5 * std::cos(x * pi);
	case FadeShape::Sharp: return 0.5 + 4.0 * (x - 0.5) * (x - 0.5) * (x - 0.5);
	default: return x;
	}
}


float Clip::Gain(double time, const Crossfade &cross) const
{
	double gain = volume;
	const auto curve = [](double x, FadeShape shape, bool linear) { return FadeCurve(x, shape != FadeShape::Auto ? shape : linear ? FadeShape::Linear : FadeShape::Fast); };
	// Наложение заменяет свой фейд на этом краю.
	if(cross.in > 0)
		gain *= curve((time - start) / cross.in, inShape, cross.inLinear);
	else if(fadeIn > 0)
		gain *= FadeCurve((time - start) / fadeIn, inShape);
	if(cross.out > 0)
		gain *= curve((static_cast<double>(start) + length - time) / cross.out, outShape, cross.outLinear);
	else if(fadeOut > 0)
		gain *= FadeCurve((static_cast<double>(start) + length - time) / fadeOut, outShape);
	return static_cast<float>(gain);
}


template<double RowPos::*From, double RowPos::*To>
static double Convert(const std::vector<RowPos> &rows, double at)
{
	if(rows.empty())
		return 0;
	auto next = std::upper_bound(rows.begin(), rows.end(), at, [](double v, const RowPos &r) { return v < r.*From; });
	if(next == rows.begin())
		++next;
	if(next == rows.end())
		--next;
	if(next == rows.begin())
		return at - rows.front().*From + rows.front().*To;
	const RowPos &a = *(next - 1), &b = *next;
	const double span = b.*From - a.*From;
	return a.*To + (span > 0 ? (at - a.*From) / span * (b.*To - a.*To) : 0.0);
}

double BeatToTime(const std::vector<RowPos> &rows, double beat) { return Convert<&RowPos::beat, &RowPos::time>(rows, beat); }
double TimeToBeat(const std::vector<RowPos> &rows, double time) { return Convert<&RowPos::time, &RowPos::beat>(rows, time); }


bool Data::UsesSample(SAMPLEINDEX sample) const
{
	return std::any_of(parts.begin(), parts.end(), [sample](const Part &p) { return p.IsAudio() && p.target.index == sample; });
}


Crossfade Data::CrossfadeOf(const Clip &clip) const
{
	Crossfade cross;
	if(!parts[clip.part].IsAudio() || clip.mute)
		return cross;
	const double start = clip.start, end = start + clip.length;
	for(const Clip &other : clips)
	{
		if(&other == &clip || other.track != clip.track || other.mute || !parts[other.part].IsAudio())
			continue;
		// Сегмент целиком внутри другого звучит поверх него.
		const double from = other.start, to = from + other.length;
		if(from < start && to > start && to < end && to - start > cross.in)
		{
			cross.in = to - start;
			cross.before = &other;
		} else if(from > start && from < end && to > end && end - from > cross.out)
		{
			cross.out = end - from;
			cross.after = &other;
		}
	}
	return cross;
}


const Clip *Data::PatternAt(size_t track, double time) const
{
	const Clip *found = nullptr;
	for(const Clip &clip : clips)
	{
		if(clip.track == track && !clip.mute && clip.start <= time && time < static_cast<double>(clip.start) + clip.length && parts[clip.part].IsPattern() && (!found || clip.start >= found->start))
			found = &clip;
	}
	return found;
}


float Data::ClipValue(const Clip &clip, double time, bool before) const
{
	const Part &part = parts[clip.part];
	double at = time - clip.start;
	if(at >= clip.length)
	{
		at = clip.length;
		before = true;
	}
	at = std::max(at, 0.0) + clip.offset;
	double inside = std::fmod(at, static_cast<double>(part.length));
	// Конец партии — это ещё её последняя точка, а не первая точка повтора.
	if(before && inside == 0.0 && at > clip.offset)
		inside = part.length;
	return part.Value(inside, before);
}


const Clip *Data::GraphAt(const Target &target, double time) const
{
	const Clip *found = nullptr;
	for(const Clip &clip : clips)
	{
		if(clip.start <= time && parts[clip.part].target == target && !clip.mute && !IsMuted(clip.track) && !parts[clip.part].points.empty()
			&& (!found || clip.start >= found->start))
			found = &clip;
	}
	return found;
}


// Точки, без которых линия сдвинулась бы заметнее, чем на tolerance.
static std::vector<Point> Thin(const std::vector<Point> &line, float tolerance)
{
	if(line.size() < 3)
		return line;
	std::vector<bool> keep(line.size(), false);
	keep.front() = keep.back() = true;
	std::vector<std::pair<size_t, size_t>> todo{{0, line.size() - 1}};
	while(!todo.empty())
	{
		const auto [from, to] = todo.back();
		todo.pop_back();
		const Point &a = line[from], &b = line[to];
		const float slope = b.time > a.time ? (b.value - a.value) / (b.time - a.time) : 0.0f;
		float most = tolerance;
		size_t split = 0;
		for(size_t i = from + 1; i < to; i++)
		{
			if(const float off = std::abs(a.value + slope * (line[i].time - a.time) - line[i].value); off > most)
			{
				most = off;
				split = i;
			}
		}
		if(!split)
			continue;
		keep[split] = true;
		todo.push_back({from, split});
		todo.push_back({split, to});
	}
	std::vector<Point> result;
	for(size_t i = 0; i < line.size(); i++)
		if(keep[i])
			result.push_back(line[i]);
	return result;
}


void Part::Overwrite(const std::vector<Point> &line)
{
	if(line.empty())
		return;
	const int32 from = line.front().time, to = line.back().time;
	const auto at = [](int32 time, float value) { Point p; p.time = time; p.value = value; return p; };
	const auto first = std::lower_bound(points.begin(), points.end(), from, [](const Point &p, int32 t) { return p.time < t; });
	const auto last = std::upper_bound(points.begin(), points.end(), to, [](int32 t, const Point &p) { return t < p.time; });
	std::vector<Point> result(points.begin(), first);
	if(first == points.begin())
	{
		if(!points.empty() && from > 0)
			result.push_back(at(from, points.front().value));
	} else if(!result.back().hold)
	{
		if(first != points.end())
		{
			const Cut<Point> cut(points, first - points.begin() - 1, from);
			result.back() = cut.a;
			result.push_back(cut.middle);
			result.back().pen.outTime = result.back().pen.outValue = 0.0f;
		} else
		{
			result.push_back(at(from, result.back().value));
		}
	}
	const auto drawn = Thin(line, 0.008f);
	result.insert(result.end(), drawn.begin(), drawn.end());
	Pen follows = last != points.end() ? last->pen : Pen{};
	if(last != points.end())
	{
		const Point a = last != points.begin() ? *(last - 1) : at(0, last->value);
		if(a.hold)
		{
			result.push_back(at(to, a.value));
			result.back().hold = true;
		} else
		{
			if(last != points.begin())
			{
				const Cut<Point> cut(points, last - points.begin() - 1, to);
				result.push_back(cut.middle);
				result.back().pen.inTime = result.back().pen.inValue = 0.0f;
				follows = cut.b.pen;
			} else
			{
				result.push_back(at(to, a.value));
			}
		}
	}
	const size_t rest = result.size();
	result.insert(result.end(), last, points.end());
	if(rest < result.size())
		result[rest].pen = follows;
	result.erase(std::unique(result.begin(), result.end(), [](const Point &a, const Point &b) { return a.time == b.time && a.value == b.value && a.hold == b.hold && !b.pen.on; }), result.end());
	points = std::move(result);
}


void Data::RecordGraph(const Target &target, float before, std::vector<Point> line, int32 bar)
{
	const auto fits = [&](int32 length) { return static_cast<int32>((static_cast<int64>(length) + bar - 1) / bar * bar); };
	bar = std::max(bar, int32(1));
	while(!line.empty())
	{
		const int32 from = line.front().time;
		const Clip *found = GraphAt(target, from);
		// Дальше управляет уже следующий сегмент графа.
		int32 limit = int32_max;
		for(const Clip &clip : clips)
			if(clip.start > from && parts[clip.part].target == target && !clip.mute && !IsMuted(clip.track))
				limit = std::min(limit, clip.start);
		int32 shift = 0;
		uint16 index = 0;
		bool grow = false;
		if(found)
		{
			index = found->part;
			const int32 length = parts[index].length, inside = from - found->start;
			grow = found->offset == 0 && found->length == length;
			if(!grow && inside >= found->length)
			{
				before = ClipValue(*found, from);
				found = nullptr;
			} else if(grow)
			{
				shift = found->start;
			} else
			{
				const int32 repeat = (inside + found->offset) / length;
				shift = found->start - found->offset + repeat * length;
				limit = std::min({limit, found->start + found->length, shift + length});
			}
		}
		if(!found)
		{
			if(parts.size() >= MaxParts || clips.size() >= MaxClips)
				return;
			Part part;
			part.target = target;
			Point point;
			point.value = before;
			part.points.push_back(point);
			Clip clip;
			// Раньше графа не было вовсе — новый идёт с начала песни; иначе сменяет кончившийся.
			const bool fresh = !GraphAt(target, from);
			clip.start = shift = fresh ? 0 : from;
			part.length = clip.length = bar;
			// Отдельная дорожка: первая пустая после занятых.
			size_t track = 0;
			for(const Clip &other : clips)
				track = std::max<size_t>(track, other.track + 1);
			if(!fresh)
				track = GraphAt(target, from)->track;
			else
				while(track < tracks.size() && (tracks[track].plugin || tracks[track].nested || tracks[track].mute || !tracks[track].name.empty() || (target.IsTrack() && target.index == track)))
					track++;
			track = std::min(track, MaxTracks - 1);
			if(track >= tracks.size())
				tracks.resize(track + 1);
			clip.track = static_cast<uint16>(track);
			clip.part = index = static_cast<uint16>(parts.size());
			parts.push_back(std::move(part));
			clips.push_back(clip);
			grow = true;
		}
		Part &part = parts[index];
		// Что достаётся этому сегменту; на границе линия режется.
		std::vector<Point> own;
		size_t count = 0;
		for(; count < line.size() && line[count].time < limit; count++)
			own.push_back(line[count]);
		if(count < line.size())
		{
			const Point &a = own.back(), &b = line[count];
			Point cut = b;
			cut.time = limit;
			cut.value = a.value + (b.value - a.value) * (limit - a.time) / std::max(b.time - a.time, 1);
			own.push_back(cut);
			line.erase(line.begin(), line.begin() + count);
			if(line.front().time > limit)
				line.insert(line.begin(), cut);
		} else
		{
			line.clear();
		}
		for(Point &p : own)
			p.time = std::max(p.time - shift, int32(0));
		part.Overwrite(own);
		if(const int32 end = own.back().time; grow && end > part.length)
		{
			const int32 length = std::min(fits(end), limit == int32_max ? int32_max : std::max(limit - shift, end));
			for(Clip &clip : clips)
				if(clip.part == index && clip.offset == 0 && clip.length == part.length)
					clip.length = length;
			part.length = length;
		}
	}
}


void Data::CoverStart(const Target &target, float value)
{
	const Clip *first = nullptr;
	for(const Clip &clip : clips)
		if(parts[clip.part].target == target && !clip.mute && !IsMuted(clip.track) && (!first || clip.start < first->start))
			first = &clip;
	if(!first || first->start <= 0 || parts.size() >= MaxParts || clips.size() >= MaxClips)
		return;
	Part part;
	part.target = target;
	Point point;
	point.value = value;
	part.points.push_back(point);
	Clip clip;
	clip.track = first->track;
	clip.length = part.length = first->start;
	clip.part = static_cast<uint16>(parts.size());
	parts.push_back(std::move(part));
	clips.push_back(clip);
}


void Data::RemapInstruments(const std::vector<INSTRUMENTINDEX> &newIndex)
{
	RemapTargets(&Target::IsInstrument, [&](uint16 index) { return index >= newIndex.size() ? static_cast<int>(index) : newIndex[index] ? static_cast<int>(newIndex[index]) : -1; });
	for(Part &part : parts)
	{
		if(part.instrument < newIndex.size())
			part.instrument = newIndex[part.instrument];
		// Нота с удалённым инструментом берёт инструмент партии.
		for(Note &note : part.notes)
			if(note.instrument < newIndex.size())
				note.instrument = newIndex[note.instrument];
		for(auto *rows : {&part.drums, &part.strip})
			for(DrumRow &row : *rows)
				if(row.instrument < newIndex.size())
					row.instrument = newIndex[row.instrument];
		part.CompleteDrums();
		part.CompleteStrip();
	}
}


void Data::Normalize()
{
	constexpr int32 maxTime = int32_max / 4;
	if(tracks.size() > MaxTracks)
		tracks.resize(MaxTracks);
	if(!tracks.empty())
		tracks[0].nested = false;
	for(Track &track : tracks)
		if(track.plugin > MAX_MIXPLUGINS)
			track.plugin = 0;
	for(Track &track : tracks)
	{
		track.volume = std::isfinite(track.volume) ? std::clamp(track.volume, 0.0f, MaxTrackVolume) : 1.0f;
		track.pan = std::isfinite(track.pan) ? std::clamp(track.pan, -1.0f, 1.0f) : 0.0f;
	}
	if(markers.size() > MaxMarkers)
		markers.resize(MaxMarkers);
	for(Marker &marker : markers)
		marker.time = std::clamp(marker.time, int32(0), maxTime);
	std::stable_sort(markers.begin(), markers.end(), [](const Marker &a, const Marker &b) { return a.time < b.time; });
	song.end = std::clamp(song.end, int32(0), maxTime);
	song.loop = std::clamp(song.loop, int32(0), maxTime);
	// Тоника всегда входит в лад.
	if(!(song.scale & 1) || (song.scale >> 12) > 11)
		song.scale = 0;
	clips.erase(std::remove_if(clips.begin(), clips.end(), [&](const Clip &c)
		{ return c.part >= parts.size() || c.track >= tracks.size() || c.length <= 0 || c.start < 0 || c.start > maxTime || c.length > maxTime; }), clips.end());

	std::vector<bool> used(parts.size(), false);
	for(const Clip &clip : clips)
		used[clip.part] = true;
	// Дубли бывают только у нот. Все они одной длины, иначе при выборе другого сегмент начал бы повторяться.
	const auto playing = used;
	for(Clip &clip : clips)
	{
		if(clip.takes.empty())
			continue;
		if(clip.take < clip.takes.size())
			clip.takes[clip.take] = clip.part;
		std::vector<uint16> takes;
		uint8 take = 0;
		for(size_t i = 0; i < clip.takes.size() && takes.size() < MaxTakes; i++)
		{
			const uint16 part = clip.takes[i];
			if(part >= parts.size() || parts[part].target.type != TargetType::Notes || std::find(takes.begin(), takes.end(), part) != takes.end())
				continue;
			if(part == clip.part)
				take = static_cast<uint8>(takes.size());
			takes.push_back(part);
		}
		if(takes.size() < 2 || std::find(takes.begin(), takes.end(), clip.part) == takes.end())
			takes.clear();
		clip.take = takes.empty() ? uint8(0) : take;
		clip.takes = std::move(takes);
		for(uint16 part : clip.takes)
		{
			used[part] = true;
			if(!playing[part])
				parts[part].length = parts[clip.part].length;
		}
	}
	std::vector<uint16> remap(parts.size(), 0);
	size_t count = 0;
	for(size_t i = 0; i < parts.size(); i++)
	{
		if(!used[i])
			continue;
		remap[i] = static_cast<uint16>(count);
		if(count != i)
			parts[count] = std::move(parts[i]);
		count++;
	}
	parts.resize(count);

	for(Part &part : parts)
	{
		part.length = std::clamp(part.length, int32(1), maxTime);
		part.notes.erase(std::remove_if(part.notes.begin(), part.notes.end(), [](const Note &n)
			{ return n.start < 0 || n.start > maxTime || n.length <= 0 || n.note < NOTE_MIN || n.note > NOTE_MAX; }), part.notes.end());
		for(Note &note : part.notes)
		{
			note.length = std::min(note.length, maxTime);
			note.volume = std::min(note.volume, MaxVolume);
			note.pan = std::clamp(note.pan, int8(-64), int8(64));
			note.fine = std::clamp(note.fine, int16(-1200), int16(1200));
			if(note.slide > Slide::Legato)
				note.slide = Slide::None;
			if(note.ending > Ending::Cut)
				note.ending = Ending::Off;
			note.glide = std::clamp(note.glide, int32(0), maxTime);
			note.vibrato = std::min(note.vibrato, uint16(1200));
			note.vibratoSpeed = std::max(note.vibratoSpeed, uint8(1));
			note.vibratoDelay = std::clamp(note.vibratoDelay, int32(0), maxTime);
			note.arpSpeed = std::max(note.arpSpeed, uint8(1));
			if(note.commands.size() > MaxCommands)
				note.commands.resize(MaxCommands);
			std::stable_sort(note.commands.begin(), note.commands.end(), [](const Command &a, const Command &b) { return a.time < b.time; });
			if(note.bend.empty())
				continue;
			if(note.bend.size() > MaxBends)
				note.bend.resize(MaxBends);
			for(Bend &b : note.bend)
			{
				b.time = std::clamp(b.time, int32(0), maxTime);
				b.value = std::isfinite(b.value) ? std::clamp(b.value, -MaxBend, MaxBend) : 0.0f;
				b.curve = std::isfinite(b.curve) ? std::clamp(b.curve, -1.0f, 1.0f) : 0.0f;
				TidyPen(b.pen, MaxBend * 2);
			}
			std::stable_sort(note.bend.begin(), note.bend.end(), [](const Bend &a, const Bend &b) { return a.time < b.time; });
		}
		std::sort(part.notes.begin(), part.notes.end(), [](const Note &a, const Note &b)
			{ return a.start != b.start ? a.start < b.start : a.note < b.note; });
		if(part.target.type != TargetType::Notes)
		{
			part.drums.clear();
			part.strip.clear();
		}
		part.CompleteDrums();
		part.CompleteStrip();
		if(part.IsGraph())
		{
			const auto limit = [](float v, float low, float high, float standard) { return std::isfinite(v) ? std::clamp(v, low, high) : standard; };
			for(Point &point : part.points)
			{
				point.time = std::clamp(point.time, int32(0), part.length);
				point.value = limit(point.value, 0.0f, 1.0f, 0.0f);
				point.curve = limit(point.curve, -1.0f, 1.0f, 0.0f);
				TidyPen(point.pen, 2.0f);
			}
			std::stable_sort(part.points.begin(), part.points.end(), [](const Point &a, const Point &b) { return a.time < b.time; });
			part.low = limit(part.low, 32.0f, 1000.0f, 60.0f);
			part.high = std::max(part.low, limit(part.high, 32.0f, 1000.0f, 240.0f));
			part.instrument = 0;
			part.notes.clear();
		} else if(part.IsPattern())
		{
			part.instrument = 0;
			part.notes.clear();
			part.points.clear();
		} else if(part.IsAudio())
		{
			part.instrument = 0;
			part.notes.clear();
			part.points.clear();
			part.pitch = std::isfinite(part.pitch) ? std::clamp(part.pitch, -60.0f, 60.0f) : 0.0f;
			part.speed = std::isfinite(part.speed) ? std::clamp(part.speed, 1.0f / 32, 32.0f) : 1.0f;
		} else
		{
			part.points.clear();
		}
	}
	for(Clip &clip : clips)
	{
		clip.part = remap[clip.part];
		for(uint16 &take : clip.takes)
			take = remap[take];
		clip.offset = ((clip.offset % parts[clip.part].length) + parts[clip.part].length) % parts[clip.part].length;
		if(parts[clip.part].IsAudio())
		{
			clip.offset = 0;
			clip.source = std::min(clip.source, uint32(MAX_SAMPLE_LENGTH));
			clip.volume = std::isfinite(clip.volume) ? std::clamp(clip.volume, 0.0f, 1.0f) : 1.0f;
			clip.boost = std::isfinite(clip.boost) ? std::clamp(clip.boost, 1.0f, MaxBoost) : 1.0f;
			clip.fadeIn = std::clamp(clip.fadeIn, int32(0), clip.length);
			clip.fadeOut = std::clamp(clip.fadeOut, int32(0), clip.length);
			for(FadeShape *shape : {&clip.inShape, &clip.outShape})
				if(*shape >= FadeShape::Count)
					*shape = FadeShape::Auto;
		} else
		{
			clip.source = 0;
			clip.volume = clip.boost = 1.0f;
			clip.fadeIn = clip.fadeOut = 0;
			clip.inShape = clip.outShape = FadeShape::Auto;
		}
	}
	// Группа, от которой остался один сегмент, — уже не группа.
	std::map<uint16, Clip *> groups;
	for(Clip &clip : clips)
	{
		if(!clip.group)
			continue;
		const auto [first, added] = groups.emplace(clip.group, &clip);
		if(!added)
			first->second = nullptr;
	}
	for(const auto &[id, alone] : groups)
		if(alone)
			alone->group = 0;
}


uint16 Data::NewGroup() const
{
	std::set<uint16> used;
	for(const Clip &clip : clips)
		used.insert(clip.group);
	uint16 id = 1;
	while(used.count(id))
		id++;
	return id;
}


void Data::Regroup(size_t from)
{
	std::map<uint16, uint16> ids;
	for(size_t i = from; i < clips.size(); i++)
	{
		if(!clips[i].group)
			continue;
		auto it = ids.find(clips[i].group);
		if(it == ids.end())
			it = ids.emplace(clips[i].group, NewGroup()).first;
		clips[i].group = it->second;
	}
}


// Каждая запись хранит свою длину: новые поля дописываются в конец, а
// старая версия их пропускает.
static void WriteRecord(std::ostream &f, const std::string &record)
{
	mpt::IO::WriteIntLE<uint32>(f, mpt::saturate_cast<uint32>(record.size()));
	mpt::IO::WriteRaw(f, mpt::as_span(record));
}


static constexpr uint8 NoteSize = 33;
static constexpr size_t MaxDrumRows = 1000;


static void WriteText(std::ostream &f, const std::string &text)
{
	const uint16 length = static_cast<uint16>(std::min(text.size(), size_t(1000)));
	mpt::IO::WriteIntLE<uint16>(f, length);
	mpt::IO::WriteRaw(f, mpt::as_span(text).first(length));
}


void Write(std::ostream &f, const Data &data)
{
	mpt::IO::WriteIntLE<uint16>(f, 1);  // версия
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.tracks.size()));
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.parts.size()));
	mpt::IO::WriteIntLE<uint32>(f, static_cast<uint32>(data.clips.size()));
	for(const Track &track : data.tracks)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint8>(r, (track.mute ? 1 : 0) | (track.solo ? 2 : 0) | (track.nested ? 4 : 0) | (track.folded ? 8 : 0));
		WriteText(r, track.name);
		mpt::IO::WriteIntLE<uint16>(r, track.plugin);
		if(track.volume != 1.0f || track.pan != 0.0f || track.color || track.height != 100)
		{
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{track.volume}));
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{track.pan}));
			if(track.color || track.height != 100)
				mpt::IO::WriteIntLE<uint32>(r, track.color);
			if(track.height != 100)
				mpt::IO::WriteIntLE<uint16>(r, track.height);
		}
		WriteRecord(f, r.str());
	}
	const auto writePen = [](std::ostream &r, const Pen &pen)
	{
		for(const float v : {pen.inTime, pen.inValue, pen.outTime, pen.outValue})
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{v}));
	};
	for(const Part &part : data.parts)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint16>(r, part.instrument);
		mpt::IO::WriteIntLE<int32>(r, part.length);
		WriteText(r, part.name);
		mpt::IO::WriteIntLE<uint32>(r, static_cast<uint32>(part.notes.size()));
		const bool plain = std::all_of(part.notes.begin(), part.notes.end(), [](const Note &n) { return n.IsPlain(); });
		const bool lines = std::any_of(part.notes.begin(), part.notes.end(), [](const Note &n) { return n.line != 0; });
		mpt::IO::WriteIntLE<uint8>(r, plain ? 10 : NoteSize + (lines ? 1 : 0));  // байт на ноту
		for(const Note &note : part.notes)
		{
			mpt::IO::WriteIntLE<int32>(r, note.start);
			mpt::IO::WriteIntLE<int32>(r, note.length);
			mpt::IO::WriteIntLE<uint8>(r, note.note);
			mpt::IO::WriteIntLE<uint8>(r, note.volume);
			if(plain)
				continue;
			mpt::IO::WriteIntLE<int8>(r, note.pan);
			mpt::IO::WriteIntLE<int16>(r, note.fine);
			mpt::IO::WriteIntLE<uint16>(r, note.instrument);
			mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(note.slide));
			mpt::IO::WriteIntLE<int32>(r, note.glide);
			mpt::IO::WriteIntLE<uint16>(r, note.vibrato);
			mpt::IO::WriteIntLE<uint8>(r, note.vibratoSpeed);
			mpt::IO::WriteIntLE<int32>(r, note.vibratoDelay);
			mpt::IO::WriteIntLE<int8>(r, note.arp1);
			mpt::IO::WriteIntLE<int8>(r, note.arp2);
			mpt::IO::WriteIntLE<uint8>(r, note.arpSpeed);
			mpt::IO::WriteIntLE<uint16>(r, static_cast<uint16>(note.bend.size()));
			mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(note.ending));
			if(lines)
				mpt::IO::WriteIntLE<uint8>(r, note.line);
		}
		const bool bends = std::any_of(part.notes.begin(), part.notes.end(), [](const Note &n) { return !n.bend.empty(); });
		const bool commands = std::any_of(part.notes.begin(), part.notes.end(), [](const Note &n) { return !n.commands.empty(); });
		if(part.target.type != TargetType::Notes || part.target.param || bends || commands || !part.drums.empty() || !part.strip.empty())
		{
			mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(part.target.type));
			mpt::IO::WriteIntLE<uint16>(r, part.target.index);
			mpt::IO::WriteIntLE<uint32>(r, part.target.param);
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{part.low}));
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{part.high}));
			mpt::IO::WriteIntLE<uint32>(r, static_cast<uint32>(part.points.size()));
			const bool pens = std::any_of(part.points.begin(), part.points.end(), [](const Point &p) { return p.pen.on; });
			mpt::IO::WriteIntLE<uint8>(r, pens ? 29 : 13);  // байт на точку
			for(const Point &point : part.points)
			{
				mpt::IO::WriteIntLE<int32>(r, point.time);
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{point.value}));
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{point.curve}));
				mpt::IO::WriteIntLE<uint8>(r, (point.hold ? 1 : 0) | (point.smooth ? 2 : 0) | (point.pen.on ? 4 : 0));
				if(pens)
					writePen(r, point.pen);
			}
			if(part.IsAudio())
			{
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{part.pitch}));
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{part.speed}));
			}
		}
		// Кривые высоты, за ними — строки барабанов.
		for(const Note &note : part.notes)
		{
			for(const Bend &b : note.bend)
			{
				mpt::IO::WriteIntLE<int32>(r, b.time);
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{b.value}));
				// После последней точки линии нет, и её кривизна со знаком «минус» значит: кривая намеренно идёт дальше ноты.
				const float curve = b.smooth ? std::numeric_limits<float>::quiet_NaN() : b.curve;
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{&b == &note.bend.back() ? std::copysign(curve, note.HasTail() ? -1.0f : 1.0f) : curve}));
			}
		}
		uint32 pens = 0;
		for(const Note &note : part.notes)
			pens += static_cast<uint32>(std::count_if(note.bend.begin(), note.bend.end(), [](const Bend &b) { return b.pen.on; }));
		const bool strip = !part.strip.empty() || pens;
		if(!part.drums.empty() || commands || strip)
		{
			mpt::IO::WriteIntLE<uint16>(r, static_cast<uint16>(std::min(part.drums.size(), MaxDrumRows)));
			for(size_t i = 0; i < std::min(part.drums.size(), MaxDrumRows); i++)
			{
				mpt::IO::WriteIntLE<uint16>(r, part.drums[i].instrument);
				mpt::IO::WriteIntLE<uint8>(r, part.drums[i].note);
			}
		}
		// Команды нот: сколько у каждой и сами команды.
		if(commands || strip)
		{
			for(const Note &note : part.notes)
			{
				const uint16 count = static_cast<uint16>(std::min(note.commands.size(), MaxCommands));
				mpt::IO::WriteIntLE<uint16>(r, count);
				for(size_t i = 0; i < count; i++)
				{
					mpt::IO::WriteIntLE<int32>(r, note.commands[i].time);
					mpt::IO::WriteIntLE<uint8>(r, note.commands[i].command);
					mpt::IO::WriteIntLE<uint16>(r, note.commands[i].param);
				}
			}
		}
		// Строки под клавишами.
		if(strip)
		{
			const size_t rows = std::min(part.strip.size(), MaxDrumRows);
			mpt::IO::WriteIntLE<uint16>(r, static_cast<uint16>(rows));
			for(size_t i = 0; i < rows; i++)
			{
				mpt::IO::WriteIntLE<uint16>(r, part.strip[i].instrument);
				mpt::IO::WriteIntLE<uint8>(r, part.strip[i].note);
			}
		}
		// Усы кривых высоты: номер ноты, номер точки и сами усы.
		if(pens)
		{
			mpt::IO::WriteIntLE<uint32>(r, pens);
			for(size_t n = 0; n < part.notes.size(); n++)
			{
				for(size_t i = 0; i < part.notes[n].bend.size(); i++)
				{
					if(!part.notes[n].bend[i].pen.on)
						continue;
					mpt::IO::WriteIntLE<uint32>(r, static_cast<uint32>(n));
					mpt::IO::WriteIntLE<uint16>(r, static_cast<uint16>(i));
					writePen(r, part.notes[n].bend[i].pen);
				}
			}
		}
		WriteRecord(f, r.str());
	}
	for(const Clip &clip : data.clips)
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint8>(r, 0);  // вид сегмента: ноты
		mpt::IO::WriteIntLE<uint16>(r, clip.part);
		mpt::IO::WriteIntLE<uint16>(r, clip.track);
		mpt::IO::WriteIntLE<int32>(r, clip.start);
		mpt::IO::WriteIntLE<int32>(r, clip.length);
		mpt::IO::WriteIntLE<int32>(r, clip.offset);
		// Поля идут по порядку, и последние есть только там, где они нужны.
		const bool shapes = clip.inShape != FadeShape::Auto || clip.outShape != FadeShape::Auto;
		if(data.parts[clip.part].IsAudio() || clip.group || clip.mute || !clip.takes.empty())
		{
			mpt::IO::WriteIntLE<uint32>(r, clip.source);
			mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{clip.volume}));
			mpt::IO::WriteIntLE<int32>(r, clip.fadeIn);
			mpt::IO::WriteIntLE<int32>(r, clip.fadeOut);
			if(shapes || clip.group || clip.boost != 1.0f || clip.mute || !clip.takes.empty())
			{
				mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(clip.inShape));
				mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(clip.outShape));
			}
			if(clip.group || clip.boost != 1.0f || clip.mute || !clip.takes.empty())
				mpt::IO::WriteIntLE<uint16>(r, clip.group);
			if(clip.boost != 1.0f || clip.mute || !clip.takes.empty())
				mpt::IO::WriteRaw(r, mpt::as_raw_memory(IEEE754binary32LE{clip.boost}));
			if(clip.mute || !clip.takes.empty())
				mpt::IO::WriteIntLE<uint8>(r, clip.mute ? 1 : 0);
			if(!clip.takes.empty())
			{
				mpt::IO::WriteIntLE<uint8>(r, clip.take);
				mpt::IO::WriteIntLE<uint8>(r, static_cast<uint8>(clip.takes.size()));
				for(const uint16 take : clip.takes)
					mpt::IO::WriteIntLE<uint16>(r, take);
			}
		}
		WriteRecord(f, r.str());
	}
	if(data.song.free || data.song.scale || !data.markers.empty())
	{
		std::ostringstream r;
		mpt::IO::WriteIntLE<uint8>(r, data.song.free ? 1 : 0);  // песня без паттернов
		mpt::IO::WriteIntLE<int32>(r, data.song.end);
		mpt::IO::WriteIntLE<int32>(r, data.song.loop);
		mpt::IO::WriteIntLE<uint16>(r, data.song.scale);
		WriteRecord(f, r.str());
	}
	if(!data.markers.empty())
	{
		std::ostringstream r;
		const uint16 count = static_cast<uint16>(std::min(data.markers.size(), MaxMarkers));
		mpt::IO::WriteIntLE<uint16>(r, count);
		for(uint16 i = 0; i < count; i++)
		{
			mpt::IO::WriteIntLE<int32>(r, data.markers[i].time);
			WriteText(r, data.markers[i].name);
		}
		WriteRecord(f, r.str());
	}
}


static std::string ReadText(FileReader &file)
{
	std::string text;
	const uint16 length = file.ReadUint16LE();
	file.ReadString<mpt::String::maybeNullTerminated>(text, length);
	return text;
}


void Read(std::istream &f, Data &data, const std::size_t size)
{
	data = {};
	// Размер пришёл из файла: в испорченном он бывает любым.
	const auto start = f.tellg();
	f.seekg(0, std::ios::end);
	const auto end = f.tellg();
	f.seekg(start);
	if(!f || end < start)
		return;
	std::string raw(static_cast<size_t>(std::min<uint64>(size, static_cast<uint64>(end - start))), '\0');
	f.read(raw.data(), static_cast<std::streamsize>(size));
	raw.resize(static_cast<size_t>(f.gcount()));
	FileReader file{mpt::byte_cast<mpt::const_byte_span>(mpt::as_span(raw))};
	if(file.ReadUint16LE() != 1)
		return;
	const uint32 tracks = file.ReadUint32LE(), parts = file.ReadUint32LE(), clips = file.ReadUint32LE();
	if(tracks > MaxTracks || parts > MaxParts || clips > MaxClips)
		return;
	for(uint32 i = 0; i < tracks && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		Track track;
		const uint8 flags = r.ReadUint8();
		track.mute = (flags & 1) != 0;
		track.solo = (flags & 2) != 0;
		track.nested = (flags & 4) != 0;
		track.folded = (flags & 8) != 0;
		track.name = ReadText(r);
		if(r.CanRead(2))
			track.plugin = r.ReadUint16LE();
		if(r.CanRead(8))
		{
			track.volume = r.ReadFloatLE();
			track.pan = r.ReadFloatLE();
			track.color = r.CanRead(4) ? r.ReadUint32LE() & 0x01FFFFFF : 0;
			if(r.CanRead(2))
				track.height = std::clamp(r.ReadUint16LE(), MinTrackHeight, MaxTrackHeight);
		}
		data.tracks.push_back(std::move(track));
	}
	for(uint32 i = 0; i < parts && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		const auto readPen = [&r](Pen &pen)
		{
			pen.on = true;
			for(float *v : {&pen.inTime, &pen.inValue, &pen.outTime, &pen.outValue})
				*v = r.ReadFloatLE();
		};
		Part part;
		part.instrument = r.ReadUint16LE();
		part.length = r.ReadInt32LE();
		part.name = ReadText(r);
		const uint32 notes = r.ReadUint32LE();
		const uint8 noteSize = r.ReadUint8();
		std::vector<uint16> bends;
		if(noteSize >= 10 && notes <= MaxNotes && r.CanRead(static_cast<size_t>(notes) * noteSize))
		{
			part.notes.reserve(notes);
			for(uint32 n = 0; n < notes; n++)
			{
				Note note;
				note.start = r.ReadInt32LE();
				note.length = r.ReadInt32LE();
				note.note = r.ReadUint8();
				note.volume = r.ReadUint8();
				if(noteSize >= NoteSize)
				{
					note.pan = r.ReadInt8();
					note.fine = r.ReadInt16LE();
					note.instrument = r.ReadUint16LE();
					note.slide = static_cast<Slide>(r.ReadUint8());
					note.glide = r.ReadInt32LE();
					note.vibrato = r.ReadUint16LE();
					note.vibratoSpeed = r.ReadUint8();
					note.vibratoDelay = r.ReadInt32LE();
					note.arp1 = r.ReadInt8();
					note.arp2 = r.ReadInt8();
					note.arpSpeed = r.ReadUint8();
					bends.push_back(r.ReadUint16LE());
					note.ending = static_cast<Ending>(r.ReadUint8());
				}
				if(noteSize > NoteSize)
					note.line = r.ReadUint8();
				r.Skip(noteSize - (noteSize > NoteSize ? NoteSize + 1 : noteSize == NoteSize ? NoteSize : 10));
				part.notes.push_back(note);
			}
		}
		if(r.CanRead(20))
		{
			part.target.type = static_cast<TargetType>(r.ReadUint8());
			part.target.index = r.ReadUint16LE();
			part.target.param = r.ReadUint32LE();
			part.low = r.ReadFloatLE();
			part.high = r.ReadFloatLE();
			const uint32 points = r.ReadUint32LE();
			const uint8 pointSize = r.ReadUint8();
			if(pointSize >= 13 && points <= MaxNotes && r.CanRead(static_cast<size_t>(points) * pointSize))
			{
				part.points.reserve(points);
				for(uint32 n = 0; n < points; n++)
				{
					Point point;
					point.time = r.ReadInt32LE();
					point.value = r.ReadFloatLE();
					point.curve = r.ReadFloatLE();
					const uint8 flags = r.ReadUint8();
					point.hold = (flags & 1) != 0;
					point.smooth = (flags & 2) != 0;
					if((flags & 4) && pointSize >= 29)
					{
						readPen(point.pen);
						r.Skip(pointSize - 29);
					} else
					{
						r.Skip(pointSize - 13);
					}
					part.points.push_back(point);
				}
			}
			if(part.IsAudio() && r.CanRead(4))
				part.pitch = r.ReadFloatLE();
			if(part.IsAudio() && r.CanRead(4))
				part.speed = r.ReadFloatLE();
			std::vector<size_t> hidden;
			for(size_t n = 0; n < bends.size(); n++)
			{
				if(!r.CanRead(static_cast<size_t>(bends[n]) * 12))
					break;
				auto &bend = part.notes[n].bend;
				bend.resize(bends[n]);
				for(Bend &b : bend)
				{
					b.time = r.ReadInt32LE();
					b.value = r.ReadFloatLE();
					b.curve = r.ReadFloatLE();
					b.smooth = std::isnan(b.curve);
					if(&b == &bend.back() && b.time > part.notes[n].length && !std::signbit(b.curve))
						hidden.push_back(n);
					if(b.smooth)
						b.curve = 0.0f;
				}
			}
			if(const uint16 rows = r.CanRead(2) ? r.ReadUint16LE() : uint16(0); rows && rows <= MaxDrumRows && r.CanRead(size_t(rows) * 3))
			{
				part.drums.resize(rows);
				for(DrumRow &row : part.drums)
				{
					row.instrument = r.ReadUint16LE();
					row.note = r.ReadUint8();
				}
			}
			for(Note &note : part.notes)
			{
				const uint16 count = r.CanRead(2) ? r.ReadUint16LE() : uint16(0);
				if(count > MaxCommands || !r.CanRead(size_t(count) * 7))
					break;
				note.commands.resize(count);
				for(Command &command : note.commands)
				{
					command.time = r.ReadInt32LE();
					command.command = r.ReadUint8();
					command.param = r.ReadUint16LE();
				}
			}
			if(const uint16 rows = r.CanRead(2) ? r.ReadUint16LE() : uint16(0); rows && rows <= MaxDrumRows && r.CanRead(size_t(rows) * 3))
			{
				part.strip.resize(rows);
				for(DrumRow &row : part.strip)
				{
					row.instrument = r.ReadUint16LE();
					row.note = r.ReadUint8();
				}
			}
			for(uint32 left = r.CanRead(4) ? r.ReadUint32LE() : uint32(0); left && r.CanRead(22); left--)
			{
				const uint32 n = r.ReadUint32LE();
				const uint16 at = r.ReadUint16LE();
				Pen pen;
				readPen(pen);
				if(n < part.notes.size() && at < part.notes[n].bend.size())
					part.notes[n].bend[at].pen = pen;
			}
			// Раньше точки за концом ноты не звучали.
			for(const size_t n : hidden)
				part.notes[n].bend = part.notes[n].CutBend(0, std::max(part.notes[n].length, int32(1)));
		}
		data.parts.push_back(std::move(part));
	}
	for(uint32 i = 0; i < clips && file.CanRead(4); i++)
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		if(r.ReadUint8() != 0)
			continue;
		Clip clip;
		clip.part = r.ReadUint16LE();
		clip.track = r.ReadUint16LE();
		clip.start = r.ReadInt32LE();
		clip.length = r.ReadInt32LE();
		clip.offset = r.ReadInt32LE();
		if(r.CanRead(16))
		{
			clip.source = r.ReadUint32LE();
			clip.volume = r.ReadFloatLE();
			clip.fadeIn = r.ReadInt32LE();
			clip.fadeOut = r.ReadInt32LE();
			if(r.CanRead(2))
			{
				clip.inShape = static_cast<FadeShape>(r.ReadUint8());
				clip.outShape = static_cast<FadeShape>(r.ReadUint8());
			}
			if(r.CanRead(2))
				clip.group = r.ReadUint16LE();
			if(r.CanRead(4))
				clip.boost = r.ReadFloatLE();
			if(r.CanRead(1))
				clip.mute = (r.ReadUint8() & 1) != 0;
			if(r.CanRead(2))
			{
				clip.take = r.ReadUint8();
				for(uint8 left = r.ReadUint8(); left && r.CanRead(2); left--)
					clip.takes.push_back(r.ReadUint16LE());
			}
		}
		data.clips.push_back(clip);
	}
	if(file.CanRead(4))
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		data.song.free = (r.ReadUint8() & 1) != 0;
		data.song.end = r.ReadInt32LE();
		data.song.loop = r.ReadInt32LE();
		if(r.CanRead(2))
			data.song.scale = r.ReadUint16LE();
	}
	if(file.CanRead(4))
	{
		FileReader r = file.ReadChunk(file.ReadUint32LE());
		const uint16 count = r.ReadUint16LE();
		for(uint16 i = 0; i < count && i < MaxMarkers && r.CanRead(6); i++)
		{
			Marker marker;
			marker.time = r.ReadInt32LE();
			marker.name = ReadText(r);
			data.markers.push_back(std::move(marker));
		}
	}
	data.Normalize();
}

}  // namespace Timeline


void CSoundFile::TimelineNoteOff(const Timeline::Voice &voice)
{
	if(voice.audio)
	{
		// Сегмент кончился: сэмпл затихает за один тик и освобождает канал.
		if(voice.channel == CHANNELINDEX_INVALID || m_PlayState.Chn[voice.channel].timelineVoice != voice.id)
			return;
		ModChannel &chn = m_PlayState.Chn[voice.channel];
		chn.timelineVoice = 0;
		chn.dwFlags.set(CHN_KEYOFF | CHN_NOTEFADE);
		chn.nFadeOutVol = 0;
		if(voice.stretch)
			m_timelineTails.push_back(voice.stretch);
		return;
	}
	// Плагину note off нужен всегда, даже если канал уже заняли другой нотой.
	if(voice.plugin && voice.plugin <= MAX_MIXPLUGINS && voice.instrument <= GetNumInstruments() && Instruments[voice.instrument])
	{
		if(IMixPlugin *plugin = m_MixPlugins[voice.plugin - 1].pMixPlugin; plugin)
			plugin->MidiCommand(*Instruments[voice.instrument], static_cast<uint16>(voice.midiNote | IMixPlugin::MIDI_NOTE_OFF), 0, voice.channel);
	}
	ModChannel &chn = m_PlayState.Chn[voice.channel];
	if(chn.timelineVoice != voice.id)
		return;
	chn.timelineVoice = 0;
	chn.lastMidiNoteWithoutArp = NOTE_NONE;
	if(voice.expression.ending == Timeline::Ending::Cut)
	{
		if(chn.dwFlags[CHN_ADLIB] && m_opl)
			m_opl->NoteCut(voice.channel);
		chn.dwFlags.set(CHN_KEYOFF | CHN_NOTEFADE | CHN_FASTVOLRAMP);
		chn.nFadeOutVol = 0;
		return;
	}
	if(voice.expression.ending == Timeline::Ending::Fade && chn.pModInstrument)
	{
		chn.dwFlags.set(CHN_NOTEFADE);
		if(!chn.pModInstrument->nFadeOut)
			chn.nFadeOutVol = 0;
		return;
	}
	KeyOff(chn);
	// Сэмпл без петли доигрывает до конца (удары не обрываются по длине ноты),
	// а с петлёй и без затухания иначе звучал бы вечно.
	if(!chn.pModInstrument)
	{
		chn.dwFlags.reset(CHN_LOOP | CHN_PINGPONGFLAG);
	} else if(!chn.pModInstrument->nFadeOut && chn.dwFlags[CHN_LOOP])
	{
		const auto &env = chn.pModInstrument->VolEnv;
		if(!chn.VolEnv.flags[ENV_ENABLED] || env.empty() || env.back().value != 0 || chn.VolEnv.flags[ENV_LOOP])
			chn.nFadeOutVol = 0;
	}
	if(chn.dwFlags[CHN_ADLIB] && m_opl)
		m_opl->NoteOff(voice.channel);
}


// Канал для нового голоса таймлайна, INVALID — свободных нет.
CHANNELINDEX CSoundFile::TimelineChannel()
{
	// Свободный канал берём с конца: с начала их занимают NNA паттернов.
	CHANNELINDEX channel = CHANNELINDEX_INVALID;
	for(CHANNELINDEX i = static_cast<CHANNELINDEX>(m_PlayState.Chn.size()); i-- > GetPlayChannels();)
	{
		const ModChannel &c = m_PlayState.Chn[i];
		if(!c.nLength && !c.timelineVoice && !c.isPreviewNote && (!c.HasMIDIOutput() || c.dwFlags[CHN_KEYOFF | CHN_NOTEFADE] || c.lastMidiNoteWithoutArp == NOTE_NONE))
		{
			channel = i;
			break;
		}
	}
	if(channel == CHANNELINDEX_INVALID)
		channel = GetNNAChannel(CHANNELINDEX_INVALID);
	if(channel == CHANNELINDEX_INVALID || channel < GetPlayChannels())
		return CHANNELINDEX_INVALID;

	ModChannel &chn = m_PlayState.Chn[channel];
	if(chn.timelineVoice)
	{
		// Отобрали канал у другой ноты таймлайна.
		const auto old = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v) { return v.id == chn.timelineVoice; });
		if(old != m_timelineVoices.end())
		{
			TimelineNoteOff(*old);
			// Сегмент с сэмплом остаётся в списке без канала, иначе он тут же начался бы снова.
			if(old->audio)
				old->channel = CHANNELINDEX_INVALID;
			else
				m_timelineVoices.erase(old);
		}
	}
	StopOldNNA(chn, channel);
	chn.Reset(ModChannel::resetTotal, *this, CHANNELINDEX_INVALID, CHN_MUTE);
	return channel;
}


// Какой отсчёт сэмпла играет этот голос.
double CSoundFile::TimelineVoicePlace(const Timeline::Voice &voice) const
{
	return voice.stretch ? voice.stretch->Place() : m_PlayState.Chn[voice.channel].position.ToDouble();
}


double CSoundFile::TimelineSamplePosition(const ModChannel &chn) const
{
	const auto voice = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v) { return v.id == chn.timelineVoice; });
	if(voice == m_timelineVoices.end() || !voice->stretch)
		return -1.0;
	return voice->reverse && chn.pModSample ? std::max(chn.pModSample->nLength - 1.0 - voice->stretch->Place(), 0.0) : voice->stretch->Place();
}


const Timeline::RenderUse *CSoundFile::TimelineRender(const Timeline::Clip &clip) const
{
	const auto &part = m_timeline.parts[clip.part];
	if(!part.IsRendered() || part.target.index < 1 || part.target.index > GetNumSamples())
		return nullptr;
	const ModSample &sample = GetSample(part.target.index);
	const bool fit = part.FitsBeats();
	const double origin = fit ? clip.start - static_cast<double>(clip.source) * part.length / std::max(sample.nLength, SmpLength(1)) : 0.0;
	for(const auto &use : m_timelineRenders)
	{
		if(use.sample != part.target.index || use.fit != fit || use.pitch != part.pitch || use.smooth != part.IsSmooth() || use.reverse != part.IsReversed() || !use.render || !use.render->Matches(sample))
			continue;
		if(fit ? (use.length == part.length && (use.steady || std::abs(use.origin - origin) < 1.0)) : use.speed == part.speed)
			return &use;
	}
	return nullptr;
}


float CSoundFile::TimelineRenderProgress(const Timeline::Clip &clip) const
{
	if(!m_timeline.parts[clip.part].IsRendered())
		return -1.0f;
	const auto *use = TimelineRender(clip);
	if(!use)
		return 0.0f;
	if(use->stale || use->render->Failed())
		return 2.0f;
	return use->render->Ready() ? 1.0f : std::min(use->render->Progress(), 0.99f);
}


float CSoundFile::TimelineRenderProgress() const
{
	double done = 0, total = 0;
	bool ready = true;
	for(const auto &use : m_timelineRenders)
	{
		const double size = use.render->map.back().out;
		const bool finished = use.render->Ready() || use.render->Failed();
		ready &= finished;
		total += size;
		done += size * (finished ? 1.0 : use.render->Progress());
	}
	return ready ? 1.0f : static_cast<float>(std::min(done / total, 0.99));
}


void CSoundFile::UpdateTimelineRenders(const std::vector<Timeline::RowPos> *rows)
{
	constexpr double beat = Timeline::TicksPerBeat;
	m_timelineRendersDirty = false;
	std::vector<Timeline::RenderUse> before;
	std::swap(before, m_timelineRenders);
	std::vector<Timeline::RowPos> ownRows;
	std::map<SAMPLEINDEX, uint64> prints;
	for(const auto &clip : m_timeline.clips)
	{
		const auto &part = m_timeline.parts[clip.part];
		if(!part.IsRendered() || part.target.index < 1 || part.target.index > GetNumSamples() || TimelineRender(clip))
			continue;
		const ModSample &sample = GetSample(part.target.index);
		if(!sample.HasSampleData() || !sample.nC5Speed)
			continue;
		Timeline::RenderUse use;
		use.sample = part.target.index;
		use.fit = part.FitsBeats();
		use.pitch = part.pitch;
		use.smooth = part.IsSmooth();
		use.reverse = part.IsReversed();
		use.speed = part.speed;
		use.length = part.length;
		const double factor = std::exp2(part.pitch / 12.0), length = sample.nLength;
		std::vector<Nanowarp::Point> map{{0.0, 0.0}};
		if(use.fit)
		{
			// Запись идёт за темпом песни: он известен на каждой строке.
			if(!rows)
			{
				GetLengthTarget target;
				target.sequence = 0;
				target.rows = &ownRows;
				GetLength(eNoAdjust, target);
				rows = &ownRows;
			}
			use.origin = clip.start - static_cast<double>(clip.source) * part.length / length;
			const double from = use.origin / beat, beats = part.length / beat, start = Timeline::BeatToTime(*rows, from), scale = sample.nC5Speed * factor;
			std::vector<Nanowarp::Point> all = map;
			for(const auto &row : *rows)
			{
				const Nanowarp::Point p{(row.beat - from) / beats * length, (row.time - start) * scale};
				if(p.in > all.back().in + 1 && p.in < length - 1 && p.out > all.back().out + 1)
					all.push_back(p);
			}
			const Nanowarp::Point end{length, (Timeline::BeatToTime(*rows, from + beats) - start) * scale};
			while(all.size() > 1 && all.back().out >= end.out)
				all.pop_back();
			all.push_back(end);
			Timeline::Simplify(all, 0, all.size() - 1, sample.nC5Speed * 0.002, map);
			use.steady = map.size() == 2;
		} else
		{
			map.push_back({length, length * factor / part.speed});
		}
		if(!(map.back().out >= 1.0) || map.back().out * sample.GetNumChannels() > Timeline::Render::MaxFrames)
			continue;
		auto print = prints.find(use.sample);
		if(print == prints.end())
			print = prints.emplace(use.sample, Timeline::Render::Print(sample)).first;
		const auto cached = std::find_if(m_timelineRenderCache.begin(), m_timelineRenderCache.end(), [&](const auto &r)
			{ return r->smooth == use.smooth && r->reverse == use.reverse && r->Matches(sample) && r->print == print->second && r->Near(map); });
		if(cached != m_timelineRenderCache.end())
		{
			use.render = *cached;
			use.stale = std::any_of(before.begin(), before.end(), [&](const auto &b) { return b.stale && b.render == use.render; });
			std::rotate(cached, cached + 1, m_timelineRenderCache.end());
		} else
		{
			use.render = std::make_shared<Timeline::Render>(sample, use.smooth, use.reverse, print->second, std::move(map));
			m_timelineRenderCache.push_back(use.render);
#ifdef MODPLUG_TRACKER
			if(!m_timelineRenderer)
				m_timelineRenderer = std::make_shared<Timeline::Renderer>();
			m_timelineRenderer->Add(use.render);
#endif
		}
		m_timelineRenders.push_back(std::move(use));
	}
	// Готовые остаются на случай отмены правки или сравнения, остальные больше не нужны.
	size_t spare = 0, size = 0;
	for(size_t i = m_timelineRenderCache.size(); i-- > 0;)
	{
		auto &render = m_timelineRenderCache[i];
		if(std::any_of(m_timelineRenders.begin(), m_timelineRenders.end(), [&](const auto &use) { return use.render == render; }))
			continue;
		const size_t bytes = static_cast<size_t>(render->map.back().out) * render->channels * sizeof(int16);
		if(render->Ready() && ++spare <= 6 && (size += bytes) < (size_t(1) << 28))
			continue;
		render->Abort();
		m_timelineRenderCache.erase(m_timelineRenderCache.begin() + i);
	}
}


// Сэмплы: на каждом тике звучат ровно те сегменты, что стоят под курсором, поэтому
// перемотка, Mute и правка на ходу подхватывают их с нужного места.
void CSoundFile::ProcessTimelineAudio(double now, double next, bool jumped)
{
	constexpr double beat = Timeline::TicksPerBeat;
	const double from = (now + 1e-6) * beat, to = (next - 1e-6) * beat;
	const double secondsPerBeat = static_cast<double>(m_PlayState.m_nSamplesPerTick) / m_MixerSettings.gdwMixingFreq / std::max(next - now, 1e-9);
	// Затихшим голосам буфер больше не нужен.
	m_timelineTails.erase(std::remove_if(m_timelineTails.begin(), m_timelineTails.end(), [this](const auto &tail)
	{
		bool used = false;
		for(auto &chn : m_PlayState.Chn)
		{
			if(chn.timelineBuffer != tail->Data())
				continue;
			if(chn.nLength)
				used = true;
			else
				chn.timelineBuffer = nullptr;
		}
		return !used;
	}), m_timelineTails.end());
	using Timeline::Reading;
	const auto reading = [this](const Timeline::Clip &c)
	{
		const auto &part = m_timeline.parts[c.part];
#ifdef TIMELINE_STRETCH
		if(part.IsStretched())
			return Reading::Stretched;
#endif
		return part.IsReversed() || c.boost != 1.0f ? Reading::Window : Reading::Direct;
	};
	const auto matches = [&](const Timeline::Voice &v, const Timeline::Clip &c)
	{
		const auto &part = m_timeline.parts[c.part];
		return v.audio && v.part == c.part && v.track == c.track && v.start == c.start && v.source == c.source && v.instrument == part.target.index && v.reverse == part.IsReversed() && (v.channel == CHANNELINDEX_INVALID || (v.reading == reading(c) && v.boost == c.boost));
	};
	const auto active = [&](const Timeline::Clip &c)
	{
		return m_timeline.parts[c.part].IsAudio() && c.start < to && static_cast<double>(c.start) + c.length > from && !c.mute && m_timeline.IsAudible(c.track);
	};
	// Кого уже доигрывает голос следующего куска.
	std::vector<const Timeline::Clip *> continued;
	const auto endsNow = [&](const Timeline::Clip &c) { return static_cast<double>(c.start) + c.length < to; };
	for(size_t i = 0; i < m_timelineVoices.size();)
	{
		auto &voice = m_timelineVoices[i];
		const auto own = !voice.audio ? m_timeline.clips.end() : std::find_if(m_timeline.clips.begin(), m_timeline.clips.end(), [&](const auto &c) { return matches(voice, c) && active(c); });
		if(voice.audio && (own == m_timeline.clips.end() || endsNow(*own)))
		{
			const double edge = own == m_timeline.clips.end() ? now * beat : static_cast<double>(own->start) + own->length;
			// Разрезанная запись: следующий кусок продолжает этот же голос, стыка не слышно.
			const auto follows = [&](const Timeline::Clip &c)
			{
				if(voice.channel == CHANNELINDEX_INVALID || m_PlayState.Chn[voice.channel].timelineVoice != voice.id || c.track != voice.track || !active(c) || c.start < now * beat - 1 || c.start > edge + 1 || c.start <= voice.start)
					return false;
				const auto &part = m_timeline.parts[c.part];
				if(part.target.index != voice.instrument || voice.instrument > GetNumSamples() || reading(c) != voice.reading || part.IsReversed() != voice.reverse || c.boost != voice.boost || (part.IsStretched() && part.pitch != m_timeline.parts[voice.part].pitch))
					return false;
				const double rate = part.AudioRate(GetSample(voice.instrument), secondsPerBeat);
				const double place = c.source + (now - c.start / beat) * secondsPerBeat * rate;
				return std::abs(place - TimelineVoicePlace(voice)) < rate * 0.002;
			};
			if(const auto next = std::find_if(m_timeline.clips.begin(), m_timeline.clips.end(), follows); next != m_timeline.clips.end())
			{
				voice.part = next->part;
				voice.start = next->start;
				voice.source = next->source;
				if(own != m_timeline.clips.end())
					continued.push_back(&*own);
				i++;
				continue;
			}
			if(own != m_timeline.clips.end())
			{
				i++;
				continue;
			}
			TimelineNoteOff(m_timelineVoices[i]);
			m_timelineVoices.erase(m_timelineVoices.begin() + i);
		} else
		{
			i++;
		}
	}
	if(from < 0)
		return;
#ifdef MODPLUG_TRACKER
	const bool wait = IsRenderingToDisc();
#else
	constexpr bool wait = true;
#endif
	if(jumped)
	{
		for(auto &use : m_timelineRenders)
			use.stale = false;
	}
	m_timelineRendersIn -= std::min(m_timelineRendersIn, m_PlayState.m_nSamplesPerTick);
	if(m_timelineRendersDirty && (wait || !m_timelineRendersIn) && std::any_of(m_timeline.parts.begin(), m_timeline.parts.end(), [](const auto &p) { return p.IsRendered(); }))
	{
		UpdateTimelineRenders();
		m_timelineRendersIn = m_MixerSettings.gdwMixingFreq / 2;
	}
	std::vector<Timeline::RowPos> rows;
	for(const auto &clip : m_timeline.clips)
	{
		if(!active(clip) || mpt::contains(continued, &clip))
			continue;
		const auto &part = m_timeline.parts[clip.part];
		const SAMPLEINDEX index = part.target.index;
		if(index < 1 || index > GetNumSamples())
			continue;
		ModSample &sample = GetSample(index);
		if(!sample.HasSampleData() || sample.uFlags[CHN_MUTE])
			continue;
		const double rate = part.AudioRate(sample, secondsPerBeat);
		auto voice = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v) { return matches(v, clip); });
		// Готовое растяжение этого сегмента. Когда оно появляется или перестаёт подходить, голос меняется на ходу.
		std::shared_ptr<Timeline::Render> render;
		double handover = -1;
		if(auto *use = const_cast<Timeline::RenderUse *>(TimelineRender(clip)); use && !use->stale)
		{
			if(wait)
				use->render->Wait();
			if(use->render->Ready())
				render = use->render;
			if(render && part.FitsBeats() && voice != m_timelineVoices.end() && voice->stretch && voice->stretch->Source() == render.get())
			{
				const double place = clip.source + (now * beat - clip.start) / part.length * sample.nLength;
				if(place < sample.nLength && std::abs(render->Out(place) - voice->stretch->Reached()) > sample.nC5Speed * std::exp2(part.pitch / 12.0) * 0.015)
				{
					// Темп песни уже не тот, на который рассчитано.
					use->stale = m_timelineRendersDirty = true;
					render.reset();
				}
			}
		}
		if(voice != m_timelineVoices.end() && voice->stretch && voice->stretch->Source() != render.get() && voice->channel != CHANNELINDEX_INVALID && m_PlayState.Chn[voice->channel].timelineVoice == voice->id)
		{
			handover = voice->stretch->Place();
			TimelineNoteOff(*voice);
			m_timelineVoices.erase(voice);
			voice = m_timelineVoices.end();
		}
		uint32 delay = 0;
		if(voice == m_timelineVoices.end())
		{
			// Сколько сэмпла уже прошло. Сегмент, который начинается внутри тика, ждёт своего отсчёта.
			double passed = now - clip.start / beat, position = clip.source;
			if(passed < 0 && handover < 0)
			{
				const double wait = -passed * secondsPerBeat * m_MixerSettings.gdwMixingFreq;
				delay = std::min(static_cast<uint32>(std::ceil(wait - 0.001)), m_PlayState.m_nSamplesPerTick - 1);
				passed = 0;
				position += std::max(delay - wait, 0.0) * rate / m_MixerSettings.gdwMixingFreq;
			}
			if(handover >= 0)
			{
				position = handover;
			} else if(part.FitsBeats())
			{
				position += passed * beat / part.length * sample.nLength;
			} else
			{
				if(jumped || passed > next - now)
				{
					if(rows.empty())
					{
						GetLengthTarget target;
						target.rows = &rows;
						GetLength(eNoAdjust, target);
					}
					passed = Timeline::BeatToTime(rows, now) - Timeline::BeatToTime(rows, clip.start / beat);
				} else
				{
					passed *= secondsPerBeat;
				}
				position += passed * rate;
			}
			position = std::max(position, 0.0);
			const CHANNELINDEX channel = position < sample.nLength ? TimelineChannel() : CHANNELINDEX_INVALID;
			Timeline::Voice v;
			v.audio = true;
			v.part = clip.part;
			v.track = clip.track;
			v.start = clip.start;
			v.source = clip.source;
			v.instrument = index;
			v.channel = channel;
			v.place = position;
			v.reading = reading(clip);
			v.reverse = part.IsReversed();
			v.boost = clip.boost;
			if(!++m_timelineVoiceId)
				m_timelineVoiceId = 1;
			v.id = m_timelineVoiceId;
			if(channel != CHANNELINDEX_INVALID)
			{
				ModChannel &chn = m_PlayState.Chn[channel];
				chn.nNewNote = chn.nLastNote = NOTE_MIDDLEC;
				chn.nVolume = 256;
				chn.pCurrentSample = sample.samplev();
				chn.pModInstrument = nullptr;
				chn.pModSample = &sample;
				chn.nFineTune = sample.nFineTune;
				chn.nC5Speed = sample.nC5Speed;
				chn.dwFlags = (sample.uFlags & (CHN_SAMPLEFLAGS & ~CHN_MUTE));
				chn.nPan = 128;
				chn.UpdateInstrumentVolume(&sample, nullptr);
				chn.nFadeOutVol = 0x10000;
				chn.nMasterChn = 0;
				NoteChange(chn, NOTE_MIDDLEC, false, true, true, channel);
				// Запись играет один раз насквозь: петли сэмпла — для нот.
				chn.dwFlags.reset(CHN_LOOP | CHN_SUSTAINLOOP | CHN_PINGPONGLOOP | CHN_PINGPONGSUSTAIN | CHN_PINGPONGFLAG | CHN_REVERSE);
				chn.nLoopStart = 0;
				chn.nLoopEnd = chn.nLength = sample.nLength;
				chn.nVolume = 256;
				chn.nPan = 128;
				chn.position = SamplePosition::FromDouble(position);
				chn.nnaChannelAge = 0;
				chn.timelineRelease = 0;
				chn.timelineVoice = v.id;
				chn.timelineTrack = static_cast<uint16>(clip.track + 1);
			}
			m_timelineVoices.push_back(v);
			voice = m_timelineVoices.end() - 1;
		}
		if(voice->channel == CHANNELINDEX_INVALID || m_PlayState.Chn[voice->channel].timelineVoice != voice->id)
			continue;
		ModChannel &chn = m_PlayState.Chn[voice->channel];
		chn.timelineRate = rate / m_MixerSettings.gdwMixingFreq;
		chn.timelineDelay = delay;
		chn.timelineStop = uint32_max;
		if(endsNow(clip))
			chn.timelineStop = std::max(mpt::saturate_round<uint32>(((static_cast<double>(clip.start) + clip.length) / beat - now) * secondsPerBeat * m_MixerSettings.gdwMixingFreq), delay);
		// Запись уже кончилась.
		if(voice->reading == Reading::Window && !chn.nLength)
			continue;
		if(voice->reading != Reading::Direct)
		{
			const double mixRate = m_MixerSettings.gdwMixingFreq, speed = std::min(chn.timelineRate, 64.0), step = std::exp2(part.pitch / 12.0) * sample.nC5Speed / mixRate;
			if(voice->stretch && voice->stretch->Data() && voice->stretch->Channels() != sample.GetNumChannels())
			{
				// Сэмпл на ходу стал моно или стерео.
				voice->place = voice->stretch->Place();
				voice->stretch.reset();
			}
			const int tick = static_cast<int>(m_PlayState.m_nSamplesPerTick);
			int frames = tick - static_cast<int>(delay);
			bool rendered = false, shared = false;
			if(!voice->stretch && voice->reading == Reading::Window)
				voice->stretch = std::make_shared<Timeline::Stretcher>(voice->place, voice->reverse, voice->boost);
			if(!voice->stretch && render)
				voice->stretch = std::make_shared<Timeline::Stretcher>(render, voice->place, voice->boost);
			if(!voice->stretch)
			{
				// Ту же запись с того же места уже растягивает сосед: его состояние даёт точно такой же звук, и наложение не слышно.
				for(const auto &other : m_timelineVoices)
				{
					if(!other.stretch || other.stretch->Source() || other.track != voice->track || other.instrument != index || m_timeline.parts[other.part].pitch != part.pitch
						|| other.reading != voice->reading || other.reverse != voice->reverse || other.boost != voice->boost
						|| std::abs(m_timeline.parts[other.part].AudioRate(sample, secondsPerBeat) - rate) > rate * 0.001)
						continue;
					const double place = voice->place - delay * speed, ahead = std::abs(other.stretch->Place() - tick * speed - place), level = std::abs(other.stretch->Place() - place);
					if(std::min(ahead, level) >= rate * 0.002)
						continue;
					rendered = ahead < level;
					// Сосед считает тик целиком, а начинаем мы с его середины.
					shared = true;
					frames = tick;
					voice->stretch = std::make_shared<Timeline::Stretcher>(*other.stretch);
					break;
				}
			}
			if(!voice->stretch)
				voice->stretch = std::make_shared<Timeline::Stretcher>(sample, voice->place, speed, step, voice->reverse, voice->boost);
			if(!rendered)
				voice->stretch->Render(sample, frames, voice->reading == Reading::Window ? chn.timelineRate : speed, step);
			if(const int16 *data = voice->stretch->Data())
			{
				chn.pCurrentSample = chn.timelineBuffer = data;
				chn.dwFlags.set(CHN_16BIT);
				chn.dwFlags.set(CHN_STEREO, sample.uFlags[CHN_STEREO]);
				chn.nLoopStart = 0;
				chn.nLoopEnd = chn.nLength = voice->stretch->Length();
				chn.position = SamplePosition::FromDouble(voice->stretch->Start() + (shared ? delay * voice->stretch->Step() : 0.0));
				chn.timelineRate = voice->stretch->Step();
			}
		}
	}
	// Громкость — когда места всех голосов уже известны: по ним видно, одна ли запись на наложении.
	for(const auto &clip : m_timeline.clips)
	{
		if(!active(clip))
			continue;
		const auto find = [&](const Timeline::Clip &c) -> const Timeline::Voice *
		{
			const auto v = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &voice) { return matches(voice, c); });
			return v != m_timelineVoices.end() && v->channel != CHANNELINDEX_INVALID && m_PlayState.Chn[v->channel].timelineVoice == v->id ? &*v : nullptr;
		};
		const auto *voice = find(clip);
		if(!voice)
			continue;
		const auto &sample = GetSample(voice->instrument);
		const auto same = [&](const Timeline::Clip *c)
		{
			const auto *other = c ? find(*c) : nullptr;
			if(!other || other->instrument != voice->instrument || (other->reading == Reading::Stretched) != (voice->reading == Reading::Stretched) || other->reverse != voice->reverse)
				return false;
			const auto &a = m_timeline.parts[clip.part], &b = m_timeline.parts[c->part];
			const double rate = a.AudioRate(sample, secondsPerBeat);
			// Буфер уже ушёл на тик вперёд, а сам сэмпл микшер ещё не играл.
			const auto place = [this](const Timeline::Voice &v)
			{
				if(v.reading == Reading::Stretched)
					return TimelineVoicePlace(v);
				const ModChannel &chn = m_PlayState.Chn[v.channel];
				return (v.reading == Reading::Window && v.stretch ? v.stretch->From() : TimelineVoicePlace(v)) - chn.timelineDelay * chn.timelineRate;
			};
			return a.pitch == b.pitch && std::abs(rate - b.AudioRate(sample, secondsPerBeat)) < rate * 0.001 && std::abs(place(*voice) - place(*other)) < rate * 0.002;
		};
		auto cross = m_timeline.CrossfadeOf(clip);
		cross.inLinear = same(cross.before);
		cross.outLinear = same(cross.after);
		m_PlayState.Chn[voice->channel].timelineGain = clip.Gain((std::max(from, static_cast<double>(clip.start)) + std::min(to, static_cast<double>(clip.start) + clip.length)) / 2, cross) * (voice->stretch && voice->stretch->Data() ? voice->stretch->Level() : 1.0f);
	}
}


// Склейка: тот же звук, что у ProcessTimelineAudio, но сразу целиком и без микшера. Нерастянутая запись на своей частоте копируется как есть.
bool CSoundFile::MixTimelineAudio(const std::vector<size_t> &clips, const std::vector<Timeline::RowPos> &rows, int32 from, int32 to, uint32 rate, int channels, std::vector<float> &out)
{
	constexpr double beat = Timeline::TicksPerBeat;
	const auto seconds = [&](double ticks) { return Timeline::BeatToTime(rows, ticks / beat); };
	const double begin = seconds(from), length = (seconds(to) - begin) * rate;
	if(!(length >= 1.0) || length * channels > (1 << 28) || rows.empty())
		return false;
	const size_t frames = static_cast<size_t>(std::llround(length));
	out.assign(frames * channels, 0.0f);

	struct Sound
	{
		const Timeline::Clip *clip;
		const Timeline::Part *part;
		const ModSample *sample;
		double start, end;  // отсчёты результата
		size_t run = 0;
		Timeline::Crossfade cross;
	};
	std::vector<Sound> sounds;
	for(size_t i : clips)
	{
		if(i >= m_timeline.clips.size())
			continue;
		const auto &clip = m_timeline.clips[i];
		const auto &part = m_timeline.parts[clip.part];
		if(!part.IsAudio() || clip.mute || part.target.index < 1 || part.target.index > GetNumSamples() || !GetSample(part.target.index).HasSampleData() || !GetSample(part.target.index).nC5Speed)
			continue;
		sounds.push_back({&clip, &part, &GetSample(part.target.index), (seconds(clip.start) - begin) * rate, (seconds(static_cast<double>(clip.start) + clip.length) - begin) * rate});
	}
	std::stable_sort(sounds.begin(), sounds.end(), [](const Sound &a, const Sound &b) { return a.clip->start < b.clip->start; });
	const auto place = [&](const Sound &s, double frame)
	{
		if(s.part->FitsBeats())
			return s.clip->source + (Timeline::TimeToBeat(rows, begin + frame / rate) * beat - s.clip->start) / s.part->length * s.sample->nLength;
		return s.clip->source + (frame - s.start) / rate * s.part->AudioRate(*s.sample, 1.0);
	};

	// Куски одной записи, которые продолжают друг друга или совпадают, играет один голос: на стыке ничего не слышно.
	struct Run { size_t first; double end; };
	std::vector<Run> runs;
	for(size_t i = 0; i < sounds.size(); i++)
	{
		auto &s = sounds[i];
		size_t run = 0;
		for(; run < runs.size(); run++)
		{
			const auto &f = sounds[runs[run].first];
			const auto &a = *f.part, &b = *s.part;
			if(a.target.index == b.target.index && a.IsReversed() == b.IsReversed() && a.IsStretched() == b.IsStretched() && a.IsRendered() == b.IsRendered() && a.IsSmooth() == b.IsSmooth() && a.pitch == b.pitch
				&& a.FitsBeats() == b.FitsBeats() && (a.FitsBeats() ? a.length == b.length : a.AudioRate(*f.sample, 1.0) == b.AudioRate(*s.sample, 1.0))
				&& s.start <= runs[run].end + 1 && std::abs(place(f, s.start) - s.clip->source) < s.sample->nC5Speed * 0.002)
				break;
		}
		if(run == runs.size())
			runs.push_back({i, s.end});
		else
			runs[run].end = std::max(runs[run].end, s.end);
		s.run = run;
	}
	for(auto &s : sounds)
	{
		// Соседи, которых не склеивают, накладываются на готовый сэмпл, а не на его куски.
		s.cross = m_timeline.CrossfadeOf(*s.clip);
		const auto find = [&](const Timeline::Clip *c) { return std::find_if(sounds.begin(), sounds.end(), [&](const Sound &o) { return o.clip == c; }); };
		if(s.cross.before)
		{
			const auto other = find(s.cross.before);
			s.cross.inLinear = other != sounds.end() && other->run == s.run;
		}
		if(s.cross.after)
		{
			const auto other = find(s.cross.after);
			s.cross.outLinear = other != sounds.end() && other->run == s.run;
		}
	}
	const auto isOutside = [&](const Timeline::Clip *c) { return c && std::none_of(sounds.begin(), sounds.end(), [&](const Sound &o) { return o.clip == c; }); };

	// Интерполяция: синус с окном, при понижении частоты — заодно фильтр.
	constexpr int Half = 16, Phases = 512;
	std::vector<double> kernel(Half * Phases + 2, 0.0);
	for(int i = 0; i < Half * Phases; i++)
	{
		constexpr double pi = 3.14159265358979323846;
		const double x = static_cast<double>(i) / Phases, w = x / Half;
		kernel[i] = (i ? std::sin(pi * x) / (pi * x) : 1.0) * (0.42 + 0.5 * std::cos(pi * w) + 0.08 * std::cos(2 * pi * w));
	}
	const auto read = [&](const auto &at, double position, double step, float *sum)
	{
		const double base = std::floor(position), offset = position - base;
		const int64 index = static_cast<int64>(base);
		if(std::abs(step - 1.0) < 1e-9 && (offset < 1e-4 || offset > 1.0 - 1e-4))
		{
			for(int c = 0; c < channels; c++)
				sum[c] = at(index + (offset > 0.5 ? 1 : 0), c);
			return;
		}
		const double width = std::clamp(step, 1.0, 64.0), scale = 1.0 / width;
		const int reach = static_cast<int>(std::ceil(Half * width));
		double total[2] = {0, 0};
		for(int64 i = index - reach + 1; i <= index + reach; i++)
		{
			const double x = std::abs(position - i) * scale * Phases;
			if(x >= Half * Phases)
				continue;
			const size_t k = static_cast<size_t>(x);
			const double weight = kernel[k] + (x - k) * (kernel[k + 1] - kernel[k]);
			for(int c = 0; c < channels; c++)
				total[c] += weight * at(i, c);
		}
		for(int c = 0; c < channels; c++)
			sum[c] = static_cast<float>(total[c] * scale);
	};

	const bool renders = std::any_of(sounds.begin(), sounds.end(), [](const Sound &s) { return s.part->IsRendered(); });
	if(renders)
		UpdateTimelineRenders(&rows);
	for(size_t run = 0; run < runs.size(); run++)
	{
		const Sound &first = sounds[runs[run].first];
		const ModSample &sample = *first.sample;
		const auto &part = *first.part;
		const int inputs = sample.GetNumChannels();
		const float level = sample.nGlobalVol / 64.0f;
		std::vector<const Sound *> own;
		for(const auto &s : sounds)
			if(s.run == run)
				own.push_back(&s);
		// Микшер входит в середину записи и выходит из неё не мгновенно — и здесь без щелчков.
		const auto continues = [&](double frame, const Sound &self) { return std::any_of(own.begin(), own.end(), [&](const Sound *o) { return o != &self && o->start <= frame + 1 && o->end >= frame - 1; }); };
		std::vector<std::pair<bool, bool>> soft;
		for(const auto *s : own)
			soft.emplace_back(s->clip->source > 0 && !continues(s->start, *s), place(*s, s->end) < sample.nLength && !continues(s->end, *s));

		std::shared_ptr<Timeline::Render> render;
		if(part.IsRendered())
		{
			if(const auto *use = TimelineRender(*first.clip))
			{
				render = use->render;
				render->Wait();
				if(!render->Ready())
					render.reset();
			}
		}
		std::unique_ptr<Timeline::LiveStretcher> live;
		const bool wide = sample.uFlags[CHN_16BIT], reverse = part.IsReversed();
		const auto direct = [&](int64 i, int c) -> float
		{
			if(i < 0 || i >= static_cast<int64>(sample.nLength))
				return 0.0f;
			const size_t at = static_cast<size_t>(reverse ? sample.nLength - 1 - i : i) * inputs + (c < inputs ? c : 0);
			return wide ? sample.sample16()[at] / 32768.0f : sample.sample8()[at] / 128.0f;
		};
		const double pitch = std::exp2(part.pitch / 12.0) * sample.nC5Speed / rate;
		constexpr size_t Block = 256;
		const size_t start = static_cast<size_t>(std::clamp(std::ceil(first.start - 1e-6), 0.0, static_cast<double>(frames)));
		const size_t end = static_cast<size_t>(std::clamp(std::ceil(runs[run].end - 1e-6), 0.0, static_cast<double>(frames)));
		for(size_t at = start; at < end; at += Block)
		{
			const int count = static_cast<int>(std::min(Block, end - at));
			const double p0 = place(first, static_cast<double>(at)), step = (place(first, static_cast<double>(at + count)) - p0) / count;
			const double t0 = Timeline::TimeToBeat(rows, begin + static_cast<double>(at) / rate) * beat, tick = (Timeline::TimeToBeat(rows, begin + static_cast<double>(at + count) / rate) * beat - t0) / count;
#ifdef TIMELINE_STRETCH
			if(part.IsStretched() && !render)
			{
				if(!live)
					live = std::make_unique<Timeline::LiveStretcher>(sample, std::max(p0, 0.0), std::min(step, 64.0), pitch, reverse, 1.0f);
				live->Render(sample, count, std::min(step, 64.0), pitch);
			}
#endif
			const double r0 = render ? render->Out(p0) : 0.0, rstep = render ? (render->Out(p0 + step * count) - r0) / count : 1.0;
			for(int i = 0; i < count; i++)
			{
				double gain = 0;
				const double frame = static_cast<double>(at + i), time = t0 + tick * i;
				for(size_t k = 0; k < own.size(); k++)
				{
					const Sound &s = *own[k];
					if(frame < s.start - 1e-6 || frame >= s.end - 1e-6)
						continue;
					double g = s.clip->boost;
					// Край под соседом, который остаётся сам по себе, его наложение ещё сделает.
					auto cross = s.cross;
					Timeline::Clip clip = *s.clip;
					if(isOutside(cross.before))
						cross.in = clip.fadeIn = 0;
					if(isOutside(cross.after))
						cross.out = clip.fadeOut = 0;
					g *= clip.Gain(time, cross);
					if(soft[k].first)
						g *= std::min((frame - s.start) / (rate * 0.0004), 1.0);
					if(soft[k].second)
						g *= std::min((s.end - frame) / (rate * 0.002), 1.0);
					gain += g;
				}
				if(gain == 0)
					continue;
				float sum[2] = {0, 0};
				if(render)
				{
					const int16 *data = render->Data();
					const int64 size = render->Length();
					read([&](int64 j, int c) { j += Timeline::Render::Back; return j < 0 || j >= size ? 0.0f : data[j * inputs + (c < inputs ? c : 0)] / 16384.0f; }, r0 + rstep * i, rstep, sum);
				} else if(live)
				{
					const int16 *data = live->Data();
					const int64 size = live->Length();
					read([&](int64 j, int c) { return j < 0 || j >= size ? 0.0f : data[j * inputs + (c < inputs ? c : 0)] / 16384.0f; }, live->Start() + live->Step() * i, live->Step(), sum);
				} else
				{
					read(direct, p0 + step * i, step, sum);
				}
				for(int c = 0; c < channels; c++)
					out[(at + i) * channels + c] += static_cast<float>(sum[c] * gain * level);
			}
		}
	}
	return !sounds.empty();
}


// Громкость ноты умножает громкость сэмпла по умолчанию.
static int NoteLevel(int level, uint8 volume, int share) { return (level * volume * share / Timeline::MaxVolume + 128) / 256; }


// Команда ноты — то же действие, что в паттерне.
void CSoundFile::TimelineCommand(ModChannel &chn, CHANNELINDEX nChn, const Timeline::Command &command)
{
	const uint8 param = static_cast<uint8>(command.param);
	switch(command.command)
	{
	case CMD_PANNING8:
		chn.nPan = param == 0xFF ? 256 : param;
		chn.dwFlags.reset(CHN_SURROUND);
		return;
	case CMD_OFFSET:
		SampleOffset(chn, static_cast<SmpLength>(command.param) << 8);
		return;
	}
	if(!m_opl || !chn.dwFlags[CHN_ADLIB])
		return;
	switch(command.command)
	{
	case CMD_FM_LEVEL1:
	case CMD_FM_LEVEL2:
	case CMD_FM_LEVEL3:
	case CMD_FM_LEVEL4:
		m_opl->FMOperatorLevel(nChn, static_cast<uint8>(command.command - CMD_FM_LEVEL1), param & 127);
		break;
	case CMD_OPL:
	{
		const uint8 field = static_cast<uint8>(command.param >> 12), op = (command.param >> 8) & 15;
		if(m_opl->FMVoiceParam(nChn, field, op, param))
			break;
		if(field <= static_cast<uint8>(OPL::OPLField::KSL) && op <= 4)
			m_opl->OPLOperatorParam(nChn, static_cast<OPL::OPLField>(field), static_cast<int8>(op - 1), param);
		else if(field >= OPLParamAMDepth && field <= OPLParamFeedback)
			m_opl->OPLChannelParam(nChn, static_cast<uint8>(field - OPLParamAMDepth), param);
		break;
	}
	case CMD_FM_LFO_DEPTH: m_opl->FMLfoDepth(nChn, param); break;
	case CMD_PSG_NOISE: m_opl->PSGNoiseMode(nChn, param & 3); break;
	case CMD_SSG_MIX: m_opl->SSGMode(nChn, param & 7); break;
	case CMD_SSG_NOISE: m_opl->SSGNoise(nChn, param & 31); break;
	case CMD_SSG_ENV_SHAPE: m_opl->SSGEnvelopeShape(nChn, param & 15); break;
	case CMD_SSG_ENV_HI:
	case CMD_SSG_ENV_LO: m_opl->SSGEnvelopePeriod(nChn, param, command.command == CMD_SSG_ENV_HI); break;
	case CMD_FM_KEYOFF:
		KeyOff(chn);
		m_opl->NoteOff(nChn);
		break;
	}
}


void CSoundFile::TimelineNoteOn(const Timeline::Clip &clip, size_t index, int from, double start, double end)
{
	const auto &part = m_timeline.parts[clip.part];
	const auto &note = part.notes[index];
	const INSTRUMENTINDEX instr = part.InstrumentOf(note);
	const ModInstrument *ins = nullptr;
	if(GetNumInstruments())
	{
		if(instr < 1 || instr > GetNumInstruments() || !Instruments[instr] || Instruments[instr]->dwFlags[INS_MUTE])
			return;
		ins = Instruments[instr];
	} else if(instr < 1 || instr > GetNumSamples() || GetSample(instr).uFlags[CHN_MUTE])
	{
		return;
	}

	const bool plugged = ins && ins->HasValidMIDIChannel() && ins->nMixPlug > 0;
	const SAMPLEINDEX smp = ins ? ins->Keyboard[note.note - NOTE_MIN] : static_cast<SAMPLEINDEX>(instr);
	const bool chip = smp >= 1 && smp <= GetNumSamples() && GetSample(smp).uFlags[CHN_ADLIB];
	// Сколько отсчётов тика пройдёт до самой ноты.
	uint32 delay = 0;
	if(part.IsExact() && !chip && !plugged && m_PlayState.m_nSamplesPerTick)
	{
		const double ticks = m_PlayState.m_nCurrentRowsPerBeat ? m_PlayState.m_nCurrentRowsPerBeat : DEFAULT_ROWS_PER_BEAT;
		const double tick = 1.0 / (ticks * std::max(m_PlayState.TicksOnRow(), uint32(1)));
		delay = static_cast<uint32>(std::clamp(std::round((start / Timeline::TicksPerBeat - m_PlayState.m_timelinePos) / tick * m_PlayState.m_nSamplesPerTick), 0.0, m_PlayState.m_nSamplesPerTick - 1.0));
	}

	// Инструмент с NNA «Cut» обрывает свой хвост новой нотой, как в паттерне: голосов у чипа мало.
	CHANNELINDEX channel = CHANNELINDEX_INVALID;
	if(!ins || (ins->nNNA == NewNoteAction::NoteCut && !plugged))
	{
		for(CHANNELINDEX i = GetPlayChannels(); i < m_PlayState.Chn.size(); i++)
		{
			const ModChannel &c = m_PlayState.Chn[i];
			if(c.timelineVoice || c.timelineBuffer || c.timelineTrack != clip.track + 1 || c.timelineLine != note.line || !c.dwFlags[CHN_KEYOFF | CHN_NOTEFADE] || !c.nLength || c.isPreviewNote)
				continue;
			if(ins ? c.pModInstrument == ins : c.pModSample == &GetSample(instr))
			{
				channel = i;
				break;
			}
			// Чипу голос нужнее, чем хвост другого инструмента той же дорожки.
			if(chip && c.dwFlags[CHN_ADLIB] && (!c.pModInstrument || c.pModInstrument->nNNA == NewNoteAction::NoteCut))
				channel = i;
		}
	}
	if(channel != CHANNELINDEX_INVALID && delay)
	{
		// Хвост доигрывает до самой новой ноты на своём канале.
		ModChannel &c = m_PlayState.Chn[channel];
		if(!c.increment.IsNegative())
		{
			c.dwFlags.reset(CHN_LOOP | CHN_PINGPONGLOOP | CHN_PINGPONGFLAG);
			c.nLength = c.nLoopEnd = std::min(c.nLength, (c.position + c.increment * static_cast<int32>(delay)).GetUInt() + 1);
		}
		channel = CHANNELINDEX_INVALID;
	}
	if(channel != CHANNELINDEX_INVALID)
	{
		// От прошлой ноты остаётся только звук, а не её панорама и фильтр.
		ModChannel &c = m_PlayState.Chn[channel];
		// Угасавшая нота держит клавишу чипа: без отпускания у новой не будет атаки.
		if(c.dwFlags[CHN_ADLIB] && !c.dwFlags[CHN_KEYOFF] && m_opl)
			m_opl->NoteOff(channel);
		c.nPan = 128;
		c.nRestorePanOnNewNote = 0;
		c.nCutOff = 0x7F;
		c.nResonance = 0;
		c.dwFlags.reset(CHN_SURROUND);
	} else
	{
		channel = TimelineChannel();
	}
	if(channel == CHANNELINDEX_INVALID)
		return;
	ModChannel &chn = m_PlayState.Chn[channel];
	chn.nNewNote = chn.nLastNote = note.note;
	chn.nVolume = 256;
	chn.ResetEnvelopes();
	InstrumentChange(m_PlayState, channel, instr);
	chn.nFadeOutVol = 0x10000;
	chn.nMasterChn = 0;
	if(chn.dwFlags[CHN_ADLIB] && chn.pModSample && m_opl)
	{
		m_opl->SetFMChipCount(m_fmChipCount[0], m_fmChipCount[1], m_fmChipCount[2], m_fmChipCount[3]);
		m_opl->SetFMFnumFloor(m_fmFnumFloor), m_opl->SetFMDac(m_fmDac), m_opl->SetFMLongReset(m_fmLongReset);
		m_opl->Patch(channel, *chn.pModSample);
		for(const auto &command : note.commands)
			if(command.time < 0 && command.command != CMD_OFFSET && command.command != CMD_PANNING8)
				TimelineCommand(chn, channel, command);
	}
	NoteChange(chn, note.note, false, true, true, channel);
	chn.timelineDelay = delay;

	Timeline::Voice voice;
	voice.level = chn.nVolume;
	for(const auto &command : note.commands)
	{
		if(command.time >= 0)
			break;
		voice.commands++;
		if(command.command == CMD_VOLUME)
			voice.level = std::min<int>(command.param, 256);
		else if(command.command == CMD_VOLUME8)
			voice.share = std::min<int>(command.param, 256);
		else if(command.command == CMD_OFFSET || command.command == CMD_PANNING8)
			TimelineCommand(chn, channel, command);
	}
	chn.nVolume = NoteLevel(voice.level, note.volume, voice.share);
	if(note.pan)
		chn.nPan = 128 + note.pan * 2;
	chn.nnaChannelAge = 0;

	voice.end = end;
	if(!++m_timelineVoiceId)
		m_timelineVoiceId = 1;
	chn.timelineRelease = 0;
	voice.id = chn.timelineVoice = m_timelineVoiceId;
	chn.timelineTrack = static_cast<uint16>(clip.track + 1);
	chn.timelineLine = note.line;
	voice.channel = channel;
	voice.instrument = instr;
	voice.track = clip.track;
	voice.part = clip.part;
	voice.start = clip.start;
	voice.expression = note;
	voice.begin = start;
	voice.base = note.note;
	if(from >= 0)
	{
		const auto &previous = part.notes[from];
		voice.from = static_cast<float>(previous.note - note.note) + previous.BendAt(std::min(previous.length, note.start - previous.start));
	}
	if(ins && ins->HasValidMIDIChannel() && ins->nMixPlug > 0 && ins->nMixPlug <= MAX_MIXPLUGINS)
	{
		if(IMixPlugin *plugin = m_MixPlugins[ins->nMixPlug - 1].pMixPlugin; plugin)
		{
			voice.plugin = ins->nMixPlug;
			voice.midiNote = ins->NoteMap[note.note - NOTE_MIN];
			plugin->MidiCommand(*ins, voice.midiNote, static_cast<uint16>(note.volume * voice.share / Timeline::MaxVolume), channel);
		}
	}
	m_timelineVoices.push_back(std::move(voice));
}


// Предыдущая нота ещё звучит — она и продолжается на новой высоте.
bool CSoundFile::TimelineLegato(const Timeline::Clip &clip, size_t index, int from, double start, double end)
{
	const auto &part = m_timeline.parts[clip.part];
	const auto &note = part.notes[index], &previous = part.notes[from];
	const auto voice = std::find_if(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v)
		{ return !v.audio && v.part == clip.part && v.start == clip.start && v.track == clip.track && v.expression == previous && v.begin < start && m_PlayState.Chn[v.channel].timelineVoice == v.id; });
	if(voice == m_timelineVoices.end())
		return false;
	ModChannel &chn = m_PlayState.Chn[voice->channel];
	// Фаза вибрато и шаг арпеджио идут дальше, высота — от той, что слышна сейчас.
	voice->from = voice->base + chn.timelinePitch - note.note;
	if(previous.vibrato || previous.HasArp())
		voice->from = static_cast<float>(previous.note - note.note) + previous.BendAt(start - voice->begin);
	voice->expression = note;
	voice->commands = std::distance(note.commands.begin(), std::find_if(note.commands.begin(), note.commands.end(), [](const auto &c) { return c.time >= 0; }));
	voice->begin = start;
	voice->end = end;
	voice->share = 256;
	for(const auto &command : note.commands)
		if(command.time < 0 && command.command == CMD_VOLUME8)
			voice->share = std::min<int>(command.param, 256);
	chn.nVolume = NoteLevel(voice->level, note.volume, voice->share);
	if(note.pan)
		chn.nPan = 128 + note.pan * 2;
	TimelinePluginNote(*voice);
	return true;
}


// Сколько отсчётов длится тик в этом месте песни.
double CSoundFile::TimelineTickFrames(double beat)
{
	const double error = m_PlayState.m_dBufferDiff;
	const double now = GetTickDuration(m_PlayState);
	m_PlayState.m_dBufferDiff = error;
	const Timeline::Target tempo{Timeline::TargetType::Tempo};
	if(std::none_of(m_timeline.clips.begin(), m_timeline.clips.end(), [&](const auto &c) { return m_timeline.parts[c.part].target == tempo; }))
		return now;
	const double time = beat * Timeline::TicksPerBeat;
	double there = Order(0).GetDefaultTempo().ToDouble();
	if(const auto *clip = m_timeline.GraphAt(tempo, time))
	{
		const auto &part = m_timeline.parts[clip->part];
		there = part.low + (part.high - part.low) * m_timeline.ClipValue(*clip, time);
	}
	return now * m_PlayState.m_nMusicTempo.ToDouble() / std::max(there, 1.0);
}


// Нота, внутрь которой перешли: сэмпл, огибающие и чип встают туда, где были бы при игре подряд.
// Без этого давно затихшая нота начиналась с удара.
void CSoundFile::ResumeTimelineNote(const Timeline::Clip &clip, size_t index, double start, double end, double now, double step)
{
	constexpr double beat = Timeline::TicksPerBeat;
	const auto &part = m_timeline.parts[clip.part];
	const double base = start - part.notes[index].start;
	const auto plugin = [&](size_t i)
	{
		const INSTRUMENTINDEX instr = part.InstrumentOf(part.notes[i]);
		return GetNumInstruments() && instr >= 1 && instr <= GetNumInstruments() && Instruments[instr] && Instruments[instr]->HasValidMIDIChannel() && Instruments[instr]->nMixPlug > 0;
	};
	const auto before = [&](size_t i)
	{
		const int previous = part.notes[i].slide != Timeline::Slide::None ? part.Previous(i) : -1;
		return (previous >= 0 && base + part.notes[previous].start >= clip.start - 1e-3) ? previous : -1;
	};
	// Связанные ноты — один звук: он идёт от первой из них.
	std::vector<size_t> chain{index};
	// Плагин внутрь ноты не промотать: он берёт сразу последнюю.
	while(!plugin(index) && part.notes[chain.back()].slide == Timeline::Slide::Legato && chain.size() < part.notes.size())
	{
		const int previous = before(chain.back());
		if(previous < 0 || part.notes[previous].start >= part.notes[chain.back()].start || part.notes[previous].start + part.notes[previous].length < part.notes[chain.back()].start || plugin(previous))
			break;
		chain.push_back(previous);
	}
	std::reverse(chain.begin(), chain.end());

	const size_t voices = m_timelineVoices.size();
	const auto startOf = [&](size_t link) { return base + part.notes[chain[link]].start; };
	TimelineNoteOn(clip, chain.front(), before(chain.front()), startOf(0), end);
	if(m_timelineVoices.size() == voices)
		return;
	Timeline::Voice &voice = m_timelineVoices.back();
	const CHANNELINDEX channel = voice.channel;
	ModChannel &chn = m_PlayState.Chn[channel];
	const bool chip = chn.dwFlags[CHN_ADLIB] && m_opl;
	const bool envelopeFirst = m_playBehaviour[kITEnvelopePositionHandling];
	const uint32 tickFrames = m_PlayState.m_nSamplesPerTick;
	const int64 ticks = std::min(static_cast<int64>(std::floor((now - startOf(0) / beat) / step + 1e-3)), int64(1000000));
	size_t link = 0;
	double frames = 0;
	uint32 struck = 0;
	bool skipped = false;
	const auto milliHertz = [&]()
	{
		const uint32 freq = GetChannelIncrement(chn, chn.nPeriod, 0).second;
		return Util::muldivr_unsigned(mpt::saturate_round<uint32>(freq * std::exp2(chn.timelinePitch / 12.0)), 261625, 8363 << FREQ_FRACBITS);
	};
	const auto skipChip = [&]()
	{
		const uint32 pitch = milliHertz();
		if(!pitch || frames < 1.0)
			return;
		const bool beating = m_playBehaviour[kOPLBeatingOscillators];
		if(!skipped)
			m_opl->Frequency(channel, pitch, false, beating);
		m_opl->SkipAhead(channel, pitch, beating, static_cast<uint64>(frames + 0.5), struck, skipped);
		skipped = true;
		frames = 0;
		struck = 0;
	};
	const auto slot = std::exchange(voice.plugin, decltype(voice.plugin){});
	SamplePosition inc;
	double tick = TimelineTickFrames(startOf(0) / beat);
	const bool steady = tick == TimelineTickFrames(now);
	for(int64 i = 0; i < ticks; i++)
	{
		const double at = now - static_cast<double>(ticks - i) * step;
		while(link + 1 < chain.size() && startOf(link + 1) <= at * beat + 1e-3)
		{
			link++;
			TimelineLegato(clip, chain[link], static_cast<int>(chain[link - 1]), startOf(link), end);
		}
		if(chip)
		{
			// Отпущенная посреди ноты клавиша: до неё огибающая шла своим ходом.
			const auto &commands = voice.expression.commands;
			for(size_t c = voice.commands; c < commands.size() && commands[c].time <= at * beat - voice.begin + 0.5; c++)
				if(commands[c].command == CMD_FM_KEYOFF)
				{
					skipChip();
					break;
				}
		}
		if(!steady && !(i % 8))
			tick = TimelineTickFrames(at);
		const float pitch = chn.timelinePitch;
		m_PlayState.m_nSamplesPerTick = mpt::saturate_round<uint32>(tick);
		UpdateTimelineNote(voice, at);
		frames += tick;
		struck++;

		int32 period = chn.nPeriod;
		const bool pitched = (chn.PitchEnv.flags & (ENV_ENABLED | ENV_FILTER)) == ENV_ENABLED;
		if(envelopeFirst)
			IncrementEnvelopePositions(chn);
		if(pitched)
			ProcessPitchFilterEnvelope(chn, period);
		if(!envelopeFirst)
			IncrementEnvelopePositions(chn);
		int volume = 0;
		ProcessInstrumentFade(chn, volume);
		if(chn.dwFlags[CHN_ADLIB] || !chn.nLength)
			continue;
		if(!i || !steady || pitched || pitch != chn.timelinePitch)
		{
			chn.increment = SamplePosition::FromDouble(GetChannelIncrement(chn, period, 0).first.ToDouble() * std::exp2(chn.timelinePitch / 12.0));
			inc = SamplePosition::FromDouble(chn.increment.ToDouble() * tick);
			if(chn.dwFlags[CHN_PINGPONGFLAG])
				inc.Negate();
		}
		chn.position += inc;
		if(!WrapSamplePosition(chn, inc))
		{
			// Сэмпл уже доиграл.
			chn.Stop();
			chn.nLength = 0;
		}
	}
	while(link + 1 < chain.size())
	{
		link++;
		TimelineLegato(clip, chain[link], static_cast<int>(chain[link - 1]), startOf(link), end);
	}
	voice.plugin = slot;
	m_PlayState.m_nSamplesPerTick = tickFrames;
	if(chip)
		skipChip();
}


// Плагин играет ту ноту, которая теперь у голоса.
void CSoundFile::TimelinePluginNote(Timeline::Voice &voice)
{
	if(!voice.plugin || voice.plugin > MAX_MIXPLUGINS || voice.instrument > GetNumInstruments() || !Instruments[voice.instrument])
		return;
	// Синт сам решает, как связать ноты: новая приходит раньше, чем отпущена старая.
	const ModInstrument &ins = *Instruments[voice.instrument];
	const uint8 midiNote = ins.NoteMap[voice.expression.note - NOTE_MIN];
	IMixPlugin *plugin = m_MixPlugins[voice.plugin - 1].pMixPlugin;
	if(!plugin)
		return;
	voice.base = voice.expression.note;
	if(midiNote == voice.midiNote)
		return;
	plugin->MidiCommand(ins, midiNote, static_cast<uint16>(voice.expression.volume * 256 / Timeline::MaxVolume), voice.channel);
	plugin->MidiCommand(ins, static_cast<uint16>(voice.midiNote | IMixPlugin::MIDI_NOTE_OFF), 0, voice.channel);
	voice.midiNote = midiNote;
}


// Высота ноты на этом тике: переезд, кривая, подстройка, вибрато и арпеджио.
void CSoundFile::UpdateTimelineNote(Timeline::Voice &voice, double now)
{
	ModChannel &chn = m_PlayState.Chn[voice.channel];
	const bool released = voice.id && chn.timelineRelease == voice.id;
	if(chn.timelineVoice != voice.id && !released)
		return;
	const auto &note = voice.expression;
	const double at = std::max(now * Timeline::TicksPerBeat - voice.begin, 0.0);
	for(; !released && voice.commands < note.commands.size() && note.commands[voice.commands].time <= at + 0.5; voice.commands++)
	{
		if(note.commands[voice.commands].command == CMD_VOLUME8)
		{
			voice.share = std::min<int>(note.commands[voice.commands].param, 256);
			chn.nVolume = NoteLevel(voice.level, note.volume, voice.share);
			continue;
		}
		// Возврат в центр уступает панораме, которую ноте задали потом.
		if(note.commands[voice.commands].command != CMD_PANNING8 || !note.pan)
			TimelineCommand(chn, voice.channel, note.commands[voice.commands]);
	}
	double pitch = note.note - voice.base + note.fine / 100.0 + note.BendAt(at);
	if(note.slide != Timeline::Slide::None && voice.from != 0.0f && at < note.glide)
		pitch += voice.from * (1.0 - at / note.glide);
	if(note.vibrato)
	{
		if(at >= note.vibratoDelay)
		{
			pitch += std::sin(voice.phase * 6.283185307179586) * note.vibrato / 100.0;
			voice.phase = std::fmod(voice.phase + note.vibratoSpeed / 10.0 * m_PlayState.m_nSamplesPerTick / m_MixerSettings.gdwMixingFreq, 1.0);
		} else
		{
			voice.phase = 0;
		}
	}
	const int step = note.HasArp() ? static_cast<int>(voice.ticks / note.arpSpeed % 3) : 0;
	const int arp = step == 1 ? note.arp1 : step == 2 ? note.arp2 : 0;
	voice.ticks++;
	chn.timelinePitch = static_cast<float>(pitch + arp);
	if(!voice.plugin || voice.plugin > MAX_MIXPLUGINS || voice.instrument > GetNumInstruments() || !Instruments[voice.instrument])
		return;
	const ModInstrument &ins = *Instruments[voice.instrument];
	IMixPlugin *plugin = m_MixPlugins[voice.plugin - 1].pMixPlugin;
	if(!plugin)
		return;
	// Плагину арпеджио — отдельными нотами, остальное — колесом высоты.
	const int shifted = std::clamp(note.note + arp, static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX));
	if(const uint8 midiNote = ins.NoteMap[shifted - NOTE_MIN]; note.HasArp() && midiNote != voice.midiNote)
	{
		plugin->MidiCommand(ins, static_cast<uint16>(voice.midiNote | IMixPlugin::MIDI_NOTE_OFF), 0, voice.channel);
		plugin->MidiCommand(ins, midiNote, static_cast<uint16>(note.volume * 256 / Timeline::MaxVolume), voice.channel);
		voice.midiNote = midiNote;
	}
	const int range = ins.midiPWD ? std::abs(static_cast<int>(ins.midiPWD)) : 2;
	const int32 wheel = std::clamp(static_cast<int32>(std::lround(MIDIEvents::pitchBendCentre + pitch / range * MIDIEvents::pitchBendCentre)), static_cast<int32>(MIDIEvents::pitchBendMin), static_cast<int32>(MIDIEvents::pitchBendMax));
	bool &bent = m_timelineBent[voice.plugin - 1];
	if(wheel == voice.bent || (voice.bent < 0 && wheel == MIDIEvents::pitchBendCentre && !bent))
		return;
	voice.bent = wheel;
	bent = wheel != MIDIEvents::pitchBendCentre;
	plugin->MidiPitchBendRaw(wheel, voice.channel);
}


// Ноты поменяли, пока они звучат: звук едет следом, не начинаясь заново.
void CSoundFile::FollowTimelineNotes()
{
	const auto pitch = [](const Timeline::Note &note) { return note.note * 100 + note.fine; };
	std::set<uint32> done;
	for(const auto &first : m_timelineVoices)
	{
		if(first.audio || done.count(first.id))
			continue;
		const auto clip = std::find_if(m_timeline.clips.begin(), m_timeline.clips.end(), [&](const auto &c) { return c.track == first.track && c.start == first.start; });
		if(clip == m_timeline.clips.end())
			continue;
		// Аккорд узнаём по месту и длине: сколько его нот звучит, столько должно быть и в сегменте.
		const Timeline::Note was = first.expression;
		const double begin = first.begin;
		const auto same = [&](const Timeline::Note &note) { return note.start == was.start && note.length == was.length && note.instrument == was.instrument; };
		std::vector<Timeline::Voice *> voices;
		for(auto &voice : m_timelineVoices)
		{
			if(voice.audio || voice.track != clip->track || voice.start != clip->start || voice.begin != begin || !same(voice.expression))
				continue;
			voices.push_back(&voice);
			done.insert(voice.id);
		}
		std::vector<const Timeline::Note *> notes;
		for(const auto &note : m_timeline.parts[clip->part].notes)
			if(same(note))
				notes.push_back(&note);
		if(notes.size() != voices.size())
			continue;
		std::stable_sort(voices.begin(), voices.end(), [&](const auto *a, const auto *b) { return pitch(a->expression) < pitch(b->expression); });
		std::stable_sort(notes.begin(), notes.end(), [&](const auto *a, const auto *b) { return pitch(*a) < pitch(*b); });
		for(size_t i = 0; i < voices.size(); i++)
		{
			const bool moved = voices[i]->expression.note != notes[i]->note;
			voices[i]->part = clip->part;
			voices[i]->expression = *notes[i];
			if(moved)
				TimelinePluginNote(*voices[i]);
		}
	}
}


void CSoundFile::StopTimelineNotes()
{
	for(const auto &voice : m_timelineVoices)
		TimelineNoteOff(voice);
	m_timelineVoices.clear();
	m_timelineReleased.clear();
	m_timelineExpected = -1.0;
}


////////////////////////////////////////////////////////////////////////////////
// Графы

static constexpr double GraphEpsilon = 1e-6;  // в долях


// Темп берётся раз в строку, чтобы длина песни (GetLength) считалась точно так же.
// После конца сегмента темп остаётся, но Txx в паттерне его меняет.
void CSoundFile::TimelineTempo(PlayState &playState) const
{
	const double time = (playState.m_timelinePos + GraphEpsilon) * Timeline::TicksPerBeat;
	if(!(time >= 0))
		return;
	const Timeline::Clip *clip = m_timeline.clips.empty() ? nullptr : m_timeline.GraphAt({Timeline::TargetType::Tempo}, time);
	if(!clip || time >= static_cast<double>(clip->start) + clip->length)
		return;
	const auto &part = m_timeline.parts[clip->part];
	playState.m_nMusicTempo = TEMPO(part.low + (part.high - part.low) * m_timeline.ClipValue(*clip, time));
}


static bool TimelineVoiceMatches(const CSoundFile &sndFile, const ModChannel &chn, uint16 instr)
{
	if(sndFile.GetNumInstruments())
		return instr >= 1 && instr <= sndFile.GetNumInstruments() && chn.pModInstrument && chn.pModInstrument == sndFile.Instruments[instr];
	return instr >= 1 && instr <= sndFile.GetNumSamples() && chn.pModSample == &sndFile.GetSample(instr);
}


void CSoundFile::ReleaseTimelineGraph(const Timeline::Target &target)
{
	using Type = Timeline::TargetType;
	const auto base = std::find_if(m_timelineBase.begin(), m_timelineBase.end(), [&](const auto &b) { return b.target == target; });
	if(base != m_timelineBase.end())
	{
		// Плагин в слоте могли сменить посреди песни: чужое значение ему не нужно.
		auto &slot = m_MixPlugins[target.index];
		const bool same = slot.pMixPlugin == base->plugin;
		if(same && target.type == Type::PluginMix)
			slot.fDryRatio = base->value;
		else if(same && slot.pMixPlugin && target.param < static_cast<uint32>(slot.pMixPlugin->GetNumParameters()))
			slot.pMixPlugin->SetParameter(target.param, base->value, &m_PlayState);
		m_timelineBase.erase(base);
	}
	if(target.type == Type::PluginVolume || target.type == Type::PluginPan || target.type == Type::InstrumentVolume || target.type == Type::InstrumentPan || target.IsTrack())
		UpdateTimelinePluginGain();
	if(!target.IsVoice())
		return;
	for(CHANNELINDEX i = 0; i < m_PlayState.Chn.size(); i++)
	{
		ModChannel &chn = m_PlayState.Chn[i];
		if(!TimelineVoiceMatches(*this, chn, target.index) || !chn.pModSample)
			continue;
		if(target.type == Type::FMLevel)
		{
			if(const int level = Timeline::FMLevel(*chn.pModSample, target.param); level >= 0 && m_opl && chn.dwFlags[CHN_ADLIB])
				m_opl->FMOperatorLevel(i, static_cast<uint8>(target.param), static_cast<uint8>(level));
		} else if(target.IsLfo())
		{
			if(const auto lfo = Timeline::FMLfoOf(*chn.pModSample, target.type); lfo.value >= 0)
				SetTimelineLfo(i, target.type, lfo.value);
		} else
		{
			const auto *ins = chn.pModInstrument;
			chn.nCutOff = (ins && ins->IsCutoffEnabled()) ? ins->GetCutoff() : 127;
			chn.nResonance = (ins && ins->IsResonanceEnabled()) ? ins->GetResonance() : 0;
			UpdateTimelineFilter(chn);
		}
	}
}


void CSoundFile::UpdateTimelineFilter(ModChannel &chn) const
{
	if(chn.dwFlags[CHN_ADLIB])
		return;
	if(IsEnvelopeProcessed(chn, ENV_PITCH) && chn.PitchEnv.flags[ENV_FILTER])
		return;  // огибающая фильтра сама возьмёт новое значение
	if(chn.nCutOff >= 127 && !chn.nResonance)
		chn.dwFlags.reset(CHN_FILTER);
	else
		SetupChannelFilter(chn, !chn.dwFlags[CHN_FILTER]);
}


// Громкость и панорама плагинов: их собственные графы, графы инструментов, которые играет плагин,
// и графы дорожки, если синт играет только на ней (звук у него один на все ноты).
void CSoundFile::UpdateTimelinePluginGain()
{
	using Type = Timeline::TargetType;
	for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
	{
		IMixPlugin *plugin = m_MixPlugins[i].pMixPlugin;
		if(!plugin)
			continue;
		float volume = 1.0f, pan = 0.0f;
		if(const uint16 own = m_timelineSynthTrack[i]; own && own <= m_timeline.tracks.size())
		{
			std::tie(volume, pan) = m_timeline.Gain(own - 1);
		}
		for(const auto &graph : m_timelineGraphs)
		{
			const auto &t = graph.target;
			const bool instrument = (t.type == Type::InstrumentVolume || t.type == Type::InstrumentPan) && t.index >= 1 && t.index <= GetNumInstruments()
				&& Instruments[t.index] && Instruments[t.index]->nMixPlug == i + 1 && plugin->IsInstrument();
			const bool track = t.IsTrack() && m_timelineSynthTrack[i] && m_timeline.IsWithin(m_timelineSynthTrack[i] - 1, t.index);
			if(instrument || track || (t.index == i && (t.type == Type::PluginVolume || t.type == Type::PluginPan)))
			{
				if(t.type == Type::PluginVolume || t.type == Type::InstrumentVolume || t.type == Type::TrackVolume)
					volume *= graph.Middle();
				else
					pan += graph.Middle() * 2.0f - 1.0f;
			}
		}
		plugin->SetTimelineGain(volume * std::clamp(1.0f - pan, 0.0f, 1.0f), volume * std::clamp(1.0f + pan, 0.0f, 1.0f));
	}
}


void CSoundFile::HoldTimelineTarget(const Timeline::Target &target, bool hold)
{
	m_timelineHeld.erase(std::remove(m_timelineHeld.begin(), m_timelineHeld.end(), target), m_timelineHeld.end());
	if(hold)
		m_timelineHeld.push_back(target);
}


bool CSoundFile::IsTimelineGraphValue(const Timeline::Target &target, float value) const
{
	const auto graph = std::find_if(m_timelineGraphs.begin(), m_timelineGraphs.end(), [&](const auto &g) { return g.target == target; });
	if(graph == m_timelineGraphs.end())
		return false;
	const float slack = std::abs(graph->next - graph->value) * 2 + 0.004f;
	return value >= std::min(graph->value, graph->next) - slack && value <= std::max(graph->value, graph->next) + slack;
}


void CSoundFile::StopTimelineGraphs()
{
	const auto graphs = std::move(m_timelineGraphs);
	m_timelineGraphs.clear();
	if(m_opl && !graphs.empty())
		for(CHANNELINDEX i = 0; i < MAX_CHANNELS; i++)
			m_opl->Fade(i, 1.0f);
	for(const auto &graph : graphs)
		ReleaseTimelineGraph(graph.target);
}


// LFO голоса в единицах FMLfoOf.
void CSoundFile::SetTimelineLfo(CHANNELINDEX nChn, Timeline::TargetType type, double value)
{
	const ModChannel &chn = m_PlayState.Chn[nChn];
	if(!m_opl || !chn.dwFlags[CHN_ADLIB] || !chn.pModSample)
		return;
	const bool vibrato = type == Timeline::TargetType::FMVibrato, tremolo = type == Timeline::TargetType::FMTremolo;
	if(chn.pModSample->ofm8)
		m_opl->FMInstrumentLfo(nChn, vibrato ? 0 : tremolo ? 1 : 2, static_cast<uint16>(std::lround(value * (vibrato ? 10 : 100))));
	else if(vibrato || tremolo)
		m_opl->FMLfoDepth(nChn, static_cast<uint8>(vibrato ? (FMLfoKeepAMS | std::lround(value)) : (FMLfoKeepFMS | (std::lround(value) << 4))));
	else
		m_opl->FMInstrumentLfo(nChn, 2, static_cast<uint16>(std::lround(value)));
}


// Графы, которые крутят сами голоса: фильтр и чип.
void CSoundFile::ApplyTimelineVoiceGraphs(bool lfoOnly)
{
	using Type = Timeline::TargetType;
	for(const auto &graph : m_timelineGraphs)
	{
		const auto &target = graph.target;
		if(!target.IsVoice() || (lfoOnly && !target.IsLfo()))
			continue;
		for(CHANNELINDEX i = 0; i < m_PlayState.Chn.size(); i++)
		{
			ModChannel &chn = m_PlayState.Chn[i];
			if(!chn.nLength || !chn.pModSample || !TimelineVoiceMatches(*this, chn, target.index))
				continue;
			if(target.type == Type::FMLevel)
			{
				if(const int level = Timeline::FMLevel(*chn.pModSample, target.param); level >= 0 && m_opl && chn.dwFlags[CHN_ADLIB])
				{
					const int range = Timeline::FMLevelRange(*chn.pModSample);
					m_opl->FMOperatorLevel(i, static_cast<uint8>(target.param), static_cast<uint8>(std::lround((1.0f - graph.value) * range)));
				}
			} else if(target.IsLfo())
			{
				if(const auto lfo = Timeline::FMLfoOf(*chn.pModSample, target.type); lfo.value >= 0)
					SetTimelineLfo(i, target.type, graph.value * lfo.high);
			} else
			{
				(target.type == Type::InstrumentCutoff ? chn.nCutOff : chn.nResonance) = static_cast<uint8>(std::lround(graph.value * 127.0f));
				UpdateTimelineFilter(chn);
			}
		}
	}
}


// Значения всех графов на этот тик.
void CSoundFile::ProcessTimelineGraphs(double now, double next, bool jumped)
{
	using Type = Timeline::TargetType;
	const double from = (now + GraphEpsilon) * Timeline::TicksPerBeat, to = next * Timeline::TicksPerBeat;
	std::vector<TimelineGraph> graphs;
	if(from >= 0)
	{
		for(const auto &clip : m_timeline.clips)
		{
			const auto &part = m_timeline.parts[clip.part];
			const auto &target = part.target;
			if(!part.IsGraph() || target.type == Type::Removed || target.type == Type::Tempo || clip.start > from
				|| (target.IsPlugin() && target.index >= MAX_MIXPLUGINS)
				|| std::find(m_timelineHeld.begin(), m_timelineHeld.end(), target) != m_timelineHeld.end()
				|| std::any_of(graphs.begin(), graphs.end(), [&](const auto &g) { return g.target == target; }))
				continue;
			if(const auto *active = m_timeline.GraphAt(target, from))
				graphs.push_back({target, m_timeline.ClipValue(*active, from), m_timeline.ClipValue(*active, to, true)});
		}
	}
	const auto old = std::exchange(m_timelineGraphs, std::move(graphs));
	bool pluginGain = false;
	for(const auto &graph : old)
	{
		// Ручка в руке: прежнее значение возвращать не надо.
		if(std::find(m_timelineHeld.begin(), m_timelineHeld.end(), graph.target) != m_timelineHeld.end())
		{
			pluginGain = true;
			continue;
		}
		if(std::none_of(m_timelineGraphs.begin(), m_timelineGraphs.end(), [&](const auto &g) { return g.target == graph.target; }))
			ReleaseTimelineGraph(graph.target);
	}
	if(m_timelineGraphs.empty() && !old.empty() && m_opl)
		for(CHANNELINDEX i = 0; i < MAX_CHANNELS; i++)
			m_opl->Fade(i, 1.0f);
	for(const auto &graph : m_timelineGraphs)
	{
		const auto &target = graph.target;
		const auto before = std::find_if(old.begin(), old.end(), [&](const auto &g) { return g.target == target; });
		const bool fresh = before == old.end(), changed = fresh || jumped || before->value != graph.value || graph.next != graph.value;
		pluginGain |= changed;
		if(target.type == Type::PluginMix)
		{
			auto &slot = m_MixPlugins[target.index];
			if(fresh)
				m_timelineBase.push_back({target, slot.pMixPlugin, slot.fDryRatio});
			slot.fDryRatio = 1.0f - graph.value;
		} else if(target.type == Type::PluginParam)
		{
			IMixPlugin *plugin = m_MixPlugins[target.index].pMixPlugin;
			if(!plugin || target.param >= static_cast<uint32>(plugin->GetNumParameters()))
				continue;
			const auto base = std::find_if(m_timelineBase.begin(), m_timelineBase.end(), [&](const auto &b) { return b.target == target; });
			if(base == m_timelineBase.end())
				m_timelineBase.push_back({target, plugin, plugin->GetParameter(target.param)});
			else if(base->plugin != plugin)
				*base = {target, plugin, plugin->GetParameter(target.param)};
			if(graph.next != graph.value)
				plugin->SlideParameter(target.param, graph.value, graph.value, graph.next, m_PlayState, CHANNELINDEX_INVALID);
			else if(changed)
				plugin->SetParameter(target.param, graph.value, &m_PlayState);
		}
	}
	ApplyTimelineVoiceGraphs(false);
	if(pluginGain)
		UpdateTimelinePluginGain();
}


// Громкость (14 бит) и панорама голоса с учётом графов.
void CSoundFile::ApplyTimelineGraphs(ModChannel &chn, CHANNELINDEX nChn, int &vol)
{
	using Type = Timeline::TargetType;
	float gain = chn.timelineGain;
	if(chn.timelineTrack && chn.timelineTrack <= m_timeline.tracks.size())
	{
		const auto [volume, pan] = m_timeline.Gain(chn.timelineTrack - 1);
		gain *= volume;
		if(pan != 0.0f)
			chn.nRealPan = std::clamp(chn.nRealPan + static_cast<int32>(std::lround(pan * 128.0f)), int32(0), int32(256));
	}
	for(const auto &graph : m_timelineGraphs)
	{
		const auto &target = graph.target;
		if(target.IsChannel())
		{
			if(SourceChannel(nChn) != target.index)
				continue;
		} else if(target.IsTrack())
		{
			if(!chn.timelineTrack || !m_timeline.IsWithin(chn.timelineTrack - 1, target.index))
				continue;
		} else if(target.type != Type::InstrumentVolume && target.type != Type::InstrumentPan)
		{
			continue;
		} else if(!TimelineVoiceMatches(*this, chn, target.index))
		{
			continue;
		}
		if(target.type == Type::ChannelVolume || target.type == Type::InstrumentVolume || target.type == Type::TrackVolume)
			gain *= graph.Middle();
		else
			chn.nRealPan = std::clamp(chn.nRealPan + static_cast<int32>(std::lround((graph.Middle() * 2.0f - 1.0f) * 128.0f)), int32(0), int32(256));
	}
	if(m_opl && chn.dwFlags[CHN_ADLIB])
		m_opl->Fade(nChn, gain);
	else
		vol = static_cast<int>(vol * gain + 0.5f);
}


// Общая громкость с учётом графа.
int32 CSoundFile::TimelineGlobalVolume() const
{
	int32 volume = m_PlayState.m_nGlobalVolume;
	for(const auto &graph : m_timelineGraphs)
		if(graph.target.type == Timeline::TargetType::MasterVolume)
			volume = static_cast<int32>(std::lround(volume * graph.Middle()));
	return volume;
}


std::vector<CSoundFile::TrackPlugin> CSoundFile::TimelinePlugins(bool all) const
{
	std::vector<TrackPlugin> plugins;
	const auto addChain = [&](uint16 track, PLUGINDEX first)
	{
		if(first < 1 || first > MAX_MIXPLUGINS || !m_MixPlugins[first - 1].pMixPlugin)
			return;
		if(std::any_of(plugins.begin(), plugins.end(), [&](const auto &p) { return p.track == track && p.instrument == first - 1; }))
			return;
		PLUGINDEX last = first - 1;
		for(PLUGINDEX next = m_MixPlugins[last].GetOutputPlugin(); next > last && next < MAX_MIXPLUGINS && m_MixPlugins[next].pMixPlugin; next = m_MixPlugins[last].GetOutputPlugin())
		{
			// Цепочка инструмента и так приходит в эффекты дорожки.
			if(!all && next + 1 == m_timeline.EffectStart(track))
				return;
			last = next;
		}
		if(all || last + 1 != m_timeline.EffectStart(track))
			plugins.push_back({track, static_cast<PLUGINDEX>(first - 1), last});
	};
	bool sampleChains = false;
	for(SAMPLEINDEX smp = 1; smp <= GetNumSamples() && !sampleChains; smp++)
		sampleChains = Samples[smp].mixPlugin != 0;
	const auto addSample = [&](uint16 track, uint32 smp)
	{
		if(sampleChains && smp >= 1 && smp <= GetNumSamples())
			addChain(track, Samples[smp].mixPlugin);
	};
	const auto add = [&](uint16 track, INSTRUMENTINDEX instrument)
	{
		if(!GetNumInstruments())
			return addSample(track, instrument);
		if(instrument < 1 || instrument > GetNumInstruments() || !Instruments[instrument])
			return;
		addChain(track, Instruments[instrument]->nMixPlug);
		if(sampleChains)
			for(const SAMPLEINDEX smp : Instruments[instrument]->GetSamples())
				addSample(track, smp);
	};
	std::set<std::pair<uint16, uint16>> patterns;
	for(const auto &clip : m_timeline.clips)
	{
		if(clip.part >= m_timeline.parts.size() || clip.track >= m_timeline.tracks.size())
			continue;
		const auto &part = m_timeline.parts[clip.part];
		if(part.target.type == Timeline::TargetType::Notes)
		{
			add(clip.track, part.instrument);
			std::set<uint16> own;
			for(const auto &note : part.notes)
				if(note.instrument && own.insert(note.instrument).second)
					add(clip.track, note.instrument);
		} else if(part.IsAudio())
		{
			addSample(clip.track, part.target.index);
		} else if(part.IsPattern() && Patterns.IsValidPat(part.target.index) && patterns.insert({clip.track, part.target.index}).second)
		{
			std::array<bool, 256> used{};
			for(const auto &m : Patterns[part.target.index])
				if(!m.IsPcNote())
					used[m.instr] = true;
			for(INSTRUMENTINDEX i = 1; i < used.size(); i++)
				if(used[i])
					add(clip.track, i);
		}
	}
	return plugins;
}


void CSoundFile::UpdateTimelineOutputs()
{
	m_timelineOutputs.fill(0);
#ifdef MODPLUG_TRACKER
	m_timelineMeters.fill(0);
	m_timelineMetered.reset();
	if(m_channelScopes && !m_timeline.tracks.empty())
	{
		std::array<uint16, MAX_MIXPLUGINS> users{};
		for(size_t t = 0; t < m_timeline.tracks.size() && t + 1 < m_timelineMetered.size(); t++)
		{
			PLUGINDEX slot = m_timeline.tracks[t].plugin;
			if(!slot || slot > MAX_MIXPLUGINS || !m_MixPlugins[slot - 1].pMixPlugin)
				continue;
			slot--;
			for(PLUGINDEX next = m_MixPlugins[slot].GetOutputPlugin(); next > slot && next < MAX_MIXPLUGINS && m_MixPlugins[next].pMixPlugin && !m_MixPlugins[next].IsMasterEffect(); next = m_MixPlugins[slot].GetOutputPlugin())
				slot = next;
			m_timelineMeters[slot] = static_cast<uint16>(t + 1);
			m_timelineMetered.set(t + 1);
			users[slot]++;
		}
		for(const auto &p : TimelinePlugins(true))
		{
			if(p.track + 1u >= m_timelineMetered.size() || m_timelineMetered[p.track + 1] || !m_MixPlugins[p.instrument].pMixPlugin->IsInstrument())
				continue;
			m_timelineMeters[p.last] = static_cast<uint16>(p.track + 1);
			users[p.last]++;
		}
		// Общий на несколько дорожек звук не делится.
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
			if(users[i] > 1)
				m_timelineMeters[i] = 0;
	}
#endif
	std::array<uint16, MAX_MIXPLUGINS> synthTrack{};
	if(std::any_of(m_timeline.parts.begin(), m_timeline.parts.end(), [](const auto &p) { return p.IsGraph() && p.target.IsTrack(); })
		|| std::any_of(m_timeline.tracks.begin(), m_timeline.tracks.end(), [](const auto &t) { return t.volume != 1.0f || t.pan != 0.0f; }) || m_timelineTrackGain)
	{
		std::bitset<MAX_MIXPLUGINS> shared;
		for(const auto &p : TimelinePlugins(true))
		{
			if(!m_MixPlugins[p.instrument].pMixPlugin->IsInstrument())
				continue;
			uint16 track = static_cast<uint16>(p.track + 1);
			if(const uint16 other = synthTrack[p.instrument]; other && other != track)
			{
				// Синт на нескольких дорожках одной папки слушается самой папки.
				const auto root = [&](uint16 t) { const int folder = m_timeline.Folder(t - 1); return static_cast<uint16>(folder >= 0 ? folder + 1 : t); };
				if(root(other) != root(track))
					shared.set(p.instrument);
				track = root(track);
			}
			synthTrack[p.instrument] = track;
		}
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
			if(shared[i])
				synthTrack[i] = 0;
	}
	std::vector<std::pair<float, float>> gains;
	for(size_t t = 0; t < m_timeline.tracks.size(); t++)
		gains.push_back(m_timeline.Gain(t));
	m_timelineTrackGain = std::any_of(gains.begin(), gains.end(), [](const auto &g) { return g != std::pair{1.0f, 0.0f}; });
	if(synthTrack != m_timelineSynthTrack || gains != m_timelineGains)
	{
		m_timelineSynthTrack = synthTrack;
		m_timelineGains = std::move(gains);
		UpdateTimelinePluginGain();
	}
	if(std::none_of(m_timeline.tracks.begin(), m_timeline.tracks.end(), [](const auto &t) { return t.plugin != 0; }))
		return;
	const auto plugins = TimelinePlugins();
	for(const auto &p : plugins)
	{
		const PLUGINDEX effect = m_timeline.EffectStart(p.track);
		// Звук идёт только из младшего слота в старший, мастер-эффект играет всю песню.
		if(effect > p.last + 1 && effect <= MAX_MIXPLUGINS && m_MixPlugins[effect - 1].pMixPlugin && !m_MixPlugins[p.last].IsMasterEffect()
			&& std::all_of(plugins.begin(), plugins.end(), [&](const auto &o) { return o.last != p.last || m_timeline.EffectStart(o.track) == effect; }))
			m_timelineOutputs[p.last] = effect;
	}
	// Эффекты вложенной дорожки идут в эффекты её папки.
	for(size_t t = 0; t < m_timeline.tracks.size(); t++)
	{
		const int folder = m_timeline.Folder(t);
		const PLUGINDEX effect = folder >= 0 ? m_timeline.tracks[folder].plugin : PLUGINDEX(0), last = LastTrackEffect(t);
		if(last < MAX_MIXPLUGINS && effect > last + 1 && effect <= MAX_MIXPLUGINS && m_MixPlugins[effect - 1].pMixPlugin && !m_MixPlugins[last].IsMasterEffect())
			m_timelineOutputs[last] = effect;
	}
}


// Последний слот собственных эффектов дорожки. Цепочка, которая сама приходит в эффекты папки, не в счёт.
PLUGINDEX CSoundFile::LastTrackEffect(size_t track) const
{
	const PLUGINDEX first = m_timeline.tracks[track].plugin;
	if(first < 1 || first > MAX_MIXPLUGINS || !m_MixPlugins[first - 1].pMixPlugin)
		return PLUGINDEX_INVALID;
	const int folder = m_timeline.Folder(track);
	const PLUGINDEX outer = folder >= 0 ? m_timeline.tracks[folder].plugin : PLUGINDEX(0);
	PLUGINDEX last = first - 1;
	for(PLUGINDEX next = last; next >= last && next < MAX_MIXPLUGINS && m_MixPlugins[next].pMixPlugin; next = m_MixPlugins[last].GetOutputPlugin())
	{
		if(next + 1 == outer)
			return PLUGINDEX_INVALID;
		if(next == last && next != first - 1)
			break;
		last = next;
	}
	return last;
}


void CSoundFile::SwapTimeline(Timeline::Data &data)
{
	std::swap(m_timeline, data);
	FollowTimelineNotes();
	m_timelineOutputsIn = 0;
	m_timelineChannelsDirty = true;
	m_timelineRendersDirty = true;
}


CHANNELINDEX CSoundFile::SourceChannel(CHANNELINDEX chn) const
{
	if(chn >= GetPlayChannels() && chn < m_PlayState.Chn.size())
		chn = m_PlayState.Chn[chn].nMasterChn ? static_cast<CHANNELINDEX>(m_PlayState.Chn[chn].nMasterChn - 1) : CHANNELINDEX_INVALID;
	if(chn >= GetNumChannels() && chn < GetPlayChannels())
		chn = m_timelineChannels[chn - GetNumChannels()].source;
	return chn < GetNumChannels() ? chn : CHANNELINDEX_INVALID;
}


// Где на самом деле лежит ячейка канала таймлайна. false — он сейчас ничего не играет.
bool CSoundFile::TimelineCell(PATTERNINDEX &pat, ROWINDEX &row, CHANNELINDEX &chn) const
{
	if(chn < GetNumChannels())
		return true;
	if(chn >= GetPlayChannels())
		return false;
	const auto &c = m_timelineChannels[chn - GetNumChannels()];
	pat = c.pattern;
	row = c.row;
	chn = c.source;
	return Patterns.IsValidPat(pat) && row < Patterns[pat].GetNumRows() && chn < GetNumChannels();
}


const ModCommand *CSoundFile::PatternCell(PATTERNINDEX pat, ROWINDEX row, CHANNELINDEX chn) const
{
	static const ModCommand empty;
	return TimelineCell(pat, row, chn) ? Patterns[pat].GetpModCommand(row, chn) : &empty;
}


void CSoundFile::AddTimelineChannel(uint16 track, CHANNELINDEX source)
{
	const CHANNELINDEX index = GetPlayChannels();
	// Здесь мог звучать хвост чужой ноты.
	ModChannel &chn = m_PlayState.Chn[index];
	StopOldNNA(chn, index);
	PatternChannel channel;
	channel.track = track;
	channel.source = source;
	channel.volume = ChnSettings[source].nVolume;
	channel.pan = ChnSettings[source].nPan;
	m_timelineChannels.push_back(channel);
	chn.Reset(ModChannel::resetTotal, *this, index, GetChannelMuteFlag());
	chn.nLastNote = NOTE_NONE;
	chn.timelineTrack = static_cast<uint16>(track + 1);
}


// Место под фоновые ноты остаётся всегда.
static constexpr CHANNELINDEX MaxPlayChannels = MAX_CHANNELS - 32;

void CSoundFile::ClearTimelineChannels()
{
	m_timelineChannelsDirty = true;
	if(!m_timelineChannels.empty())
	{
		const CHANNELINDEX first = GetNumChannels(), last = GetPlayChannels();
		for(CHANNELINDEX i = first; i < m_PlayState.Chn.size(); i++)
		{
			ModChannel &chn = m_PlayState.Chn[i];
			if(i >= last && (chn.nMasterChn <= first || chn.nMasterChn > last))
				continue;
			StopOldNNA(chn, i);
			chn.Reset(ModChannel::resetTotal, *this, CHANNELINDEX_INVALID, CHN_MUTE);
		}
		m_timelineChannels.clear();
	}
}


size_t CSoundFile::UpdateTimelineChannels(bool rebuild)
{
	if(rebuild)
		ClearTimelineChannels();
	m_timelineChannelsDirty = false;
	m_timelineMissing = 0;
	if(m_famiTracker)
		return 0;
	std::set<std::pair<uint16, PATTERNINDEX>> patterns;
	for(const auto &clip : m_timeline.clips)
		if(m_timeline.parts[clip.part].IsPattern() && Patterns.IsValidPat(m_timeline.parts[clip.part].target.index))
			patterns.emplace(clip.track, m_timeline.parts[clip.part].target.index);
	if(patterns.empty())
		return 0;
	std::set<std::pair<uint16, CHANNELINDEX>> known;
	for(const auto &c : m_timelineChannels)
		known.emplace(c.track, c.source);
	for(const auto &[track, pat] : patterns)
	{
		std::vector<bool> used(GetNumChannels(), false);
		const auto &pattern = Patterns[pat];
		const CHANNELINDEX width = std::min(GetNumChannels(), pattern.GetNumChannels());
		for(ROWINDEX row = 0; row < pattern.GetNumRows(); row++)
		{
			const ModCommand *m = pattern.GetpModCommand(row, 0);
			for(CHANNELINDEX chn = 0; chn < width; chn++)
				if(!m[chn].IsEmpty())
					used[chn] = true;
		}
		for(CHANNELINDEX chn = 0; chn < width; chn++)
		{
			if(!used[chn] || !known.emplace(track, chn).second)
				continue;
			if(GetPlayChannels() < MaxPlayChannels)
				AddTimelineChannel(track, chn);
			else
				m_timelineMissing++;
		}
	}
	return m_timelineMissing;
}


// Порядок песни, скорость, темп и общая громкость принадлежат основной дорожке паттернов.
static bool IsSongCommand(EffectCommand command, uint8 param)
{
	switch(command)
	{
	case CMD_POSITIONJUMP:
	case CMD_PATTERNBREAK:
	case CMD_SPEED:
	case CMD_TEMPO:
	case CMD_GLOBALVOLUME:
	case CMD_GLOBALVOLSLIDE:
	case CMD_DBMECHO:
		return true;
	case CMD_MODCMDEX:
		return (param & 0xF0) == 0x60 || (param & 0xF0) == 0xE0;
	case CMD_S3MCMDEX:
		return (param & 0xF0) == 0x60 || (param & 0xF0) == 0xB0 || (param & 0xF0) == 0xE0;
	default:
		return false;
	}
}


bool CSoundFile::IsPatternMuted(const PlayState &playState, const ModSequence &order) const
{
	const ORDERINDEX ord = playState.m_nCurrentOrder;
	return !m_famiTracker && order.IsMuted(ord) && order[ord] == playState.m_nPattern;
}


// Что остаётся от заглушённой строки: ход песни и то, что помнит канал. Само по себе это не звучит.
static bool IsSilentCommand(EffectCommand command, uint8 param)
{
	if(IsSongCommand(command, param))
		return true;
	switch(command)
	{
	case CMD_MODCMDEX:
	case CMD_S3MCMDEX:
		return !param;  // повтор прошлого параметра: им могла быть и задержка строки
	case CMD_XPARAM:
	case CMD_PANNING8:
	case CMD_CHANNELVOLUME:
	case CMD_FINETUNE:
	case CMD_VIBRATO:
	case CMD_FINEVIBRATO:
	case CMD_TREMOLO:
	case CMD_PORTAMENTOUP:
	case CMD_PORTAMENTODOWN:
	case CMD_ARP_SPEED:
	case CMD_FM_LFO_DEPTH:
	case CMD_FM_LFO_SPEED:
	case CMD_FM_OPM_LFO:
	case CMD_FM_LEVEL1:
	case CMD_FM_LEVEL2:
	case CMD_FM_LEVEL3:
	case CMD_FM_LEVEL4:
	case CMD_FM_EXT_DECAY:
	case CMD_FM_EXT_DECAY2:
	case CMD_FM_EXT_VOLUME:
	case CMD_FM_EXT_MACRO_RELEASE:
	case CMD_FM_NOISE:
	case CMD_OPL:
	case CMD_PSG_NOISE:
	case CMD_SSG_MIX:
	case CMD_SSG_NOISE:
	case CMD_SSG_ENV_SHAPE:
	case CMD_SSG_ENV_HI:
	case CMD_SSG_ENV_LO:
		return true;
	default:
		return false;
	}
}


// Строка заглушённого паттерна: ноты умолкают, а темп, переходы и настройки канала остаются, чтобы следующий паттерн звучал как обычно.
void CSoundFile::MutedRow(PlayState &playState, const ModCommand *row, std::vector<ModCommand> &cells)
{
	const CHANNELINDEX channels = GetNumChannels();
	cells.assign(channels, ModCommand{});
	for(CHANNELINDEX i = 0; i < channels; i++)
	{
		ModChannel &chn = playState.Chn[i];
		ModCommand &cell = cells[i];
		cell.note = (chn.HasMIDIOutput() && chn.lastMidiNoteWithoutArp != NOTE_NONE) ? NOTE_KEYOFF : NOTE_NOTECUT;
		if(row[i].IsPcNote())
			continue;
		if(row[i].instr)
			chn.nNewIns = row[i].instr;
		for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			if(const auto [command, param] = row[i].GetEffect(slot); IsSilentCommand(command, param))
				cell.SetEffect(slot, command, param);
	}
	if(&playState != &m_PlayState)
		return;
	for(CHANNELINDEX v = GetPlayChannels(); v < m_PlayState.Chn.size(); v++)
	{
		ModChannel &tail = m_PlayState.Chn[v];
		if(!tail.nMasterChn || tail.nMasterChn > channels || tail.timelineTrack || !tail.nFadeOutVol)
			continue;
		StopOldNNA(tail, v);
		tail.nFadeOutVol = 0;
		tail.dwFlags.set(CHN_KEYOFF | CHN_NOTEFADE | CHN_FASTVOLRAMP);
	}
}


// Строка песни и строки паттернов с дорожек таймлайна, которые звучат вместе с ней.
void CSoundFile::TimelineRow(const PlayState &playState, const ModCommand *row, std::vector<ModCommand> &cells)
{
	const CHANNELINDEX first = GetNumChannels();
	const auto &pattern = Patterns[playState.m_nPattern];
	const double rowsPerBeat = std::max(pattern.GetOverrideSignature() ? pattern.GetRowsPerBeat() : m_nDefaultRowsPerBeat, ROWINDEX(1));
	constexpr double margin = 0.01;  // тики
	const double time = playState.m_timelinePos * Timeline::TicksPerBeat + margin, rowTicks = Timeline::TicksPerBeat / rowsPerBeat;
	const auto find = [&](size_t track, double at) { return at >= 0 && !m_famiTracker && (&playState != &m_PlayState || Order.GetCurrentSequenceIndex() == 0) ? m_timeline.PatternAt(track, at) : nullptr; };

	// Новую ноту в пустом канале могли вписать на ходу.
	for(size_t track = 0; track < m_timeline.tracks.size() && !m_timeline.clips.empty(); track++)
	{
		const auto *clip = find(track, time);
		if(!clip)
			continue;
		const PATTERNINDEX pat = m_timeline.parts[clip->part].target.index;
		if(!Patterns.IsValidPat(pat))
			continue;
		const ROWINDEX r = static_cast<ROWINDEX>((time - clip->start + clip->offset) / rowTicks) % Patterns[pat].GetNumRows();
		const ModCommand *m = Patterns[pat].GetpModCommand(r, 0);
		for(CHANNELINDEX chn = 0; chn < std::min(first, Patterns[pat].GetNumChannels()); chn++)
		{
			if(&playState == &m_PlayState && !m[chn].IsEmpty() && GetPlayChannels() < MaxPlayChannels
				&& std::none_of(m_timelineChannels.begin(), m_timelineChannels.end(), [&](const auto &c) { return c.track == track && c.source == chn; }))
				AddTimelineChannel(static_cast<uint16>(track), chn);
		}
	}

	cells.assign(row, row + first);
	cells.resize(GetPlayChannels());
	for(size_t i = 0; i < m_timelineChannels.size(); i++)
	{
		auto &c = m_timelineChannels[i];
		c.pattern = PATTERNINDEX_INVALID;
		ModCommand &cell = cells[first + i];
		const auto *clip = find(c.track, time);
		const PATTERNINDEX pat = clip ? static_cast<PATTERNINDEX>(m_timeline.parts[clip->part].target.index) : PATTERNINDEX_INVALID;
		if(!Patterns.IsValidPat(pat) || c.source >= first)
		{
			// Сегмент кончился, а следующий не начался — его ноты умолкают.
			const ModChannel &chn = playState.Chn[first + i];
			const bool plugin = chn.HasMIDIOutput() && chn.lastMidiNoteWithoutArp != NOTE_NONE;
			if(chn.nLength || plugin || find(c.track, time - rowTicks))
				cell.note = plugin ? NOTE_KEYOFF : NOTE_NOTECUT;
			for(CHANNELINDEX v = GetPlayChannels(); &playState == &m_PlayState && v < m_PlayState.Chn.size(); v++)
			{
				ModChannel &tail = m_PlayState.Chn[v];
				if(tail.nMasterChn != first + i + 1 || !tail.nFadeOutVol)
					continue;
				StopOldNNA(tail, v);
				tail.nFadeOutVol = 0;
				tail.dwFlags.set(CHN_KEYOFF | CHN_NOTEFADE | CHN_FASTVOLRAMP);
			}
			continue;
		}
		c.pattern = pat;
		c.row = static_cast<ROWINDEX>((time - clip->start + clip->offset) / rowTicks) % Patterns[pat].GetNumRows();
		cell = *Patterns[pat].GetpModCommand(c.row, c.source);
		if(cell.IsPcNote())
			continue;
		for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
			if(const auto [command, param] = cell.GetEffect(slot); IsSongCommand(command, param))
				cell.SetEffect(slot, CMD_NONE, 0);
	}
}


// Mute, громкость и панорама — от канала песни, Mute и Solo — ещё и от дорожки.
void CSoundFile::SyncTimelineChannels()
{
	for(size_t i = 0; i < m_timelineChannels.size(); i++)
	{
		auto &c = m_timelineChannels[i];
		if(c.source >= GetNumChannels())
			continue;
		const CHANNELINDEX index = static_cast<CHANNELINDEX>(GetNumChannels() + i);
		const auto &settings = ChnSettings[c.source];
		ModChannel &chn = m_PlayState.Chn[index];
		if(c.volume != settings.nVolume)
			chn.nGlobalVol = static_cast<uint8>(c.volume = settings.nVolume);
		if(c.pan != settings.nPan)
			chn.nPan = c.pan = settings.nPan;
		chn.timelineTrack = static_cast<uint16>(c.track + 1);
		const bool mute = m_timelineSilent || (settings.dwFlags[CHN_MUTE] && !m_timelineOnly) || !m_timeline.IsAudible(c.track);
		if(mute == chn.dwFlags[CHN_MUTE | CHN_SYNCMUTE])
			continue;
		for(CHANNELINDEX v = index; v < m_PlayState.Chn.size(); v++)
		{
			ModChannel &voice = m_PlayState.Chn[v];
			if(v != index && (v < GetPlayChannels() || voice.nMasterChn != index + 1))
				continue;
			if(mute)
			{
				voice.dwFlags.set(GetChannelMuteFlag());
				if(voice.dwFlags[CHN_ADLIB] && m_opl)
					m_opl->NoteCut(v);
				if(voice.HasMIDIOutput() && voice.lastMidiNoteWithoutArp != NOTE_NONE)
					SendMIDINote(v, NOTE_KEYOFF, 0);
			} else
			{
				voice.dwFlags.reset(CHN_MUTE | CHN_SYNCMUTE);
			}
		}
	}
}


void CSoundFile::ResolveTimelinePos()
{
#ifdef MODPLUG_TRACKER
	const bool needed = !m_timeline.clips.empty() || m_timelineLoop.on;
#else
	const bool needed = !m_timeline.clips.empty();
#endif  // MODPLUG_TRACKER
	if(std::isnan(m_PlayState.m_timelinePos) && needed && Order.GetCurrentSequenceIndex() == 0)
	{
		// Песня перескочила (повтор, очередь порядка): узнаём место прогоном.
		const auto target = GetLength(eNoAdjust, GetLengthTarget(m_PlayState.m_nCurrentOrder, m_PlayState.m_nRow)).back();
		m_PlayState.m_timelinePos = target.targetReached ? target.beats : Timeline::NoPosition;
		if(target.targetReached)
			m_PlayState.m_timelinePos += static_cast<double>(m_PlayState.m_nTickCount) / (std::max(m_PlayState.m_nCurrentRowsPerBeat, ROWINDEX(1)) * m_PlayState.TicksOnRow());
		m_PlayState.m_timelinePatternPos = target.targetReached ? target.patternBeats : Timeline::NoPosition;
	}
}


#ifdef MODPLUG_TRACKER

////////////////////////////////////////////////////////////////////////////////
// Участок, который редактор играет по кругу

// Где песня относительно участка. Вызывается, когда строка тика уже известна.
void CSoundFile::UpdateTimelineLoop()
{
	constexpr double epsilon = 1e-6;
	const auto &loop = m_timelineLoop;
	if(!loop.IsPlayable() || m_famiTracker || IsRenderingToDisc() || m_PlayState.m_flags[SONG_PAUSED | SONG_STEP | SONG_PATTERNLOOP] || Order.GetCurrentSequenceIndex() != 0)
	{
		m_timelineInLoop = false;
		return;
	}
	if(std::isnan(m_PlayState.m_timelinePos))
	{
		m_timelineInLoop = false;
		ResolveTimelinePos();
	}
	const double now = m_PlayState.m_timelinePos;
	const bool before = m_timelineInLoop;
	// Конец участка могли передвинуть под играющей песней: тогда она вернётся к началу.
	m_timelineInLoop = now >= loop.start - epsilon && (before || now < loop.end - epsilon);
	if(m_timelineInLoop && !before)
		for(ModChannel &chn : m_PlayState.PatternChannels(*this))
			chn.timelineHeld = true;
}


// Тики песни ложатся на её строки: rows — песня от начала до конца, как её выдаёт GetLength.
void CSoundFile::SetTimelineLoop(int32 from, int32 to, bool on, const std::vector<Timeline::RowPos> &rows)
{
	Timeline::Region loop;
	loop.from = from;
	loop.to = to;
	loop.on = on;
	if(loop.Exists() && !rows.empty() && !m_famiTracker)
	{
		const double start = from / static_cast<double>(Timeline::TicksPerBeat);
		auto row = std::upper_bound(rows.begin(), rows.end(), start + 1e-6, [](double beat, const auto &r) { return beat < r.beat; });
		if(row != rows.begin())
			--row;
		loop.order = row->order;
		loop.row = row->row;
		// Паттерн играет строками, а в песне без паттернов начать можно с любого тика.
		loop.start = m_timeline.song.free ? std::max(start, row->beat) : row->beat;
		loop.end = std::min(to / static_cast<double>(Timeline::TicksPerBeat), rows.back().beat + 1.0 / rows.back().rowsPerBeat);
	}
	m_timelineLoop = loop;
}


// Песня дошла до конца участка: дальше она играет с его начала.
bool CSoundFile::RestartTimelineLoop()
{
	const auto &loop = m_timelineLoop;
	const double rowsPerBeat = m_PlayState.m_nCurrentRowsPerBeat ? m_PlayState.m_nCurrentRowsPerBeat : DEFAULT_ROWS_PER_BEAT;
	const double tick = 1.0 / (rowsPerBeat * std::max(m_PlayState.TicksOnRow(), uint32(1)));
	if(!m_timelineInLoop || !loop.IsPlayable() || !(m_PlayState.m_timelinePos + tick / 2 >= loop.end))
		return false;
	// Скорость, темп и громкость — какими они бывают в этом месте. Сам звук не перематывается: это долго, а хвосты нот обрывались бы.
	const auto target = GetLength(eAdjustOnlyVisitedRows, GetLengthTarget(loop.order, loop.row).StartPos(0, 0, 0)).back();
	m_timelineInLoop = false;
	if(!target.targetReached)
		return false;
	ReleasePatternNotes();
	auto &state = m_PlayState;
	state.m_nCurrentOrder = state.m_nNextOrder = loop.order;
	state.m_nRow = state.m_nNextRow = loop.row;
	state.m_nextPatStartRow = 0;
	state.m_nTickCount = TICKS_ROW_FINISHED;
	state.m_nPatternDelay = state.m_nFrameDelay = 0;
	state.m_nMusicSpeed = target.speed;
	state.m_nMusicTempo = target.tempo;
	state.m_nGlobalVolume = target.globalVolume;
	state.m_lTotalSampleCount = mpt::saturate_round<samplecount_t>(std::max(target.duration, 0.0) * m_MixerSettings.gdwMixingFreq);
	state.m_ppqPosBeat = target.ppqBeat;
	state.m_ppqPosFract = target.ppqFract;
	state.m_timelinePos = target.beats;
	state.m_timelinePatternPos = target.patternBeats;
	state.m_flags.reset(SONG_BREAKTOROW);
	state.m_flags.set(SONG_POSITIONCHANGED);
	for(ModChannel &chn : state.PatternChannels(*this))
		chn.nPatternLoop = chn.nPatternLoopCount = 0;
	m_timelineSkip = (loop.start - target.beats) * std::max(m_nDefaultRowsPerBeat, ROWINDEX(1));
	return true;
}


// Перед строкой нового тика: петля и начало посреди строки.
void CSoundFile::ProcessTimelineStart()
{
	RestartTimelineLoop();
	const double skip = std::exchange(m_timelineSkip, 0.0);
	if(!(skip > 0) || !m_timeline.song.free || m_PlayState.m_nTickCount != TICKS_ROW_FINISHED)
		return;
	const uint32 speed = std::max(m_PlayState.m_nMusicSpeed, uint32(1)), ticks = static_cast<uint32>(std::lround(std::min(skip * speed, speed - 1.0)));
	if(!ticks || !ProcessRow())
		return;
	// Строка пустая, так что пропускать в ней нечего, кроме времени.
	ResolveTimelinePos();
	TimelineTempo(m_PlayState);
	const double beats = ticks / (static_cast<double>(std::max(m_nDefaultRowsPerBeat, ROWINDEX(1))) * speed);
	m_PlayState.m_nTickCount = ticks - 1;
	m_PlayState.m_timelinePos += beats;
	m_PlayState.m_ppqPosFract += beats;
}


// Ноты паттернов на конце участка. Те, что тянутся ещё с его начала, звучат дальше.
void CSoundFile::ReleasePatternNotes()
{
	for(CHANNELINDEX i = 0; i < m_PlayState.Chn.size(); i++)
	{
		ModChannel &chn = m_PlayState.Chn[i];
		if(chn.timelineVoice || chn.isPreviewNote || (chn.timelineHeld && i < GetPlayChannels()))
			continue;
		if(chn.HasMIDIOutput() && (i < GetPlayChannels() || chn.lastMidiNoteWithoutArp != NOTE_NONE))
			SendMIDINote(i, NOTE_KEYOFF, 0);
		if(!chn.nLength || chn.dwFlags[CHN_KEYOFF | CHN_NOTEFADE])
			continue;
		KeyOff(chn);
		if(chn.dwFlags[CHN_ADLIB])
		{
			if(m_opl)
				m_opl->NoteOff(i);
			continue;
		}
		// Удары доигрывают сами, а сэмпл с петлёй и без затухания звучал бы вечно.
		if(!chn.dwFlags[CHN_LOOP])
			continue;
		if(const auto *ins = chn.pModInstrument; ins && (ins->nFadeOut || (chn.VolEnv.flags[ENV_ENABLED] && !chn.VolEnv.flags[ENV_LOOP] && !ins->VolEnv.empty() && !ins->VolEnv.back().value)))
			continue;
		chn.dwFlags.set(CHN_NOTEFADE);
		chn.nFadeOutVol = 0;
	}
}

#endif  // MODPLUG_TRACKER


// Один тик: отпускает кончившиеся ноты и начинает те, что попали в него.
void CSoundFile::ProcessTimeline()
{
	constexpr double epsilon = 1e-6;
	if(m_PlayState.m_flags[SONG_PAUSED] || m_timeline.clips.empty() || Order.GetCurrentSequenceIndex() != 0)
	{
		if(!m_timelineVoices.empty())
			StopTimelineNotes();
		if(!m_timelineGraphs.empty() && !m_PlayState.m_flags[SONG_PAUSED])
			StopTimelineGraphs();
		m_timelineExpected = -1.0;
		return;
	}
	const double now = m_PlayState.m_timelinePos;
	const ROWINDEX rowsPerBeat = m_PlayState.m_nCurrentRowsPerBeat ? m_PlayState.m_nCurrentRowsPerBeat : DEFAULT_ROWS_PER_BEAT;
	const double next = now + 1.0 / (rowsPerBeat * std::max(m_PlayState.TicksOnRow(), uint32(1)));

	const bool jumped = std::abs(now - m_timelineExpected) > epsilon;
	if(jumped)
		StopTimelineNotes();
	m_timelineExpected = next;
	ProcessTimelineGraphs(now, next, jumped);
	if(m_timelineSilent)
		return;
	ProcessTimelineAudio(now, next, jumped);

	ProcessTimelineNotes(now, next, jumped);
	// Ноты, внутрь которых перешли, сразу звучат так, как велит граф.
	ApplyTimelineVoiceGraphs(!jumped);
}


void CSoundFile::ProcessTimelineNotes(double now, double next, bool jumped)
{
	constexpr double epsilon = 1e-6, beat = Timeline::TicksPerBeat;
	const double from = now * beat, to = next * beat, margin = epsilon * beat;
	struct Start { const Timeline::Clip *clip; size_t index; int previous; double start, end; };
	std::vector<Start> starts;
	for(const auto &clip : m_timeline.clips)
	{
		const double clipEnd = static_cast<double>(clip.start) + clip.length;
		if(now < -epsilon || m_timeline.parts[clip.part].notes.empty() || clip.start >= to - margin || clipEnd <= from + margin || clip.mute || !m_timeline.IsAudible(clip.track))
			continue;
		const auto &part = m_timeline.parts[clip.part];
		const double origin = static_cast<double>(clip.start) - clip.offset;
		const int64 lastLoop = static_cast<int64>(std::floor((to - origin) / part.length));
		int64 firstLoop = std::max(int64(0), static_cast<int64>(std::floor((from - margin - origin) / part.length)));
		if(jumped && firstLoop > 0)
		{
			// Длинная нота могла начаться в прошлых повторах партии.
			int32 longest = 0;
			for(const auto &note : part.notes)
				longest = std::max(longest, note.length);
			firstLoop = std::max(int64(0), firstLoop - longest / part.length - 1);
		}
		for(int64 loop = firstLoop; loop <= lastLoop; loop++)
		{
			const double base = origin + static_cast<double>(loop) * part.length;
			for(size_t i = 0; i < part.notes.size(); i++)
			{
				const auto &note = part.notes[i];
				if(note.start >= part.length)
					break;
				const double start = base + note.start;
				if(start >= to - margin)
					break;
				const double end = std::min(start + note.length, clipEnd);
				if(start < clip.start - margin || start >= clipEnd - margin)
					continue;
				// После перехода играют и ноты, которые уже должны звучать.
				if(start < from - margin && (!jumped || end <= from + margin))
					continue;
				int previous = note.slide != Timeline::Slide::None ? part.Previous(i) : -1;
				// Слева от начала сегмента ноты не слышно, и ехать не от чего.
				if(previous >= 0 && base + part.notes[previous].start < clip.start - margin)
					previous = -1;
				starts.push_back({&clip, i, previous, start, end});
			}
		}
	}
	// Связанная нота забирает голос предыдущей раньше, чем его отпустят.
	starts.erase(std::remove_if(starts.begin(), starts.end(), [&](const Start &s)
	{
		return s.previous >= 0 && m_timeline.parts[s.clip->part].notes[s.index].slide == Timeline::Slide::Legato && TimelineLegato(*s.clip, s.index, s.previous, s.start, s.end / beat);
	}), starts.end());

	const auto muted = [this](const Timeline::Voice &voice)
	{
		return std::any_of(m_timeline.clips.begin(), m_timeline.clips.end(), [&](const auto &c) { return c.mute && c.track == voice.track && c.start == voice.start; });
	};
	for(size_t i = 0; i < m_timelineVoices.size();)
	{
		if(!m_timelineVoices[i].audio && (m_timelineVoices[i].end < next - epsilon || !m_timeline.IsAudible(m_timelineVoices[i].track) || muted(m_timelineVoices[i])))
		{
			const auto &voice = m_timelineVoices[i];
			// Слайд идёт и после отпускания: хвост звука едет по кривой дальше. Нота, обрезанная краем сегмента, — нет.
			const bool tail = !jumped && voice.end < next - epsilon && voice.expression.HasTail() && voice.expression.ending != Timeline::Ending::Cut
				&& voice.end * beat + 1 >= voice.begin + voice.expression.length && m_PlayState.Chn[voice.channel].timelineVoice == voice.id;
			TimelineNoteOff(voice);
			if(tail)
			{
				m_PlayState.Chn[voice.channel].timelineRelease = voice.id;
				m_timelineReleased.push_back(voice);
			}
			m_timelineVoices.erase(m_timelineVoices.begin() + i);
		} else
		{
			i++;
		}
	}
	if(jumped)
		m_timelineReleased.clear();
	for(const Start &s : starts)
	{
		if(s.start < from - margin)
			ResumeTimelineNote(*s.clip, s.index, s.start, s.end / beat, now, next - now);
		else
			TimelineNoteOn(*s.clip, s.index, s.previous, s.start, s.end / beat);
	}
	for(auto &voice : m_timelineVoices)
		if(!voice.audio)
			UpdateTimelineNote(voice, now);
	m_timelineReleased.erase(std::remove_if(m_timelineReleased.begin(), m_timelineReleased.end(), [&](auto &voice)
	{
		const ModChannel &chn = m_PlayState.Chn[voice.channel];
		if(chn.timelineRelease != voice.id || (!chn.nLength && !voice.plugin))
			return true;
		// Колесо высоты у плагина общее: живым нотам оно нужнее.
		if(voice.plugin && std::any_of(m_timelineVoices.begin(), m_timelineVoices.end(), [&](const auto &v) { return v.plugin == voice.plugin; }))
			return true;
		UpdateTimelineNote(voice, now);
		return from > voice.begin + voice.expression.PitchEnd();
	}), m_timelineReleased.end());
}


bool CSoundFile::HasTypedTimelinePattern() const
{
	const auto &order = Order(0);
	return std::any_of(order.begin(), order.end(), [&](PATTERNINDEX pat) { return Patterns.IsValidPat(pat) && Patterns[pat].GetName() == "Timeline" && !Patterns.IsPatternEmpty(pat); });
}


// Порядок песни, которая не пользуется паттернами: пустые такты до её конца.
bool CSoundFile::BuildTimelineOrder()
{
	auto &order = Order(0);
	const auto &song = m_timeline.song;
	if(!song.free)
		return false;
	// В пустые такты вписали ноты: они там и остаются, порядок теперь ведут паттерны.
	if(HasTypedTimelinePattern())
		return false;
	const ROWINDEX rowsPerBeat = std::max(m_nDefaultRowsPerBeat, ROWINDEX(1)), bar = std::clamp(m_nDefaultRowsPerMeasure, rowsPerBeat, GetModSpecifications().patternRowsMax);
	const auto toRows = [&](int32 ticks) { return static_cast<uint32>(std::ceil(static_cast<double>(ticks) * rowsPerBeat / Timeline::TicksPerBeat - 1e-6)); };
	uint32 rows = toRows(song.end);
	if(!rows)
		rows = std::max({(toRows(m_timeline.LastEnd()) + bar - 1) / bar, (toRows(m_timelineRecordEnd) + bar - 1) / bar, uint32(1)}) * bar;
	// Повтор может начинаться и не с начала такта: до него и после — свои целые такты.
	const uint32 maxRows = static_cast<uint32>(GetModSpecifications().ordersMax - 4) * bar;
	rows = std::clamp(rows, uint32(1), maxRows);
	uint32 loopRow = toRows(song.loop);
	if(loopRow >= rows)
		loopRow = 0;
	const auto fits = [&](PATTERNINDEX pat, ROWINDEX length) { return Patterns.IsValidPat(pat) && Patterns[pat].GetNumRows() == length && !Patterns[pat].GetOverrideSignature() && Patterns[pat].GetName() == "Timeline" && Patterns.IsPatternEmpty(pat); };
	bool changed = false;
	std::map<ROWINDEX, PATTERNINDEX> made;
	// Свои пустые паттерны узнаются по имени: чужие пустые кто-то мог приготовить для себя.
	const auto empty = [&](ROWINDEX length) -> PATTERNINDEX
	{
		const auto [it, added] = made.emplace(length, PATTERNINDEX_INVALID);
		if(!added)
			return it->second;
		for(PATTERNINDEX i = 0; i < Patterns.Size(); i++)
			if(fits(i, length))
				return it->second = i;
		it->second = Patterns.InsertAny(length);
		if(it->second != PATTERNINDEX_INVALID)
			Patterns[it->second].SetName("Timeline");
		changed = true;
		return it->second;
	};
	std::vector<PATTERNINDEX> wanted;
	const auto fill = [&](uint32 count)
	{
		for(; count > 0; count -= std::min<uint32>(count, bar))
			wanted.push_back(empty(std::min<uint32>(count, bar)));
	};
	fill(loopRow);
	const ORDERINDEX restart = static_cast<ORDERINDEX>(wanted.size());
	fill(rows - loopRow);
	if(std::find(wanted.begin(), wanted.end(), PATTERNINDEX_INVALID) != wanted.end())
		return changed;
	if(!std::equal(order.begin(), order.end(), wanted.begin(), wanted.end()))
	{
		order.resize(0);
		for(const PATTERNINDEX pat : wanted)
			order.push_back(pat);
		changed = true;
	}
	if(order.GetRestartPos() != restart)
	{
		order.SetRestartPos(restart);
		changed = true;
	}
	return changed;
}


OPENMPT_NAMESPACE_END
