/*
 * unknown.cpp
 * -----------
 * Purpose: Identifier of IUnknown: some versions of Wine's headers define it, others only declare it.
 * Authors: OpenFMT
 */

struct Identifier
{
	unsigned int first;
	unsigned short second, third;
	unsigned char rest[8];
};

extern "C"
{
extern __attribute__((weak, visibility("default"))) const Identifier IID_IUnknown;
const Identifier IID_IUnknown = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
}
