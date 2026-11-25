#pragma once
// Forced-include for the interop test: MSVC's bounds-checked sscanf_s with
// only numeric conversions behaves like sscanf.
#include <cstdio>
#ifndef _MSC_VER
#define sscanf_s sscanf
#endif
