/* Darwin signal numbers; not an SDK */
#pragma once
typedef void (*sig_t)(int);
sig_t signal(int, sig_t);
#define SIG_DFL ((sig_t)0)
#define SIG_IGN ((sig_t)1)
#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGPIPE 13
#define SIGTERM 15
#define SIGTSTP 18
#define SIGTTIN 21
#define SIGTTOU 22
