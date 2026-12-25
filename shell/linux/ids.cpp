/*
 * ids.cpp
 * -------
 * Purpose: Identifiers of interfaces that in Windows come from uuid.lib.
 * Authors: OpenFMT
 */

#define INITGUID
#include <windows.h>
#include <guiddef.h>

#include <ole2.h>
#include <msctf.h>
#include <shobjidl.h>

// Эти два заголовок только объявляет
extern "C" const IID IID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
extern "C" const CLSID CLSID_TF_InputProcessorProfiles = {0x33C53A50, 0xF456, 0x4884, {0xB0, 0x49, 0x85, 0xFD, 0x64, 0x3E, 0xCF, 0xED}};
