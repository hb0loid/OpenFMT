// Настройки LAME для сборки под Linux
#pragma once
#define STDC_HEADERS 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_STDINT_H 1
#define HAVE_STRCHR 1
#define HAVE_MEMCPY 1
#define HAVE_UTIME 1
#define PACKAGE "lame"
#define PROTOTYPES 1
#define USE_FAST_LOG 1
#define LAME_LIBRARY_BUILD
#ifdef __SSE2__
#define HAVE_SSE2_INTRINSICS
#endif
typedef double ieee754_float64_t;
typedef float ieee754_float32_t;
