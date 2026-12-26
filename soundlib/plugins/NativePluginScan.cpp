/*
 * NativePluginScan.cpp
 * --------------------
 * Purpose: Finds out which plugins a VST3 or CLAP file contains.
 * Notes  : Windows x64 tracker only. The files are examined in a separate process, and the results are remembered.
 */

#include "stdafx.h"
#include "NativePlugin.h"

#ifdef OPENFMT_WITH_VST3

#include "../../common/mptFileTemporary.h"
#include "../../mptrack/Mptrack.h"
#include "../../mptrack/Settings.h"
#include "mpt/binary/hex.hpp"
#ifndef _WIN32
#include "../../mptrack/plugins/VstDefinitions.h"
#include "../../shell/linux/wine.h"
#endif

#include <filesystem>
#include <fstream>
#include <shellapi.h>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr const wchar_t *ScanCommand = L"-openfmt-plugin-scan";
constexpr size_t MaxClasses = 4096, MaxNameLength = 1024;

using ClassID = decltype(VSTPluginLib::classID);

bool IsClap(const mpt::PathString &path)
{
	return !mpt::PathCompareNoCase(path.WithoutTrailingSlash().GetFilenameExtension(), P_(".clap"));
}


uint32 HashClass(const ClassID &id)
{
	uint32 hash = 2166136261u;
	for(char byte : id)
		hash = (hash ^ static_cast<uint8>(byte)) * 16777619u;
	return hash ? hash : 1;
}


std::optional<std::string> ScanCatalog(const mpt::PathString &path)
{
	wchar_t exe[32768]{};
	const DWORD exeLength = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
	std::error_code error;
	const auto absolutePath = std::filesystem::absolute(std::filesystem::path(path.WithoutTrailingSlash().AsNative()), error).wstring();
	if(!exeLength || exeLength >= std::size(exe) || error)
		return std::nullopt;
	const mpt::TempFileGuard output;
	const auto tempFile = output.GetFilename().AsNative();
	std::wstring command = L"\"" + std::wstring(exe) + L"\" " + ScanCommand + L" \"" + absolutePath + L"\" \"" + tempFile + L"\"";
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION child{};
	DWORD timeout = 15000;
#ifndef _WIN32
	if(const std::wstring binary = ResolveNativePluginBinary(path).AsNative(); IsWindowsBinary(binary))
	{
		child.hProcess = RunInWine(FindWindowsHost(L"OpenFMT.exe"), {ScanCommand, WinePath(absolutePath), WinePath(tempFile)}, binary);
		if(!child.hProcess)
			return std::nullopt;
		timeout = 90000;  // Wine may have to prepare its environment first
	} else
#endif
	if(!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
		return std::nullopt;
	if(WaitForSingleObject(child.hProcess, timeout) != WAIT_OBJECT_0)
	{
		TerminateProcess(child.hProcess, 1);
		WaitForSingleObject(child.hProcess, 1000);
	}
	DWORD exitCode = 1;
	GetExitCodeProcess(child.hProcess, &exitCode);
	CloseHandle(child.hThread);
	CloseHandle(child.hProcess);
	if(exitCode)
		return std::nullopt;
	constexpr size_t maxCatalogSize = MaxClasses * (sizeof(ClassID) + sizeof(uint32le) + 1 + MaxNameLength);
	const auto size = std::filesystem::file_size(std::filesystem::path(tempFile), error);
	if(error || size > maxCatalogSize)
		return std::nullopt;
	std::ifstream input{std::filesystem::path(tempFile), std::ios::binary};
	std::string bytes(static_cast<size_t>(size), '\0');
	if(!input.read(bytes.data(), bytes.size()))
		return std::nullopt;
	return bytes;
}


std::optional<std::vector<VSTPluginLib>> ReadCatalog(const mpt::PathString &path, std::string_view bytes)
{
	std::vector<VSTPluginLib> result;
	while(!bytes.empty())
	{
		ClassID id{};
		uint32le size{};
		constexpr size_t headerSize = sizeof(id) + sizeof(size) + 1;
		if(bytes.size() < headerSize || result.size() >= MaxClasses)
			return std::nullopt;
		std::memcpy(id.data(), bytes.data(), id.size());
		std::memcpy(&size, bytes.data() + id.size(), sizeof(size));
		if(size > MaxNameLength || size > bytes.size() - headerSize)
			return std::nullopt;
		const auto name = bytes.substr(headerSize, size);
		auto &plugin = result.emplace_back(&CreateNativePlugin, false, path, mpt::PathString::FromUTF8(std::string(name)));
		plugin.classID = id;
		plugin.pluginId1 = IsClap(path) ? kClapMagic : kVst3Magic;
		plugin.pluginId2 = static_cast<int32>(HashClass(id));
		plugin.shellPluginID = HashClass(id);
		plugin.isInstrument = bytes[headerSize - 1] != 0;
		plugin.category = plugin.isInstrument ? PluginCategory::Synth : PluginCategory::Effect;
		bytes.remove_prefix(headerSize + size);
	}
	return result;
}


#ifndef _WIN32
bool IsVst2(const mpt::PathString &path)
{
	return path.GetFilenameExtension() == P_(".so");
}


intptr_t VSTCALLBACK ProbeCallback(Vst::AEffect *, Vst::VstOpcodeToHost opcode, int32, intptr_t, void *, float)
{
	return opcode == Vst::audioMasterVersion ? Vst::kVstVersion : 0;
}


std::optional<std::vector<NativePluginClass>> ProbeVst2Plugin(const mpt::PathString &path)
{
	const HMODULE library = LoadLibraryW(path.AsNative().c_str());
	if(!library)
		return std::nullopt;
	auto entry = reinterpret_cast<Vst::MainProc>(GetProcAddress(library, "VSTPluginMain"));
	if(!entry)
		entry = reinterpret_cast<Vst::MainProc>(GetProcAddress(library, "main"));
	Vst::AEffect *effect = entry ? entry(ProbeCallback) : nullptr;
	if(!effect || effect->magic != Vst::kEffectMagic || !effect->dispatcher)
		return std::nullopt;
	effect->dispatcher(effect, Vst::effGetPlugCategory, 0, 0, nullptr, 0.0f);
	return std::vector<NativePluginClass>{};
}
#endif


mpt::ustring GetBinaryStamp(const mpt::PathString &path)
{
	WIN32_FILE_ATTRIBUTE_DATA data{};
	if(!GetFileAttributesExW(mpt::support_long_path(ResolveNativePluginBinary(path).AsNative()).c_str(), GetFileExInfoStandard, &data))
		return {};
	return mpt::ufmt::HEX0<8>(data.ftLastWriteTime.dwHighDateTime)
		+ mpt::ufmt::HEX0<8>(data.ftLastWriteTime.dwLowDateTime)
		+ mpt::ufmt::HEX0<8>(data.nFileSizeHigh)
		+ mpt::ufmt::HEX0<8>(data.nFileSizeLow) + UL_(":");
}

}  // namespace


mpt::PathString ResolveNativePluginBinary(const mpt::PathString &path)
{
	return IsClap(path) ? path : ResolveVst3Binary(path);
}


#ifndef _WIN32
bool IsWorkingVst2Plugin(const mpt::PathString &path)
{
	return ScanCatalog(path).has_value();
}
#endif


bool RunPluginScanCommand()
{
	int count = 0;
	const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
	if(!args)
		return false;
	const bool scan = count == 4 && std::wstring_view(args[1]) == ScanCommand;
	if(scan)
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		const auto path = mpt::PathString::FromNative(args[2]);
#ifndef _WIN32
		const auto plugins = IsVst2(path) ? ProbeVst2Plugin(path) : IsClap(path) ? ProbeClapPlugins(path) : ProbeVst3Effects(path);
#else
		const auto plugins = IsClap(path) ? ProbeClapPlugins(path) : ProbeVst3Effects(path);
#endif
		if(plugins)
		{
			std::ofstream out{std::filesystem::path(args[3]), std::ios::binary | std::ios::trunc};
			for(const auto &plugin : *plugins)
			{
				uint32le size{};
				size = static_cast<uint32>(std::min(plugin.name.size(), MaxNameLength));
				out.write(plugin.id.data(), plugin.id.size());
				out.write(reinterpret_cast<const char *>(&size), sizeof(size));
				out.put(plugin.isInstrument ? 1 : 0);
				out.write(plugin.name.data(), size);
			}
			out.close();
			if(!out)
				DeleteFileW(args[3]);
		}
		if(SUCCEEDED(initialized))
			CoUninitialize();
	}
	LocalFree(args);
	return scan;
}


std::vector<VSTPluginLib> ScanNativePlugins(const mpt::PathString &path, bool fromCache)
{
	constexpr size_t maxCachedCatalogSize = 12000;
	const auto section = IsClap(path) ? U_("CLAP Cache v1") : U_("VST3 Cache v2");
	auto &cache = theApp.GetPluginCache();
	const auto key = path.WithoutTrailingSlash().ToUnicode();
	const auto stamp = GetBinaryStamp(path);
	if(fromCache && !stamp.empty())
	{
		const auto record = cache.Read<mpt::ustring>(section, key, U_(""));
		if(record.size() <= stamp.size() + 2 * maxCachedCatalogSize && record.starts_with(stamp))
		{
			const auto encoded = record.substr(stamp.size());
			const auto bytes = mpt::decode_hex(encoded);
			if(bytes.size() * 2 == encoded.size())
			{
				if(auto plugins = ReadCatalog(path, std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())))
					return std::move(*plugins);
			}
		}
	}

	const auto bytes = ScanCatalog(path);
	if(bytes)
	{
		if(auto plugins = ReadCatalog(path, *bytes))
		{
			if(!stamp.empty() && bytes->size() <= maxCachedCatalogSize && stamp == GetBinaryStamp(path))
				cache.Write(section, key, stamp + mpt::encode_hex(mpt::as_span(*bytes)));
			else
				cache.Remove(section, key);
			return std::move(*plugins);
		}
	}
	cache.Remove(section, key);
	return {};
}

OPENMPT_NAMESPACE_END

#endif // OPENFMT_WITH_VST3
