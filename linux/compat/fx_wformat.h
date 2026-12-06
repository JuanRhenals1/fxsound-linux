/*
FxSound - Linux compatibility layer
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.

Wide-character printf/scanf and stream I/O with Microsoft semantics.

The FxSound sources were written for MSVC, where "%s" and "%c" inside a
wide format string (swprintf, fwprintf, swscanf...) refer to wchar_t data.
glibc follows the C standard, where they mean char data and "%ls"/"%lc"
are needed for wchar_t. MSVC also has a 2-argument swprintf without a
buffer size. These wrappers translate the format string at run time so the
original code works unchanged on Linux. They are meant for the legacy
sources only, which are compiled with long as a 32-bit type (fx_legacy.h),
so "%ld" is also turned into "%d".

Streams: glibc fixes a FILE's orientation (byte or wide) at the first
operation, so the MSVC habit of mixing fgetws() and fgets() on one file
fails there (the preset reader does exactly that). fgetws() and fwprintf()
are therefore routed through byte I/O with UTF-8 conversion, which keeps
every stream byte-oriented. Preset files are ASCII or UTF-8.
*/
#ifndef FX_LINUX_WFORMAT_H
#define FX_LINUX_WFORMAT_H

#ifdef __cplusplus

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <cstdint>
#include <string>
#include <vector>

namespace fxcompat {

/* Translate an MSVC wide format string into a glibc one. */
inline std::wstring msWideFormat(const wchar_t *fmt, bool scanf_style)
{
    std::wstring out;
    if (!fmt) return out;
    for (const wchar_t *p = fmt; *p; ) {
        if (*p != L'%') { out += *p++; continue; }
        out += *p++;                                   /* '%' */
        if (*p == L'%') { out += *p++; continue; }
        if (scanf_style && *p == L'*') out += *p++;    /* assignment suppression */
        while (*p && wcschr(L"-+ #0'", *p)) out += *p++; /* flags */
        while (*p && (iswdigit(*p) || *p == L'*')) out += *p++; /* width */
        if (*p == L'.') { out += *p++; while (*p && (iswdigit(*p) || *p == L'*')) out += *p++; }
        /* length modifier */
        wchar_t len = 0;
        if (*p == L'I' && p[1] == L'6' && p[2] == L'4') { out += L"ll"; p += 3; len = L'L'; }
        else if (*p == L'I' && p[1] == L'3' && p[2] == L'2') { p += 3; }
        else if (*p == L'w') { len = L'l'; p++; }
        else if (*p == L'h' || *p == L'l' || *p == L'L' || *p == L'z' || *p == L'j' || *p == L't' || *p == L'q') {
            len = *p;
            std::wstring mod(1, *p++);
            if ((len == L'h' || len == L'l') && *p == len) mod += *p++;
            /* keep the modifier unless it is h on a string/char (MS = narrow) */
            if (!(len == L'h' && (*p == L's' || *p == L'c' || *p == L'S' || *p == L'C'))) out += mod;
        }
        if (!*p) break;
        wchar_t conv = *p++;
        switch (conv) {
        case L's': case L'c':
            if (len == 0 || len == L'l') out += L'l';     /* MS: wide by default */
            out += conv;
            break;
        case L'S': out += L's'; break;                    /* MS: narrow */
        case L'C': out += L'c'; break;
        case L'[':
            if (len == 0 || len == L'l') out += L'l';
            out += conv;
            if (*p == L'^') out += *p++;
            if (*p == L']') out += *p++;
            while (*p && *p != L']') out += *p++;
            if (*p) out += *p++;
            break;
        case L'd': case L'i': case L'u': case L'x': case L'X': case L'o':
            /* The legacy sources are built with long == 32 bits (see
               fx_legacy.h), so "%ld" receives an int: drop the "l". */
            if (len == L'l' && !out.empty() && out.back() == L'l') out.pop_back();
            out += conv;
            break;
        default:
            out += conv;
            break;
        }
    }
    return out;
}

/* Append the UTF-8 encoding of a wide string. */
inline void appendUtf8(std::string &out, const wchar_t *w, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t c = (uint32_t)w[i];
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | (c >> 6)); out += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += (char)(0xE0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
        else { out += (char)(0xF0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 0x3F)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
    }
}

/* vswprintf into a growing buffer. */
inline std::wstring vformatWide(const wchar_t *fmt, va_list ap)
{
    std::wstring f = msWideFormat(fmt, false);
    std::vector<wchar_t> buf(512);
    for (;;) {
        va_list cp; va_copy(cp, ap);
        int r = std::vswprintf(buf.data(), buf.size(), f.c_str(), cp);
        va_end(cp);
        if (r >= 0) return std::wstring(buf.data(), (size_t)r);
        if (buf.size() > (1u << 22)) return std::wstring();
        buf.resize(buf.size() * 4);
    }
}

} // namespace fxcompat

/* fgetws() on a byte-oriented stream: reads one UTF-8 line (bytes that are
   not valid UTF-8 are taken as Latin-1, like an MSVC ANSI text file). */
inline wchar_t *fx_ms_fgetws(wchar_t *buf, int n, FILE *fp)
{
    if (!buf || n <= 0 || !fp) return nullptr;
    int count = 0;
    int c = 0;
    while (count < n - 1 && (c = fgetc(fp)) != EOF) {
        uint32_t cp = (uint32_t)c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) {
            uint32_t v = (uint32_t)c & (0x3F >> extra);
            int got = 0;
            int bytes[3];
            for (; got < extra; got++) {
                int d = fgetc(fp);
                bytes[got] = d;
                if (d == EOF || (d & 0xC0) != 0x80) break;
                v = (v << 6) | (d & 0x3F);
            }
            if (got == extra) cp = v;
            else { for (int k = got; k >= 0; k--) if (bytes[k] != EOF) ungetc(bytes[k], fp); }
        }
        buf[count++] = (wchar_t)cp;
        if (cp == L'\n') break;
    }
    if (count == 0) return nullptr;
    buf[count] = 0;
    return buf;
}

inline int fx_ms_fputws(const wchar_t *s, FILE *fp)
{
    std::string out;
    fxcompat::appendUtf8(out, s, wcslen(s));
    return fputs(out.c_str(), fp) < 0 ? -1 : 0;
}

/* MSVC legacy swprintf(buffer, format, ...) with no size. */
inline int fx_ms_swprintf(wchar_t *buf, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, false);
    int r = std::vswprintf(buf, 1 << 15, f.c_str(), ap);
    va_end(ap);
    return r;
}
/* Standard swprintf(buffer, size, format, ...). */
inline int fx_ms_swprintf(wchar_t *buf, size_t n, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, false);
    int r = std::vswprintf(buf, n, f.c_str(), ap);
    va_end(ap);
    return r;
}
inline int fx_ms_swprintf_s(wchar_t *buf, size_t n, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, false);
    int r = std::vswprintf(buf, n, f.c_str(), ap);
    va_end(ap);
    return r;
}
inline int fx_ms_fwprintf(FILE *fp, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring w = fxcompat::vformatWide(fmt, ap);
    va_end(ap);
    std::string out;
    fxcompat::appendUtf8(out, w.data(), w.size());
    if (fwrite(out.data(), 1, out.size(), fp) != out.size()) return -1;
    return (int)w.size();
}
inline int fx_ms_wprintf(const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, false);
    int r = std::vwprintf(f.c_str(), ap);
    va_end(ap);
    return r;
}
inline int fx_ms_swscanf(const wchar_t *src, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, true);
    int r = std::vswscanf(src, f.c_str(), ap);
    va_end(ap);
    return r;
}
inline int fx_ms_fwscanf(FILE *fp, const wchar_t *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    std::wstring f = fxcompat::msWideFormat(fmt, true);
    int r = std::vfwscanf(fp, f.c_str(), ap);
    va_end(ap);
    return r;
}

#define swprintf fx_ms_swprintf
#define swprintf_s fx_ms_swprintf_s
#define _swprintf fx_ms_swprintf
#define wsprintf fx_ms_swprintf
#define wsprintfW fx_ms_swprintf
#define fwprintf fx_ms_fwprintf
#define fgetws fx_ms_fgetws
#define fputws fx_ms_fputws
#define wprintf fx_ms_wprintf
#define swscanf fx_ms_swscanf
#define fwscanf fx_ms_fwscanf

#endif /* __cplusplus */

/* Narrow MSVC "secure" helpers used in a few places. */
#ifndef sprintf_s
#define sprintf_s snprintf
#endif

#endif /* FX_LINUX_WFORMAT_H */
