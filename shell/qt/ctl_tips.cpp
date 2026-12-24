/*
 * ctl_tips.cpp
 * ------------
 * Purpose: Tooltips, including those that stay open and have a title, a close button and a link.
 * Authors: OpenFMT
 */

#include "controls.h"

#include <algorithm>

namespace qs
{

namespace
{

class Tip : public Control
{
public:
	using Control::Control;

	~Tip() override
	{
		if(m_ownFont)
			::DeleteObject(m_ownFont);
	}

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_NCCREATE:
		{
			NONCLIENTMETRICSW metrics{};
			metrics.cbSize = sizeof(metrics);
			::SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
			font = m_ownFont = ::CreateFontIndirectW(&metrics.lfStatusFont);
			win.style &= ~(WS_BORDER | WS_CAPTION);
			win.rect = QRect(0, 0, 1, 1);
			return TRUE;
		}
		case TTM_ADDTOOLW:
		{
			const auto &source = *reinterpret_cast<const TOOLINFOW *>(lParam);
			Tool tool;
			Assign(tool, source, true);
			m_tools.push_back(std::move(tool));
			return TRUE;
		}
		case TTM_DELTOOLW:
		{
			const int index = Find(*reinterpret_cast<const TOOLINFOW *>(lParam));
			if(index < 0)
				return 0;
			if(index == m_current)
			{
				Hide();
				m_current = -1;
			} else if(m_current > index)
			{
				m_current--;
			}
			m_tools.erase(m_tools.begin() + index);
			return 0;
		}
		case TTM_NEWTOOLRECTW:
		{
			const auto &source = *reinterpret_cast<const TOOLINFOW *>(lParam);
			if(const int index = Find(source); index >= 0)
				m_tools[index].rect = Q(source.rect);
			return 0;
		}
		case TTM_SETTOOLINFOW: case TTM_UPDATETIPTEXTW:
		{
			const auto &source = *reinterpret_cast<const TOOLINFOW *>(lParam);
			if(const int index = Find(source); index >= 0)
			{
				if(message == TTM_SETTOOLINFOW)
					Assign(m_tools[index], source, true);
				else
					SetText(m_tools[index], source.hinst, source.lpszText);
				if(index == m_current && win.Visible())
					Show(index);
			}
			return 0;
		}
		case TTM_GETTOOLINFOW:
		{
			auto &out = *reinterpret_cast<TOOLINFOW *>(lParam);
			const int index = Find(out);
			if(index < 0)
				return FALSE;
			Fill(out, m_tools[index]);
			return TRUE;
		}
		case TTM_GETCURRENTTOOLW:
			if(m_current < 0)
				return FALSE;
			if(lParam)
				Fill(*reinterpret_cast<TOOLINFOW *>(lParam), m_tools[m_current]);
			return TRUE;
		case TTM_GETTOOLCOUNT: return static_cast<LRESULT>(m_tools.size());
		case TTM_ACTIVATE:
			m_active = wParam != 0;
			if(!m_active)
			{
				Hide();
				m_current = -1;
				m_popped = false;
			}
			return 0;
		case TTM_POP: Hide(); return 0;
		case TTM_UPDATE:
			if(m_current >= 0 && win.Visible())
				Show(m_current);
			return 0;
		case TTM_SETDELAYTIME:
		{
			const int time = static_cast<short>(LOWORD(lParam));
			switch(wParam)
			{
			case TTDT_AUTOMATIC: m_initial = time < 0 ? 500 : time; m_autoPop = 10 * m_initial; m_reshow = m_initial / 5; break;
			case TTDT_INITIAL: m_initial = time < 0 ? 500 : time; break;
			case TTDT_AUTOPOP: m_autoPop = time < 0 ? 5000 : time; break;
			case TTDT_RESHOW: m_reshow = time < 0 ? 100 : time; break;
			}
			return 0;
		}
		case TTM_GETDELAYTIME: return wParam == TTDT_AUTOPOP ? m_autoPop : wParam == TTDT_RESHOW ? m_reshow : m_initial;
		case TTM_SETMAXTIPWIDTH: return std::exchange(m_width, static_cast<int>(lParam));
		case TTM_GETMAXTIPWIDTH: return m_width;
		case TTM_SETTIPBKCOLOR: m_back = static_cast<COLORREF>(wParam); Refresh(); return 0;
		case TTM_SETTIPTEXTCOLOR: m_text = static_cast<COLORREF>(wParam); Refresh(); return 0;
		case TTM_GETTIPBKCOLOR: return m_back;
		case TTM_GETTIPTEXTCOLOR: return m_text;
		case TTM_SETMARGIN: case TTM_GETMARGIN: case TTM_SETWINDOWTHEME: return 0;
		case TTM_SETTITLEW: m_title = lParam ? reinterpret_cast<LPCWSTR>(lParam) : L""; return TRUE;
		case TTM_TRACKPOSITION:
			m_track = QPoint(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
			if(m_tracking && win.Visible())
				Show(m_current);
			return 0;
		case TTM_TRACKACTIVATE:
		{
			if(!wParam)
			{
				m_tracking = false;
				Hide();
				return 0;
			}
			const int index = lParam ? Find(*reinterpret_cast<const TOOLINFOW *>(lParam)) : -1;
			if(index < 0)
				return 0;
			m_tracking = true;
			m_current = index;
			Show(index);
			return 0;
		}
		case TTM_RELAYEVENT: Relay(*reinterpret_cast<const MSG *>(lParam)); return 0;
		case TTM_WINDOWFROMPOINT: { const POINT &point = *reinterpret_cast<const POINT *>(lParam); return reinterpret_cast<LRESULT>(QS_WindowFromPoint(point)); }

		case WM_TIMER:
			if(wParam == ShowTimer)
			{
				QS_KillTimer(win.hwnd, ShowTimer);
				if(m_active && m_current >= 0 && Under(m_tools[m_current]))
					Show(m_current);
			} else if(wParam == PopTimer)
			{
				Hide();
				m_popped = true;
			} else if(wParam == WatchTimer && m_current >= 0 && !m_tracking && !Under(m_tools[m_current]))
			{
				// Указатель ушёл туда, откуда сообщений не приходит
				Hide();
				m_current = -1;
				m_popped = false;
			}
			return 0;
		case WM_NCHITTEST: return (win.style & (TTS_BALLOON | TTS_CLOSE)) ? HTCLIENT : HTTRANSPARENT;
		case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
		case WM_SETCURSOR:
			QS_SetCursor(::LoadCursorW(nullptr, m_linkRect.contains(QCursor::pos() - win.Origin()) ? IDC_HAND : IDC_ARROW));
			return TRUE;
		case WM_MOUSEMOVE: Refresh(); return 0;
		case WM_LBUTTONUP:
			if(m_closeRect.contains(Unpack(lParam)))
			{
				Tell(TTN_POP, static_cast<UINT_PTR>(-1));
				if(win.alive)
					Hide(false);
			} else if(m_linkRect.contains(Unpack(lParam)))
			{
				Tell(TTN_LINKCLICK, m_current >= 0 ? m_tools[m_current].id : 0);
			}
			return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void Paint(QPainter &p) override
	{
		const Palette &c = Colors();
		const QColor back = m_back == CLR_DEFAULT ? c.tip : ColorOf(m_back), text = m_text == CLR_DEFAULT ? c.tipText : ColorOf(m_text);
		p.fillRect(Rect(), c.border);
		p.fillRect(Rect().adjusted(1, 1, -1, -1), back);
		QRect inside = Rect().adjusted(MarginX(), MarginY(), -MarginX(), -MarginY());
		if(!m_title.empty())
		{
			QFont bold = Font();
			bold.setBold(true);
			p.setFont(bold);
			DrawLabel(p, QRect(inside.x(), inside.y(), inside.width(), TextHeight()), m_title, DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP, c.dark ? c.link : QColor(0, 51, 153));
			p.setFont(Font());
			inside.adjust(0, TextHeight() + Scale(6), 0, 0);
		}
		if(!m_closeRect.isNull())
		{
			const QRect cross = m_closeRect.adjusted(Scale(4), Scale(4), -Scale(4), -Scale(4));
			p.save();
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(QPen(m_closeRect.contains(QCursor::pos() - win.Origin()) ? text : c.muted, 1.3));
			p.drawLine(cross.topLeft(), cross.bottomRight());
			p.drawLine(cross.topRight(), cross.bottomLeft());
			p.restore();
		}
		if(m_links)
		{
			for(const Piece &piece : m_pieces)
			{
				QFont font = Font();
				font.setUnderline(piece.link);
				p.setFont(font);
				DrawLabel(p, piece.rect, piece.text, DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP, piece.link ? c.link : text);
			}
			p.setFont(Font());
			return;
		}
		DrawLabel(p, inside, m_shown, Flags() | DT_NOCLIP, text);
	}

private:
	static constexpr UINT_PTR ShowTimer = 1, PopTimer = 2, WatchTimer = 3;

	struct Tool
	{
		UINT flags = 0;
		HWND hwnd = nullptr;
		UINT_PTR id = 0;
		QRect rect;
		std::wstring text;
		bool ask = false;
		LPARAM data = 0;
	};
	struct Piece
	{
		std::wstring text;
		bool link;
		QRect rect;
	};

	static int MarginX() { return Scale(7); }
	static int MarginY() { return Scale(4); }
	UINT Flags() const { return DT_EXPANDTABS | ((win.style & TTS_NOPREFIX) ? DT_NOPREFIX : DT_HIDEPREFIX) | (m_width < 0 ? DT_SINGLELINE : DT_WORDBREAK); }

	static void SetText(Tool &tool, HINSTANCE instance, LPCWSTR text)
	{
		tool.ask = text == LPSTR_TEXTCALLBACKW;
		tool.text.clear();
		if(tool.ask || !text)
			return;
		if(!IS_INTRESOURCE(text))
		{
			tool.text = text;
			return;
		}
		const wchar_t *resource = nullptr;
		const int length = ::LoadStringW(instance, LOWORD(reinterpret_cast<UINT_PTR>(text)), reinterpret_cast<LPWSTR>(&resource), 0);
		if(length > 0)
			tool.text.assign(resource, static_cast<size_t>(length));
	}

	static void Assign(Tool &tool, const TOOLINFOW &source, bool text)
	{
		tool.flags = source.uFlags;
		tool.hwnd = source.hwnd;
		tool.id = source.uId;
		tool.rect = Q(source.rect);
		if(source.cbSize >= TTTOOLINFOW_V2_SIZE)
			tool.data = source.lParam;
		if(text)
			SetText(tool, source.hinst, source.lpszText);
	}

	static void Fill(TOOLINFOW &out, const Tool &tool)
	{
		out.uFlags = tool.flags;
		out.hwnd = tool.hwnd;
		out.uId = tool.id;
		out.rect = R(tool.rect);
		if(out.cbSize >= TTTOOLINFOW_V2_SIZE)
			out.lParam = tool.data;
		if(out.lpszText && out.lpszText != LPSTR_TEXTCALLBACKW && !IS_INTRESOURCE(out.lpszText))
			::lstrcpynW(out.lpszText, tool.text.c_str(), 80);
	}

	int Find(const TOOLINFOW &info) const
	{
		for(int i = 0; i < static_cast<int>(m_tools.size()); i++)
		{
			if(m_tools[i].hwnd == info.hwnd && m_tools[i].id == info.uId)
				return i;
		}
		return -1;
	}

	static HWND WindowOf(const Tool &tool) { return (tool.flags & TTF_IDISHWND) ? reinterpret_cast<HWND>(tool.id) : tool.hwnd; }

	// Указатель всё ещё над тем, что подсказка объясняет
	static bool Under(const Tool &tool)
	{
		const Win *target = W(WindowOf(tool));
		if(!target || !target->Shown())
			return false;
		const QPoint point = QCursor::pos() - target->Origin();
		return (tool.flags & TTF_IDISHWND) ? QRect(QPoint(), target->ClientSize()).contains(point) : tool.rect.contains(point);
	}

	LRESULT Tell(UINT code, UINT_PTR id)
	{
		NMHDR header{win.hwnd, id, code};
		Win *target = m_current >= 0 ? W(m_tools[m_current].hwnd) : win.owner;
		return target ? Send(target, WM_NOTIFY, id, reinterpret_cast<LPARAM>(&header)) : 0;
	}

	void Relay(const MSG &msg)
	{
		if(m_tracking)
			return;
		switch(msg.message)
		{
		case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_NCLBUTTONDOWN: case WM_KEYDOWN: case WM_SYSKEYDOWN:
			Hide();
			m_popped = true;
			return;
		case WM_MOUSEMOVE: case WM_NCMOUSEMOVE: break;
		default: return;
		}
		int found = -1;
		const QPoint point = Unpack(msg.lParam);
		for(int i = 0; i < static_cast<int>(m_tools.size()) && found < 0; i++)
		{
			const Tool &tool = m_tools[i];
			if(!(tool.flags & TTF_TRACK) && msg.hwnd == WindowOf(tool) && ((tool.flags & TTF_IDISHWND) || tool.rect.contains(point)))
				found = i;
		}
		const bool visible = win.Visible();
		if(found != m_current)
		{
			if(visible)
				m_last.start();
			Hide();
			m_current = found;
			m_popped = false;
		} else if(visible || m_popped || point == m_point)
		{
			return;
		}
		m_point = point;
		if(m_current < 0 || !m_active)
			return;
		// От одной кнопки к соседней подсказка переходит почти сразу
		const bool soon = m_last.isValid() && m_last.elapsed() < 600;
		QS_SetTimer(win.hwnd, ShowTimer, static_cast<UINT>(std::max(1, soon ? m_reshow : m_initial)), nullptr);
	}

	std::wstring TextOf(Tool &tool)
	{
		if(!tool.ask)
			return tool.text;
		Win *target = W(tool.hwnd);
		if(!target)
			return {};
		NMTTDISPINFOW info{};
		info.hdr = {win.hwnd, tool.id, static_cast<UINT>(TTN_GETDISPINFOW)};
		info.lpszText = info.szText;
		info.uFlags = tool.flags;
		info.lParam = tool.data;
		const HWND self = win.hwnd;
		Send(target, WM_NOTIFY, tool.id, reinterpret_cast<LPARAM>(&info));
		if(!W(self) || !info.lpszText)
			return {};
		Tool loaded;
		SetText(loaded, info.hinst, info.lpszText);
		return loaded.text;
	}

	void Show(int index)
	{
		const HWND self = win.hwnd;
		Win *owner = W(m_tools[index].hwnd);
		if(owner && !owner->Shown())
			return;
		m_shown = TextOf(m_tools[index]);
		if(!W(self) || index >= static_cast<int>(m_tools.size()))
			return;
		if(m_shown.empty())
		{
			Hide();
			return;
		}
		m_current = index;
		const Tool &tool = m_tools[index];
		const QSize size = Measure(tool);
		QRect rect(Place(tool, size), size);
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		::GetMonitorInfoW(::MonitorFromPoint({rect.x(), rect.y()}, MONITOR_DEFAULTTONEAREST), &monitor);
		const QRect screen = Q(monitor.rcMonitor);
		if(rect.right() > screen.right())
			rect.moveRight(screen.right());
		if(rect.x() < screen.x())
			rect.moveLeft(screen.x());
		if(rect.bottom() > screen.bottom())
			rect.moveBottom(((tool.flags & TTF_TRACK) ? rect.y() : QCursor::pos().y()) - Scale(4));
		QS_SetWindowPos(self, HWND_TOPMOST, rect.x(), rect.y(), rect.width(), rect.height(), SWP_NOACTIVATE);
		if(!W(self))
			return;
		Tell(TTN_SHOW, tool.id);
		if(!W(self))
			return;
		QS_SetWindowPos(self, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
		Refresh();
		if(!m_tracking)
		{
			QS_SetTimer(self, WatchTimer, 100, nullptr);
			if(m_autoPop > 0)
				QS_SetTimer(self, PopTimer, static_cast<UINT>(m_autoPop), nullptr);
		}
	}

	QPoint Place(const Tool &tool, QSize size) const
	{
		if(tool.flags & TTF_TRACK)
			return (tool.flags & TTF_ABSOLUTE) || !(win.style & TTS_BALLOON) ? m_track : m_track - QPoint(size.width() / 2, 0);
		// Под указателем, с учётом его собственной высоты
		return QCursor::pos() + QPoint(0, ::GetSystemMetrics(SM_CYCURSOR) * 2 / 3);
	}

	QSize Measure(const Tool &tool)
	{
		m_links = (tool.flags & TTF_PARSELINKS) && m_shown.find(L"<a") != std::wstring::npos;
		m_linkRect = m_closeRect = QRect();
		const int top = MarginY() + (m_title.empty() ? 0 : TextHeight() + Scale(6));
		QSize text;
		if(m_links)
		{
			SplitLinks(top);
			for(const Piece &piece : m_pieces)
				text = text.expandedTo(QSize(piece.rect.x() + piece.rect.width() - MarginX(), piece.rect.y() + piece.rect.height() - top));
		} else
		{
			text = LabelSize(font, m_shown, Flags(), m_width < 0 ? 0 : std::min(m_width, Scale(1600)));
			// Перевод строки в конце GDI не считает, а место под последнюю строку нужно
			text.rwidth() += 1;
		}
		if(!m_title.empty())
		{
			QFont bold = Font();
			bold.setBold(true);
			text.setWidth(std::max(text.width(), QFontMetrics(bold).horizontalAdvance(S(m_title)) + Scale(24)));
		}
		const QSize size(text.width() + 2 * MarginX(), top + text.height() + MarginY());
		if(win.style & TTS_CLOSE)
			m_closeRect = QRect(size.width() - Scale(20), Scale(3), Scale(16), Scale(16));
		return size;
	}

	void SplitLinks(int top)
	{
		m_pieces.clear();
		const QFontMetrics metrics(Font());
		const int height = TextHeight();
		int x = MarginX(), y = top;
		bool link = false;
		std::wstring word;
		const auto flush = [&]
		{
			if(word.empty())
				return;
			const int width = metrics.horizontalAdvance(S(word));
			m_pieces.push_back({word, link, QRect(x, y, width, height)});
			if(link)
				m_linkRect |= m_pieces.back().rect;
			x += width;
			word.clear();
		};
		for(size_t i = 0; i < m_shown.size(); i++)
		{
			const wchar_t c = m_shown[i];
			if(c == L'<')
			{
				const size_t end = m_shown.find(L'>', i);
				if(end != std::wstring::npos)
				{
					flush();
					link = m_shown[i + 1] != L'/';
					i = end;
					continue;
				}
			}
			if(c == L'\n')
			{
				flush();
				x = MarginX();
				y += height;
			} else if(c != L'\r')
			{
				word += c;
			}
		}
		flush();
	}

	void Hide(bool tell = true)
	{
		QS_KillTimer(win.hwnd, ShowTimer);
		QS_KillTimer(win.hwnd, PopTimer);
		QS_KillTimer(win.hwnd, WatchTimer);
		if(!win.Visible())
			return;
		QS_SetWindowPos(win.hwnd, nullptr, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW);
		if(tell && win.alive && m_current >= 0)
			Tell(TTN_POP, m_tools[m_current].id);
	}

	std::vector<Tool> m_tools;
	std::vector<Piece> m_pieces;
	std::wstring m_shown, m_title;
	HFONT m_ownFont = nullptr;
	int m_current = -1, m_width = -1, m_initial = 500, m_reshow = 100, m_autoPop = 5000;
	COLORREF m_back = CLR_DEFAULT, m_text = CLR_DEFAULT;
	QPoint m_track, m_point{-1, -1};
	QRect m_linkRect, m_closeRect;
	QElapsedTimer m_last;
	bool m_active = true, m_popped = false, m_tracking = false, m_links = false;
};

}  // namespace

void RegisterTips() { AddControl<Tip>(TOOLTIPS_CLASSW, CS_DBLCLKS | CS_SAVEBITS); }

}  // namespace qs
