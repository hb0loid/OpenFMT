/*
 * widestream.h
 * ------------
 * Purpose: std::ifstream and std::ofstream that open a file by a wide name, as they do in Windows.
 * Notes  : For sources that rely on it and are otherwise left alone.
 * Authors: OpenFMT
 */

#pragma once

#include <filesystem>
#include <fstream>

namespace std
{
struct WideIfstream : ifstream
{
	WideIfstream(const wchar_t *name, ios_base::openmode mode) : ifstream(filesystem::path(name), mode) {}
};
struct WideOfstream : ofstream
{
	WideOfstream(const wchar_t *name, ios_base::openmode mode) : ofstream(filesystem::path(name), mode) {}
};
}  // namespace std

#define ifstream WideIfstream
#define ofstream WideOfstream
