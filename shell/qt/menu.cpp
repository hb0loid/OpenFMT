/*
 * menu.cpp
 * --------
 * Purpose: Menus. The program keeps its HMENU; Qt shows what is in it at the moment of opening.
 * Authors: OpenFMT
 */

#include "qs.h"
#include "theme.h"
#include "widgets.h"

#include <QtGui/QActionGroup>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/private/qmenubar_p.h>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QToolButton>

#include <algorithm>
#include <array>

namespace qs
{

namespace
{

// Кто получит команду и извещения этого меню
struct Session
{
	HWND wnd = nullptr;
	UINT flags = 0;
	UINT_PTR chosen = 0;
	bool any = false;
	int back = -1;  // пункт строки меню, к которому вернул Esc
};

// Картинки пунктов: меню Windows чужой битмап не принимает, поэтому в данных пункта — номер картинки отсюда
constexpr ULONG_PTR PictureMark = 0x51500000;
std::array<QImage, 256> pictures;
size_t pictureCount = 0;

const QImage *PictureOf(const MENUITEMINFOW &info)
{
	const ULONG_PTR index = info.dwItemData - PictureMark;
	return (info.fType & MFT_OWNERDRAW) || index >= pictures.size() || pictures[index].isNull() ? nullptr : &pictures[index];
}

using DrawItem = std::function<void(QPainter *, const QRect &, bool)>;

class Popup : public QMenu
{
public:
	Popup(HMENU handle, std::shared_ptr<Session> session, int position, bool system, QWidget *parent)
		: QMenu(parent), m_handle(handle), m_session(std::move(session)), m_position(position), m_system(system)
	{
		setProperty("qsMenu", static_cast<qulonglong>(reinterpret_cast<UINT_PTR>(handle)));
		setFont(FontOf(FontFor(SystemFont::Menu)));
		QObject::connect(this, &QMenu::aboutToShow, this, [this] { Fill(); });
		QObject::connect(this, &QMenu::aboutToHide, this, [this]
		{
			if(std::exchange(m_open, false) && !(m_session->flags & TPM_NONOTIFY))
				QS_SendMessage(m_session->wnd, WM_UNINITMENUPOPUP, reinterpret_cast<WPARAM>(m_handle), 0);
		});
		QObject::connect(this, &QMenu::hovered, this, [this](QAction *action) { Hover(action); });
		QObject::connect(this, &QMenu::triggered, this, [this](QAction *action)
		{
			// Сигнал приходит и от вложенных меню; команду отдаёт только то, где пункт лежит
			if(!actions().contains(action))
				return;
			m_session->any = true;
			m_session->chosen = static_cast<UINT_PTR>(action->property("qsId").toULongLong());
		});
	}
	~Popup() override { m_draw.clear(); }

	void Fill()
	{
		const Depth depth;
		if(!(m_session->flags & TPM_NONOTIFY))
			QS_SendMessage(m_session->wnd, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(m_handle), MAKELPARAM(m_position, m_system ? TRUE : FALSE));
		m_open = true;
		Build();
	}

	void Build()
	{
		clear();
		qDeleteAll(findChildren<QMenu *>(Qt::FindDirectChildrenOnly));
		m_draw.clear();
		int iconWidth = 0;
		const int count = ::GetMenuItemCount(m_handle);
		for(int i = 0; i < count; i++)
		{
			wchar_t text[512]{};
			MENUITEMINFOW info{sizeof(info)};
			info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_BITMAP | MIIM_DATA | MIIM_CHECKMARKS;
			info.dwTypeData = text;
			info.cch = static_cast<UINT>(std::size(text));
			if(!::GetMenuItemInfoW(m_handle, i, TRUE, &info))
				continue;
			if((info.fType & (MFT_MENUBREAK | MFT_MENUBARBREAK)) && i > 0 && !(info.fType & MFT_SEPARATOR) && !actions().isEmpty() && !actions().back()->isSeparator())
				addSeparator();
			if(info.fType & MFT_SEPARATOR)
			{
				addSeparator();
				continue;
			}
			const bool enabled = !(info.fState & (MFS_DISABLED | MFS_GRAYED));
			QAction *action = nullptr;
			if(info.hSubMenu)
			{
				auto *sub = new Popup(info.hSubMenu, m_session, i, false, this);
				sub->setTitle(S(text));
				action = addMenu(sub);
			} else
			{
				action = addAction(S(text));
			}
			action->setEnabled(enabled);
			action->setProperty("qsId", static_cast<qulonglong>(info.wID));
			action->setProperty("qsPos", i);
			if(info.fState & MFS_CHECKED)
			{
				action->setCheckable(true);
				action->setChecked(true);
				if(info.fType & MFT_RADIOCHECK)
					(new QActionGroup(action))->addAction(action);
			}
			if(info.fState & MFS_DEFAULT)
			{
				QFont bold = font();
				bold.setBold(true);
				action->setFont(bold);
			}
			HBITMAP picture = info.hbmpItem;
			if(!picture)
				picture = (info.fState & MFS_CHECKED) ? info.hbmpChecked : info.hbmpUnchecked;
			// Значения до 11 — заготовки Windows (HBMMENU_…), своей картинки у них нет
			if(picture && reinterpret_cast<UINT_PTR>(picture) > 11)
				action->setIcon(QIcon(QPixmap::fromImage(ImageOf(picture))));
			if(const QImage *own = PictureOf(info))
			{
				action->setIcon(QIcon(QPixmap::fromImage(*own)));
				iconWidth = std::max(iconWidth, own->width());
				setProperty("qsIconWidth", iconWidth);
			}
			if(info.fType & MFT_OWNERDRAW)
				OwnerDraw(*action, info);
		}
	}

protected:
	// Esc в меню, раскрытом из строки, возвращает в строку, а не закрывает всё сразу
	void keyPressEvent(QKeyEvent *event) override
	{
		if(event->key() == Qt::Key_Escape && qobject_cast<QMenuBar *>(parentWidget()))
		{
			m_session->back = m_position;
			close();
			return;
		}
		QMenu::keyPressEvent(event);
	}

	// Размер пункта, который рисует программа, называет она сама; остальное — стиль
	void initStyleOption(QStyleOptionMenuItem *option, const QAction *action) const override
	{
		QMenu::initStyleOption(option, action);
		if(const QVariant size = action->property("qsSize"); size.isValid())
			option->text = QString::fromLatin1("\x01%1,%2").arg(size.toSize().width()).arg(size.toSize().height());
	}

private:
	void OwnerDraw(QAction &action, const MENUITEMINFOW &info)
	{
		MEASUREITEMSTRUCT measure{};
		measure.CtlType = ODT_MENU;
		measure.itemID = info.wID;
		measure.itemData = info.dwItemData;
		QS_SendMessage(m_session->wnd, WM_MEASUREITEM, 0, reinterpret_cast<LPARAM>(&measure));
		const UINT id = info.wID, state = info.fState;
		const ULONG_PTR data = info.dwItemData;
		const HMENU handle = m_handle;
		const auto session = m_session;
		auto draw = std::make_unique<DrawItem>([=](QPainter *p, const QRect &rect, bool selected)
		{
			ScratchDC scratch(rect.size());
			RECT area{0, 0, rect.width(), rect.height()};
			QS_FillRect(scratch.dc, &area, qsGetSysColorBrush(COLOR_MENU));
			DRAWITEMSTRUCT item{};
			item.CtlType = ODT_MENU;
			item.itemID = id;
			item.itemAction = ODA_DRAWENTIRE;
			item.itemState = (selected ? ODS_SELECTED : 0) | ((state & MFS_CHECKED) ? ODS_CHECKED : 0) | ((state & (MFS_DISABLED | MFS_GRAYED)) ? (ODS_DISABLED | ODS_GRAYED) : 0);
			item.hwndItem = reinterpret_cast<HWND>(handle);
			item.hDC = scratch.dc;
			item.rcItem = area;
			item.itemData = data;
			const HGDIOBJ old = QS_SelectObject(scratch.dc, FontFor(SystemFont::Menu));
			QS_SendMessage(session->wnd, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&item));
			QS_SelectObject(scratch.dc, old);
			QS_GdiFlush();
			Blit(*p, rect.topLeft(), scratch.image, scratch.image.rect());
		});
		action.setProperty("qsDraw", QVariant::fromValue(static_cast<void *>(draw.get())));
		action.setProperty("qsSize", QSize(static_cast<int>(measure.itemWidth) + Metric(SM_CXMENUCHECK), static_cast<int>(measure.itemHeight)));
		m_draw.push_back(std::move(draw));
	}

	void Hover(QAction *action)
	{
		if(!actions().contains(action) || (m_session->flags & TPM_NONOTIFY))
			return;
		const int position = action->property("qsPos").toInt();
		UINT flags = MF_HILITE | (action->isEnabled() ? 0 : MF_GRAYED) | (action->isChecked() ? MF_CHECKED : 0);
		if(action->menu())
			flags |= MF_POPUP;
		QS_SendMessage(m_session->wnd, WM_MENUSELECT, MAKEWPARAM(action->menu() ? position : action->property("qsId").toUInt(), flags), reinterpret_cast<LPARAM>(m_handle));
	}

	HMENU m_handle;
	std::shared_ptr<Session> m_session;
	int m_position;
	bool m_system, m_open = false;
	std::vector<std::unique_ptr<DrawItem>> m_draw;
};

int menuDepth = 0;

void BeginLoop(HWND wnd, bool popup)
{
	if(menuDepth++ == 0)
		QS_SendMessage(wnd, WM_ENTERMENULOOP, popup, 0);
}

void EndLoop(HWND wnd, bool popup)
{
	if(--menuDepth == 0)
	{
		QS_SendMessage(wnd, WM_MENUSELECT, MAKEWPARAM(0, 0xFFFF), 0);
		QS_SendMessage(wnd, WM_EXITMENULOOP, popup, 0);
	}
}

// Меню окна песни; подписи — на языке системы, из меню настоящего окна
void ShowSystemMenu(HWND child, QPoint place)
{
	Win *win = W(child);
	if(!win)
		return;
	const HMENU source = ::GetSystemMenu(QS_NativeWindow(win->Top()->hwnd), FALSE), menu = ::CreatePopupMenu();
	const bool zoomed = (win->style & WS_MAXIMIZE) != 0, minimized = (win->style & WS_MINIMIZE) != 0;
	const std::pair<UINT, const wchar_t *> entries[] = {{SC_RESTORE, L"&Restore"}, {SC_MINIMIZE, L"Mi&nimize"}, {SC_MAXIMIZE, L"Ma&ximize"}, {0, nullptr}, {SC_CLOSE, L"&Close"}};
	for(const auto &[command, fallback] : entries)
	{
		if(!command)
		{
			::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
			continue;
		}
		wchar_t text[128]{};
		::GetMenuStringW(source, command, text, static_cast<int>(std::size(text)), MF_BYCOMMAND);
		std::wstring label = *text ? text : fallback;  // в Linux такого меню у системы нет
		if(command == SC_CLOSE)
			label = label.substr(0, label.find(L'\t')) + L"\tCtrl+F4";
		const bool off = (command == SC_RESTORE && !zoomed && !minimized) || (command == SC_MAXIMIZE && zoomed) || (command == SC_MINIMIZE && minimized);
		::AppendMenuW(menu, MF_STRING | (off ? MF_GRAYED : 0), command, label.c_str());
	}
	const UINT chosen = static_cast<UINT>(QS_TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY, place.x(), place.y(), win->Top()->hwnd, nullptr));
	::DestroyMenu(menu);
	if(chosen && W(child))
		QS_PostMessage(child, WM_SYSCOMMAND, chosen, 0);
}

/////////////////////////////////////////////////////////////////////////////
// Menu bar

HWND menuMode = nullptr;  // чья строка меню ждёт выбора с клавиатуры

class MenuBar : public QMenuBar
{
public:
	~MenuBar() override
	{
		if(menuMode == m_wnd)
			menuMode = nullptr;
		if(m_open)
			menuDepth--;
	}

	MenuBar(Win &win, QWidget *parent) : QMenuBar(parent), m_wnd(win.hwnd)
	{
		setNativeMenuBar(false);
		setAutoFillBackground(false);
		setFocusPolicy(Qt::NoFocus);
	}

	void Build()
	{
		Win *win = W(m_wnd);
		if(!win)
			return;
		clear();
		setFont(FontOf(FontFor(SystemFont::Menu)));
		qDeleteAll(findChildren<QMenu *>(Qt::FindDirectChildrenOnly));
		const int count = win->menu ? ::GetMenuItemCount(win->menu) : 0;
		const auto session = std::make_shared<Session>();
		session->wnd = m_wnd;
		bool buttons = false;
		for(int i = 0; i < count; i++)
		{
			wchar_t text[256]{};
			MENUITEMINFOW info{sizeof(info)};
			info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_BITMAP;
			info.dwTypeData = text;
			info.cch = static_cast<UINT>(std::size(text));
			if(!::GetMenuItemInfoW(win->menu, i, TRUE, &info))
				continue;
			// Значок и кнопки развёрнутого окна песни — отдельно. У пункта с подменю вместо номера стоит адрес меню
			if((!info.hSubMenu && (info.wID & 0xF000) == 0xF000) || (!text[0] && info.hSubMenu))
			{
				buttons = true;
				continue;
			}
			QAction *action = nullptr;
			if(info.hSubMenu)
			{
				auto *popup = new Popup(info.hSubMenu, session, i, false, this);
				popup->setTitle(S(text));
				action = addMenu(popup);
				QObject::connect(popup, &QMenu::aboutToShow, this, [this] { Opened(); });
				QObject::connect(popup, &QMenu::aboutToHide, this, [this] { QTimer::singleShot(0, this, [this] { Closed(); }); });
			} else
			{
				action = addAction(S(text));
				QObject::connect(action, &QAction::triggered, this, [this, id = info.wID] { QS_PostMessage(m_wnd, WM_COMMAND, id, 0); });
			}
			action->setEnabled(!(info.fState & (MFS_DISABLED | MFS_GRAYED)));
			action->setProperty("qsPos", i);
		}
		m_session = session;
		ShowButtons(buttons);
		Wrap();
	}

	int heightForWidth(int width) const override
	{
		int rows = 1;
		Rows(width, rows);
		return Metric(SM_CYMENU) + (rows - 1) * Metric(SM_CYMENUSIZE);
	}

	bool Key(wchar_t letter)
	{
		if(!letter)
			return Enter(Next(-1, 1));
		for(QAction *action : actions())
		{
			const wchar_t mnemonic = MnemonicOf(WS(action->text()));
			if(!mnemonic || !action->isEnabled())
				continue;
			if(mnemonic == Upper(letter) || SameKey(mnemonic, letter))
			{
				Choose(action);
				return true;
			}
		}
		return false;
	}

	// Режим выбора: пункт подсвечен, но ничего не раскрыто (Alt, F10, первый Esc)
	void KeyInMode(UINT key, const QString &text)
	{
		switch(key)
		{
		case VK_ESCAPE: case VK_MENU: case VK_F10: Leave(); break;
		case VK_LEFT: Enter(Next(m_current, -1)); break;
		case VK_RIGHT: Enter(Next(m_current, 1)); break;
		case VK_UP: case VK_DOWN: case VK_RETURN: Choose(actions().value(m_current)); break;
		default:
			if(!text.isEmpty() && text[0].isPrint() && !Key(static_cast<wchar_t>(text[0].unicode())))
				Beep();
			break;
		}
	}

	bool Enter(int index)
	{
		if(index < 0 || index >= actions().size())
			return false;
		m_current = index;
		menuMode = m_wnd;
		SetCues(true);
		if(!std::exchange(m_open, true))
		{
			m_session->any = false;
			BeginLoop(m_wnd, false);
		}
		update();
		if(const Win *win = W(m_wnd))
			QS_SendMessage(m_wnd, WM_MENUSELECT, MAKEWPARAM(actions()[index]->property("qsPos").toInt(), MF_HILITE | (actions()[index]->menu() ? MF_POPUP : 0)), reinterpret_cast<LPARAM>(win->menu));
		return true;
	}

	void Leave()
	{
		Calm();
		SetCues(false);
		if(std::exchange(m_open, false))
			EndLoop(m_wnd, false);
	}

protected:
	void initStyleOption(QStyleOptionMenuItem *option, const QAction *action) const override
	{
		QMenuBar::initStyleOption(option, action);
		if(m_current >= 0 && action == actions().value(m_current))
			option->state |= QStyle::State_Selected;
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if(menuMode == m_wnd)
			Leave();
		else
			LeaveMenuMode();
		QMenuBar::mousePressEvent(event);
	}

	void paintEvent(QPaintEvent *event) override
	{
		Wrap();
		{
			QPainter p(this);
			p.fillRect(event->rect(), SysColor(COLOR_MENUBAR));
		}
		QMenuBar::paintEvent(event);
	}

	void resizeEvent(QResizeEvent *event) override
	{
		QMenuBar::resizeEvent(event);
		Wrap();
	}

private:
	QMenuBarPrivate *Data() const { return static_cast<QMenuBarPrivate *>(QObjectPrivate::get(const_cast<MenuBar *>(this))); }

	// Пункты, которым не хватило ширины, Windows переносит на следующую строку, а Qt прячет за стрелку
	QList<QRect> Rows(int width, int &rows) const
	{
		QMenuBarPrivate *data = Data();
		actionGeometry(actions().value(0));  // заодно Qt пересчитает все места
		QList<QRect> rects = data->actionRects;
		const int step = Metric(SM_CYMENUSIZE);
		int x = -1;
		rows = 1;
		bool first = true;
		for(QRect &rect : rects)
		{
			if(rect.isNull())
				continue;
			if(x < 0)
				x = rect.left();  // место после значка песни
			if(!first && x + rect.width() > width)
			{
				rows++;
				x = 0;
			}
			rect.moveTo(x, (rows - 1) * step);
			x += rect.width();
			first = false;
		}
		// Кнопки развёрнутого окна песни идут за последним пунктом, но прижаты вправо
		if(m_buttons && !first && x + m_buttons->sizeHint().width() > width)
			rows++;
		return rects;
	}

	void Wrap()
	{
		int rows = 1;
		const QList<QRect> rects = Rows(width(), rows);
		QMenuBarPrivate *data = Data();
		data->hiddenActions.clear();
		if(QWidget *arrow = findChild<QWidget *>("qt_menubar_ext_button", Qt::FindDirectChildrenOnly))
			arrow->hide();
		if(m_icon)
			m_icon->move(m_icon->x(), 0);
		if(m_buttons)
			m_buttons->move(m_buttons->x(), (rows - 1) * Metric(SM_CYMENUSIZE));
		if(rects == data->actionRects)
			return;
		data->actionRects = rects;
		update();
	}

	static wchar_t Upper(wchar_t c) { return static_cast<wchar_t>(reinterpret_cast<UINT_PTR>(::CharUpperW(reinterpret_cast<LPWSTR>(static_cast<UINT_PTR>(c))))); }
	static bool SameKey(wchar_t mnemonic, wchar_t typed)
	{
		const SHORT key = ::VkKeyScanW(typed);
		static const HKL english = ::LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL | KLF_SUBSTITUTE_OK);
		return key != -1 && ::MapVirtualKeyExW(LOBYTE(key), MAPVK_VK_TO_CHAR, english) == static_cast<UINT>(mnemonic);
	}

	int Next(int from, int step) const
	{
		const int count = static_cast<int>(actions().size());
		for(int i = 1; i <= count; i++)
		{
			const int index = ((from < 0 && step > 0 ? -1 : from) + step * i + count * (i + 1)) % count;
			if(actions()[index]->isEnabled())
				return index;
		}
		return -1;
	}

	void Calm()
	{
		m_current = -1;
		if(menuMode == m_wnd)
			menuMode = nullptr;
		update();
	}

	void Choose(QAction *action)
	{
		if(!action)
			return;
		if(!action->menu())
		{
			Leave();
			action->trigger();
			return;
		}
		Calm();
		SetCues(true);
		setActiveAction(action);
		if(!action->menu()->isVisible())
			action->menu()->popup(mapToGlobal(actionGeometry(action).bottomLeft() + QPoint(0, 1)));
	}

	void Opened()
	{
		Calm();
		if(!std::exchange(m_open, true))
		{
			m_session->any = false;
			BeginLoop(m_wnd, false);
		}
	}

	void Closed()
	{
		// Переход к соседнему меню тоже закрывает прежнее
		for(const QAction *action : actions())
		{
			if(action->menu() && action->menu()->isVisible())
				return;
		}
		if(!m_open || menuMode == m_wnd)
			return;
		if(const int back = std::exchange(m_session->back, -1); back >= 0)
		{
			for(int i = 0; i < actions().size(); i++)
			{
				if(actions()[i]->property("qsPos").toInt() == back && Enter(i))
					return;
			}
		}
		m_open = false;
		SetCues(false);
		EndLoop(m_wnd, false);
		if(std::exchange(m_session->any, false))
			QS_PostMessage(m_wnd, WM_COMMAND, m_session->chosen, 0);
	}

	void ShowButtons(bool show)
	{
		if(!show || (m_icon && m_icon->size() != m_icon->sizeHint()))
		{
			if(m_buttons)
			{
				setCornerWidget(nullptr, Qt::TopRightCorner);
				setCornerWidget(nullptr, Qt::TopLeftCorner);
			}
			delete m_buttons;
			delete m_icon;
			m_buttons = m_icon = nullptr;
			if(!show)
				return;
		}
		if(m_buttons)
		{
			m_icon->update();
			return;
		}
		// Место в строке получает только уже показанный виджет
		m_icon = new SongIcon(this, m_wnd);
		m_icon->show();
		setCornerWidget(m_icon, Qt::TopLeftCorner);
		m_buttons = new QWidget(this);
		auto *layout = new QHBoxLayout(m_buttons);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		static constexpr UINT commands[] = {SC_MINIMIZE, SC_RESTORE, SC_CLOSE};
		for(const UINT command : commands)
			layout->addWidget(new CaptionButton(m_buttons, m_wnd, command));
		setCornerWidget(m_buttons, Qt::TopRightCorner);
		m_buttons->show();
	}

	// Значок развёрнутой песни: щелчок открывает меню её окна, двойной — закрывает
	class SongIcon : public QWidget
	{
	public:
		SongIcon(QWidget *parent, HWND wnd) : QWidget(parent), m_wnd(wnd) { setFixedSize(sizeHint()); }
		// По этому размеру строка меню отступает от значка
		QSize sizeHint() const override { return QSize(Metric(SM_CXSMICON) + Scale(7), Metric(SM_CYMENU)); }

	protected:
		void mousePressEvent(QMouseEvent *event) override
		{
			if(event->button() != Qt::LeftButton)
				return;
			const QPoint place = mapToGlobal(QPoint(0, height()));
			QTimer::singleShot(0, G().pump, [wnd = m_wnd, place]
			{
				if(const HWND child = MaximizedChild(wnd))
					ShowSystemMenu(child, place);
			});
		}
		void mouseDoubleClickEvent(QMouseEvent *) override { QS_PostMessage(m_wnd, WM_COMMAND, SC_CLOSE, 0); }
		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			p.fillRect(rect(), Colors().menu);
			const Win *child = W(MaximizedChild(m_wnd));
			if(!child)
				return;
			const HICON icon = child->icon[0] ? child->icon[0] : child->icon[1] ? child->icon[1] : child->cls->smallIcon ? child->cls->smallIcon : child->cls->icon;
			const int size = Metric(SM_CXSMICON);
			const QImage image = ImageOf(icon);
			if(!image.isNull())
				p.drawImage(QRect(Scale(5), (height() - size) / 2, size, size), image.size() == QSize(size, size) ? image : image.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
		}

	private:
		HWND m_wnd;
	};

	class CaptionButton : public QWidget
	{
	public:
		CaptionButton(QWidget *parent, HWND wnd, UINT command) : QWidget(parent), m_wnd(wnd), m_command(command) { setFixedSize(Scale(24), Metric(SM_CYMENU)); setAttribute(Qt::WA_Hover); }

	protected:
		void mousePressEvent(QMouseEvent *) override { m_down = true, update(); }
		void mouseReleaseEvent(QMouseEvent *event) override
		{
			const bool click = std::exchange(m_down, false) && rect().contains(event->position().toPoint());
			update();
			if(click)
				QS_PostMessage(m_wnd, WM_COMMAND, m_command, 0);
		}
		void paintEvent(QPaintEvent *) override
		{
			const Palette &c = Colors();
			QPainter p(this);
			const bool hot = underMouse(), close = m_command == SC_CLOSE;
			p.fillRect(rect(), hot ? (close ? QColor(196, 43, 28) : c.buttonHot) : c.menu);
			p.setPen(QPen(hot && close ? QColor(Qt::white) : hot ? c.text : c.muted, 1));
			const QPoint center = rect().center();
			const int half = Scale(4);
			if(close)
			{
				p.setRenderHint(QPainter::Antialiasing);
				p.drawLine(center + QPoint(-half, -half), center + QPoint(half, half));
				p.drawLine(center + QPoint(half, -half), center + QPoint(-half, half));
			} else if(m_command == SC_MINIMIZE)
			{
				p.drawLine(center + QPoint(-half, half / 2), center + QPoint(half, half / 2));
			} else
			{
				const int shift = Scale(2);
				p.drawRect(QRect(center + QPoint(-half, -half + shift), QSize(half * 2 - shift, half * 2 - shift)));
				p.drawPolyline(QPolygon{center + QPoint(-half + shift, -half + shift), center + QPoint(-half + shift, -half), center + QPoint(half, -half), center + QPoint(half, half - shift), center + QPoint(half - shift, half - shift)});
			}
		}

	private:
		HWND m_wnd;
		UINT m_command;
		bool m_down = false;
	};

	HWND m_wnd;
	std::shared_ptr<Session> m_session = std::make_shared<Session>();
	QWidget *m_buttons = nullptr, *m_icon = nullptr;
	int m_current = -1;
	bool m_open = false;
};

MenuBar *BarOf(const Win &win) { return static_cast<MenuBar *>(win.menuBar); }

}  // namespace

int OpenMenus() { return menuDepth; }

void ShowMenuBar(Win &win)
{
	if(win.Child() || !win.outer)
		return;
	if(!win.menu)
	{
		if(win.menuBar)
		{
			Bury(win.menuBar);
			win.menuBar = nullptr;
		}
		return;
	}
	if(!win.menuBar)
	{
		win.menuBar = new MenuBar(win, win.outer);
		win.menuBar->show();
	}
	BarOf(win)->Build();
	LayoutMenuBar(win);
}

int MenuBarHeight(const Win &win, int width)
{
	if(win.Child() || !win.menu)
		return 0;
	const int row = Metric(SM_CYMENU);
	if(!win.menuBar)
		return row;
	const int height = win.menuBar->heightForWidth(std::max(width, 1));
	return height > 0 ? std::max(height, row) : row;
}

void LayoutMenuBar(Win &win)
{
	if(!win.menuBar || !win.outer)
		return;
	const QRect wanted(0, 0, win.outer->width(), std::max(win.client.y(), 1));
	if(win.menuBar->geometry() != wanted)
		win.menuBar->setGeometry(wanted);
}

bool MenuBarKey(Win &win, wchar_t key)
{
	if(!win.menuBar)
		return false;
	return BarOf(win)->Key(key == L' ' ? 0 : key);
}

bool MenuModeKey(UINT key, const QString &text, bool press)
{
	const Win *win = W(menuMode);
	if(!win || !win->menuBar)
		return false;
	if(press)
		BarOf(*win)->KeyInMode(key, text);
	return true;
}

void LeaveMenuMode()
{
	if(const Win *win = W(menuMode); win && win->menuBar)
		BarOf(*win)->Leave();
	menuMode = nullptr;
}

}  // namespace qs

using namespace qs;

HMENU WINAPI QS_GetMenu(HWND wnd)
{
	const Win *win = W(wnd);
	return win ? (win->Child() ? nullptr : win->menu) : (IsFake(wnd) ? nullptr : ::GetMenu(wnd));
}

BOOL WINAPI QS_SetMenu(HWND wnd, HMENU menu)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::SetMenu(wnd, menu);
	if(win->Child())
		return FALSE;
	const bool changed = win->menu != menu;
	win->menu = menu;
	ShowMenuBar(*win);
	if(changed)
		QS_SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	return TRUE;
}

BOOL WINAPI QS_DrawMenuBar(HWND wnd)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::DrawMenuBar(wnd);
	ShowMenuBar(*win);
	if(!win->Child() && win->client.y() != MenuBarHeight(*win, win->outer ? win->outer->width() : 0))
		QS_SetWindowPos(wnd, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	return TRUE;
}

BOOL WINAPI QS_TrackPopupMenuEx(HMENU menu, UINT flags, int x, int y, HWND wnd, LPTPMPARAMS params)
{
	Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::TrackPopupMenuEx(menu, flags, x, y, wnd, params);
	if(::GetMenuItemCount(menu) <= 0)
		return FALSE;
	const Depth depth;
	QS_ReleaseCapture();
	const auto session = std::make_shared<Session>();
	session->wnd = wnd;
	session->flags = flags;
	BeginLoop(wnd, true);
	if(!W(wnd))
		return FALSE;
	QPointer<Popup> popup = new Popup(menu, session, 0, false, win->Top()->outer);
	{
		const ModalScope modal;
		QPoint place(x, y);
		// Первое заполнение — до измерения: место зависит от размера
		popup->Fill();
		const QSize size = popup->sizeHint();
		if(flags & TPM_RIGHTALIGN)
			place.rx() -= size.width();
		else if(flags & TPM_CENTERALIGN)
			place.rx() -= size.width() / 2;
		if(flags & TPM_BOTTOMALIGN)
			place.ry() -= size.height();
		else if(flags & TPM_VCENTERALIGN)
			place.ry() -= size.height() / 2;
		// Не помещается вниз — раскрывается вверх от той же точки, а если и там мало места, прижимается к краю.
		// Меню под самим курсором опасно: отпущенная кнопка мыши выбрала бы случайный пункт
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		::GetMonitorInfoW(::MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST), &monitor);
		const int top = monitor.rcWork.top, bottom = monitor.rcWork.bottom;
		if(place.y() + size.height() > bottom)
		{
			// Кнопку, из которой меню открыто, оно закрывать не должно
			const int above = (params ? static_cast<int>(params->rcExclude.top) : y) - size.height();
			place.setY(above >= top ? above : std::max(bottom - size.height(), top));
		} else if(place.y() < top)
		{
			place.setY(y + size.height() <= bottom ? y : top);
		}
		popup->exec(place);
	}
	Bury(popup);
	if(W(wnd))
		EndLoop(wnd, true);
	else
		menuDepth = std::max(0, menuDepth - 1);
	SetCues(false);
	// Окно закрылось, пока меню было открыто: как в Windows, ничего не выбрано — выбор достался бы удалённому объекту
	if(!W(wnd))
		return FALSE;
	if(flags & TPM_RETURNCMD)
		return session->any ? static_cast<BOOL>(session->chosen) : 0;
	if(session->any && session->chosen)
		QS_PostMessage(wnd, WM_COMMAND, session->chosen, 0);
	return TRUE;
}

BOOL WINAPI QS_TrackPopupMenu(HMENU menu, UINT flags, int x, int y, int reserved, HWND wnd, const RECT *rect)
{
	if(!IsFake(wnd))
		return ::TrackPopupMenu(menu, flags, x, y, reserved, wnd, rect);
	return QS_TrackPopupMenuEx(menu, flags, x, y, wnd, nullptr);
}

BOOL WINAPI QS_SetMenuItemInfo(HMENU menu, UINT item, BOOL byPosition, LPCMENUITEMINFOW info)
{
	// Значения до 11 — заготовки Windows (HBMMENU_…)
	if(!info || !(info->fMask & MIIM_BITMAP) || (info->fMask & MIIM_DATA) || reinterpret_cast<UINT_PTR>(info->hbmpItem) <= 11)
		return ::SetMenuItemInfoW(menu, item, byPosition, info);
	const size_t index = pictureCount++ % pictures.size();
	pictures[index] = ImageOf(info->hbmpItem).copy();
	MENUITEMINFOW change = *info;
	change.fMask = (info->fMask & ~MIIM_BITMAP) | MIIM_DATA;
	change.hbmpItem = nullptr;
	change.dwItemData = PictureMark + index;
	return ::SetMenuItemInfoW(menu, item, byPosition, &change);
}

BOOL WINAPI QS_GetMenuItemRect(HWND wnd, HMENU menu, UINT item, LPRECT rect)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetMenuItemRect(wnd, menu, item, rect);
	if(win->menuBar && menu == win->menu)
	{
		const auto *bar = static_cast<const QMenuBar *>(win->menuBar);
		for(QAction *action : bar->actions())
		{
			if(action->property("qsPos").toUInt() == item)
			{
				*rect = R(bar->actionGeometry(action).translated(win->OuterOrigin()));
				return TRUE;
			}
		}
	}
	return FALSE;
}

BOOL WINAPI QS_GetMenuBarInfo(HWND wnd, LONG object, LONG item, PMENUBARINFO info)
{
	const Win *win = W(wnd);
	if(!win)
		return IsFake(wnd) ? FALSE : ::GetMenuBarInfo(wnd, object, item, info);
	info->hMenu = win->menu;
	info->hwndMenu = nullptr;
	info->fBarFocused = info->fFocused = FALSE;
	if(!win->menuBar)
		return FALSE;
	if(item > 0)
		return QS_GetMenuItemRect(wnd, win->menu, item - 1, &info->rcBar);
	info->rcBar = R(QRect(win->OuterOrigin(), win->menuBar->size()));
	return TRUE;
}
