/*
 * mptPathString.h
 * ---------------
 * Purpose: Wrapper class around the platform-native representation of path names. Should be the only type that is used to store path names.
 * Notes  : Currently none.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "mpt/base/detect.hpp"
#include "mpt/base/namespace.hpp"
#include "mpt/path/basic_path.hpp"
#include "mpt/path/native_path.hpp"
#include "mpt/path/os_path.hpp"
#include "mpt/string/types.hpp"

#if defined(MODPLUG_TRACKER)
#include "mpt/string_transcode/transcode.hpp"
#endif

#include "mptString.h"

#if defined(MODPLUG_TRACKER) && MPT_OS_WINDOWS
#include <windows.h>
#endif



OPENMPT_NAMESPACE_BEGIN



namespace mpt
{



#if defined(MPT_ENABLE_CHARSET_LOCALE)

using PathString = mpt::native_path;

#define MPT_PATHSTRING_LITERAL(x) MPT_OS_PATH_LITERAL( x )
#if defined(MPT_WITH_WINAPI_TYPES) && !MPT_OS_WINDOWS
// В исходниках папки пишутся через обратную черту
inline PathString PathStringFromLiteral(PathString::raw_path_type path)
{
	for(auto &c : path)
	{
		if(c == L'\\')
			c = L'/';
	}
	return PathString::FromNative(path);
}
#define MPT_PATHSTRING(x) mpt::PathStringFromLiteral(MPT_OS_PATH_LITERAL( x ))
#else
#define MPT_PATHSTRING(x) mpt::PathString::FromNative(MPT_OS_PATH_LITERAL( x ))
#endif

#else // !MPT_ENABLE_CHARSET_LOCALE

using PathString = mpt::BasicPathString<mpt::Utf8PathTraits, false>;

#define MPT_PATHSTRING_LITERAL(x) ( x )
#define MPT_PATHSTRING(x) mpt::PathString::FromNative( x )

#endif // MPT_ENABLE_CHARSET_LOCALE

using RawPathString = PathString::raw_path_type;

#define PC_(x) MPT_PATHSTRING_LITERAL(x)
#define PL_(x) MPT_PATHSTRING_LITERAL(x)
#define P_(x) MPT_PATHSTRING(x)



template <typename T, typename std::enable_if<std::is_same<T, mpt::PathString>::value, bool>::type = true>
inline mpt::ustring ToUString(const T &x)
{
	return x.ToUnicode();
}



#if defined(MPT_EXTERNAL_SAMPLES)

// Файлы, на которые ссылается модуль (сэмплы, библиотеки _lib), записаны в нём
// так, как их понимает Windows: с обратными чертами и без различия больших и
// малых букв. Здесь такое имя находится на диске; не нашлось — вернётся как есть.
#if MPT_OS_WINDOWS
inline mpt::PathString FindStoredPath(mpt::PathString path) { return path; }
#else
mpt::PathString FindStoredPath(const mpt::PathString &path);
mpt::PathString RelativePathToAbsolute(const mpt::PathString &path, const mpt::PathString &relativeTo);
#endif // MPT_OS_WINDOWS

#endif // MPT_EXTERNAL_SAMPLES



#if defined(MODPLUG_TRACKER)



#if MPT_OS_WINDOWS



// Relative / absolute paths conversion

mpt::PathString AbsolutePathToRelative(const mpt::PathString &p, const mpt::PathString &relativeTo); // similar to std::fs::path::lexically_approximate
	
mpt::PathString RelativePathToAbsolute(const mpt::PathString &p, const mpt::PathString &relativeTo);



#if !MPT_OS_WINDOWS_WINRT
inline int PathCompareNoCase(const PathString &a, const PathString &b)
{
	return lstrcmpi(a.AsNative().c_str(), b.AsNative().c_str());
}
#endif // !MPT_OS_WINDOWS_WINRT



#elif defined(MPT_WITH_WINAPI_TYPES)



mpt::PathString AbsolutePathToRelative(const mpt::PathString &p, const mpt::PathString &relativeTo);

inline int PathCompareNoCase(const PathString &a, const PathString &b)
{
	return _tcsicmp(mpt::ToWin(a.ToUnicode()).c_str(), mpt::ToWin(b.ToUnicode()).c_str());
}



#endif // MPT_OS_WINDOWS



template <typename Tstring>
inline Tstring SanitizePathComponent(const Tstring &str)
{
	return mpt::transcode<Tstring>(mpt::native_path::FromNative(mpt::transcode<mpt::native_path::raw_path_type>(str)).AsSanitizedComponent().AsNative());
}



#endif // MODPLUG_TRACKER



} // namespace mpt



OPENMPT_NAMESPACE_END
