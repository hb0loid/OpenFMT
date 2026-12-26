/*
 * events.cpp
 * ----------
 * Purpose: Files and timers that plugins want to be told about.
 * Authors: OpenFMT
 */

#include "events.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QSocketNotifier>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>

namespace
{

struct Watch
{
	std::vector<QObject *> objects;
	std::function<void(unsigned)> call;
	std::atomic<bool> stopped = false;
};

std::mutex guard;

// Некоторые плагины зовут отсюда не из главного потока, а файлы и таймеры живут только в нём
template <typename Function>
void InMainThread(QObject *object, Function &&function)
{
	if(object->thread() == QThread::currentThread())
		function();
	else
		QMetaObject::invokeMethod(object, std::forward<Function>(function), Qt::QueuedConnection);
}

std::map<int, std::shared_ptr<Watch>> &Watches()
{
	static auto &watches = *new std::map<int, std::shared_ptr<Watch>>;  // живёт дольше любых плагинов
	return watches;
}

int Keep(std::shared_ptr<Watch> watch)
{
	static int last = 0;
	const std::lock_guard lock(guard);
	Watches().emplace(++last, std::move(watch));
	return last;
}

void Call(const std::shared_ptr<Watch> &watch, unsigned events)
{
	const auto alive = watch;  // плагин может отказаться от вызовов прямо отсюда
	if(!alive->stopped)
		alive->call(events);
}

}  // namespace

int qs::WatchFile(int file, unsigned events, std::function<void(unsigned)> call)
{
	if(qApp == nullptr)
		Init();  // до первого окна
	const auto watch = std::make_shared<Watch>();
	watch->call = std::move(call);
	const std::pair<unsigned, QSocketNotifier::Type> kinds[] = {{FileRead, QSocketNotifier::Read}, {FileWrite, QSocketNotifier::Write}, {FileError, QSocketNotifier::Exception}};
	for(const auto &[event, type] : kinds)
	{
		if(!(events & event))
			continue;
		auto *notifier = new QSocketNotifier(type);
		notifier->moveToThread(qApp->thread());
		QObject::connect(notifier, &QSocketNotifier::activated, notifier, [watch, event = event] { Call(watch, event); });
		watch->objects.push_back(notifier);
		InMainThread(notifier, [watch, notifier, file]
		{
			if(watch->stopped)
				return;
			notifier->setSocket(file);
			notifier->setEnabled(true);
		});
	}
	return Keep(watch);
}

int qs::StartRepeating(int milliseconds, std::function<void()> call)
{
	const auto watch = std::make_shared<Watch>();
	watch->call = [call = std::move(call)](unsigned) { call(); };
	auto *timer = new QTimer;
	timer->moveToThread(qApp->thread());
	timer->setTimerType(Qt::PreciseTimer);
	QObject::connect(timer, &QTimer::timeout, timer, [watch] { Call(watch, 0); });
	watch->objects.push_back(timer);
	InMainThread(timer, [watch, timer, milliseconds]
	{
		if(!watch->stopped)
			timer->start(std::max(milliseconds, 1));
	});
	return Keep(watch);
}

void qs::StopWatching(int id)
{
	std::shared_ptr<Watch> watch;
	{
		const std::lock_guard lock(guard);
		const auto found = Watches().find(id);
		if(found == Watches().end())
			return;
		watch = std::move(found->second);
		Watches().erase(found);
	}
	watch->stopped = true;
	for(QObject *object : watch->objects)
	{
		InMainThread(object, [object]
		{
			// Файл могут закрыть сразу после этого вызова
			if(auto *notifier = qobject_cast<QSocketNotifier *>(object))
				notifier->setEnabled(false);
			else if(auto *timer = qobject_cast<QTimer *>(object))
				timer->stop();
			object->deleteLater();
		});
	}
}
