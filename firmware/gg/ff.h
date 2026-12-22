// Stand-in for FatFs: SMS Plus' save states write through it. This firmware has no file system (save states are
// not used); the calls fail.
#ifndef FF_STUB_H
#define FF_STUB_H
#include <stdint.h>
typedef unsigned int UINT;
typedef int FRESULT;
typedef struct { int unused; } FIL;
#define FR_OK 0
FRESULT f_write(FIL *fp, const void *buf, UINT n, UINT *written);
FRESULT f_read(FIL *fp, void *buf, UINT n, UINT *read);
#endif
