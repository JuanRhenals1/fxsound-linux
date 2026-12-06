/* FxSound Linux compatibility: wave format types from <mmsystem.h>.
 * Licensed under the GNU AGPL v3 or later. Types only; the Windows
 * waveOut/mmio playback code is not built on Linux. */
#ifndef FX_LINUX_MMSYSTEM_H
#define FX_LINUX_MMSYSTEM_H
#include "windows.h"
typedef UINT MMRESULT;
typedef void *HWAVEOUT;
typedef void *HWAVEIN;
typedef char *HPSTR;
typedef void *HMMIO;
typedef DWORD FOURCC;
#define WAVE_FORMAT_PCM 1
#define WAVE_FORMAT_IEEE_FLOAT 3
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE
#define MMSYSERR_NOERROR 0
#define mmioFOURCC(a,b,c,d) ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))
typedef struct tWAVEFORMATEX {
    WORD wFormatTag; WORD nChannels; DWORD nSamplesPerSec; DWORD nAvgBytesPerSec;
    WORD nBlockAlign; WORD wBitsPerSample; WORD cbSize;
} WAVEFORMATEX, *PWAVEFORMATEX, *LPWAVEFORMATEX;
typedef struct { WAVEFORMATEX wf; } PCMWAVEFORMAT;
typedef struct wavehdr_tag {
    LPSTR lpData; DWORD dwBufferLength; DWORD dwBytesRecorded; DWORD_PTR dwUser;
    DWORD dwFlags; DWORD dwLoops; struct wavehdr_tag *lpNext; DWORD_PTR reserved;
} WAVEHDR, *LPWAVEHDR;
typedef struct _MMCKINFO { FOURCC ckid; DWORD cksize; FOURCC fccType; DWORD dwDataOffset; DWORD dwFlags; } MMCKINFO, *LPMMCKINFO;
#endif
