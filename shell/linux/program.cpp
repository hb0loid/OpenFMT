/*
 * program.cpp
 * -----------
 * Purpose: Parts of the tracker that in Windows lean on Windows itself: links, asserts, the start.
 * Authors: OpenFMT
 */

#include "stdafx.h"

#include "../../mptrack/LinkResolver.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Mptrack.h"
#include "crash.h"

#include <climits>
#include <unistd.h>

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR cmdLine, int cmdShow);

OPENMPT_NAMESPACE_BEGIN

// Ссылки на файлы в Linux разбирает сама файловая система
LinkResolver::LinkResolver() {}
LinkResolver::~LinkResolver() {}
mpt::PathString LinkResolver::Resolve(const TCHAR *inPath) { return mpt::PathString::FromNative(inPath); }

OPENMPT_NAMESPACE_END

OPENMPT_NAMESPACE_BEGIN

MPT_ATTR_NOINLINE MPT_DECL_NOINLINE void AssertHandler(const mpt::source_location &loc, const char *expr, const char *msg)
{
	std::fprintf(stderr, "%s:%u: %s%s%s\n", loc.file_name(), static_cast<unsigned int>(loc.line()), expr, msg ? ": " : "", msg ? msg : "");
}

OPENMPT_NAMESPACE_END

int __argc = 0;
wchar_t **__wargv = nullptr;

int main(int argc, char **argv)
{
	// Окна плагинов бывают только в X11; в Wayland его даёт Xwayland
	if(getenv("DISPLAY"))
		setenv("QT_QPA_PLATFORM", "xcb", 0);
	if(argc > 1 && !strcmp(argv[1], "--crash-report"))
		return ShowCrashReport(argc, argv);
	static std::vector<std::wstring> texts;
	static std::vector<wchar_t *> list;
	for(int i = 0; i < argc; i++)
	{
		// Файлы называют от текущей папки, а трекер её меняет
		char full[PATH_MAX];
		const char *text = i > 0 && argv[i][0] != '-' && argv[i][0] != '/' && access(argv[i], F_OK) == 0 && realpath(argv[i], full) ? full : argv[i];
		texts.push_back(WideText(text, strlen(text)));
	}
	for(std::wstring &text : texts)
		list.push_back(text.data());
	list.push_back(nullptr);
	__argc = argc;
	__wargv = list.data();
	// Всё после имени программы
	std::wstring line = GetCommandLineW();
	const size_t first = line.find(L"\" \"");
	line = first == std::wstring::npos ? std::wstring() : line.substr(first + 2);
	return wWinMain(GetModuleHandleW(nullptr), nullptr, line.data(), SW_SHOWNORMAL);
}
