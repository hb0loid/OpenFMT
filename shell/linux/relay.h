/*
 * relay.h
 * -------
 * Purpose: The connection with a plugin host in Wine, as far as kernel.cpp has to know it.
 * Authors: OpenFMT
 */

#pragma once

#include "system.h"

#include <memory>

class Relay
{
public:
	virtual ~Relay() = default;
	virtual void Signal(unsigned id) = 0;
	virtual bool Closed() const = 0;
};

// Все — под замком WaitLock
bool AttachEvent(const std::string &name, std::shared_ptr<Relay> relay, unsigned id);  // событием name пользуется и программа за relay
void SignalFrom(const Relay &relay, unsigned id);

struct Started
{
	HANDLE process;
	int pid;
};
// Как CreateProcessW, но с готовыми каналами ввода и вывода и с переменными окружения вида ИМЯ=значение
Started StartProcess(const std::vector<std::string> &arguments, const std::vector<std::string> &variables, int input, int output);
