/*
FxSound - Linux compatibility layer
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.

Force-included (-include) in every file of the original Windows sources.

Windows is LLP64: 'long' is 32 bits there, even in 64-bit builds. The DSP
engine depends on that everywhere: its sample buffers are passed around as
'long *' while holding 32-bit floats, its emulated DSP memory is made of
'long' words, and structures mix the two. Linux x86_64/arm64 is LP64, where
'long' is 64 bits, which breaks all of it (the first symptom is garbage on
the right channel and NaNs in the output).

Rather than editing ~1500 lines, the legacy sources are compiled with
'long' meaning 'int'. All system headers they use are included first, so
only the FxSound code is affected. The few spellings that cannot survive
the macro ('long long', 'long int', '__int64') were changed in the sources
to equivalent types.
*/
#ifndef FX_LINUX_LEGACY_H
#define FX_LINUX_LEGACY_H

/* System headers used anywhere in the legacy sources. */
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#ifdef __cplusplus
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#endif

#include "windows.h"
#include "mmsystem.h"

/* Our replacement for __int64 must not contain the word 'long'. */
#undef __int64
#define __int64 int64_t

#define long int

#endif /* FX_LINUX_LEGACY_H */
