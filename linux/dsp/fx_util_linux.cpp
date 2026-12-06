/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Linux versions of the few utility functions from audiopassthru/src that the
DSP engine calls. The original files (FileGeneral.cpp, pstr.cpp,
pstrWide.cpp, regWithoutKeyname.cpp) also contain a lot of Windows-only
code the DSP never uses, so only the needed functions are reproduced here,
with the same behaviour.
*/
#include "codedefs.h"
#include "slout.h"
#include "File.h"
#include "pstr.h"
#include "reg.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <sys/stat.h>

/* ---- FILE (audiopassthru/src/FILE/FileGeneral.cpp) ---- */

FILE PT_DECLSPEC *fileOpen_Wide(wchar_t *wcp_name, wchar_t *wcp_mode, CSlout *hp_slout)
{
	FILE *stream;
	wchar_t wcp_file_msg[512];

	if (wcp_name == NULL)
	{
		if (hp_slout != NULL)
		{
			swprintf(wcp_file_msg, L"Unable to open file with no name.");
			hp_slout->Message_Wide(FIRST_LINE, wcp_file_msg);
		}
		return(NULL);
	}

	if (_wfopen_s(&stream, wcp_name, wcp_mode) != 0)
	{
		if (hp_slout != NULL)
		{
			swprintf(wcp_file_msg, 512, L"%s: %S", wcp_name, strerror(errno));
			hp_slout->Error_Wide(FIRST_LINE, wcp_file_msg);
		}
		return(NULL);
	}

	return(stream);
}

int PT_DECLSPEC fileExist_Wide(wchar_t *wcp_name, int *ip_exist)
{
	struct stat stbuf;

	if (wcp_name == NULL)
		return(NOT_OKAY);

	*ip_exist = (_wstat(wcp_name, &stbuf) == -1) ? IS_FALSE : IS_TRUE;

	return(OKAY);
}

/* ---- PSTR (audiopassthru/src/pstr/pstr.cpp, pstrWide.cpp) ---- */

int PT_DECLSPEC pstrCalcLocationOfStrInStr_Wide(wchar_t *wcp_haystack, wchar_t *wcp_needle,
                                                int i_start_search_index,
                                                int *ip_location, int *ip_found)
{
	wchar_t *wcp_index;

	if (wcp_haystack == NULL || wcp_needle == NULL)
		return(NOT_OKAY);

	if (i_start_search_index < 0)
		return(NOT_OKAY);

	*ip_found = IS_FALSE;
	*ip_location = -1;

	wcp_index = wcsstr(wcp_haystack + i_start_search_index, wcp_needle);
	if (wcp_index != NULL)
	{
		*ip_location = (int)(wcp_index - wcp_haystack);
		*ip_found = IS_TRUE;
	}

	return(OKAY);
}

int PT_DECLSPEC pstrCovertWideCharStringToUTF8String_WithAlloc(wchar_t *wcp_original_string, char **cpp_converted_utf8_string, int *ip_number_of_bytes)
{
	*cpp_converted_utf8_string = NULL;
	*ip_number_of_bytes = WideCharToMultiByte(CP_UTF8, 0, wcp_original_string, -1, 0, 0, 0, 0);
	if (*ip_number_of_bytes == 0)
		return(NOT_OKAY);

	*cpp_converted_utf8_string = (char *)calloc(*ip_number_of_bytes, sizeof(char));
	if (*cpp_converted_utf8_string == NULL)
		return(NOT_OKAY);

	*ip_number_of_bytes = WideCharToMultiByte(CP_UTF8, 0, wcp_original_string, -1, *cpp_converted_utf8_string, *ip_number_of_bytes, 0, 0);
	if (*ip_number_of_bytes == 0)
	{
		free(*cpp_converted_utf8_string);
		*cpp_converted_utf8_string = NULL;
		return(NOT_OKAY);
	}

	return(OKAY);
}

int PT_DECLSPEC pstrCovertUTF8StringToWideCharString_WithAlloc(char *cp_original_utf8_string, wchar_t **wcpp_converted_string, int *ip_number_of_wchar)
{
	*wcpp_converted_string = NULL;
	*ip_number_of_wchar = MultiByteToWideChar(CP_UTF8, 0, cp_original_utf8_string, -1, NULL, 0);
	if (*ip_number_of_wchar == 0)
		return(NOT_OKAY);

	*wcpp_converted_string = (wchar_t *)calloc(*ip_number_of_wchar, sizeof(wchar_t));
	if (*wcpp_converted_string == NULL)
		return(NOT_OKAY);

	*ip_number_of_wchar = MultiByteToWideChar(CP_UTF8, 0, cp_original_utf8_string, -1, *wcpp_converted_string, *ip_number_of_wchar);
	if (*ip_number_of_wchar == 0)
	{
		free(*wcpp_converted_string);
		*wcpp_converted_string = NULL;
		return(NOT_OKAY);
	}

	return(OKAY);
}

/* ---- REG (audiopassthru/src/reg/regWithoutKeyname.cpp) ---- */

static HKEY regTopKey(int i_key_class)
{
	switch (i_key_class)
	{
	case REG_CLASSES_ROOT:  return HKEY_CLASSES_ROOT;
	case REG_LOCAL_MACHINE: return HKEY_LOCAL_MACHINE;
	case REG_CURRENT_USER:  return HKEY_CURRENT_USER;
	case REG_USERS:         return HKEY_USERS;
	default:                return NULL;
	}
}

int PT_DECLSPEC regCreateKey_Wide(int i_key_class, wchar_t *wcp_keyname, wchar_t *wcp_data)
{
	HKEY topkey, subkey;
	DWORD key_disposition;

	if (wcp_keyname == NULL || wcp_data == NULL)
		return(NOT_OKAY);

	topkey = regTopKey(i_key_class);
	if (topkey == NULL)
		return(NOT_OKAY);

	/* Note we need the string length including the terminating null char */
	DWORD i_num_bytes = (DWORD)((wcslen(wcp_data) + 1) * sizeof(wchar_t));

	if (RegCreateKeyExW(topkey, wcp_keyname, 0, (LPWSTR)L"", REG_OPTION_NON_VOLATILE,
	                    KEY_ALL_ACCESS, NULL, &subkey, &key_disposition) != ERROR_SUCCESS)
		return(NOT_OKAY);

	if (RegSetValueExW(subkey, L"", 0, REG_SZ, (BYTE *)wcp_data, i_num_bytes) != ERROR_SUCCESS)
	{
		RegCloseKey(subkey);
		return(NOT_OKAY);
	}

	if (RegCloseKey(subkey) != ERROR_SUCCESS)
		return(NOT_OKAY);

	return(OKAY);
}

int PT_DECLSPEC regReadKey_Wide(int i_key_class, wchar_t *wcp_keyname,
                                int *ip_key_exists_flag, wchar_t *wcp_data,
                                unsigned long ul_buffer_size)
{
	HKEY hkey, topkey;

	*ip_key_exists_flag = IS_FALSE;

	if (wcp_keyname == NULL)
		return(NOT_OKAY);

	topkey = regTopKey(i_key_class);
	if (topkey == NULL)
		return(NOT_OKAY);

	/* If we can't open the key, report that it doesn't exist */
	if (RegOpenKeyExW(topkey, wcp_keyname, 0, KEY_QUERY_VALUE, &hkey) != ERROR_SUCCESS)
		return(OKAY);

	/*
	 * Callers pass the size of wcp_data in wchar_t units. The Windows version
	 * handed that number to RegQueryValueExW as a byte count; with 4-byte
	 * wchar_t on Linux that would only allow a quarter of the buffer, so
	 * convert it to bytes here.
	 */
	DWORD cb = (DWORD)(ul_buffer_size * sizeof(wchar_t));
	if (RegQueryValueExW(hkey, L"", 0, NULL, (BYTE *)wcp_data, &cb) != ERROR_SUCCESS)
	{
		RegCloseKey(hkey);
		return(OKAY);
	}

	if (RegCloseKey(hkey) != ERROR_SUCCESS)
		return(NOT_OKAY);

	*ip_key_exists_flag = IS_TRUE;

	return(OKAY);
}

/* ---- MTH (audiopassthru/src/MTH/MthUtil.cpp; its string helpers are WIN32-only there) ---- */

int PT_DECLSPEC mthIsLong_Wide(wchar_t *wcp_string, int *ip_is_long)
{
	int length, index, done;

	*ip_is_long = IS_FALSE;

	if (wcp_string == NULL)
		return(NOT_OKAY);

	length = (int)wcslen(wcp_string);
	if (length <= 0)
		return(OKAY);

	done = IS_FALSE;
	index = 0;
	while (!done)
	{
		if ((wcp_string[index] < L'0') || (wcp_string[index] > L'9'))
		{
			if (index != 0)
				done = IS_TRUE;
			else if (wcp_string[index] != L'-')
				done = IS_TRUE;
		}
		if (!done)
		{
			index++;
			if (index == length)
			{
				done = IS_TRUE;
				*ip_is_long = IS_TRUE;
			}
		}
	}

	return(OKAY);
}
