/*
 * client.h
 * --------
 * Purpose: Microsoft::WRL::ComPtr for builds without the libraries of Microsoft. Written from scratch.
 * Authors: OpenFMT
 */

#pragma once

#include <objbase.h>
#include <utility>

namespace Microsoft::WRL
{

template<typename T>
class ComPtr
{
public:
	ComPtr() = default;
	ComPtr(std::nullptr_t) {}
	ComPtr(T *object) : m_object(object) { if(m_object) m_object->AddRef(); }
	ComPtr(const ComPtr &other) : ComPtr(other.m_object) {}
	ComPtr(ComPtr &&other) noexcept : m_object(std::exchange(other.m_object, nullptr)) {}
	~ComPtr() { Reset(); }
	ComPtr &operator=(ComPtr other) noexcept { std::swap(m_object, other.m_object); return *this; }
	T *operator->() const { return m_object; }
	T *Get() const { return m_object; }
	T **operator&() { return ReleaseAndGetAddressOf(); }
	T **GetAddressOf() { return &m_object; }
	T *const *GetAddressOf() const { return &m_object; }
	T **ReleaseAndGetAddressOf() { Reset(); return &m_object; }
	explicit operator bool() const { return m_object != nullptr; }
	void Reset() { if(T *old = std::exchange(m_object, nullptr)) old->Release(); }
	void Attach(T *object) { Reset(); m_object = object; }
	T *Detach() { return std::exchange(m_object, nullptr); }
	template<typename U> HRESULT As(U **out) const { return m_object->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out)); }
	template<typename U> HRESULT As(ComPtr<U> *out) const { return As(out->ReleaseAndGetAddressOf()); }

private:
	T *m_object = nullptr;
};

}  // namespace Microsoft::WRL
