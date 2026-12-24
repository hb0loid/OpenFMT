/*
 * ImportPatch.h
 * -------------
 * Purpose: Replaces a Windows function in the import table of our own executable.
 * Notes  : MFC слинкован статически, поэтому его вызовы тоже идут через эту таблицу.
 *          Чужие DLL (comctl32, uxtheme, плагины) не задеты.
 * Authors: OpenFMT
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

OPENMPT_NAMESPACE_BEGIN

template<typename T>
bool PatchImport(const char *dll, const char *function, void *hook, T &original)
{
#ifdef OPENFMT_QT
	// Вызовы оконных функций ведут в слой на Qt, у него своя таблица
	if(void *previous = nullptr; QS_HookFunction(function, hook, &previous))
	{
		original = reinterpret_cast<T>(previous);
		return true;
	}
#endif
	auto base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
	const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
	const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if(!dir.VirtualAddress)
		return false;
	for(auto imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); imp->Name; imp++)
	{
		if(lstrcmpiA(reinterpret_cast<const char *>(base + imp->Name), dll))
			continue;
		auto names = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
		auto thunks = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
		for(; names->u1.AddressOfData; names++, thunks++)
		{
			if(IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
				continue;
			const auto byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
			if(strcmp(reinterpret_cast<const char *>(byName->Name), function))
				continue;
			DWORD protect = 0;
			if(!VirtualProtect(&thunks->u1.Function, sizeof(thunks->u1.Function), PAGE_READWRITE, &protect))
				return false;
			original = reinterpret_cast<T>(thunks->u1.Function);
			thunks->u1.Function = reinterpret_cast<ULONG_PTR>(hook);
			VirtualProtect(&thunks->u1.Function, sizeof(thunks->u1.Function), protect, &protect);
			return true;
		}
	}
	return false;
}

OPENMPT_NAMESPACE_END
