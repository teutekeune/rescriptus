/* Darwin armv7 termios; not an SDK */
#pragma once
struct termios {
    unsigned long c_iflag, c_oflag, c_cflag, c_lflag;
    unsigned char c_cc[20];
    unsigned long c_ispeed, c_ospeed;
};
_Static_assert(sizeof(struct termios) == 44, "termios");
int tcgetattr(int, struct termios *), tcsetattr(int, int, const struct termios *);
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define ICRNL 0x100
#define IXON 0x200
#define OPOST 0x1
#define ONLCR 0x2
#define ECHOE 0x2
#define ECHOK 0x4
#define ECHO 0x8
#define ISIG 0x80
#define ICANON 0x100
#define IEXTEN 0x400
#define VEOF 0
#define VERASE 3
#define VWERASE 4
#define VKILL 6
#define VINTR 8
#define VQUIT 9
#define VSUSP 10
#define VMIN 16
#define VTIME 17
