// Forced into every file of the SDK by CMakeLists.txt: what it takes for granted from Microsoft's compiler.
#pragma once
#include "volk.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <codecvt>
#include <locale>
#ifndef _MSC_VER
#include <cstddef>
template <typename T, size_t N> constexpr size_t portCount(const T (&)[N]) { return N; }
#define _countof(a) portCount(a)
template <size_t N> inline int wcscpy_s(wchar_t (&to)[N], const wchar_t *from) { std::wcsncpy(to, from, N - 1); to[N - 1] = 0; return 0; }
inline int wcscpy_s(wchar_t *to, size_t n, const wchar_t *from) { std::wcsncpy(to, from, n - 1); to[n - 1] = 0; return 0; }
inline int strcpy_s(char *to, size_t n, const char *from) { std::snprintf(to, n, "%s", from); return 0; }
#define sprintf_s snprintf
inline int wcstombs_s(size_t *done, char *to, size_t n, const wchar_t *from, size_t)
{
    size_t i = 0;
    for (; from[i] && i + 1 < n; ++i) // resource names: plain ASCII
        to[i] = static_cast<char>(from[i]);
    to[i] = 0;
    if (done)
        *done = i + 1;
    return 0;
}
#endif
#ifndef FFX_UNUSED
#define FFX_UNUSED(x) ((void)(x))
#endif
