#ifndef _SHIM_UNISTD_H
#define _SHIM_UNISTD_H
#include <stddef.h>
#include <sys/types.h>

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1
#define _SC_PAGESIZE 30
long sysconf(int name);

unsigned int sleep(unsigned int seconds);
int usleep(unsigned int usec);
int access(const char *path, int mode);
int unlink(const char *path);
int rmdir(const char *path);
int close(int fd);
int fsync(int fd);
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
int isatty(int fd);
pid_t getpid(void);
char *getcwd(char *buf, size_t size);
int chdir(const char *path);
int getopt(int argc, char *const argv[], const char *optstring);
extern char *optarg;
extern int optind, opterr, optopt;
#endif
