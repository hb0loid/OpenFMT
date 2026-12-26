/*
 * crash.cpp
 * ---------
 * Purpose: What the tracker does when it crashes in Linux: writes down where it happened, saves the modified songs
 *          and starts a separate process that tells the user about it.
 * Authors: OpenFMT
 */

#include "stdafx.h"

#include "../../common/version.h"
#include "../../mptrack/ExceptionHandler.h"
#include "../../mptrack/InputHandler.h"
#include "../../mptrack/Lang.h"
#include "../../mptrack/Mainfrm.h"
#include "../../mptrack/Moddoc.h"
#include "../../mptrack/Mptrack.h"
#include "crash.h"

#include <QtCore/QDir>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>

#include <atomic>
#include <csetjmp>
#include <csignal>
#include <cxxabi.h>
#include <execinfo.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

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

namespace
{

constexpr int Signals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
constexpr int TimeLimit = 20;  // секунд на спасение песен: сохранение может и зависнуть
constexpr size_t StackSize = 8 << 20;

// Всё, что можно подготовить заранее, готово до падения
std::string reports, program, title, text, rescued, openFolder, closeText;
std::atomic<int> crashedThread{0};
std::terminate_handler oldTerminate = nullptr;
sigjmp_buf escape;
volatile sig_atomic_t guarded = 0;
stack_t oldStack{};
void *ownStack = nullptr;

void Write(int file, const std::string &line)
{
	if(write(file, line.data(), line.size()) < 0) {}
}

// Шаг отчёта, который может упасть и сам: тогда просто следующий
template <typename Step>
void Try(Step &&step)
{
	guarded = 1;
	if(sigsetjmp(escape, 1) == 0)
	{
		try
		{
			step();
		} catch(...)
		{
		}
	}
	guarded = 0;
}

// Рассказать о падении должен другой процесс: этот уже ни на что не годится.
// Он ждёт, пока закроется pipe, то есть пока этот не закончит спасать песни.
void StartReporter(const std::string &folder, int &toReporter)
{
	int ends[2];
	if(pipe(ends) != 0)
		return;
	const char *args[] = {program.c_str(), "--crash-report", folder.c_str(), title.c_str(), text.c_str(), rescued.c_str(), openFolder.c_str(), closeText.c_str(), nullptr};
	const pid_t child = fork();
	if(child == 0)
	{
		for(const int number : Signals)
			signal(number, SIG_DFL);
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, nullptr);
		setsid();
		dup2(ends[0], 0);
		for(int file = 3; file < 1024; file++)
			close(file);
		execv(program.c_str(), const_cast<char *const *>(args));
		_exit(127);
	}
	close(ends[0]);
	toReporter = ends[1];
}

void WriteReport(const std::string &folder, int number, const siginfo_t *info)
{
	const int file = open((folder + "error.txt").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if(file < 0)
		return;
	void *frames[96];
	const int count = backtrace(frames, 96);
	char line[256];
	snprintf(line, sizeof(line), "OpenFMT " OPENFMT_VERSION_A "\nSIG%s, address %p, thread %d%s\n\n", sigabbrev_np(number), info ? info->si_addr : nullptr, crashedThread.load(), crashedThread == getpid() ? " (main)" : "");
	Write(file, line);
	backtrace_symbols_fd(frames, count, file);
	Try([file]
	{
		std::string more = "\n" + mpt::ToCharset(mpt::Charset::UTF8, Build::GetVersionStringExtended()) + "\n" + mpt::ToCharset(mpt::Charset::UTF8, SourceInfo::Current().GetUrlWithRevision());
		if(utsname system{}; uname(&system) == 0)
			more += std::string("\n") + system.sysname + " " + system.release + " " + system.machine;
		more += std::string("\nQt ") + qVersion() + "\n";
		if(currentContext)
			more += mpt::ToCharset(mpt::Charset::UTF8, currentContext->description) + "\n";
		Write(file, more);
	});
	Try([file]
	{
		const CInputHandler *input = CMainFrame::GetInputHandler();
		if(input == nullptr)
			return;
		const auto commands = input->m_activeCommandSet.get();
		Write(file, "\nLast commands:\n");
		for(size_t i = 0; i < input->m_lastCommands.size(); i++)
		{
			const CommandID id = input->m_lastCommands[(input->m_lastCommandPos + i) % input->m_lastCommands.size()];
			if(id != kcNull)
				Write(file, std::to_string(static_cast<int>(id)) + " " + (commands ? mpt::ToCharset(mpt::Charset::UTF8, commands->GetCommandText(id)) : std::string()) + "\n");
		}
	});
	close(file);
}

void RescueSongs(const std::string &folder)
{
	std::vector<CModDoc *> documents;
	Try([&documents] { documents = theApp.GetOpenDocuments(); });
	int number = 0;
	for(CModDoc *document : documents)
	{
		Try([&]
		{
			if(!document->IsModified())
				return;
			const mpt::PathString name = mpt::PathString::FromUTF8(folder + std::to_string(++number) + "_") + mpt::PathString::FromCString(document->GetTitle()).AsSanitizedComponent() + P_(".") + mpt::PathString::FromUnicode(document->GetSaveExtension());
			ScopedLogCapturer log(*document, _T(""), nullptr, false);
			document->SaveFile(name, false);
		});
	}
}

void OnCrash(int number, siginfo_t *info, void *)
{
	const int thread = static_cast<int>(syscall(SYS_gettid));
	if(int none = 0; !crashedThread.compare_exchange_strong(none, thread))
	{
		if(none != thread)
		{
			for(;;)  // упал ещё один поток: отчёт уже пишется
				pause();
		}
		if(guarded)
			siglongjmp(escape, 1);
	} else
	{
		alarm(TimeLimit);
		char name[64];
		const time_t now = time(nullptr);
		tm parts{};
		localtime_r(&now, &parts);
		strftime(name, sizeof(name), "%Y-%m-%d %H.%M.%S/", &parts);
		const std::string folder = reports + name;
		mkdir(folder.c_str(), 0700);
		int toReporter = -1;
		StartReporter(folder, toReporter);
		WriteReport(folder, number, info);
		RescueSongs(folder);
	}
	// Дальше — как у любой другой программы: её место в журнале системы
	signal(number, SIG_DFL);
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, number);
	sigprocmask(SIG_UNBLOCK, &set, nullptr);
	syscall(SYS_tgkill, getpid(), thread, number);
}

[[noreturn]] void OnTerminate()
{
	if(const std::type_info *type = abi::__cxa_current_exception_type())
		std::fprintf(stderr, "exception: %s\n", type->name());
	std::abort();
}

std::string Translated(const TCHAR *key) { return mpt::ToCharset(mpt::Charset::UTF8, CString(Lang::Tr(key))); }

void PrepareTexts()
{
	title = Translated(_T("OpenFMT has crashed"));
	text = Translated(_T("OpenFMT has stopped because of an error. The report was saved to:"));
	rescued = Translated(_T("Modified songs were saved there too. Check that they are intact."));
	openFolder = Translated(_T("Open Folder"));
	closeText = Translated(_T("Close"));
}

}  // namespace

void ExceptionHandler::Register()
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	reports = state && *state == '/' ? std::string(state) + "/" : std::string(home ? home : "/tmp") + "/.local/state/";
	reports += "OpenFMT/crashes/";
	for(size_t at = reports.find('/', 1); at != std::string::npos; at = reports.find('/', at + 1))
	{
		mkdir(reports.substr(0, at).c_str(), 0700);
	}
	char path[4096];
	const ssize_t length = readlink("/proc/self/exe", path, sizeof(path));
	program.assign(path, length > 0 ? length : 0);
	PrepareTexts();
	void *frame;
	backtrace(&frame, 1);  // первый вызов загружает библиотеку, а при падении это уже поздно
	ownStack = malloc(StackSize);
	const stack_t stack{ownStack, 0, StackSize};
	sigaltstack(&stack, &oldStack);
	struct sigaction action{};
	action.sa_sigaction = OnCrash;
	action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
	for(const int number : Signals)
		sigaction(number, &action, nullptr);
	if(handleStdTerminate)
		oldTerminate = std::set_terminate(OnTerminate);
}

// Настройки прочитаны, язык известен
void ExceptionHandler::ConfigureSystemHandler() { PrepareTexts(); }
void ExceptionHandler::UnconfigureSystemHandler() {}

void ExceptionHandler::Unregister()
{
	for(const int number : Signals)
		signal(number, SIG_DFL);
	if(handleStdTerminate)
		std::set_terminate(std::exchange(oldTerminate, nullptr));
	sigaltstack(&oldStack, nullptr);
	free(std::exchange(ownStack, nullptr));
}

void ExceptionHandler::TaintProcess(TaintReason) {}
ExceptionHandler::Context *ExceptionHandler::SetContext(Context *newContext) noexcept { return std::exchange(currentContext, newContext); }
LONG WINAPI ExceptionHandler::UnhandledExceptionFilterContinue(_EXCEPTION_POINTERS *) { return EXCEPTION_CONTINUE_SEARCH; }
LONG WINAPI ExceptionHandler::ExceptionFilter(_EXCEPTION_POINTERS *) { return EXCEPTION_CONTINUE_SEARCH; }

void ExceptionHandler::UnhandledMFCException(CException *e, const MSG *)
{
	if(e)
		e->ReportError();
}

void DebugInjectCrash() { *static_cast<volatile int *>(nullptr) = 0; }
void DebugTraceDump() {}

OPENMPT_NAMESPACE_END

// openfmt --crash-report <папка> <заголовок> <текст> <о спасённых песнях> <кнопка папки> <кнопка закрытия>
int ShowCrashReport(int argc, char **argv)
{
	if(argc != 8)
		return 1;
	char byte;
	while(read(0, &byte, 1) > 0) {}
	QApplication app(argc, argv);
	const QString folder = QString::fromUtf8(argv[2]);
	QString message = QString::fromUtf8(argv[4]) + "\n" + folder;
	if(QDir(folder).entryList(QDir::Files).size() > 1)
		message += "\n\n" + QString::fromUtf8(argv[5]);
	QMessageBox box(QMessageBox::Critical, QString::fromUtf8(argv[3]), message);
	QPushButton *open = box.addButton(QString::fromUtf8(argv[6]), QMessageBox::AcceptRole);
	box.addButton(QString::fromUtf8(argv[7]), QMessageBox::RejectRole);
	box.exec();
	if(box.clickedButton() == open)
		QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
	return 0;
}
