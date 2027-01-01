/*
 * TimelineMotion.cpp
 * ------------------
 * Purpose: Timeline window: smooth scrolling and zooming, notes and segments that glide to their new place.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "HighDPISupport.h"
#include "Moddoc.h"
#include "TrackerSettings.h"
#include "../soundlib/Sndfile.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;

// Какая доля пути осталась: быстрый старт и мягкая остановка, как у прокрутки во всей программе (shell/qt/motion.cpp).
static double Left(double seconds) { return 0.72 * std::exp(-seconds / 0.016) + 0.28 * std::exp(-seconds / 0.045); }

static constexpr size_t MaxMoving = 3000;


static double Seconds(std::chrono::steady_clock::time_point since)
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
}


bool CTimelineWnd::IsSmooth() const
{
	return TrackerSettings::Instance().smoothMotion && m_hWnd && ::IsWindowVisible(m_hWnd);
}


////////////////////////////////////////////////////////////////////////////////
// Вид

CTimelineWnd::View CTimelineWnd::GetView() const
{
	View view;
	view.tracks = {m_pxPerBeat, static_cast<double>(m_scrollX), m_trackHeight, static_cast<double>(m_scrollY)};
	view.notes = {m_notePxPerBeat, static_cast<double>(m_noteScrollX), IsDrums() ? m_drumHeight : m_keyHeight, static_cast<double>(m_noteScrollY)};
	view.strip = m_stripScroll;
	return view;
}


void CTimelineWnd::SetView(const View &view)
{
	const auto whole = [](double v) { return static_cast<int>(std::lround(v)); };
	m_pxPerBeat = view.tracks.zoom;
	m_scrollX = whole(view.tracks.x);
	m_trackHeight = view.tracks.height;
	m_scrollY = whole(view.tracks.y);
	m_notePxPerBeat = view.notes.zoom;
	m_noteScrollX = whole(view.notes.x);
	(IsDrums() ? m_drumHeight : m_keyHeight) = view.notes.height;
	m_noteScrollY = whole(view.notes.y);
	m_stripScroll = whole(view.strip);
}


// Делает с видом что угодно, а на экране он туда доезжает. Прокрутка подряд складывается: считается от места, куда вид едет.
void CTimelineWnd::Glide(const std::function<void()> &change)
{
	if(m_glideDepth || m_drag != Drag::None || m_noteScrollY < 0 || !IsSmooth())
		return change();
	const bool gliding = m_gliding && GetView() == m_viewShown;
	const View shown = GetView();
	const int current = m_current;
	const bool full = Full(), drums = IsDrums();
	if(gliding)
		SetView(m_viewGoal);
	m_glideDepth++;
	change();
	m_glideDepth--;
	m_gliding = false;
	if(!m_hWnd || m_drag != Drag::None || current != m_current || full != Full() || drums != IsDrums())
		return;
	const View goal = GetView();
	if(goal == shown)
		return;
	SetView(shown);
	PlaceEffects();
	if(!gliding)
		m_viewExact = shown;
	m_glideTime = std::chrono::steady_clock::now();
	m_glideLeft = 1;
	m_viewShown = shown;
	m_viewGoal = goal;
	m_gliding = true;
	// The frame clock will draw the new view. Keep any invalidation already requested by change().
}


void CTimelineWnd::StepGlide()
{
	if(!m_gliding || m_glideDepth)
		return;
	// Вид поменяли мимо — значит, так и надо.
	if(!(GetView() == m_viewShown) || m_drag != Drag::None || !IsSmooth())
	{
		m_gliding = false;
		return;
	}
	const double left = Left(Seconds(m_glideTime)), part = 1.0 - left / m_glideLeft;
	m_glideLeft = left;
	bool there = true;
	const auto step = [&](double &now, double goal, double close)
	{
		now += (goal - now) * part;
		there &= std::abs(goal - now) < close;
	};
	const auto pixels = [this](double height) { return S(static_cast<int>(std::lround(height))); };
	for(const auto axes : {&View::tracks, &View::notes})
	{
		auto &now = m_viewExact.*axes;
		const auto &goal = m_viewGoal.*axes;
		// Масштаб и прокрутка проходят одну и ту же долю пути, и место под мышью стоит.
		step(now.zoom, goal.zoom, goal.zoom * 0.001);
		step(now.x, goal.x, 0.5);
		const int was = pixels(now.height), to = pixels(goal.height);
		step(now.height, goal.height, 0.1);
		if(was == to)
		{
			step(now.y, goal.y, 0.5);
		} else
		{
			// Строки растут по целой точке: прокрутка считается от строки, которая стоит на месте.
			const double row = (goal.y - now.y) / (to - was);
			now.y += row * (pixels(now.height) - was);
			there = false;
		}
	}
	step(m_viewExact.strip, m_viewGoal.strip, 0.5);
	if(there)
		m_viewExact = m_viewGoal;
	const View before = GetView();
	SetView(m_viewExact);
	const View wanted = GetView();
	const bool clean = !m_dirty;
	ClampView();
	m_viewShown = GetView();
	if(!(wanted == m_viewShown))
		m_viewExact = m_viewShown;
	m_gliding = !there;
	// Only the areas whose geometry changed need repainting, including on the last frame.
	if(!clean)
		return Redraw();
	const View now = GetView();
	if(!(now.tracks == before.tracks))
	{
		m_scrolled = true;
		InvalidateRect(TracksStrip(), FALSE);
		InvalidateRect(OverviewRow(), FALSE);
	}
	if(!(now.notes == before.notes) || now.strip != before.strip)
	{
		m_editorMoved = true;
		InvalidateRect(EditorStrip(), FALSE);
	}
}


// Окно едет за курсором: небольшие сдвиги — сразу, прыжки — плавно.
void CTimelineWnd::FollowTo(int target)
{
	const double since = Seconds(m_followTime), passed = since > 0.1 ? 0.015 : since;
	m_followTime = std::chrono::steady_clock::now();
	const int away = target - m_scrollX;
	if(std::abs(away) > S(24) && IsSmooth())
		target = m_scrollX + static_cast<int>(std::lround(away * (1.0 - Left(passed))));
	m_scrollX = target;
	UpdateScrollBar();
	if(m_gliding)
		m_viewExact.tracks.x = m_viewGoal.tracks.x = m_viewShown.tracks.x = m_scrollX;
}


////////////////////////////////////////////////////////////////////////////////
// Ноты и сегменты

double CTimelineWnd::ItemsLeft() const { return m_moving ? Left(Seconds(m_moveTime)) : 0.0; }


int32 CTimelineWnd::Between(double from, int32 to, double left) { return static_cast<int32>(std::lround(to + (from - to) * left)); }


CTimelineWnd::ShownNote CTimelineWnd::PlaceOf(const Timeline::Note &n) const
{
	return {static_cast<double>(n.start), static_cast<double>(n.length), static_cast<double>(RowOf(n)), static_cast<double>(n.volume), static_cast<double>(n.pan), static_cast<double>(n.fine),
		static_cast<double>(n.glide), static_cast<double>(n.vibrato), static_cast<double>(n.vibratoSpeed)};
}


// Данные только что сменились, was — какими они были. Всё, что переехало, отправляется со своего видимого места.
void CTimelineWnd::MoveFrom(const Timeline::Data &was, int wasCurrent)
{
	const double left = ItemsLeft();
	const auto notesBefore = std::exchange(m_noteFrom, {});
	const auto clipsBefore = std::exchange(m_clipFrom, {});
	const auto fading = std::exchange(m_notesGone, {});
	m_moving = false;
	m_drawn.reset();
	if(!IsSmooth() || m_recording)
		return;
	// При мелкой сетке и так едет ровно, а догонять мышь ни к чему.
	if(m_drag != Drag::None && Snap() / Beat * (m_drag == Drag::NoteMove || m_drag == Drag::NoteRight || m_drag == Drag::NoteScale ? m_notePxPerBeat : m_pxPerBeat) < S(6))
		return;
	const auto &data = Data();

	// Сегменты: по номерам, а если часть удалили или добавили — на месте стоят те, что не изменились.
	const auto place = [&](size_t i) -> ShownClip
	{
		const auto &c = was.clips[i];
		ShownClip now{static_cast<double>(c.start), static_cast<double>(c.length), static_cast<double>(c.track)};
		if(i < clipsBefore.size())
		{
			now.start += (clipsBefore[i].start - now.start) * left;
			now.length += (clipsBefore[i].length - now.length) * left;
			now.track += (clipsBefore[i].track - now.track) * left;
		}
		return now;
	};
	if(was.clips.size() == data.clips.size() && data.clips.size() <= MaxMoving && was.tracks.size() == data.tracks.size())
	{
		bool any = false;
		m_clipFrom.resize(data.clips.size());
		for(size_t i = 0; i < data.clips.size(); i++)
		{
			const auto &c = data.clips[i];
			const ShownClip to{static_cast<double>(c.start), static_cast<double>(c.length), static_cast<double>(c.track)};
			m_clipFrom[i] = was.clips[i].part == c.part || was.clips[i].start != c.start ? place(i) : to;
			any |= m_clipFrom[i].start != to.start || m_clipFrom[i].length != to.length || m_clipFrom[i].track != to.track;
		}
		if(!any)
			m_clipFrom.clear();
		m_moving |= any;
	}

	const auto *part = CurrentPart();
	if(part && IsNotes() && wasCurrent == m_current && m_current < static_cast<int>(was.clips.size()) && was.clips[m_current].part == data.clips[m_current].part && was.clips[m_current].part < was.parts.size())
	{
		const auto &old = was.parts[was.clips[m_current].part];
		const auto &before = old.notes, &after = part->notes;
		const auto shown = [&](size_t i)
		{
			ShownNote now = PlaceOf(before[i]);
			if(i < notesBefore.size())
				for(size_t k = 0; k < now.size(); k++)
					now[k] += (notesBefore[i][k] - now[k]) * left;
			return now;
		};
		const auto less = [](const Timeline::Note &a, const Timeline::Note &b) { return std::tie(a.start, a.note, a.instrument, a.length, a.volume) < std::tie(b.start, b.note, b.instrument, b.length, b.volume); };
		const auto sorted = [&](const std::vector<Timeline::Note> &notes)
		{
			std::vector<size_t> order(notes.size());
			std::iota(order.begin(), order.end(), size_t(0));
			std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return less(notes[a], notes[b]); });
			return order;
		};
		const auto from = sorted(before), to = sorted(after);
		std::vector<size_t> gone, fresh;
		std::vector<std::pair<size_t, size_t>> pairs;
		size_t a = 0, b = 0;
		while(a < from.size() || b < to.size())
		{
			if(a < from.size() && b < to.size() && before[from[a]] == after[to[b]])
				pairs.emplace_back(from[a++], to[b++]);
			else if(b >= to.size() || (a < from.size() && !less(after[to[b]], before[from[a]])))
				gone.push_back(from[a++]);
			else
				fresh.push_back(to[b++]);
		}
		if(gone.size() <= MaxMoving && fresh.size() <= MaxMoving && old.drums == part->drums)
		{
			m_noteFrom.resize(after.size());
			for(size_t i = 0; i < after.size(); i++)
				m_noteFrom[i] = PlaceOf(after[i]);
			if(gone.size() == fresh.size())
			{
				for(size_t i = 0; i < gone.size(); i++)
					pairs.emplace_back(gone[i], fresh[i]);
			} else if(gone.empty())
			{
				// Новая нота вырастает из своего начала.
				for(size_t i : fresh)
					m_noteFrom[i][1] = 0;
			} else if(fresh.empty())
			{
				for(size_t i : gone)
					m_notesGone.push_back(before[i]);
			}
			for(const auto &[i, k] : pairs)
				m_noteFrom[k] = shown(i);
			bool any = !m_notesGone.empty();
			for(size_t i = 0; i < after.size() && !any; i++)
				any = m_noteFrom[i] != PlaceOf(after[i]);
			if(!any)
				m_noteFrom.clear();
			m_moving |= any;
		}
	}
	m_moveTime = std::chrono::steady_clock::now();
}


void CTimelineWnd::StopItems()
{
	m_moving = false;
	m_noteFrom.clear();
	m_clipFrom.clear();
	m_notesGone.clear();
	m_drawn.reset();
}


void CTimelineWnd::StepItems()
{
	if(!m_moving)
		return;
	if(ItemsLeft() < 0.01)
		StopItems();
	m_dirty = true;
	Invalidate(FALSE);
}


// Рисует копию данных, в которой едущее стоит там, где оно сейчас.
void CTimelineWnd::DrawMoving(const std::function<void()> &draw)
{
	const auto &data = m_doc.GetSoundFile().m_timeline;
	const int part = CurrentPart() && IsNotes() ? data.clips[m_current].part : -1;
	if(!m_moving || (!m_clipFrom.empty() && m_clipFrom.size() != data.clips.size()) || (!m_noteFrom.empty() && (part < 0 || m_noteFrom.size() != data.parts[part].notes.size())))
	{
		if(m_moving)
			StopItems();
		return draw();
	}
	const double left = ItemsLeft();
	if(!m_drawn)
		m_drawn = std::make_unique<Timeline::Data>(data);
	m_rise.clear();
	for(size_t i = 0; i < m_clipFrom.size(); i++)
	{
		auto &c = m_drawn->clips[i];
		const auto &to = data.clips[i];
		c.start = Between(m_clipFrom[i].start, to.start, left);
		c.length = std::max(Between(m_clipFrom[i].length, to.length, left), int32(1));
		if(m_clipFrom[i].track != to.track)
			m_rise[&c] = (m_clipFrom[i].track - to.track) * left;
	}
	auto selected = m_notes;
	if(!m_noteFrom.empty())
	{
		std::vector<char> taken(m_notes.size(), 0);
		size_t next = 0;  // выделенные обычно идут в том же порядке
		for(size_t i = 0; i < m_noteFrom.size(); i++)
		{
			const auto &to = data.parts[part].notes[i];
			const auto place = PlaceOf(to);
			auto &n = m_drawn->parts[part].notes[i];
			const auto &from = m_noteFrom[i];
			if(from == place)
				continue;
			n.start = Between(from[0], to.start, left);
			n.length = std::max(Between(from[1], to.length, left), int32(1));
			n.volume = static_cast<uint8>(Between(from[3], to.volume, left));
			n.pan = static_cast<int8>(Between(from[4], to.pan, left));
			n.fine = static_cast<int16>(Between(from[5], to.fine, left));
			n.glide = Between(from[6], to.glide, left);
			n.vibrato = static_cast<uint16>(Between(from[7], to.vibrato, left));
			n.vibratoSpeed = static_cast<uint8>(Between(from[8], to.vibratoSpeed, left));
			const double rise = (from[2] - place[2]) * left;
			if(rise != 0.0)
				m_rise[&n] = rise;
			for(size_t j = 0; j < m_notes.size(); j++)
			{
				const size_t k = (next + j) % m_notes.size();
				if(taken[k] || !(m_notes[k] == to))
					continue;
				taken[k] = 1;
				next = k + 1;
				selected[k] = n;
				if(rise != 0.0)
					m_rise[&selected[k]] = rise;
				break;
			}
		}
	}
	// Обмен не двигает сами ноты в памяти, и подъём находится по их адресам.
	std::swap(m_notes, selected);
	m_drawing = m_drawn.get();
	draw();
	m_drawing = nullptr;
	std::swap(m_notes, selected);
	m_rise.clear();
}


// На сколько строк ниже своего места сейчас нарисовано то, что едет.
double CTimelineWnd::Rise(const void *item) const
{
	if(m_rise.empty())
		return 0.0;
	const auto it = m_rise.find(item);
	return it != m_rise.end() ? it->second : 0.0;
}


OPENMPT_NAMESPACE_END
