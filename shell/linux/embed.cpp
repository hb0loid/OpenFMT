/*
 * embed.cpp
 * ---------
 * Purpose: Windows of plugins inside of ours. Some toolkits show themselves only when the owner of the outer window asks them to (XEMBED).
 * Authors: OpenFMT
 */

#include "events.h"
#include "wine.h"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtGui/QGuiApplication>

#include <sys/socket.h>
#include <unistd.h>
#include <xcb/xcb.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>

namespace
{

enum Message : uint32_t { EmbeddedNotify = 0, WindowActivate = 1, RequestFocus = 3, FocusIn = 4 };

// Своя связь с сервером: Qt не рассказывает о чужих окнах внутри её окон
class Embedder final : public QAbstractNativeEventFilter
{
	template <typename T>
	using Reply = std::unique_ptr<T, decltype(&std::free)>;

	xcb_connection_t *const m_server = xcb_connect(nullptr, nullptr);
	xcb_atom_t m_message = 0, m_info = 0;

	xcb_atom_t Atom(const char *name)
	{
		const Reply<xcb_intern_atom_reply_t> reply(xcb_intern_atom_reply(m_server, xcb_intern_atom(m_server, 0, static_cast<uint16_t>(std::strlen(name)), name), nullptr), &std::free);
		return reply ? reply->atom : 0;
	}

	void Send(xcb_window_t window, Message message, uint32_t detail = 0, uint32_t first = 0)
	{
		xcb_client_message_event_t event{};
		event.response_type = XCB_CLIENT_MESSAGE;
		event.format = 32;
		event.window = window;
		event.type = m_message;
		event.data.data32[0] = XCB_CURRENT_TIME;
		event.data.data32[1] = message;
		event.data.data32[2] = detail;
		event.data.data32[3] = first;
		xcb_send_event(m_server, 0, window, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&event));
	}

	void Focus(xcb_window_t window)
	{
		xcb_set_input_focus(m_server, XCB_INPUT_FOCUS_PARENT, window, XCB_CURRENT_TIME);
		Send(window, FocusIn);
	}

	// Окна без этого свойства показывают себя сами
	bool Asks(xcb_window_t window)
	{
		const Reply<xcb_get_property_reply_t> reply(xcb_get_property_reply(m_server, xcb_get_property(m_server, 0, window, m_info, XCB_GET_PROPERTY_TYPE_ANY, 0, 2), nullptr), &std::free);
		return reply && reply->value_len >= 2;
	}

	void Embed(xcb_window_t window, xcb_window_t parent)
	{
		if(!Asks(window))
			return;
		Send(window, EmbeddedNotify, 0, parent);
		xcb_map_window(m_server, window);
		Send(window, WindowActivate);
	}

	void Read()
	{
		while(xcb_generic_event_t *event = xcb_poll_for_event(m_server))
		{
			const Reply<xcb_generic_event_t> holder(event, &std::free);
			switch(event->response_type & 0x7F)
			{
			case XCB_CREATE_NOTIFY:
			{
				const auto *created = reinterpret_cast<const xcb_create_notify_event_t *>(event);
				// Свойство появится чуть позже самого окна
				const uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
				xcb_change_window_attributes(m_server, created->window, XCB_CW_EVENT_MASK, &mask);
				Embed(created->window, created->parent);
				break;
			}
			case XCB_REPARENT_NOTIFY:
			{
				const auto *moved = reinterpret_cast<const xcb_reparent_notify_event_t *>(event);
				if(moved->event == moved->parent)
					Embed(moved->window, moved->parent);
				break;
			}
			case XCB_PROPERTY_NOTIFY:
			{
				const auto *changed = reinterpret_cast<const xcb_property_notify_event_t *>(event);
				if(changed->atom != m_info || changed->state != XCB_PROPERTY_NEW_VALUE)
					break;
				const Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(m_server, xcb_query_tree(m_server, changed->window), nullptr), &std::free);
				const Reply<xcb_get_window_attributes_reply_t> state(xcb_get_window_attributes_reply(m_server, xcb_get_window_attributes(m_server, changed->window), nullptr), &std::free);
				if(tree && state && state->map_state == XCB_MAP_STATE_UNMAPPED)
					Embed(changed->window, tree->parent);
				break;
			}
			default:
				break;
			}
		}
		xcb_flush(m_server);
	}

public:
	Embedder()
	{
		if(xcb_connection_has_error(m_server))
			return;
		m_message = Atom("_XEMBED");
		m_info = Atom("_XEMBED_INFO");
		qs::WatchFile(xcb_get_file_descriptor(m_server), qs::FileRead, [this](unsigned) { Read(); });
		qApp->installNativeEventFilter(this);
	}

	void Watch(xcb_window_t parent)
	{
		if(!m_message)
			return;
		const uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY;
		xcb_change_window_attributes(m_server, parent, XCB_CW_EVENT_MASK, &mask);
		xcb_flush(m_server);
		// Ответ приходит после того, как сервер всё это исполнил; события, что пришли с ним, уже в очереди
		std::free(xcb_get_input_focus_reply(m_server, xcb_get_input_focus(m_server), nullptr));
		Read();
	}

	// Окно Wine внутри нашего. Wine не знает, что окно теперь не само по себе: место на экране ему сообщают так, как это делают
	// оконные менеджеры, иначе щелчки попадали бы не туда.
	void Adopt(xcb_window_t window, xcb_window_t parent)
	{
		// Показывает его сама программа, уже на новом месте
		xcb_reparent_window(m_server, window, parent, 0, 0);
		std::free(xcb_get_input_focus_reply(m_server, xcb_get_input_focus(m_server), nullptr));
		const auto id = std::make_shared<int>(0);
		*id = qs::StartRepeating(30, [this, window, parent, id, last = xcb_rectangle_t{}]() mutable
		{
			if(!Follow(window, parent, last))
				qs::StopWatching(*id);
		});
	}

	bool Follow(xcb_window_t window, xcb_window_t parent, xcb_rectangle_t &last)
	{
		const auto root = xcb_setup_roots_iterator(xcb_get_setup(m_server)).data->root;
		const auto askPlace = xcb_translate_coordinates(m_server, parent, root, 0, 0);
		const auto askSize = xcb_get_geometry(m_server, window);
		const Reply<xcb_translate_coordinates_reply_t> place(xcb_translate_coordinates_reply(m_server, askPlace, nullptr), &std::free);
		const Reply<xcb_get_geometry_reply_t> size(xcb_get_geometry_reply(m_server, askSize, nullptr), &std::free);
		if(!place || !size)
			return false;
		if(size->x || size->y)
		{
			const uint32_t corner[] = {0, 0};
			xcb_configure_window(m_server, window, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, corner);
		}
		const xcb_rectangle_t now{place->dst_x, place->dst_y, size->width, size->height};
		if(size->x || size->y || std::memcmp(&now, &last, sizeof(now)))
		{
			last = now;
			xcb_configure_notify_event_t event{};
			event.response_type = XCB_CONFIGURE_NOTIFY;
			event.event = event.window = window;
			event.x = now.x;
			event.y = now.y;
			event.width = now.width;
			event.height = now.height;
			event.override_redirect = 1;
			xcb_send_event(m_server, 0, window, XCB_EVENT_MASK_STRUCTURE_NOTIFY, reinterpret_cast<const char *>(&event));
		}
		xcb_flush(m_server);
		return true;
	}

	// Сообщения внешнему окну получает тот, кто его создал, то есть Qt
	bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override
	{
		if(type != "xcb_generic_event_t")
			return false;
		const auto *event = static_cast<const xcb_generic_event_t *>(message);
		if((event->response_type & 0x7F) != XCB_CLIENT_MESSAGE)
			return false;
		const auto *client = reinterpret_cast<const xcb_client_message_event_t *>(event);
		if(client->type != m_message || client->data.data32[1] != RequestFocus)
			return false;
		const Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(m_server, xcb_query_tree(m_server, client->window), nullptr), &std::free);
		if(tree && xcb_query_tree_children_length(tree.get()) > 0)
			Focus(xcb_query_tree_children(tree.get())[0]);
		xcb_flush(m_server);
		return true;
	}
};

}  // namespace

// Вместо такой же функции libxcb, для всех библиотек программы.
// Cairo узнаёт соединение по адресу и помнит закрытые. Когда плагин на VSTGUI открывает окно снова и новое соединение попадает
// на старый адрес, cairo обрывает всю программу. Поэтому память закрытых соединений (десятки КБ) не возвращается.
extern "C" __attribute__((visibility("default"), used)) void xcb_disconnect(xcb_connection_t *connection)
{
	const int file = connection ? xcb_get_file_descriptor(connection) : -1;
	if(file < 0)
		return;
	xcb_flush(connection);
	shutdown(file, SHUT_RDWR);
	close(file);
}

static Embedder *GetEmbedder()
{
	if(QGuiApplication::platformName() != QLatin1String("xcb"))
		return nullptr;
	static auto *const embedder = new Embedder;
	return embedder;
}

void qs::WatchEmbedded(unsigned long window)
{
	if(Embedder *embedder = GetEmbedder())
		embedder->Watch(static_cast<xcb_window_t>(window));
}

void EmbedWineWindow(HWND outer, unsigned long window)
{
	if(Embedder *embedder = window ? GetEmbedder() : nullptr)
		embedder->Adopt(static_cast<xcb_window_t>(window), static_cast<xcb_window_t>(HandleToULong(outer)));
}

void qs::DarkTitle(unsigned long window, bool dark)
{
	const auto *display = qApp ? qApp->nativeInterface<QNativeInterface::QX11Application>() : nullptr;
	if(!display || !window)
		return;
	xcb_connection_t *const server = display->connection();
	const auto atom = [server](std::string_view name) -> xcb_atom_t
	{
		xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(server, xcb_intern_atom(server, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr);
		const xcb_atom_t found = reply ? reply->atom : 0;
		std::free(reply);
		return found;
	};
	static const xcb_atom_t property = atom("_GTK_THEME_VARIANT"), type = atom("UTF8_STRING");
	const std::string_view variant = dark ? "dark" : "light";
	xcb_change_property(server, XCB_PROP_MODE_REPLACE, static_cast<xcb_window_t>(window), property, type, 8, static_cast<uint32_t>(variant.size()), variant.data());
	xcb_flush(server);
}
