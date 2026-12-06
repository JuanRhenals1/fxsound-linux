/*
FxSound - Linux compatibility layer
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Linux implementations of the small Win32 subset declared in compat/windows.h.

The registry is emulated with a per-user text file:
    $XDG_CONFIG_HOME/fxsound/registry.ini   (default ~/.config/fxsound)
Set FXSOUND_REGISTRY_FILE to use another file (handy for tests).
*/
#include "windows.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <vector>

/* ------------------------------------------------------------------ */
/* UTF-8 <-> wchar_t (UTF-32 on Linux), independent of the C locale.   */
/* ------------------------------------------------------------------ */
namespace {

std::string toUtf8(const wchar_t *w, int len = -1)
{
    std::string out;
    if (!w) return out;
    for (int i = 0; len < 0 ? w[i] != 0 : i < len; ++i) {
        uint32_t c = (uint32_t)w[i];
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | (c >> 6)); out += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += (char)(0xE0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
        else { out += (char)(0xF0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 0x3F)); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
    }
    return out;
}

std::wstring fromUtf8(const char *s, int len = -1)
{
    std::wstring out;
    if (!s) return out;
    const unsigned char *p = (const unsigned char *)s;
    const unsigned char *end = len < 0 ? p + strlen(s) : p + len;
    while (p < end) {
        uint32_t c = *p++;
        int extra = 0;
        if (c >= 0xF0) { c &= 0x07; extra = 3; }
        else if (c >= 0xE0) { c &= 0x0F; extra = 2; }
        else if (c >= 0xC0) { c &= 0x1F; extra = 1; }
        else if (c >= 0x80) { c = 0xFFFD; }
        while (extra-- > 0 && p < end && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        out += (wchar_t)c;
    }
    return out;
}

std::wstring lower(const std::wstring &s)
{
    std::wstring r(s);
    for (auto &c : r) c = (wchar_t)towlower(c);
    return r;
}

} // namespace

extern "C" {

int MultiByteToWideChar(UINT, DWORD, const char *src, int srclen, wchar_t *dst, int dstlen)
{
    std::wstring w = fromUtf8(src, srclen);
    int needed = (int)w.size() + (srclen < 0 ? 1 : 0);   /* -1 means include the terminator */
    if (dstlen == 0) return needed;
    if (dstlen < needed) return 0;
    memcpy(dst, w.c_str(), needed * sizeof(wchar_t));
    return needed;
}

int WideCharToMultiByte(UINT, DWORD, const wchar_t *src, int srclen, char *dst, int dstlen, const char *, BOOL *used)
{
    if (used) *used = FALSE;
    std::string s = toUtf8(src, srclen);
    int needed = (int)s.size() + (srclen < 0 ? 1 : 0);
    if (dstlen == 0) return needed;
    if (dstlen < needed) return 0;
    memcpy(dst, s.c_str(), needed);
    return needed;
}

/* ------------------------------------------------------------------ */
/* Time                                                                */
/* ------------------------------------------------------------------ */
static const int64_t kEpochDiff100ns = 116444736000000000LL; /* 1601 -> 1970 */

static void tmToSystemTime(const struct tm &t, int ms, LPSYSTEMTIME st)
{
    st->wYear = (WORD)(t.tm_year + 1900); st->wMonth = (WORD)(t.tm_mon + 1);
    st->wDayOfWeek = (WORD)t.tm_wday; st->wDay = (WORD)t.tm_mday;
    st->wHour = (WORD)t.tm_hour; st->wMinute = (WORD)t.tm_min; st->wSecond = (WORD)t.tm_sec;
    st->wMilliseconds = (WORD)ms;
}

void GetSystemTime(LPSYSTEMTIME st)
{
    struct timeval tv; gettimeofday(&tv, nullptr);
    struct tm t; gmtime_r(&tv.tv_sec, &t);
    tmToSystemTime(t, (int)(tv.tv_usec / 1000), st);
}

void GetLocalTime(LPSYSTEMTIME st)
{
    struct timeval tv; gettimeofday(&tv, nullptr);
    struct tm t; localtime_r(&tv.tv_sec, &t);
    tmToSystemTime(t, (int)(tv.tv_usec / 1000), st);
}

static void set100ns(LPFILETIME ft, int64_t v)
{
    ft->dwLowDateTime = (DWORD)(v & 0xFFFFFFFF);
    ft->dwHighDateTime = (DWORD)((uint64_t)v >> 32);
}
static int64_t get100ns(const FILETIME *ft)
{
    return (int64_t)(((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime);
}

BOOL SystemTimeToFileTime(const SYSTEMTIME *st, LPFILETIME ft)
{
    struct tm t = {};
    t.tm_year = st->wYear - 1900; t.tm_mon = st->wMonth - 1; t.tm_mday = st->wDay;
    t.tm_hour = st->wHour; t.tm_min = st->wMinute; t.tm_sec = st->wSecond;
    time_t secs = timegm(&t);
    set100ns(ft, (int64_t)secs * 10000000LL + st->wMilliseconds * 10000LL + kEpochDiff100ns);
    return TRUE;
}

BOOL FileTimeToSystemTime(const FILETIME *ft, LPSYSTEMTIME st)
{
    int64_t v = get100ns(ft) - kEpochDiff100ns;
    time_t secs = (time_t)(v / 10000000LL);
    struct tm t; gmtime_r(&secs, &t);
    tmToSystemTime(t, (int)((v % 10000000LL) / 10000), st);
    return TRUE;
}

LONG CompareFileTime(const FILETIME *a, const FILETIME *b)
{
    int64_t x = get100ns(a), y = get100ns(b);
    return x < y ? -1 : (x > y ? 1 : 0);
}

BOOL QueryPerformanceCounter(LARGE_INTEGER *c)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    c->QuadPart = (LONGLONG)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000LL; return TRUE; }

DWORD GetTickCount(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* ------------------------------------------------------------------ */
/* Files                                                               */
/* ------------------------------------------------------------------ */
struct FxFileHandle { int fd; };

HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disp, DWORD, HANDLE)
{
    int flags = 0;
    if ((access & GENERIC_READ) && (access & GENERIC_WRITE)) flags = O_RDWR;
    else if (access & GENERIC_WRITE) flags = O_WRONLY;
    else flags = O_RDONLY;
    switch (disp) {
    case CREATE_NEW: flags |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: flags |= O_CREAT | O_TRUNC; break;
    case OPEN_ALWAYS: flags |= O_CREAT; break;
    default: break;
    }
    int fd = open(toUtf8(name).c_str(), flags, 0644);
    if (fd < 0) return INVALID_HANDLE_VALUE;
    return new FxFileHandle{fd};
}

BOOL CloseHandle(HANDLE h)
{
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    FxFileHandle *f = (FxFileHandle *)h;
    close(f->fd);
    delete f;
    return TRUE;
}

static void timespecToFileTime(const struct timespec &ts, LPFILETIME ft)
{
    set100ns(ft, (int64_t)ts.tv_sec * 10000000LL + ts.tv_nsec / 100 + kEpochDiff100ns);
}

BOOL GetFileTime(HANDLE h, LPFILETIME created, LPFILETIME accessed, LPFILETIME written)
{
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    struct stat st;
    if (fstat(((FxFileHandle *)h)->fd, &st) != 0) return FALSE;
    if (created) timespecToFileTime(st.st_mtim, created);  /* Linux has no portable birth time */
    if (accessed) timespecToFileTime(st.st_atim, accessed);
    if (written) timespecToFileTime(st.st_mtim, written);
    return TRUE;
}

BOOL SetFileTime(HANDLE h, const FILETIME *, const FILETIME *accessed, const FILETIME *written)
{
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    struct timespec ts[2];
    ts[0].tv_nsec = UTIME_OMIT; ts[1].tv_nsec = UTIME_OMIT;
    if (accessed) { int64_t v = get100ns(accessed) - kEpochDiff100ns; ts[0].tv_sec = v / 10000000LL; ts[0].tv_nsec = (v % 10000000LL) * 100; }
    if (written) { int64_t v = get100ns(written) - kEpochDiff100ns; ts[1].tv_sec = v / 10000000LL; ts[1].tv_nsec = (v % 10000000LL) * 100; }
    return futimens(((FxFileHandle *)h)->fd, ts) == 0;
}

BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES)
{
    return mkdir(toUtf8(path).c_str(), 0755) == 0;
}

int _wfopen_s(FILE **fp, const wchar_t *name, const wchar_t *mode)
{
    if (!fp) return EINVAL;
    *fp = _wfopen(name, mode);
    return *fp ? 0 : errno;
}

FILE *_wfopen(const wchar_t *name, const wchar_t *mode)
{
    if (!name || !mode) { errno = EINVAL; return nullptr; }
    std::string m;
    for (const wchar_t *p = mode; *p && *p != L','; ++p)   /* drop ",ccs=..." */
        if (*p != L't') m += (char)*p;                     /* no text mode on Linux */
    return fopen(toUtf8(name).c_str(), m.c_str());
}

int _wstat(const wchar_t *path, struct stat *buf)
{
    return stat(toUtf8(path).c_str(), buf);
}

void _wsplitpath(const wchar_t *path, wchar_t *drive, wchar_t *dir, wchar_t *fname, wchar_t *ext)
{
    std::wstring p(path ? path : L"");
    if (drive) drive[0] = 0;
    size_t slash = p.find_last_of(L"/\\");
    std::wstring d = slash == std::wstring::npos ? L"" : p.substr(0, slash + 1);
    std::wstring rest = slash == std::wstring::npos ? p : p.substr(slash + 1);
    size_t dot = rest.find_last_of(L'.');
    std::wstring n = dot == std::wstring::npos ? rest : rest.substr(0, dot);
    std::wstring e = dot == std::wstring::npos ? L"" : rest.substr(dot);
    if (dir) wcscpy(dir, d.c_str());
    if (fname) wcscpy(fname, n.c_str());
    if (ext) wcscpy(ext, e.c_str());
}

BOOL SHGetSpecialFolderPathW(HWND, LPWSTR path, int csidl, BOOL create)
{
    const char *home = getenv("HOME");
    std::string base = home ? home : "/tmp";
    std::string dir;
    switch (csidl) {
    case CSIDL_APPDATA:
    case CSIDL_LOCAL_APPDATA: {
        const char *x = getenv(csidl == CSIDL_APPDATA ? "XDG_CONFIG_HOME" : "XDG_DATA_HOME");
        dir = x && *x ? x : base + (csidl == CSIDL_APPDATA ? "/.config" : "/.local/share");
        break;
    }
    case CSIDL_COMMON_APPDATA: dir = "/usr/share"; break;
    default: dir = base; break;
    }
    if (create) mkdir(dir.c_str(), 0755);
    std::wstring w = fromUtf8(dir.c_str());
    wcsncpy(path, w.c_str(), MAX_PATH - 1);
    path[MAX_PATH - 1] = 0;
    return TRUE;
}

} // extern "C"

/* ------------------------------------------------------------------ */
/* Registry emulation                                                  */
/* ------------------------------------------------------------------ */
namespace {

struct RegValue { DWORD type; std::vector<BYTE> data; };
struct RegKey { std::wstring path; std::map<std::wstring, RegValue> values; }; /* value names lower-cased */

struct Registry {
    std::mutex mu;
    bool loaded = false;
    std::map<std::wstring, RegKey> keys;  /* key: lower-cased full path */

    std::string file()
    {
        if (const char *f = getenv("FXSOUND_REGISTRY_FILE")) return f;
        const char *x = getenv("XDG_CONFIG_HOME");
        const char *home = getenv("HOME");
        std::string dir = x && *x ? std::string(x) : std::string(home ? home : "/tmp") + "/.config";
        dir += "/fxsound";
        mkdir(dir.c_str(), 0755);
        return dir + "/registry.ini";
    }

    static std::string hex(const std::vector<BYTE> &d)
    {
        static const char *h = "0123456789abcdef";
        std::string s;
        for (BYTE b : d) { s += h[b >> 4]; s += h[b & 15]; }
        return s;
    }
    static std::vector<BYTE> unhex(const std::string &s)
    {
        std::vector<BYTE> d;
        for (size_t i = 0; i + 1 < s.size(); i += 2) d.push_back((BYTE)strtoul(s.substr(i, 2).c_str(), nullptr, 16));
        return d;
    }

    /* REG_SZ data is stored as UTF-8 text so the file stays readable;
       everything else as hex. Format:
         [HKCU\Software\...]
         name=type:payload            (name "@" is the default value) */
    void load()
    {
        if (loaded) return;
        loaded = true;
        FILE *f = fopen(file().c_str(), "r");
        if (!f) return;
        char line[8192];
        RegKey *cur = nullptr;
        while (fgets(line, sizeof line, f)) {
            std::string l(line);
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (l.empty()) continue;
            if (l[0] == '[' && l.back() == ']') {
                std::wstring path = fromUtf8(l.substr(1, l.size() - 2).c_str());
                cur = &keys[lower(path)];
                cur->path = path;
                continue;
            }
            if (!cur) continue;
            size_t eq = l.find('='), colon = l.find(':', eq);
            if (eq == std::string::npos || colon == std::string::npos) continue;
            std::wstring name = fromUtf8(l.substr(0, eq).c_str());
            if (name == L"@") name.clear();
            RegValue v;
            v.type = (DWORD)strtoul(l.substr(eq + 1, colon - eq - 1).c_str(), nullptr, 10);
            std::string payload = l.substr(colon + 1);
            if (v.type == REG_SZ || v.type == REG_EXPAND_SZ) {
                std::wstring w = fromUtf8(payload.c_str());
                const BYTE *b = (const BYTE *)w.c_str();
                v.data.assign(b, b + (w.size() + 1) * sizeof(wchar_t));
            } else {
                v.data = unhex(payload);
            }
            cur->values[lower(name)] = v;
        }
        fclose(f);
    }

    void save()
    {
        std::string path = file();
        std::string tmp = path + ".tmp";
        FILE *f = fopen(tmp.c_str(), "w");
        if (!f) return;
        for (auto &k : keys) {
            fprintf(f, "[%s]\n", toUtf8(k.second.path.c_str()).c_str());
            for (auto &v : k.second.values) {
                std::string name = v.first.empty() ? "@" : toUtf8(v.first.c_str());
                if (v.second.type == REG_SZ || v.second.type == REG_EXPAND_SZ) {
                    const wchar_t *w = (const wchar_t *)v.second.data.data();
                    size_t n = v.second.data.size() / sizeof(wchar_t);
                    std::wstring ws(w, n);
                    if (!ws.empty() && ws.back() == 0) ws.pop_back();
                    fprintf(f, "%s=%u:%s\n", name.c_str(), (unsigned)v.second.type, toUtf8(ws.c_str()).c_str());
                } else {
                    fprintf(f, "%s=%u:%s\n", name.c_str(), (unsigned)v.second.type, hex(v.second.data).c_str());
                }
            }
            fputc('\n', f);
        }
        fclose(f);
        rename(tmp.c_str(), path.c_str());
    }
};

Registry &reg() { static Registry r; return r; }

struct FxHKey { std::wstring path; };

std::wstring rootName(HKEY k)
{
    if (k == HKEY_CLASSES_ROOT) return L"HKCR";
    if (k == HKEY_CURRENT_USER) return L"HKCU";
    if (k == HKEY_LOCAL_MACHINE) return L"HKLM";
    if (k == HKEY_USERS) return L"HKU";
    return L"";
}

bool resolve(HKEY key, LPCWSTR sub, std::wstring &out)
{
    std::wstring base = rootName(key);
    if (base.empty()) {
        if (!key) return false;
        base = ((FxHKey *)key)->path;
    }
    std::wstring s = sub ? sub : L"";
    for (auto &c : s) if (c == L'/') c = L'\\';
    while (!s.empty() && s.front() == L'\\') s.erase(0, 1);
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    out = s.empty() ? base : base + L"\\" + s;
    return true;
}

} // namespace

extern "C" {

LONG RegOpenKeyExW(HKEY key, LPCWSTR sub, DWORD, REGSAM, PHKEY out)
{
    std::wstring path;
    if (!out || !resolve(key, sub, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    if (!r.keys.count(lower(path))) return ERROR_FILE_NOT_FOUND;
    *out = new FxHKey{path};
    return ERROR_SUCCESS;
}

LONG RegCreateKeyExW(HKEY key, LPCWSTR sub, DWORD, LPWSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY out, LPDWORD disposition)
{
    std::wstring path;
    if (!out || !resolve(key, sub, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    std::wstring lk = lower(path);
    bool existed = r.keys.count(lk) != 0;
    if (!existed) { r.keys[lk].path = path; r.save(); }
    if (disposition) *disposition = existed ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    *out = new FxHKey{path};
    return ERROR_SUCCESS;
}

LONG RegQueryValueExW(HKEY key, LPCWSTR name, LPDWORD, LPDWORD type, LPBYTE data, LPDWORD cb)
{
    std::wstring path;
    if (!resolve(key, nullptr, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    auto k = r.keys.find(lower(path));
    if (k == r.keys.end()) return ERROR_FILE_NOT_FOUND;
    auto v = k->second.values.find(lower(name ? name : L""));
    if (v == k->second.values.end()) return ERROR_FILE_NOT_FOUND;
    if (type) *type = v->second.type;
    DWORD size = (DWORD)v->second.data.size();
    if (!data) { if (cb) *cb = size; return ERROR_SUCCESS; }
    if (!cb || *cb < size) { if (cb) *cb = size; return ERROR_MORE_DATA; }
    memcpy(data, v->second.data.data(), size);
    *cb = size;
    return ERROR_SUCCESS;
}

LONG RegSetValueExW(HKEY key, LPCWSTR name, DWORD, DWORD type, const BYTE *data, DWORD cb)
{
    std::wstring path;
    if (!resolve(key, nullptr, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    RegKey &k = r.keys[lower(path)];
    if (k.path.empty()) k.path = path;
    RegValue v; v.type = type;
    if (data && cb) v.data.assign(data, data + cb);
    if ((type == REG_SZ || type == REG_EXPAND_SZ) &&
        (v.data.size() < sizeof(wchar_t) || ((const wchar_t *)v.data.data())[v.data.size() / sizeof(wchar_t) - 1] != 0)) {
        v.data.resize((v.data.size() / sizeof(wchar_t) + 1) * sizeof(wchar_t), 0); /* ensure terminator */
    }
    k.values[lower(name ? name : L"")] = v;
    r.save();
    return ERROR_SUCCESS;
}

LONG RegDeleteValueW(HKEY key, LPCWSTR name)
{
    std::wstring path;
    if (!resolve(key, nullptr, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    auto k = r.keys.find(lower(path));
    if (k == r.keys.end() || !k->second.values.erase(lower(name ? name : L""))) return ERROR_FILE_NOT_FOUND;
    r.save();
    return ERROR_SUCCESS;
}

LONG RegDeleteKeyW(HKEY key, LPCWSTR sub)
{
    std::wstring path;
    if (!resolve(key, sub, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    if (!r.keys.erase(lower(path))) return ERROR_FILE_NOT_FOUND;
    r.save();
    return ERROR_SUCCESS;
}

LONG RegEnumKeyExW(HKEY key, DWORD index, LPWSTR name, LPDWORD cch, LPDWORD, LPWSTR, LPDWORD, PFILETIME)
{
    std::wstring path;
    if (!resolve(key, nullptr, path)) return ERROR_FILE_NOT_FOUND;
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.load();
    std::wstring prefix = lower(path) + L"\\";
    std::vector<std::wstring> children;
    for (auto &k : r.keys) {
        if (k.first.compare(0, prefix.size(), prefix) != 0) continue;
        std::wstring rest = k.second.path.substr(prefix.size());
        std::wstring child = rest.substr(0, rest.find(L'\\'));
        bool dup = false;
        for (auto &c : children) if (lower(c) == lower(child)) dup = true;
        if (!dup) children.push_back(child);
    }
    if (index >= children.size()) return ERROR_NO_MORE_ITEMS;
    const std::wstring &c = children[index];
    if (!cch || *cch <= c.size()) { if (cch) *cch = (DWORD)c.size() + 1; return ERROR_MORE_DATA; }
    wcscpy(name, c.c_str());
    *cch = (DWORD)c.size();
    return ERROR_SUCCESS;
}

LONG RegCloseKey(HKEY key)
{
    if (rootName(key).empty() && key) delete (FxHKey *)key;
    return ERROR_SUCCESS;
}

} // extern "C"
