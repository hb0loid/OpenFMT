/*
 * ctl_edit.cpp
 * ------------
 * Purpose: Text fields.
 * Notes  : Editing itself is done by Qt. Keys come as WM_KEYDOWN and WM_CHAR, so the program can take them first.
 *          In a multi-line field Windows counts a line end as two characters and Qt as one.
 * Authors: OpenFMT
 */

#include "draw.h"
#include "controls.h"

#include <QtGui/QTextBlock>
#include <QtGui/QTextDocument>
#include <QtGui/QTextDocumentFragment>
#include <QtGui/QTextDocumentFragment>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QStyleOption>

#include <algorithm>

namespace qs
{

namespace
{

class Edit;

class Line : public QLineEdit
{
public:
	Line(HWND wnd, Edit &edit, QWidget *parent) : QLineEdit(parent), m_wnd(wnd), m_edit(edit)
	{
		setFrame(false);
		setFocusPolicy(Qt::NoFocus);
		setContextMenuPolicy(Qt::PreventContextMenu);
		setMouseTracking(true);
		setDragEnabled(false);
		setAcceptDrops(false);
	}
	bool Native(QEvent *event) { return QLineEdit::event(event); }
	QPoint CursorPlace() const { return cursorRect().center(); }

protected:
	bool event(QEvent *event) override;

	// Qt на каждую перерисовку заново меряет буквы, а таких полей в окне бывает больше сотни.
	// Короткий текст без курсора и выделения рисуется сразу, на том же месте; остальное — как в Qt.
	void paintEvent(QPaintEvent *event) override
	{
		constexpr int SideMargin = 2, TopMargin = 1;  // отступы самого QLineEdit
		const QMargins margins = textMargins();
		const QRect place = rect().marginsRemoved(margins);
		const int width = place.width() - 2 * SideMargin;
		const Win *win = W(m_wnd);
		const bool simple = win && G().focus != win && !hasSelectedText() && echoMode() == Normal && !text().isEmpty()
			&& (alignment() & Qt::AlignHorizontal_Mask) == Qt::AlignLeft && (alignment() & Qt::AlignTop) && !text().isRightToLeft();
		const bool fits = simple && fontMetrics().horizontalAdvance(text()) < width;
		if(!fits || m_scrolled)
		{
			m_scrolled = !fits;
			return QLineEdit::paintEvent(event);
		}
		QPainter p(this);
		QStyleOptionFrame panel;
		initStyleOption(&panel);
		style()->drawPrimitive(QStyle::PE_PanelLineEdit, &panel, &p, this);
		p.setClipRect(place);
		p.setPen(palette().color(QPalette::Text));
		p.drawText(QPoint(place.x() + SideMargin, place.y() + TopMargin + fontMetrics().ascent()), text());
	}

private:
	HWND m_wnd;
	Edit &m_edit;
	bool m_scrolled = true;  // прошлый раз рисовал Qt и мог сдвинуть текст
};

class Sheet : public QPlainTextEdit
{
public:
	Sheet(HWND wnd, Edit &edit, QWidget *parent) : QPlainTextEdit(parent), m_wnd(wnd), m_edit(edit)
	{
		setFrameShape(QFrame::NoFrame);
		setFocusPolicy(Qt::NoFocus);
		setContextMenuPolicy(Qt::PreventContextMenu);
		setMouseTracking(true);
		setAcceptDrops(false);
		setTabChangesFocus(false);
		document()->setDocumentMargin(1);
		viewport()->setMouseTracking(true);
		viewport()->setFocusPolicy(Qt::NoFocus);
		viewport()->setAcceptDrops(false);
	}
	bool Native(QEvent *event) { return QPlainTextEdit::event(event); }
	void SetMargins(int left, int right, int inset)
	{
		document()->setDocumentMargin(inset);
		setViewportMargins(left, 0, right, 0);
	}
	bool NativeView(QEvent *event) { return QPlainTextEdit::viewportEvent(event); }
	QPoint Offset() const { return contentOffset().toPoint(); }

protected:
	bool event(QEvent *event) override;
	bool viewportEvent(QEvent *event) override;

private:
	HWND m_wnd;
	Edit &m_edit;
};

class Edit : public Control
{
public:
	using Control::Control;

	QWidget *MakeArea(QWidget *parent) override
	{
		if(win.style & ES_MULTILINE)
		{
			m_sheet = new Sheet(win.hwnd, *this, parent);
			m_sheet->setLineWrapMode((win.style & (ES_AUTOHSCROLL | WS_HSCROLL)) ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
			m_sheet->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			m_sheet->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			m_sheet->setUndoRedoEnabled(true);
			QObject::connect(m_sheet, &QPlainTextEdit::textChanged, m_sheet, [this] { Changed(); });
			QObject::connect(m_sheet->verticalScrollBar(), &QScrollBar::rangeChanged, m_sheet, [this] { SyncScroll(); });
			QObject::connect(m_sheet->verticalScrollBar(), &QScrollBar::valueChanged, m_sheet, [this] { SyncScroll(); });
			QObject::connect(m_sheet->horizontalScrollBar(), &QScrollBar::rangeChanged, m_sheet, [this] { SyncScroll(); });
			QObject::connect(m_sheet->horizontalScrollBar(), &QScrollBar::valueChanged, m_sheet, [this] { SyncScroll(); });
			// Полосами прокрутки ведает само окно
			win.style |= m_wantScroll = win.style & (WS_VSCROLL | WS_HSCROLL);
			m_area = m_sheet;
		} else
		{
			m_line = new Line(win.hwnd, *this, parent);
			QObject::connect(m_line, &QLineEdit::textChanged, m_line, [this] { Changed(); });
			m_area = m_line;
		}
		SetTextQuiet(win.text);
		ApplyStyle();
		m_area->setFont(Font());
		PlaceText();
		return m_area;
	}

	LRESULT Proc(UINT message, WPARAM wParam, LPARAM lParam) override
	{
		switch(message)
		{
		case WM_GETDLGCODE:
		{
			LRESULT code = DLGC_HASSETSEL | DLGC_WANTCHARS | DLGC_WANTARROWS;
			if(win.style & ES_MULTILINE)
			{
				// Все клавиши — тексту, кроме тех, которыми пользуются в диалоге: Tab, Esc и ненужный полю Enter
				const auto *msg = reinterpret_cast<const MSG *>(lParam);
				const bool dialogs = msg && msg->message == WM_KEYDOWN && (msg->wParam == VK_ESCAPE || (msg->wParam == VK_TAB && QS_GetKeyState(VK_CONTROL) >= 0) || (msg->wParam == VK_RETURN && !(win.style & ES_WANTRETURN)));
				if(!dialogs)
					code |= DLGC_WANTALLKEYS;
			}
			// Поле раскрытого списка: Esc и Enter закрывают список, а не диалог
			if(const auto *msg = reinterpret_cast<const MSG *>(lParam); msg && msg->message == WM_KEYDOWN && (msg->wParam == VK_ESCAPE || msg->wParam == VK_RETURN)
				&& InCombo(true))
				code |= DLGC_WANTMESSAGE;
			return code;
		}
		case WM_SETFONT:
			font = reinterpret_cast<HFONT>(wParam);
			if(m_area)
				m_area->setFont(Font());
			FontMargins(m_margin);
			PlaceText();
			return 0;
		case WM_SETTEXT:
		{
			const std::wstring text = lParam ? reinterpret_cast<LPCWSTR>(lParam) : L"";
			if(!m_area)
			{
				win.text = text;
				return TRUE;
			}
			const bool quiet = m_quiet || (win.style & ES_MULTILINE);
			SetTextQuiet(text);
			m_modified = false;
			if(!quiet)
			{
				Command(EN_UPDATE);
				if(win.alive)
					Command(EN_CHANGE);
			}
			return TRUE;
		}
		case WM_GETTEXT: return SendText(Text(), wParam, lParam);
		case WM_GETTEXTLENGTH: return static_cast<LRESULT>(Text().size());
		case WM_SETFOCUS:
			ShowCaret(true);
			Command(EN_SETFOCUS);
			if(win.outer != win.area)
				RefreshFrame(win);
			return 0;
		case WM_KILLFOCUS:
			ShowCaret(false);
			Command(EN_KILLFOCUS);
			if(win.alive && win.outer != win.area)
				RefreshFrame(win);
			return 0;
		case WM_KEYDOWN: case WM_SYSKEYDOWN:
			// Список, частью которого служит поле, листают и закрывают с клавиатуры и отсюда
			switch(wParam)
			{
			case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT: case VK_F4:
				if(InCombo(false))
					return QS_SendMessage(win.parent->hwnd, message, wParam, lParam);
				break;
			case VK_RETURN: case VK_ESCAPE:
				if(InCombo(true))
					return QS_SendMessage(win.parent->hwnd, message, wParam, lParam);
				break;
			}
			if(message == WM_SYSKEYDOWN)
				break;
			return Key(wParam), 0;
		case WM_CHAR: return Character(static_cast<wchar_t>(wParam)), 0;
		case WM_LBUTTONDOWN:
			if(G().focus != &win)
				QS_SetFocus(win.hwnd);
			if(win.alive)
				RunNative(win, message);
			return 0;
		case WM_LBUTTONUP: case WM_MOUSEMOVE: case WM_LBUTTONDBLCLK:
			RunNative(win, message);
			return 0;
		case WM_RBUTTONDOWN:
			if(G().focus != &win)
				QS_SetFocus(win.hwnd);
			return 0;
		case WM_CONTEXTMENU:
			ContextMenu(lParam);
			return 0;
		case WM_MOUSEWHEEL:
			if(m_sheet && m_sheet->verticalScrollBar()->maximum() > 0)
			{
				m_sheet->verticalScrollBar()->setValue(m_sheet->verticalScrollBar()->value() + WheelRows(win, wParam, 1));
				return 0;
			}
			break;
		case WM_VSCROLL: case WM_HSCROLL:
			if(m_sheet && !lParam)
			{
				const int bar = message == WM_VSCROLL ? SB_VERT : SB_HORZ;
				QScrollBar *own = message == WM_VSCROLL ? m_sheet->verticalScrollBar() : m_sheet->horizontalScrollBar();
				own->setValue(ScrollBy(win, bar, wParam, message == WM_VSCROLL ? 1 : 16, std::max(1, own->pageStep())));
			}
			return 0;
		case WM_CUT: Copy(); if(!ReadOnly()) Replace(L"", true); return 0;
		case WM_COPY: Copy(); return 0;
		case WM_PASTE:
			if(!ReadOnly())
				Insert(ClipboardText(win.hwnd));
			return 0;
		case WM_CLEAR: if(!ReadOnly()) Replace(L"", true); return 0;
		case WM_UNDO: case EM_UNDO:
			if(m_line)
				m_line->undo();
			else
				m_sheet->undo();
			return TRUE;
		case EM_CANUNDO: return m_line ? m_line->isUndoAvailable() : m_sheet->document()->isUndoAvailable();
		case EM_EMPTYUNDOBUFFER:
			if(m_sheet)
			{
				m_sheet->setUndoRedoEnabled(false);
				m_sheet->setUndoRedoEnabled(true);
			}
			return 0;
		case EM_GETMODIFY: return m_modified;
		case EM_SETMODIFY: m_modified = wParam != 0; return 0;
		case EM_SETREADONLY:
			win.style = wParam ? (win.style | ES_READONLY) : (win.style & ~ES_READONLY);
			ApplyStyle();
			return TRUE;
		case EM_SETLIMITTEXT: m_limit = wParam ? static_cast<size_t>(wParam) : 0x7FFFFFFE; return 0;
		case EM_GETLIMITTEXT: return static_cast<LRESULT>(m_limit);
		case EM_GETSEL:
		{
			const auto [from, to] = Selection();
			if(wParam)
				*reinterpret_cast<DWORD *>(wParam) = from;
			if(lParam)
				*reinterpret_cast<DWORD *>(lParam) = to;
			return MAKELRESULT(std::min(from, 0xFFFF), std::min(to, 0xFFFF));
		}
		case EM_SETSEL: Select(static_cast<int>(wParam), static_cast<int>(lParam)); return 0;
		case EM_REPLACESEL: Replace(lParam ? reinterpret_cast<LPCWSTR>(lParam) : L"", false); return 0;
		case EM_SCROLLCARET:
			if(m_sheet)
				m_sheet->ensureCursorVisible();
			return TRUE;
		case EM_SETPASSWORDCHAR:
			if(m_line)
				m_line->setEchoMode(wParam ? QLineEdit::Password : QLineEdit::Normal);
			return 0;
		case EM_SETMARGINS:
			int own[2];
			FontMargins(own);
			if(wParam & EC_LEFTMARGIN)
				m_margin[0] = LOWORD(lParam) == EC_USEFONTINFO ? own[0] : LOWORD(lParam);
			if(wParam & EC_RIGHTMARGIN)
				m_margin[1] = HIWORD(lParam) == EC_USEFONTINFO ? own[1] : HIWORD(lParam);
			PlaceText();
			return 0;
		case EM_GETMARGINS: return MAKELRESULT(m_margin[0], m_margin[1]);
		case EM_SETCUEBANNER:
			if(m_line)
				m_line->setPlaceholderText(S(reinterpret_cast<LPCWSTR>(lParam)));
			return TRUE;
		case EM_SETTABSTOPS:
			if(m_sheet)
			{
				const int units = wParam && lParam ? *reinterpret_cast<const int *>(lParam) : 32;
				m_sheet->setTabStopDistance(std::max(1, units) * QFontMetrics(Font()).averageCharWidth() / 4.0);
			}
			return TRUE;
		case EM_GETLINECOUNT: return m_sheet ? m_sheet->document()->blockCount() : 1;
		case EM_LINEINDEX:
		{
			if(!m_sheet)
				return 0;
			const int line = static_cast<int>(wParam) < 0 ? m_sheet->textCursor().blockNumber() : static_cast<int>(wParam);
			const QTextBlock block = m_sheet->document()->findBlockByNumber(line);
			return block.isValid() ? block.position() + line : -1;
		}
		case EM_LINEFROMCHAR:
		{
			if(!m_sheet)
				return 0;
			return m_sheet->document()->findBlock(static_cast<int>(wParam) < 0 ? m_sheet->textCursor().selectionStart() : FromWindows(static_cast<int>(wParam))).blockNumber();
		}
		case EM_LINELENGTH:
		{
			if(!m_sheet)
				return static_cast<LRESULT>(Text().size());
			const QTextBlock block = m_sheet->document()->findBlock(static_cast<int>(wParam) < 0 ? m_sheet->textCursor().position() : FromWindows(static_cast<int>(wParam)));
			return block.isValid() ? block.length() - 1 : 0;
		}
		case EM_GETLINE:
		{
			auto *out = reinterpret_cast<wchar_t *>(lParam);
			const size_t size = *reinterpret_cast<const WORD *>(out);
			const std::wstring line = m_sheet ? WS(m_sheet->document()->findBlockByNumber(static_cast<int>(wParam)).text()) : Text();
			const size_t length = std::min(size, line.size());
			std::copy_n(line.data(), length, out);
			if(length < size)
				out[length] = 0;
			return static_cast<LRESULT>(length);
		}
		case EM_GETFIRSTVISIBLELINE: return m_sheet ? m_sheet->verticalScrollBar()->value() : 0;
		case EM_LINESCROLL:
			if(m_sheet)
				m_sheet->verticalScrollBar()->setValue(m_sheet->verticalScrollBar()->value() + static_cast<int>(lParam));
			return m_sheet != nullptr;
		case EM_CHARFROMPOS:
		{
			const QPoint point = Unpack(lParam);
			if(m_line)
				return MAKELRESULT(m_line->cursorPositionAt(point), 0);
			const QTextCursor cursor = m_sheet->cursorForPosition(point);
			return MAKELRESULT(cursor.position() + cursor.blockNumber(), cursor.blockNumber());
		}
		case EM_POSFROMCHAR:
		{
			if(m_line)
				return MAKELRESULT(Inset() + m_margin[0] + LabelSize(font, Text().substr(0, std::min<size_t>(wParam, Text().size())), DT_SINGLELINE | DT_NOPREFIX).width(), Inset());
			QTextCursor cursor(m_sheet->document());
			cursor.setPosition(std::clamp(FromWindows(static_cast<int>(wParam)), 0, m_sheet->document()->characterCount() - 1));
			const QRect rect = m_sheet->cursorRect(cursor);
			return MAKELRESULT(static_cast<WORD>(rect.x()), static_cast<WORD>(rect.y()));
		}
		case EM_GETRECT: *reinterpret_cast<RECT *>(lParam) = R(Rect().adjusted(1, 1, -1, -1)); return 0;
		case EM_SETRECT: case EM_FMTLINES: return 0;
		case WM_THEMECHANGED: case WM_SYSCOLORCHANGE:
			UpdateColors();
			return 0;
		case WM_PAINT: return 0;
		}
		return Control::Proc(message, wParam, lParam);
	}

	void StyleChanged(DWORD) override { ApplyStyle(); }
	void EnabledChanged() override
	{
		UpdateColors();
		RefreshFrame(win);  // поля вокруг текста того же цвета
	}

	// Цвета спрашиваем у программы перед каждым рисованием: поле может сменить их в любой момент
	void UpdateColors()
	{
		if(!m_area || m_coloring)
			return;
		m_coloring = true;
		const bool plain = !win.Enabled() || ReadOnly();
		const GivenColors given = AskColors(win, plain ? WM_CTLCOLORSTATIC : WM_CTLCOLOREDIT);
		const Palette &c = Colors();
		QPalette palette = m_area->palette();
		const QColor text = win.Enabled() ? given.text : c.muted;
		// Без фокуса выделение не показывается, если программа не велела иначе
		const bool show = m_focused || (win.style & ES_NOHIDESEL);
		const QColor selection = show ? c.selection : given.back;
		const bool other = palette.color(QPalette::Base) != given.back;
		if(palette.color(QPalette::Text) != text || other || palette.color(QPalette::Highlight) != selection)
		{
			palette.setColor(QPalette::Text, text);
			palette.setColor(QPalette::WindowText, text);
			palette.setColor(QPalette::Base, given.back);
			palette.setColor(QPalette::Window, given.back);
			palette.setColor(QPalette::Highlight, selection);
			palette.setColor(QPalette::HighlightedText, show ? c.selectionText : text);
			palette.setColor(QPalette::PlaceholderText, c.muted);
			m_area->setPalette(palette);
			m_area->setAutoFillBackground(true);
			if(other)
				RefreshFrame(win);  // поля вокруг текста того же цвета
		}
		m_coloring = false;
	}

	void Resized() override { SyncScroll(); }
	QColor Backdrop() const override { return m_area ? m_area->palette().color(QPalette::Base) : QColor(); }

private:
	bool ReadOnly() const { return (win.style & ES_READONLY) != 0; }

	std::wstring Text() const
	{
		if(m_line)
			return WS(m_line->text());
		if(!m_sheet)
			return win.text;
		return WS(m_sheet->toPlainText().replace(QLatin1Char('\n'), QLatin1String("\r\n")));
	}

	void SetTextQuiet(const std::wstring &text)
	{
		m_setting = true;
		if(m_line)
		{
			// Однострочное поле кончается на переводе строки
			const size_t end = text.find_first_of(L"\r\n");
			m_line->setText(S(end == std::wstring::npos ? text : text.substr(0, end)));
			m_line->setCursorPosition(0);
		} else if(m_sheet)
		{
			m_sheet->setPlainText(S(text));
		}
		m_setting = false;
	}

	void Changed()
	{
		if(m_setting)
			return;
		const Depth depth;
		m_modified = true;
		Command(EN_UPDATE);
		if(win.alive)
			Command(EN_CHANGE);
	}

	// Поля оставляют место буквам, которые выступают за свою ширину: сколько — сказано в самом шрифте,
	// но не больше половины буквы. В слишком узком поле ввода их нет.
	void FontMargins(int (&margins)[2]) const
	{
		margins[0] = margins[1] = 0;
		const int letter = BaseWidth(font);
		const FontFace &face = FaceOf(font);
		for(int i = 0; i < 2 && face.family != QLatin1String("Microsoft Sans Serif"); i++)
			margins[i] = std::clamp(static_cast<int>(std::lround(-face.sides[i])), 0, letter / 2);
		if(win.client.width() - margins[0] - margins[1] < letter * 2)
			margins[0] = margins[1] = 0;
	}

	// Поле в рамке отступает от неё ещё на точку
	int Inset() const { return (win.style & WS_BORDER) || (win.exStyle & WS_EX_CLIENTEDGE) ? 1 : 0; }

	// Текст — на точку правее и ниже края вместе с полями, строка — по меркам GDI
	void PlaceText()
	{
		if(m_line)
			m_line->setTextMargins(m_margin[0] + Inset() - 2, LinesOf(m_line->font()).ascent - QFontMetrics(m_line->font()).ascent() + Inset() - 1, m_margin[1] + Inset() - 2, 0);
		else if(m_sheet)
			m_sheet->SetMargins(m_margin[0], m_margin[1], Inset());
	}

	void ApplyStyle()
	{
		if(m_line)
		{
			m_line->setAlignment(((win.style & ES_CENTER) ? Qt::AlignHCenter : (win.style & ES_RIGHT) ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop);
			m_line->setReadOnly(ReadOnly());
			m_line->setEchoMode((win.style & ES_PASSWORD) ? QLineEdit::Password : QLineEdit::Normal);
		} else if(m_sheet)
		{
			m_sheet->setReadOnly(ReadOnly());
		}
		UpdateColors();
	}

	void SyncScroll()
	{
		if(!m_sheet || m_syncing || !win.area)
			return;
		m_syncing = true;
		const auto sync = [this](int bar, const QScrollBar *own, int page)
		{
			ScrollState &state = win.scroll[bar];
			state.low = 0;
			state.high = own->maximum() + page - 1;
			state.page = static_cast<UINT>(page);
			state.pos = own->value();
			state.enabled = own->maximum() > 0;
			if(state.bar)
				Repaint(state.bar, state.bar->rect());
		};
		if(m_wantScroll & WS_VSCROLL)
			sync(SB_VERT, m_sheet->verticalScrollBar(), std::max(1, m_sheet->verticalScrollBar()->pageStep()));
		if(m_wantScroll & WS_HSCROLL)
			sync(SB_HORZ, m_sheet->horizontalScrollBar(), std::max(1, m_sheet->horizontalScrollBar()->pageStep()));
		m_syncing = false;
	}

	int FromWindows(int position) const
	{
		if(!m_sheet || position <= 0)
			return position;
		// Каждый конец строки до этого места — лишний символ
		const QTextDocument *document = m_sheet->document();
		int low = 0, high = document->blockCount() - 1;
		while(low < high)
		{
			const int middle = (low + high + 1) / 2;
			if(document->findBlockByNumber(middle).position() + middle <= position)
				low = middle;
			else
				high = middle - 1;
		}
		return std::min(position - low, document->characterCount() - 1);
	}

	int ToWindows(int position) const { return m_sheet ? position + m_sheet->document()->findBlock(position).blockNumber() : position; }

	std::pair<int, int> Selection() const
	{
		if(m_line)
			return m_line->hasSelectedText() ? std::pair<int, int>(m_line->selectionStart(), m_line->selectionEnd()) : std::pair<int, int>(m_line->cursorPosition(), m_line->cursorPosition());
		if(!m_sheet)
			return {0, 0};
		const QTextCursor cursor = m_sheet->textCursor();
		return {ToWindows(cursor.selectionStart()), ToWindows(cursor.selectionEnd())};
	}

	void Select(int from, int to)
	{
		if(!m_area)
			return;
		if(m_line)
		{
			const int length = static_cast<int>(m_line->text().size());
			if(from < 0)
			{
				m_line->deselect();
				return;
			}
			from = std::min(from, length);
			to = to < 0 ? length : std::min(to, length);
			if(from == to)
			{
				m_line->deselect();
				m_line->setCursorPosition(from);
			} else
			{
				m_line->setSelection(from, to - from);
			}
			return;
		}
		QTextCursor cursor = m_sheet->textCursor();
		if(from < 0)
		{
			cursor.clearSelection();
		} else
		{
			const int length = m_sheet->document()->characterCount() - 1;
			cursor.setPosition(std::min(FromWindows(from), length));
			cursor.setPosition(to < 0 ? length : std::min(FromWindows(to), length), QTextCursor::KeepAnchor);
		}
		m_sheet->setTextCursor(cursor);
	}

	std::wstring Allowed(std::wstring text) const
	{
		if(win.style & ES_UPPERCASE)
			::CharUpperBuffW(text.data(), static_cast<DWORD>(text.size()));
		if(win.style & ES_LOWERCASE)
			::CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
		return text;
	}

	void Replace(const std::wstring &text, bool user)
	{
		if(user && ReadOnly())
			return;
		if(m_line)
		{
			const size_t end = text.find_first_of(L"\r\n");
			m_line->insert(S(Allowed(end == std::wstring::npos ? text : text.substr(0, end))));
		} else if(m_sheet)
		{
			QTextCursor cursor = m_sheet->textCursor();
			cursor.insertText(S(Allowed(text)).replace(QLatin1String("\r\n"), QLatin1String("\n")));
			m_sheet->setTextCursor(cursor);
		}
	}

	// Ввод и вставка: с пределом длины и только цифры, где это задано
	void Insert(std::wstring text)
	{
		if(ReadOnly() || text.empty())
			return;
		if((win.style & ES_NUMBER) && std::any_of(text.begin(), text.end(), [](wchar_t c) { return c < L'0' || c > L'9'; }))
		{
			Beep();
			return;
		}
		const auto [from, to] = Selection();
		const size_t length = Text().size() - (to - from);
		if(length >= m_limit)
		{
			Command(EN_MAXTEXT);
			if(to == from)
				return;
			text.clear();
		} else if(length + text.size() > m_limit)
		{
			text.resize(m_limit - length);
			Command(EN_MAXTEXT);
			if(!win.alive)
				return;
		}
		Replace(text, true);
	}

	void Copy() const
	{
		if(m_line && m_line->hasSelectedText() && m_line->echoMode() == QLineEdit::Normal)
			SetClipboardText(win.hwnd, WS(m_line->selectedText()));
		else if(m_sheet && m_sheet->textCursor().hasSelection())
			SetClipboardText(win.hwnd, WS(m_sheet->textCursor().selection().toPlainText().replace(QLatin1Char('\n'), QLatin1String("\r\n"))));
	}

	static Qt::KeyboardModifiers Modifiers()
	{
		Qt::KeyboardModifiers modifiers;
		if(QS_GetKeyState(VK_SHIFT) < 0) modifiers |= Qt::ShiftModifier;
		if(QS_GetKeyState(VK_CONTROL) < 0) modifiers |= Qt::ControlModifier;
		if(QS_GetKeyState(VK_MENU) < 0) modifiers |= Qt::AltModifier;
		return modifiers;
	}

	void Native(QEvent &event)
	{
		if(m_line)
			m_line->Native(&event);
		else if(m_sheet)
			m_sheet->Native(&event);
	}

	bool InCombo(bool dropped) const
	{
		return win.parent && ClassIs(win.parent, WC_COMBOBOXW) && (!dropped || QS_SendMessage(win.parent->hwnd, CB_GETDROPPEDSTATE, 0, 0));
	}

	void Key(WPARAM key)
	{
		if(!m_area)
			return;
		int code = 0;
		switch(key)
		{
		case VK_LEFT: code = Qt::Key_Left; break;
		case VK_RIGHT: code = Qt::Key_Right; break;
		case VK_UP: code = Qt::Key_Up; break;
		case VK_DOWN: code = Qt::Key_Down; break;
		case VK_HOME: code = Qt::Key_Home; break;
		case VK_END: code = Qt::Key_End; break;
		case VK_PRIOR: code = Qt::Key_PageUp; break;
		case VK_NEXT: code = Qt::Key_PageDown; break;
		case VK_DELETE: code = Qt::Key_Delete; break;
		case VK_INSERT:
			if(QS_GetKeyState(VK_SHIFT) < 0)
				QS_SendMessage(win.hwnd, WM_PASTE, 0, 0);
			else if(QS_GetKeyState(VK_CONTROL) < 0)
				QS_SendMessage(win.hwnd, WM_COPY, 0, 0);
			return;
		default: return;
		}
		if(m_line && (code == Qt::Key_Up || code == Qt::Key_Down))
			code = code == Qt::Key_Up ? Qt::Key_Left : Qt::Key_Right;
		if(code == Qt::Key_Delete && ReadOnly())
			return;
		const Qt::KeyboardModifiers modifiers = Modifiers();
		if(code == Qt::Key_Delete && (modifiers & Qt::ShiftModifier))
		{
			QS_SendMessage(win.hwnd, WM_CUT, 0, 0);
			return;
		}
		QKeyEvent event(QEvent::KeyPress, code, modifiers);
		Native(event);
	}

	void Character(wchar_t c)
	{
		switch(c)
		{
		case 1: Select(0, -1); return;               // Ctrl+A
		case 3: QS_SendMessage(win.hwnd, WM_COPY, 0, 0); return;
		case 22: QS_SendMessage(win.hwnd, WM_PASTE, 0, 0); return;
		case 24: QS_SendMessage(win.hwnd, WM_CUT, 0, 0); return;
		case 26: QS_SendMessage(win.hwnd, WM_UNDO, 0, 0); return;
		case 25:
			if(m_line)
				m_line->redo();
			else if(m_sheet)
				m_sheet->redo();
			return;
		case L'\b': case 127:
		{
			if(ReadOnly())
				return;
			QKeyEvent event(QEvent::KeyPress, Qt::Key_Backspace, c == 127 ? Qt::ControlModifier : Qt::NoModifier);
			Native(event);
			return;
		}
		case L'\r': case L'\n':
			if(m_sheet)
				Insert(L"\n");
			return;
		case L'\t':
			if(m_sheet)
				Insert(L"\t");
			return;
		}
		if(c < L' ')
			return;
		Insert(std::wstring(1, c));
	}

	// Каретку Qt показывает только у виджета с фокусом
	void ShowCaret(bool show)
	{
		if(!m_area)
			return;
		// Причина «активация окна»: иначе Qt снимет выделение
		QFocusEvent event(show ? QEvent::FocusIn : QEvent::FocusOut, Qt::ActiveWindowFocusReason);
		Native(event);
		m_focused = show;
		UpdateColors();
	}

	void ContextMenu(LPARAM lParam)
	{
		if(G().focus != &win)
			QS_SetFocus(win.hwnd);
		const HMENU menu = ::CreatePopupMenu();
		const auto [from, to] = Selection();
		const bool selected = from != to, editable = !ReadOnly();
		const bool russian = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_RUSSIAN;
		const auto add = [&](UINT id, const wchar_t *english, const wchar_t *own, bool enabled) { ::AppendMenuW(menu, MF_STRING | (enabled ? 0 : MF_GRAYED), id, russian ? own : english); };
		add(1, L"&Undo\tCtrl+Z", L"&Отменить\tCtrl+Z", editable && Proc(EM_CANUNDO, 0, 0));
		::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
		add(2, L"Cu&t\tCtrl+X", L"&Вырезать\tCtrl+X", editable && selected);
		add(3, L"&Copy\tCtrl+C", L"&Копировать\tCtrl+C", selected);
		add(4, L"&Paste\tCtrl+V", L"Вст&авить\tCtrl+V", editable && QS_IsClipboardFormatAvailable(CF_UNICODETEXT));
		add(5, L"&Delete", L"&Удалить", editable && selected);
		::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
		add(6, L"Select &All\tCtrl+A", L"В&ыделить всё\tCtrl+A", !Text().empty());
		QPoint point = Unpack(lParam);
		if(lParam == -1)
			point = win.Origin() + Rect().center();
		const HWND wnd = win.hwnd;
		const UINT chosen = static_cast<UINT>(QS_TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, point.x(), point.y(), wnd, nullptr));
		::DestroyMenu(menu);
		if(!W(wnd))
			return;
		static constexpr UINT messages[] = {WM_UNDO, WM_CUT, WM_COPY, WM_PASTE, WM_CLEAR};
		if(chosen >= 1 && chosen <= 5)
			QS_SendMessage(wnd, messages[chosen - 1], 0, 0);
		else if(chosen == 6)
			Select(0, -1);
	}

	Line *m_line = nullptr;
	Sheet *m_sheet = nullptr;
	QWidget *m_area = nullptr;
	size_t m_limit = 30000;
	int m_margin[2] = {};
	bool m_focused = false;
	DWORD m_wantScroll = 0;
	bool m_modified = false, m_setting = false, m_quiet = false, m_coloring = false, m_syncing = false;
};

bool Line::event(QEvent *event)
{
	Win *win = W(m_wnd);
	if(win && event->type() == QEvent::Paint)
		m_edit.UpdateColors();
	if(event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
		return true;  // фокус ведёт слой, каретку включает ShowCaret
	return HandleEvent(win, this, event, [this](QEvent *e) { return QLineEdit::event(e); });
}

bool Sheet::event(QEvent *event)
{
	Win *win = W(m_wnd);
	if(event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
		return true;
	return HandleEvent(win, this, event, [this](QEvent *e) { return QPlainTextEdit::event(e); });
}

bool Sheet::viewportEvent(QEvent *event)
{
	Win *win = W(m_wnd);
	switch(event->type())
	{
	case QEvent::Paint:
		if(win)
			m_edit.UpdateColors();
		break;
	case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseButtonDblClick: case QEvent::MouseMove: case QEvent::Wheel: case QEvent::ContextMenu:
		return HandleEvent(win, viewport(), event, [this](QEvent *e) { return QPlainTextEdit::viewportEvent(e); });
	default: break;
	}
	return QPlainTextEdit::viewportEvent(event);
}

}  // namespace

void RegisterEdits() { AddControl<Edit>(WC_EDITW, CS_DBLCLKS, QS_LoadCursor(nullptr, IDC_IBEAM)); }

}  // namespace qs
