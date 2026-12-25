/*
 * program.cpp
 * -----------
 * Purpose: Parts of the tracker that in Windows lean on Windows itself: crash reports, talking to another copy of the program, updates.
 * Authors: OpenFMT
 */

#include "stdafx.h"

#include "../../mptrack/ExceptionHandler.h"
#include "../../mptrack/IPCWindow.h"
#include "../../mptrack/LinkResolver.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Mptrack.h"

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR cmdLine, int cmdShow);

OPENMPT_NAMESPACE_BEGIN

bool ExceptionHandler::fullMemDump = false;
bool ExceptionHandler::stopSoundDeviceOnCrash = true;
bool ExceptionHandler::stopSoundDeviceBeforeDump = false;
bool ExceptionHandler::delegateToWindowsHandler = false;
bool ExceptionHandler::debugExceptionHandler = false;
bool ExceptionHandler::useAnyCrashHandler = false;
bool ExceptionHandler::useImplicitFallbackSEH = false;
bool ExceptionHandler::useExplicitSEH = false;
bool ExceptionHandler::handleStdTerminate = false;
bool ExceptionHandler::handleStdUnexpected = false;
bool ExceptionHandler::handleMfcExceptions = false;

static thread_local ExceptionHandler::Context *currentContext = nullptr;

void ExceptionHandler::Register() {}
void ExceptionHandler::ConfigureSystemHandler() {}
void ExceptionHandler::UnconfigureSystemHandler() {}
void ExceptionHandler::Unregister() {}
void ExceptionHandler::TaintProcess(TaintReason) {}
ExceptionHandler::Context *ExceptionHandler::SetContext(Context *newContext) noexcept { return std::exchange(currentContext, newContext); }
LONG WINAPI ExceptionHandler::UnhandledExceptionFilterContinue(_EXCEPTION_POINTERS *) { return EXCEPTION_CONTINUE_SEARCH; }
LONG WINAPI ExceptionHandler::ExceptionFilter(_EXCEPTION_POINTERS *) { return EXCEPTION_CONTINUE_SEARCH; }

void ExceptionHandler::UnhandledMFCException(CException *e, const MSG *)
{
	if(e)
		e->ReportError();
}

void DebugInjectCrash() { std::abort(); }
void DebugTraceDump() {}

// Вторая копия программы пока ничего не знает о первой
namespace IPCWindow
{
void Open(HINSTANCE) {}
void Close() {}
void UpdateLastUsed() {}
LRESULT SendIPC(HWND, Function, mpt::const_byte_span) { return 0; }
HWND FindIPCWindow(FlagSet<InstanceRequirements>) { return nullptr; }
bool SendToIPC(const std::vector<mpt::PathString> &, bool) { return false; }
}  // namespace IPCWindow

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
	static std::vector<std::wstring> texts;
	static std::vector<wchar_t *> list;
	for(int i = 0; i < argc; i++)
		texts.push_back(WideText(argv[i], strlen(argv[i])));
	for(std::wstring &text : texts)
		list.push_back(text.data());
	list.push_back(nullptr);
	// Окна плагинов бывают только в X11; в Wayland его даёт Xwayland
	if(getenv("DISPLAY"))
		setenv("QT_QPA_PLATFORM", "xcb", 0);
	__argc = argc;
	__wargv = list.data();
	// Всё после имени программы
	std::wstring line = GetCommandLineW();
	const size_t first = line.find(L"\" \"");
	line = first == std::wstring::npos ? std::wstring() : line.substr(first + 2);
	return wWinMain(GetModuleHandleW(nullptr), nullptr, line.data(), SW_SHOWNORMAL);
}
