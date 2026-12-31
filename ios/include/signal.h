/* Darwin signals; not an SDK */
#pragma once
typedef void (*sig_t)(int);
typedef unsigned int sigset_t;
struct sigaction { sig_t sa_handler; sigset_t sa_mask; int sa_flags; };
_Static_assert(sizeof(struct sigaction) == 12, "sigaction");
int sigaction(int, const struct sigaction *, struct sigaction *);
int sigprocmask(int, const sigset_t *, sigset_t *), sigsuspend(const sigset_t *);
int kill(int, int), raise(int);
sig_t signal(int, sig_t);
#define sigfillset(s) (*(s) = ~(sigset_t)0, 0)
#define SIG_DFL ((sig_t)0)
#define SIG_IGN ((sig_t)1)
#define SIG_BLOCK 1
#define SIG_SETMASK 3
#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGFPE 8
#define SIGKILL 9
#define SIGBUS 10
#define SIGSEGV 11
#define SIGSYS 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGURG 16
#define SIGSTOP 17
#define SIGTSTP 18
#define SIGCONT 19
#define SIGCHLD 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGIO 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGWINCH 28
#define SIGUSR1 30
#define SIGUSR2 31
