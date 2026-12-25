/*
 * mptPathString.cpp
 * -----------------
 * Purpose: Wrapper class around the platform-native representation of path names. Should be the only type that is used to store path names.
 * Notes  : Currently none.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "mptPathString.h"

#include <vector>

#if defined(MPT_EXTERNAL_SAMPLES) && !MPT_OS_WINDOWS
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <system_error>
#endif

#if defined(MODPLUG_TRACKER) && MPT_OS_WINDOWS
#include <tchar.h>
#endif

OPENMPT_NAMESPACE_BEGIN



namespace mpt
{



#if defined(MODPLUG_TRACKER) && MPT_OS_WINDOWS



// Convert an absolute path to a path that's relative to "&relativeTo".
mpt::PathString AbsolutePathToRelative(const mpt::PathString &path, const mpt::PathString &relativeTo)
{
	using namespace path_literals;
	using char_type = RawPathString::value_type;
	mpt::PathString result = path;
	if(path.empty() || relativeTo.empty())
	{
		return result;
	}
	if(!_tcsncicmp(relativeTo.AsNative().c_str(), path.AsNative().c_str(), relativeTo.AsNative().length()))
	{
		// Path is OpenMPT's directory or a sub directory ("C:\OpenMPT\Somepath" => ".\Somepath")
		result = mpt::PathString::FromNative(L<char_type>(".\\")); // ".\"
		result += mpt::PathString::FromNative(path.AsNative().substr(relativeTo.AsNative().length()));
	} else if(!_tcsncicmp(relativeTo.AsNative().c_str(), path.AsNative().c_str(), 2))
	{
		// Path is on the same drive as OpenMPT ("C:\Somepath" => "\Somepath")
		result = mpt::PathString::FromNative(path.AsNative().substr(2));
	}
	return result;
}


// Convert a path that is relative to "&relativeTo" to an absolute path.
mpt::PathString RelativePathToAbsolute(const mpt::PathString &path, const mpt::PathString &relativeTo)
{
	using namespace path_literals;
	using char_type = RawPathString::value_type;
	mpt::PathString result = path;
	if(path.empty() || relativeTo.empty())
	{
		return result;
	}
	if(path.length() >= 2 && path.AsNative()[0] == L<char_type>('\\') && path.AsNative()[1] == L<char_type>('\\'))
	{
		// Network / UNC paths
		return result;
	} if(path.length() >= 1 && path.AsNative()[0] == L<char_type>('\\'))
	{
		// Path is on the same drive as relativeTo ("\Somepath\" => "C:\Somepath\")
		result = mpt::PathString::FromNative(relativeTo.AsNative().substr(0, 2));
		result += mpt::PathString(path);
	} else if(path.length() >= 2 && path.AsNative().substr(0, 2) == L<char_type>(".\\"))
	{
		// Path is in relativeTo or a sub directory (".\Somepath\" => "C:\OpenMPT\Somepath\")
		result = relativeTo; // "C:\OpenMPT\"
		result += mpt::PathString::FromNative(path.AsNative().substr(2));
	} else if(path.length() < 3 || path.AsNative()[1] != L<char_type>(':') || path.AsNative()[2] != L<char_type>('\\'))
	{
		// Any other path not starting with drive letter
		result = relativeTo;  // "C:\OpenMPT\"
		result += mpt::PathString(path);
	}
	return result;
}



#elif defined(MODPLUG_TRACKER) && defined(MPT_WITH_WINAPI_TYPES)



// Convert an absolute path to a path that's relative to "&relativeTo".
mpt::PathString AbsolutePathToRelative(const mpt::PathString &path, const mpt::PathString &relativeTo)
{
	const auto own = path.AsNative(), base = relativeTo.AsNative();
	if(base.empty() || own.length() <= base.length() || own.compare(0, base.length(), base) != 0)
		return path;
	return mpt::PathString::FromNative(PL_("./") + own.substr(base.length()));
}



#endif // MODPLUG_TRACKER && MPT_OS_WINDOWS



#if defined(MPT_EXTERNAL_SAMPLES) && !MPT_OS_WINDOWS



static bool SameNameNoCase(const std::string &a, const std::string &b)
{
	const std::wstring wideA = mpt::ToWide(mpt::Charset::UTF8, a), wideB = mpt::ToWide(mpt::Charset::UTF8, b);
	return std::equal(wideA.begin(), wideA.end(), wideB.begin(), wideB.end(), [](wchar_t x, wchar_t y) { return x == y || std::towlower(x) == std::towlower(y); });
}


static mpt::PathString PathFromStd(const std::string &path)
{
	const auto raw = std::filesystem::path(path).string<RawPathString::value_type>();
	return mpt::PathString::FromNative(RawPathString(raw.begin(), raw.end()));
}


mpt::PathString FindStoredPath(const mpt::PathString &path)
{
	std::error_code ec;
	std::string native = std::filesystem::path(path.AsNative().c_str()).native();
	if(native.empty() || std::filesystem::exists(native, ec))
		return path;
	std::replace(native.begin(), native.end(), '\\', '/');
	if(std::filesystem::exists(native, ec))
		return PathFromStd(native);

	// Спускаемся по одной папке: точное имя, а без него — такое же с другими буквами.
	std::filesystem::path found;
	for(const std::filesystem::path &part : std::filesystem::path(native))
	{
		const std::filesystem::path next = found / part;
		if(std::filesystem::exists(next, ec))
		{
			found = next;
			continue;
		}
		std::filesystem::path match;
		for(std::filesystem::directory_iterator it(found.empty() ? std::filesystem::path(".") : found, ec), end; !ec && it != end; it.increment(ec))
		{
			// Из нескольких подходящих — первое по алфавиту: порядок на диске случаен.
			const std::filesystem::path name = it->path().filename();
			if(SameNameNoCase(name.native(), part.native()) && (match.empty() || name < match))
				match = name;
		}
		if(match.empty())
			return path;
		found /= match;
	}
	return PathFromStd(found.native());
}


// Convert a path that is relative to "&relativeTo" to an absolute path.
mpt::PathString RelativePathToAbsolute(const mpt::PathString &path, const mpt::PathString &relativeTo)
{
	const RawPathString &native = path.AsNative();
	if(native.empty() || relativeTo.empty() || native[0] == '/')
		return path;
	// Paths with a drive letter or a leading backslash have no counterpart here.
	if(native[0] == '\\' || (native.length() >= 2 && native[1] == ':'))
		return path;
	return FindStoredPath(relativeTo + path);
}



#endif // MPT_EXTERNAL_SAMPLES && !MPT_OS_WINDOWS



} // namespace mpt



OPENMPT_NAMESPACE_END
