/*
FxSound - Linux compatibility layer
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Minimal subset of the Win32 API needed to build the FxSound DSP engine on
Linux. Only types and functions the DSP actually uses are provided. The
registry functions are emulated by fx_registry.cpp (stored in a text file).
*/
#ifndef FX_LINUX_WINDOWS_H
#define FX_LINUX_WINDOWS_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <unistd.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef UNICODE
#define UNICODE
#endif

/* ---- Basic types ---- */
typedef int BOOL;
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef unsigned int UINT;
typedef int64_t LONGLONG;
#define __int64 int64_t
#define __int32 int
#define __int16 short
#define __int8 char
typedef uint64_t ULONGLONG;
typedef uintptr_t DWORD_PTR;
typedef uintptr_t UINT_PTR;
typedef intptr_t LONG_PTR;
typedef intptr_t LPARAM;
typedef uintptr_t WPARAM;
typedef int32_t HRESULT;
typedef char CHAR;
typedef wchar_t WCHAR;
typedef wchar_t TCHAR;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef wchar_t *LPWSTR;
typedef const wchar_t *LPCWSTR;
typedef wchar_t *LPTSTR;
typedef const wchar_t *LPCTSTR;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef DWORD *LPDWORD;
typedef DWORD *PDWORD;
typedef BYTE *LPBYTE;
typedef LONG *PLONG;
typedef BOOL *LPBOOL;
typedef void *HANDLE;
typedef void *HINSTANCE;
typedef void *HMODULE;
typedef void *HGLOBAL;
typedef void *HLOCAL;
typedef DWORD REGSAM;
typedef LONG LSTATUS;

/* codedefs.h defines HWND as a macro on non-Windows builds; follow it. */
#ifndef HWND
#define HWND void *
#endif

typedef struct _FILETIME { DWORD dwLowDateTime; DWORD dwHighDateTime; } FILETIME, *PFILETIME, *LPFILETIME;
typedef struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME, *PSYSTEMTIME, *LPSYSTEMTIME;
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; LPVOID lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
typedef union _LARGE_INTEGER { struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define S_OK ((HRESULT)0)
#define ERROR_SUCCESS 0L
#define ERROR_FILE_NOT_FOUND 2L
#define ERROR_MORE_DATA 234L
#define ERROR_NO_MORE_ITEMS 259L

#define WINAPI
#define CALLBACK
#define APIENTRY
#define __stdcall
#define __cdecl
#ifndef __declspec
#define __declspec(x)
#endif

/* ---- Message boxes / debugging: no GUI in the engine, log to stderr ---- */
#define MB_OK 0
#define MB_ICONERROR 0x10
#define MB_ICONSTOP 0x10
#define MB_ICONEXCLAMATION 0x30
#define MB_ICONWARNING 0x30
#define MB_ICONINFORMATION 0x40
#define MB_TASKMODAL 0
#define MB_SYSTEMMODAL 0
#define MB_TOPMOST 0
#define IDOK 1
static inline int MessageBoxA(HWND h, const char *text, const char *cap, UINT f)
{ (void)h; (void)f; fprintf(stderr, "[fxsound] %s: %s\n", cap ? cap : "", text ? text : ""); return IDOK; }
static inline int MessageBoxW(HWND h, const wchar_t *text, const wchar_t *cap, UINT f)
{ (void)h; (void)f; fprintf(stderr, "[fxsound] %ls: %ls\n", cap ? cap : L"", text ? text : L""); return IDOK; }
#define MessageBox MessageBoxW
static inline BOOL IsDebuggerPresent(void) { return FALSE; }
static inline void DebugBreak(void) {}
static inline DWORD GetLastError(void) { return 0; }
static inline BOOL FreeLibrary(HMODULE m) { (void)m; return TRUE; }
static inline void Sleep(DWORD ms) { usleep((useconds_t)ms * 1000); }

/* ---- Memory ---- */
#define LMEM_FIXED 0
#define LMEM_ZEROINIT 0x40
#define LPTR (LMEM_FIXED | LMEM_ZEROINIT)
#define GMEM_FIXED 0
#define GMEM_MOVEABLE 2
#define GMEM_ZEROINIT 0x40
#define GHND (GMEM_MOVEABLE | GMEM_ZEROINIT)
#define GPTR (GMEM_FIXED | GMEM_ZEROINIT)
static inline HLOCAL LocalAlloc(UINT flags, size_t n) { return (flags & LMEM_ZEROINIT) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
static inline HLOCAL LocalFree(HLOCAL p) { free(p); return NULL; }
static inline HGLOBAL GlobalAlloc(UINT flags, size_t n) { return (flags & GMEM_ZEROINIT) ? calloc(1, n ? n : 1) : malloc(n ? n : 1); }
static inline HGLOBAL GlobalFree(HGLOBAL p) { free(p); return NULL; }
static inline LPVOID GlobalLock(HGLOBAL p) { return p; }
static inline BOOL GlobalUnlock(HGLOBAL p) { (void)p; return TRUE; }

/* ---- Strings ---- */
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define stricmp strcasecmp
#define strnicmp strncasecmp
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define lstrlenW(s) ((int)wcslen(s))
#define _wtoi(s) ((int)wcstol((s), NULL, 10))
#define _wtol(s) ((long)wcstol((s), NULL, 10))
#define _wtof(s) wcstod((s), NULL)
#define CP_ACP 0
#define CP_UTF8 65001
int MultiByteToWideChar(UINT cp, DWORD flags, const char *src, int srclen, wchar_t *dst, int dstlen);
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t *src, int srclen, char *dst, int dstlen, const char *defchar, BOOL *used);

/* ---- Time ---- */
void GetSystemTime(LPSYSTEMTIME st);
void GetLocalTime(LPSYSTEMTIME st);
BOOL SystemTimeToFileTime(const SYSTEMTIME *st, LPFILETIME ft);
BOOL FileTimeToSystemTime(const FILETIME *ft, LPSYSTEMTIME st);
LONG CompareFileTime(const FILETIME *a, const FILETIME *b);
BOOL QueryPerformanceCounter(LARGE_INTEGER *c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f);
DWORD GetTickCount(void);

/* ---- Files (only what the DSP utilities reference) ---- */
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000
HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl);
#define CreateFile CreateFileW
BOOL CloseHandle(HANDLE h);
BOOL GetFileTime(HANDLE h, LPFILETIME created, LPFILETIME accessed, LPFILETIME written);
BOOL SetFileTime(HANDLE h, const FILETIME *created, const FILETIME *accessed, const FILETIME *written);
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa);
#define CreateDirectory CreateDirectoryW

/* MSVC CRT file helpers */
int _wfopen_s(FILE **fp, const wchar_t *name, const wchar_t *mode);
FILE *_wfopen(const wchar_t *name, const wchar_t *mode);
#define _stat stat
int _wstat(const wchar_t *path, struct stat *buf);
void _wsplitpath(const wchar_t *path, wchar_t *drive, wchar_t *dir, wchar_t *fname, wchar_t *ext);
#define _MAX_DRIVE 3
#define _MAX_DIR 256
#define _MAX_FNAME 256
#define _MAX_EXT 256

/* Known-folder lookup: maps CSIDL_APPDATA etc. to XDG directories */
#define CSIDL_APPDATA 0x001a
#define CSIDL_LOCAL_APPDATA 0x001c
#define CSIDL_COMMON_APPDATA 0x0023
#define CSIDL_PERSONAL 0x0005
BOOL SHGetSpecialFolderPathW(HWND h, LPWSTR path, int csidl, BOOL create);
#define SHGetSpecialFolderPath SHGetSpecialFolderPathW

/* ---- Registry (emulated in a per-user text file, see fx_registry.cpp) ---- */
typedef void *HKEY;
typedef HKEY *PHKEY;
#define HKEY_CLASSES_ROOT ((HKEY)(uintptr_t)0x80000000u)
#define HKEY_CURRENT_USER ((HKEY)(uintptr_t)0x80000001u)
#define HKEY_LOCAL_MACHINE ((HKEY)(uintptr_t)0x80000002u)
#define HKEY_USERS ((HKEY)(uintptr_t)0x80000003u)
#define KEY_QUERY_VALUE 0x0001
#define KEY_SET_VALUE 0x0002
#define KEY_CREATE_SUB_KEY 0x0004
#define KEY_ENUMERATE_SUB_KEYS 0x0008
#define KEY_READ 0x20019
#define KEY_WRITE 0x20006
#define KEY_ALL_ACCESS 0xF003F
#define KEY_WOW64_64KEY 0x0100
#define KEY_WOW64_32KEY 0x0200
#define REG_OPTION_NON_VOLATILE 0
#define REG_CREATED_NEW_KEY 1
#define REG_OPENED_EXISTING_KEY 2
#define REG_NONE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_BINARY 3
#define REG_DWORD 4
LONG RegOpenKeyExW(HKEY key, LPCWSTR sub, DWORD opts, REGSAM sam, PHKEY out);
LONG RegCreateKeyExW(HKEY key, LPCWSTR sub, DWORD reserved, LPWSTR cls, DWORD opts, REGSAM sam,
                     LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disposition);
LONG RegQueryValueExW(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD cb);
LONG RegSetValueExW(HKEY key, LPCWSTR name, DWORD reserved, DWORD type, const BYTE *data, DWORD cb);
LONG RegDeleteKeyW(HKEY key, LPCWSTR sub);
LONG RegDeleteValueW(HKEY key, LPCWSTR name);
LONG RegEnumKeyExW(HKEY key, DWORD index, LPWSTR name, LPDWORD cch, LPDWORD reserved, LPWSTR cls, LPDWORD cchcls, PFILETIME ft);
LONG RegCloseKey(HKEY key);
#define RegOpenKeyEx RegOpenKeyExW
#define RegCreateKeyEx RegCreateKeyExW
#define RegQueryValueEx RegQueryValueExW
#define RegSetValueEx RegSetValueExW
#define RegDeleteKey RegDeleteKeyW
#define RegDeleteValue RegDeleteValueW
#define RegEnumKeyEx RegEnumKeyExW

#ifdef __cplusplus
}
#endif

#include "fx_wformat.h"

#endif /* FX_LINUX_WINDOWS_H */
