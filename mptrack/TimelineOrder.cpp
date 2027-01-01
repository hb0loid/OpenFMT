/*
 * TimelineOrder.cpp
 * -----------------
 * Purpose: Timeline window: the pattern strip. Selecting, moving, copying, repeating and removing patterns of the song.
 * Notes  : Правится порядок первой последовательности. Он живёт отдельно от данных таймлайна,
 *          поэтому в отмене лежит сам — вместе с тем, каким стал: если его успели поменять в другом месте,
 *          такая отмена уже ни к чему не приложится и пропускается.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "../soundlib/mod_specifications.h"

#include <algorithm>
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

using namespace TimelineDraw;


CTimelineWnd::OrderState CTimelineWnd::OrderNow() const
{
	const auto &sequence = m_doc.GetSoundFile().Order(0);
	OrderState state;
	state.restart = sequence.GetRestartPos();
	for(ORDERINDEX i = 0; i < sequence.GetLength(); i++)
		state.items.push_back({sequence[i], sequence.IsMuted(i)});
	return state;
}


// moved — куда переехало каждое прежнее место: играющая песня продолжает с того же паттерна.
void CTimelineWnd::SetOrder(const OrderState &state, const std::vector<ORDERINDEX> &moved)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	{
		CriticalSection cs;
		auto &sequence = sndFile.Order(0);
		sequence.resize(0);
		for(const auto &item : state.items)
			sequence.push_back(item.pattern);
		for(size_t i = 0; i < state.items.size(); i++)
			if(state.items[i].muted)
				sequence.SetMuted(static_cast<ORDERINDEX>(i), true);
		sequence.SetRestartPos(state.restart);
		if(sndFile.Order.GetCurrentSequenceIndex() == 0)
		{
			const auto follow = [&](ORDERINDEX &order)
			{
				if(order < moved.size())
					order = moved[order];
			};
			follow(sndFile.m_PlayState.m_nNextOrder);
			follow(sndFile.m_PlayState.m_nSeqOverride);
			follow(sndFile.m_lockOrderStart);
			follow(sndFile.m_lockOrderEnd);
			if(sndFile.m_lockOrderStart > sndFile.m_lockOrderEnd)
				std::swap(sndFile.m_lockOrderStart, sndFile.m_lockOrderEnd);
		}
	}
	m_doc.SetModified();
	m_doc.UpdateAllViews(nullptr, SequenceHint().Data());
	Rebuild();
}


// Песня из новых и прежних мест. У прежних from — где они стояли, у добавленных — -1.
bool CTimelineWnd::ChangeOrder(std::vector<OrderItem> items)
{
	const size_t most = m_doc.GetSoundFile().GetModSpecifications().ordersMax;
	while(items.size() > most && items.back().pattern == PATTERNINDEX_INVALID)
		items.pop_back();
	const OrderState was = OrderNow();
	if(items.size() > most || items.empty())
		return false;
	OrderState now;
	std::vector<ORDERINDEX> moved(was.items.size(), ORDERINDEX_INVALID);
	for(size_t i = 0; i < items.size(); i++)
	{
		now.items.push_back({items[i].pattern, items[i].muted});
		if(items[i].from >= 0)
			moved[items[i].from] = static_cast<ORDERINDEX>(i);
	}
	// Удалённое место — это теперь первое из уцелевших за ним.
	ORDERINDEX next = static_cast<ORDERINDEX>(items.size() - 1);
	for(size_t i = moved.size(); i-- > 0;)
		next = moved[i] = moved[i] == ORDERINDEX_INVALID ? next : moved[i];
	// Место повтора едет вместе со своим паттерном, если переставили не его самого; начало песни остаётся началом.
	now.restart = was.restart;
	if(was.restart > 0 && was.restart < moved.size() && !m_orders.count(was.restart))
		now.restart = moved[was.restart];
	// Заглушить можно и тогда, когда в трекере открыта другая последовательность.
	const bool same = std::equal(now.items.begin(), now.items.end(), was.items.begin(), was.items.end(), [](const auto &a, const auto &b) { return a.pattern == b.pattern; });
	if(now == was || (!same && !CanEditOrder()))
		return false;
	m_transposed = m_stepped = m_valued = 0;
	m_undo.push_back(Data());
	m_undo.back().order = OrderStep{was, now};
	if(m_undo.size() > MaxUndo)
		m_undo.erase(m_undo.begin());
	m_redo.clear();
	SetOrder(now, moved);
	return true;
}


void CTimelineWnd::RestorePatterns(std::vector<Step> &from, std::vector<Step> &to)
{
	const OrderStep step = *from.back().order;
	from.pop_back();
	to.push_back(Data());
	to.back().order = OrderStep{step.now, step.was};
	// Совпадающие начало и конец стоят как стояли, середина сменилась.
	const auto &was = step.now.items, &now = step.was.items;
	const size_t common = std::min(was.size(), now.size());
	size_t head = 0, tail = 0;
	while(head < common && was[head] == now[head])
		head++;
	while(tail < common - head && was[was.size() - 1 - tail] == now[now.size() - 1 - tail])
		tail++;
	std::vector<ORDERINDEX> moved(was.size());
	for(size_t i = 0; i < was.size(); i++)
		moved[i] = static_cast<ORDERINDEX>(i < head ? i : i >= was.size() - tail ? i + now.size() - was.size() : std::min(i, now.size() - 1));
	ClearSelection();
	SetOrder(step.was, moved);
}


std::vector<CTimelineWnd::OrderItem> CTimelineWnd::OrderItems() const
{
	std::vector<OrderItem> items;
	for(const auto &item : OrderNow().items)
		items.push_back({item.pattern, item.muted, static_cast<int>(items.size())});
	return items;
}


// Состав порядка меняем только у той последовательности, что открыта в трекере.
bool CTimelineWnd::CanEditOrder() const
{
	return !Free() && m_doc.GetSoundFile().Order.GetCurrentSequenceIndex() == 0;
}


bool CTimelineWnd::CanSelectBlocks() const { return CanEditOrder() && !m_doc.GetSoundFile().m_famiTracker; }


void CTimelineWnd::SelectBlocks(std::set<ORDERINDEX> orders)
{
	ClearSelection();
	m_clips.clear();
	m_orders = std::move(orders);
	m_ordersOf = OrderNow();
	Redraw();
}


// Порядок поменяли в другом месте — под теми же номерами уже другие паттерны.
void CTimelineWnd::CheckBlocks()
{
	if(!m_orders.empty() && !(OrderNow() == m_ordersOf))
		m_orders.clear();
}


void CTimelineWnd::ClickPatterns(CPoint point, bool ctrl, bool shift)
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const double beat = XBeat(point.x);
	const Block *block = BlockAt(beat);
	if(!block || beat >= block->end || !sndFile.Patterns.IsValidPat(sndFile.Order(0)[block->order]))
	{
		m_orders.clear();
		return Redraw();
	}
	const ORDERINDEX order = block->order;
	m_dragPattern = sndFile.Order(0)[order];
	m_dragBeat = beat - block->start;
	m_dragOrder = order;
	m_blockWasThere = m_orders.count(order) != 0;
	if(CanSelectBlocks())
	{
		std::set<ORDERINDEX> orders = m_orders;
		if(shift && !m_orders.empty())
		{
			orders.clear();
			for(const auto &b : m_blocks)
				if(b.order >= std::min(m_orderAnchor, order) && b.order <= std::max(m_orderAnchor, order))
					orders.insert(b.order);
		} else
		{
			if(!ctrl && !m_blockWasThere)
				orders.clear();
			orders.insert(order);
			m_orderAnchor = order;
		}
		SelectBlocks(std::move(orders));
	}
	StartDrag(Drag::Block, point);
}


bool CTimelineWnd::BlockMoved(CPoint point) const { return std::abs(point.x - m_dragFrom.x) >= S(4) || std::abs(point.y - m_dragFrom.y) >= S(4); }


// Перед каким местом порядка встанет то, что тянут по полосе; second — где это на экране, в долях.
std::pair<int, double> CTimelineWnd::BlockDrop(CPoint point) const
{
	const CRect strip = PatternTrack();
	if(!CanSelectBlocks() || m_orders.empty() || m_blocks.empty() || !BlockMoved(point) || point.y < Marks().top || point.y >= strip.bottom)
		return {-1, 0};
	const double beat = XBeat(point.x);
	for(const auto &block : m_blocks)
		if(beat < (block.start + block.end) / 2)
			return {block.order, block.start};
	return {m_blocks.back().order + 1, m_blocks.back().end};
}


void CTimelineWnd::DropBlocks(CPoint point, bool ctrl, bool shift)
{
	if(!BlockMoved(point))
	{
		if(ctrl && m_blockWasThere)
			m_orders.erase(m_dragOrder);
		else if(!ctrl && !shift && CanSelectBlocks())
			m_orders = {m_dragOrder};
		return Redraw();
	}
	if(const int at = BlockDrop(point).first; at >= 0)
		return MoveBlocks(at, ctrl);
	const int track = BlockTrack(point);
	if(track < 0)
		return Redraw();
	// На дорожку ложатся все выделенные, один за другим, и отменяются разом.
	std::vector<PATTERNINDEX> patterns;
	int32 before = 0;
	for(const ORDERINDEX order : m_orders)
	{
		const PATTERNINDEX pat = m_doc.GetSoundFile().Order(0)[order];
		if(order < m_dragOrder)
			before += PatternLength(pat);
		patterns.push_back(pat);
	}
	if(patterns.empty())
		patterns.push_back(m_dragPattern);
	double beat = std::max(0.0, BlockBeat(point) - before / Beat);
	std::set<size_t> added;
	int steps = 0;
	for(const PATTERNINDEX pat : patterns)
	{
		const size_t count = Data().clips.size();
		CreatePattern(track, beat, pat);
		if(Data().clips.size() == count)
			break;
		added.insert(count);
		steps++;
		beat += PatternLength(pat) / Beat;
	}
	for(; steps > 1 && m_undo.size() > 1; steps--)
		m_undo.pop_back();
	m_orders.clear();
	if(added.size() > 1)
		m_clips = std::move(added);
	Redraw();
}


void CTimelineWnd::MoveBlocks(int at, bool copy)
{
	const auto items = OrderItems();
	std::vector<OrderItem> result, taken;
	std::set<ORDERINDEX> selected;
	for(const ORDERINDEX order : m_orders)
	{
		if(order < items.size())
			taken.push_back(items[order]);
		if(copy && !taken.empty())
			taken.back().from = -1;
	}
	for(size_t i = 0; i <= items.size(); i++)
	{
		if(static_cast<int>(i) == at)
		{
			for(const auto &item : taken)
			{
				selected.insert(static_cast<ORDERINDEX>(result.size()));
				result.push_back(item);
			}
		}
		if(i < items.size() && (copy || !m_orders.count(static_cast<ORDERINDEX>(i))))
			result.push_back(items[i]);
	}
	if(ChangeOrder(std::move(result)))
		SelectBlocks(std::move(selected));
	Redraw();
}


void CTimelineWnd::DeleteBlocks()
{
	std::set<ORDERINDEX> all;
	for(const auto &block : m_blocks)
		all.insert(block.order);
	if(m_orders.empty())
		return;
	if(std::includes(m_orders.begin(), m_orders.end(), all.begin(), all.end()))
	{
		// Без паттернов длину песни ведут сегменты. С нотами последний паттерн остаётся.
		if(PatternsEmpty())
		{
			m_orders.clear();
			SetFree(true);
		}
		return;
	}
	std::vector<OrderItem> result;
	for(const auto &item : OrderItems())
		if(!m_orders.count(static_cast<ORDERINDEX>(item.from)))
			result.push_back(item);
	if(ChangeOrder(std::move(result)))
		m_orders.clear();
	Redraw();
}


// Песня подлиннее: пустые паттерны в конце.
void CTimelineWnd::GrowOrder(double beat)
{
	CSoundFile &sndFile = m_doc.GetSoundFile();
	if(!CanEditOrder() || m_blocks.empty() || beat <= m_songEnd + 1e-6)
		return;
	const PATTERNINDEX last = sndFile.Order(0)[m_blocks.back().order];
	const ROWINDEX rows = sndFile.Patterns.IsValidPat(last) ? sndFile.Patterns[last].GetNumRows() : ROWINDEX(64);
	const double length = static_cast<double>(rows) / std::max(sndFile.m_nDefaultRowsPerBeat, ROWINDEX(1));
	const size_t room = sndFile.GetModSpecifications().ordersMax - std::min<size_t>(sndFile.GetModSpecifications().ordersMax, sndFile.Order(0).GetLength());
	const size_t count = std::min(static_cast<size_t>(std::ceil((beat - m_songEnd) / length - 1e-6)), room);
	std::vector<OrderState::Item> added;
	{
		CriticalSection cs;
		while(added.size() < count)
		{
			const PATTERNINDEX pat = m_doc.InsertPattern(rows);
			if(pat == PATTERNINDEX_INVALID)
				break;
			added.push_back({pat, false});
		}
	}
	m_orders = {m_blocks.back().order};
	InsertBlocks(added);
	m_orders.clear();
	m_doc.UpdateAllViews(nullptr, PatternHint().Names());
	Redraw();
}


// Вставить после выделенного, а без него — после паттерна под курсором песни.
void CTimelineWnd::InsertBlocks(const std::vector<OrderState::Item> &blocks, int times)
{
	const auto items = OrderItems();
	ORDERINDEX after = 0;
	if(!m_orders.empty())
		after = *m_orders.rbegin();
	else if(const Block *block = BlockAt(m_playFrom))
		after = block->order;
	else if(!m_blocks.empty())
		after = m_blocks.back().order;
	std::vector<OrderItem> result;
	std::set<ORDERINDEX> selected;
	const size_t most = m_doc.GetSoundFile().GetModSpecifications().ordersMax;
	for(const auto &item : items)
	{
		result.push_back(item);
		if(item.from != after)
			continue;
		for(int n = 0; n < times && result.size() + blocks.size() <= most; n++)
		{
			for(const auto &block : blocks)
			{
				selected.insert(static_cast<ORDERINDEX>(result.size()));
				result.push_back({block.pattern, block.muted, -1});
			}
		}
	}
	if(ChangeOrder(std::move(result)))
		SelectBlocks(std::move(selected));
	Redraw();
}


// Повторённому паттерну — своя копия на каждом выделенном месте: правка больше не задевает остальные.
void CTimelineWnd::MakeBlocksUnique()
{
	const auto selected = m_orders;
	auto items = OrderItems();
	{
		CriticalSection cs;
		auto &sequence = m_doc.GetSoundFile().Order(0);
		std::vector<PATTERNINDEX> was(sequence.begin(), sequence.end());
		for(const ORDERINDEX order : selected)
			if(order < items.size())
				items[order].pattern = sequence.EnsureUnique(order);
		// Сам порядок меняет ChangeOrder — вместе с отменой.
		std::copy(was.begin(), was.end(), sequence.begin());
	}
	if(ChangeOrder(std::move(items)))
	{
		SelectBlocks(selected);
		m_doc.UpdateAllViews(nullptr, PatternHint().Names());
	}
}


std::vector<CTimelineWnd::OrderState::Item> CTimelineWnd::SelectedBlocks() const
{
	std::vector<OrderState::Item> result;
	const auto now = OrderNow();
	for(const ORDERINDEX order : m_orders)
		if(order < now.items.size())
			result.push_back(now.items[order]);
	return result;
}


void CTimelineWnd::MuteBlocks(const std::set<ORDERINDEX> &orders)
{
	auto items = OrderItems();
	if(!CanMuteBlocks() || orders.empty() || *orders.rbegin() >= items.size())
		return;
	const bool mute = std::any_of(orders.begin(), orders.end(), [&](ORDERINDEX order) { return !items[order].muted; });
	for(const ORDERINDEX order : orders)
		items[order].muted = mute;
	const auto selected = m_orders;
	if(ChangeOrder(std::move(items)) && !selected.empty())
		SelectBlocks(selected);
	Redraw();
}


std::set<ORDERINDEX> CTimelineWnd::AllBlocks() const
{
	std::set<ORDERINDEX> orders;
	for(const auto &block : m_blocks)
		orders.insert(block.order);
	return orders;
}


bool CTimelineWnd::AllMuted() const
{
	const auto &sequence = m_doc.GetSoundFile().Order(0);
	return !m_blocks.empty() && std::all_of(m_blocks.begin(), m_blocks.end(), [&](const auto &block) { return sequence.IsMuted(block.order); });
}


// Кнопка M полосы стоит под теми же кнопками дорожек.
CRect CTimelineWnd::PatternMute() const
{
	const CRect strip = PatternTrack();
	if(!CanMuteBlocks() || strip.IsRectEmpty())
		return {};
	const int right = HeaderWidth(), top = strip.CenterPoint().y - S(9);
	return CRect(right - S(47), top, right - S(27), top + S(18));
}


// Начало и конец выделенных паттернов, тики.
std::pair<int32, int32> CTimelineWnd::BlockRange() const
{
	int32 from = int32_max, to = 0;
	for(const auto &block : m_blocks)
	{
		if(!m_orders.count(block.order))
			continue;
		from = std::min(from, Round(block.start * Beat, 1));
		to = std::max(to, Round(block.end * Beat, 1));
	}
	return {from, to};
}


OPENMPT_NAMESPACE_END
