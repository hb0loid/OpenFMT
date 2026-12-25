/*
 * platform.h
 * ----------
 * Purpose: Included before everything else when the tracker is built for Linux.
 * Notes  : The types and constants of the Windows API come from the headers of Wine, its functions from shell/qt and shell/linux.
 *          Characters are as wide as in Linux (32 bits).
 * Authors: OpenFMT
 */

#pragma once

#ifdef __cplusplus
// Дальше появятся макросы Windows, по которым Qt решил бы, что собирается под неё
#ifndef QT_NO_KEYWORDS
#define QT_NO_KEYWORDS  // слово forever в ядре микросхем — своё
#endif
#include <QtCore/qglobal.h>
#endif

#define MPT_WITH_WINAPI_TYPES  // строки, рассчитанные на функции Windows, есть и здесь
#define WINE_UNIX_LIB          // обычные вызовы Linux вместо вызовов Windows
#define NOMINMAX
#define WINE_UNICODE_NATIVE
#define WINE_NO_UNICODE_MACROS_CHECK
#define _WINSOCKAPI_           // сеть у Linux своя
#define _WINSOCK2API_
#define __ms_va_list va_list
#define __forceinline inline
#define __w64
#define __single_inheritance
#define _TRUNCATE static_cast<size_t>(-1)

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
