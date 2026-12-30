/* Freestanding termios.h for the C+ WebAssembly targets (see web/wasm_shim).
 * The terminal harness is not a tty: tcgetattr() fails, so TUIs that probe it
 * fall back to their non-interactive output modes. */
#ifndef _SHIM_TERMIOS_H
#define _SHIM_TERMIOS_H

#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define NCCS 32
#define ECHO 0x00000008
#define ICANON 0x00000100
#define ISIG 0x00000080

typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;

struct termios {
    tcflag_t c_iflag;
    tcflag_t c_oflag;
    tcflag_t c_cflag;
    tcflag_t c_lflag;
    cc_t c_cc[NCCS];
};

int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int action, const struct termios *t);
void cfmakeraw(struct termios *t);
#endif
