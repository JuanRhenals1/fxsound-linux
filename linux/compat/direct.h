/* FxSound Linux compat: <direct.h> */
#include <unistd.h>
#include <sys/stat.h>
#define _getcwd getcwd
#define _chdir chdir
#define _mkdir(p) mkdir((p), 0755)
