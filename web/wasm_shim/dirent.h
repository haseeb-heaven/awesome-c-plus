#ifndef _SHIM_DIRENT_H
#define _SHIM_DIRENT_H
#include <stddef.h>
typedef struct _shim_DIR DIR;
struct dirent {
    unsigned long d_ino;
    unsigned long d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[256];
};
#define DT_UNKNOWN 0
#define DT_REG 8
#define DT_DIR 4
DIR *opendir(const char *path);
struct dirent *readdir(DIR *d);
int closedir(DIR *d);
#endif
