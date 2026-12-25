/*
 * atlbase.h
 * ---------
 * Purpose: Pointers to COM objects and text conversions for builds without the libraries of Microsoft. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#include "atlstr.h"
#include <objbase.h>

#ifndef IID_PPV_ARGS
#define IID_PPV_ARGS(place) __uuidof(**(place)), reinterpret_cast<void **>(place)
#endif

template<typename T>
class CComPtr
{
public:
	CComPtr() = default;
	CComPtr(T *object) : p(object) { if(p) p->AddRef(); }
	CComPtr(const CComPtr &other) : CComPtr(other.p) {}
	CComPtr(CComPtr &&other) noexcept : p(std::exchange(other.p, nullptr)) {}
	~CComPtr() { Release(); }
	CComPtr &operator=(CComPtr other) noexcept { std::swap(p, other.p); return *this; }
	T *operator->() const { return p; }
	T &operator*() const { return *p; }
	T **operator&() { return &p; }
	operator T *() const { return p; }
	bool operator!() const { return !p; }
	void Release() { if(T *old = std::exchange(p, nullptr)) old->Release(); }
	void Attach(T *object) { Release(); p = object; }
	T *Detach() { return std::exchange(p, nullptr); }
	T *p = nullptr;
};

template<typename T>
class CComQIPtr : public CComPtr<T>
{
public:
	CComQIPtr() = default;
	CComQIPtr(IUnknown *object) { if(object) object->QueryInterface(__uuidof(T), reinterpret_cast<void **>(&this->p)); }
};

// Текст живёт, пока жив сам переводчик
struct CW2A
{
	explicit CW2A(const wchar_t *text) : m_text(text ? NarrowText(text, wcslen(text)) : std::string()) {}
	operator char *() { return m_text.data(); }
	std::string m_text;
};
struct CA2W
{
	explicit CA2W(const char *text, UINT = 0) : m_text(text ? WideText(text, strlen(text)) : std::wstring()) {}
	operator wchar_t *() { return m_text.data(); }
	std::wstring m_text;
};
struct CT2W
{
	explicit CT2W(const wchar_t *text) : m_text(text ? text : L"") {}
	operator wchar_t *() { return m_text.data(); }
	std::wstring m_text;
};
using CT2A = CW2A;
using CA2T = CA2W;
using CW2T = CT2W;
#define USES_CONVERSION static_cast<void>(0)
