/*
 * dialogs.cpp
 * -----------
 * Purpose: System windows: files, folders, fonts, questions with several answers.
 * Authors: OpenFMT
 */

#include "system.h"

#include "../qt/qs.h"
#include "../qt/theme.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dlfcn.h>
#include <libintl.h>
#include <shlobj.h>

#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QCommandLinkButton>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFontDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>

namespace
{

QString Text(LPCWSTR text) { return text ? QString::fromWCharArray(text) : QString(); }

QString TextOrResource(HINSTANCE module, LPCWSTR text)
{
	if(!IS_INTRESOURCE(text) || !text)
		return Text(text);
	std::wstring found;
	LoadText(module, static_cast<UINT>(reinterpret_cast<ULONG_PTR>(text)), found);
	return QString::fromStdWString(found);
}

QWidget *Owner(HWND owner)
{
	if(QWidget *widget = owner ? QWidget::find(reinterpret_cast<WId>(owner)) : nullptr)
		return widget->window();
	return QApplication::activeWindow();
}

// Пока открыто окно Qt, сообщения программе раздаёт оно
template <class T>
int Run(T &dialog)
{
	const qs::Depth depth;
	qs::G().modal++;
	const int result = dialog.exec();
	qs::G().modal--;
	return result;
}

void Prepare(QFileDialog &dialog, bool open)
{
	if(qs::G().quiet)
		dialog.setOption(QFileDialog::DontUseNativeDialog);
	// Окно файлов рисует GTK, если его загрузил рабочий стол
	void *const gtk = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_NOLOAD);
	if(!gtk)
		return;
	const auto settings = reinterpret_cast<void *(*)()>(dlsym(gtk, "gtk_settings_get_default"));
	const auto set = reinterpret_cast<void (*)(void *, const char *, ...)>(dlsym(gtk, "g_object_set"));
	if(void *const current = settings && set ? settings() : nullptr)
		set(current, "gtk-application-prefer-dark-theme", qs::Colors().dark ? 1 : 0, nullptr);
	static bool named = false;
	if(const auto name = reinterpret_cast<void (*)(const char *)>(dlsym(gtk, "g_set_application_name")); name && !std::exchange(named, true))
		name("OpenFMT");  // заголовок вопроса о замене файла
	const auto label = [](const char *text) { return QString::fromUtf8(dgettext("gtk30", text)).remove(QLatin1Char('_')); };
	const QString accept = label(open ? "_Open" : "_Save");
	dialog.setLabelText(QFileDialog::Accept, accept);
	dialog.setLabelText(QFileDialog::Reject, label("_Cancel"));
	if(dialog.windowTitle().isEmpty())
		dialog.setWindowTitle(accept);
}

BOOL ChooseFile(LPOPENFILENAMEW info, bool open)
{
	QFileDialog dialog(Owner(info->hwndOwner), info->lpstrTitle ? Text(info->lpstrTitle) : QString());
	Prepare(dialog, open);
	dialog.setAcceptMode(open ? QFileDialog::AcceptOpen : QFileDialog::AcceptSave);
	dialog.setFileMode(!open ? QFileDialog::AnyFile : (info->Flags & OFN_ALLOWMULTISELECT) ? QFileDialog::ExistingFiles : (info->Flags & OFN_FILEMUSTEXIST) ? QFileDialog::ExistingFile : QFileDialog::AnyFile);
	dialog.setOption(QFileDialog::DontConfirmOverwrite, !(info->Flags & OFN_OVERWRITEPROMPT));
	QStringList filters;
	for(const wchar_t *p = info->lpstrFilter; p && *p;)
	{
		const QString name = Text(p);
		p += wcslen(p) + 1;
		QStringList masks = Text(p).split(QLatin1Char(';'), Qt::SkipEmptyParts);
		p += wcslen(p) + 1;
		for(QString &mask : masks)
			mask = mask.trimmed() == QLatin1String("*.*") ? QStringLiteral("*") : mask.trimmed();
		// Скобки в названии Qt приняла бы за список масок
		filters << QString(name).remove(QRegularExpression(QStringLiteral("\\s*\\([^)]*\\)"))) + QStringLiteral(" (") + masks.join(QLatin1Char(' ')) + QLatin1Char(')');
	}
	if(!filters.isEmpty())
	{
		dialog.setNameFilters(filters);
		dialog.selectNameFilter(filters.value(static_cast<int>(std::clamp<qsizetype>(info->nFilterIndex, 1, filters.size())) - 1));
	}
	if(info->lpstrDefExt)
		dialog.setDefaultSuffix(Text(info->lpstrDefExt));
	if(info->lpstrInitialDir && *info->lpstrInitialDir)
		dialog.setDirectory(QString::fromStdString(NativePath(info->lpstrInitialDir)));
	if(info->lpstrFile && *info->lpstrFile)
	{
		const QFileInfo start(QString::fromStdString(NativePath(info->lpstrFile)));
		if(start.isAbsolute())
			dialog.setDirectory(start.path());
		dialog.selectFile(start.fileName());
	}
	if(Run(dialog) != QDialog::Accepted || dialog.selectedFiles().isEmpty())
		return FALSE;
	if(const qsizetype index = filters.indexOf(dialog.selectedNameFilter()); index >= 0)
		info->nFilterIndex = static_cast<DWORD>(index + 1);
	const QStringList files = dialog.selectedFiles();
	std::wstring result = files.front().toStdWString();
	info->nFileOffset = static_cast<WORD>(result.find_last_of(L'/') + 1);
	info->nFileExtension = static_cast<WORD>(result.find_last_of(L'.') == std::wstring::npos ? 0 : result.find_last_of(L'.') + 1);
	if(files.size() > 1)
	{
		// Папка, затем имена, каждое до нуля
		result.resize(info->nFileOffset - 1);
		for(const QString &file : files)
			result += L'\0' + QFileInfo(file).fileName().toStdWString();
	}
	if(result.size() + 2 > info->nMaxFile)
		return FALSE;
	wmemcpy(info->lpstrFile, result.data(), result.size());
	info->lpstrFile[result.size()] = info->lpstrFile[result.size() + 1] = 0;
	return TRUE;
}

}  // namespace

extern "C"
{

BOOL WINAPI GetOpenFileNameW(LPOPENFILENAMEW info) { return ChooseFile(info, true); }
BOOL WINAPI GetSaveFileNameW(LPOPENFILENAMEW info) { return ChooseFile(info, false); }

LPITEMIDLIST WINAPI SHBrowseForFolderW(LPBROWSEINFOW info)
{
	BrowseStart().clear();
	if(info->lpfn)
		info->lpfn(nullptr, BFFM_INITIALIZED, 0, info->lParam);
	QFileDialog dialog(Owner(info->hwndOwner), Text(info->lpszTitle));
	Prepare(dialog, true);
	dialog.setFileMode(QFileDialog::Directory);
	dialog.setOption(QFileDialog::ShowDirsOnly);
	if(!BrowseStart().empty())
		dialog.setDirectory(QString::fromStdString(NativePath(BrowseStart().c_str())));
	if(Run(dialog) != QDialog::Accepted || dialog.selectedFiles().isEmpty())
		return nullptr;
	const std::wstring path = dialog.selectedFiles().front().toStdWString();
	auto *out = static_cast<wchar_t *>(CoTaskMemAlloc((path.size() + 1) * sizeof(wchar_t)));
	wcscpy(out, path.c_str());
	return reinterpret_cast<LPITEMIDLIST>(out);
}

BOOL WINAPI SHGetPathFromIDListW(LPCITEMIDLIST item, LPWSTR out)
{
	lstrcpynW(out, reinterpret_cast<const wchar_t *>(item), MAX_PATH);
	return TRUE;
}

BOOL WINAPI ChooseFontW(LPCHOOSEFONTW info)
{
	LOGFONTW &log = *info->lpLogFont;
	QFont font(Text(log.lfFaceName));
	font.setPixelSize(std::max(1, std::abs(static_cast<int>(log.lfHeight))));
	font.setWeight(static_cast<QFont::Weight>(log.lfWeight ? std::clamp<int>(log.lfWeight, 1, 1000) : 400));
	font.setItalic(log.lfItalic != 0);
	QFontDialog dialog(font, Owner(info->hwndOwner));
	dialog.setOption(QFontDialog::DontUseNativeDialog);
	if(info->Flags & CF_FIXEDPITCHONLY)
		dialog.setOption(QFontDialog::MonospacedFonts);
	if(Run(dialog) != QDialog::Accepted)
		return FALSE;
	const QFontInfo chosen(dialog.selectedFont());
	log.lfHeight = -chosen.pixelSize();
	log.lfWeight = chosen.weight();
	log.lfItalic = chosen.italic();
	log.lfCharSet = DEFAULT_CHARSET;
	lstrcpynW(log.lfFaceName, dialog.selectedFont().family().toStdWString().c_str(), LF_FACESIZE);
	info->iPointSize = qRound(chosen.pointSizeF() * 10);
	return TRUE;
}

HRESULT WINAPI TaskDialogIndirect(const TASKDIALOGCONFIG *config, int *button, int *radio, BOOL *checked)
{
	QDialog dialog(Owner(config->hwndParent));
	dialog.setWindowTitle(TextOrResource(config->hInstance, config->pszWindowTitle));
	auto *all = new QVBoxLayout(&dialog);
	all->setSpacing(10);
	const auto label = [&](const QString &text, bool large)
	{
		if(text.isEmpty())
			return;
		auto *made = new QLabel(text);
		made->setWordWrap(true);
		made->setMinimumWidth(qs::Scale(360));
		if(large)
		{
			QFont font = made->font();
			font.setPixelSize(font.pixelSize() > 0 ? font.pixelSize() * 4 / 3 : 16);
			made->setFont(font);
		}
		all->addWidget(made);
	};
	label(TextOrResource(config->hInstance, config->pszMainInstruction), true);
	label(TextOrResource(config->hInstance, config->pszContent), false);
	auto *box = new QDialogButtonBox;
	int pressed = IDCANCEL;
	const auto connect = [&](QAbstractButton *source, int id)
	{
		QObject::connect(source, &QAbstractButton::clicked, &dialog, [&, id] { pressed = id; dialog.accept(); });
		if(auto *push = qobject_cast<QPushButton *>(source); push && id == config->nDefaultButton)
			push->setDefault(true);
	};
	const bool links = (config->dwFlags & (TDF_USE_COMMAND_LINKS | TDF_USE_COMMAND_LINKS_NO_ICON)) != 0;
	for(UINT i = 0; i < config->cButtons; i++)
	{
		const QString text = TextOrResource(config->hInstance, config->pButtons[i].pszButtonText);
		if(links)
		{
			auto *link = new QCommandLinkButton(text.section(QLatin1Char('\n'), 0, 0), text.section(QLatin1Char('\n'), 1));
			all->addWidget(link);
			connect(link, config->pButtons[i].nButtonID);
		} else
		{
			connect(box->addButton(text, QDialogButtonBox::ActionRole), config->pButtons[i].nButtonID);
		}
	}
	static constexpr struct
	{
		DWORD flag;
		QDialogButtonBox::StandardButton button;
		int id;
	} standard[] = {{TDCBF_OK_BUTTON, QDialogButtonBox::Ok, IDOK}, {TDCBF_YES_BUTTON, QDialogButtonBox::Yes, IDYES}, {TDCBF_NO_BUTTON, QDialogButtonBox::No, IDNO},
		{TDCBF_CANCEL_BUTTON, QDialogButtonBox::Cancel, IDCANCEL}, {TDCBF_RETRY_BUTTON, QDialogButtonBox::Retry, IDRETRY}, {TDCBF_CLOSE_BUTTON, QDialogButtonBox::Close, IDCLOSE}};
	for(const auto &entry : standard)
	{
		if((config->dwCommonButtons & entry.flag) || (entry.flag == TDCBF_OK_BUTTON && !config->dwCommonButtons && !config->cButtons))
			connect(box->addButton(entry.button), entry.id);
	}
	QCheckBox *check = nullptr;
	if(const QString text = TextOrResource(config->hInstance, config->pszVerificationText); !text.isEmpty())
	{
		check = new QCheckBox(text);
		check->setChecked((config->dwFlags & TDF_VERIFICATION_FLAG_CHECKED) != 0);
		all->addWidget(check);
	}
	all->addWidget(box);
	label(TextOrResource(config->hInstance, config->pszFooter), false);
	Run(dialog);
	if(button)
		*button = pressed;
	if(radio)
		*radio = 0;
	if(checked && check)
		*checked = check->isChecked();
	return S_OK;
}

}  // extern "C"
