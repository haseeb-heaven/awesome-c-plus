#ifndef _SHIM_SIGNAL_H
#define _SHIM_SIGNAL_H
#define SIGINT 2
#define SIGQUIT 3
#define SIGKILL 9
#define SIGPIPE 13
#define SIGTERM 15
#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)
typedef int sig_atomic_t;
void (*signal(int sig, void (*fn)(int)))(int);
int raise(int sig);
#endif
