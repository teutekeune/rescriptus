/* Run on the device. Can a parent act as name server for its children by
 * replacing the bootstrap port, across fork and exec? Declarations are written
 * out by hand because there is no SDK here. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

typedef unsigned int port_t;
typedef int kr_t;
extern port_t mach_task_self_;
kr_t mach_port_allocate(port_t, int, port_t *);
kr_t mach_port_insert_right(port_t, port_t, port_t, int);
kr_t task_get_special_port(port_t, int, port_t *);
kr_t task_set_special_port(port_t, int, port_t);
kr_t mach_msg(void *, int, unsigned, unsigned, port_t, unsigned, port_t);
void mach_msg_destroy(void *);
unsigned alarm(unsigned);

struct msg {
    unsigned bits, size;
    port_t remote, local;
    unsigned reserved;
    int id;
    char text[32];
    char trailer[64];
};
#define SIZE 56                         /* header + text */
#define RECEIVE_RIGHT 1
#define BOOTSTRAP 4
#define MOVE_SEND_ONCE 18
#define COPY_SEND 19
#define MAKE_SEND 20
#define MAKE_SEND_ONCE 21
#define SEND 1
#define RCV 2
#define TIMEOUT (0x10 | 0x100)          /* send and receive timeouts */

static int fail(const char *what, kr_t kr)
{
    printf("FAIL %s: 0x%x\n", what, kr);
    return 1;
}

static int child(void)
{
    port_t self = mach_task_self_, server, reply;
    struct msg m = {0};
    kr_t kr;
    alarm(20);
    if ((kr = task_get_special_port(self, BOOTSTRAP, &server))) return fail("child get", kr);
    if ((kr = mach_port_allocate(self, RECEIVE_RIGHT, &reply))) return fail("child port", kr);
    m.bits = COPY_SEND | MAKE_SEND_ONCE << 8;
    m.size = SIZE;
    m.remote = server;
    m.local = reply;
    m.id = 4242;
    strcpy(m.text, "hello from exec'd child");
    if ((kr = mach_msg(&m, SEND | TIMEOUT, SIZE, 0, 0, 3000, 0))) return fail("child send", kr);
    if ((kr = mach_msg(&m, RCV | TIMEOUT, 0, sizeof m, reply, 8000, 0)))
        return fail("child receive", kr);
    if (m.id != 4342) return fail("child reply id", m.id);
    printf("ok   child got the reply: %s\n", m.text);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) return child();

    port_t self = mach_task_self_, server, old;
    kr_t kr;
    alarm(30);
    if ((kr = mach_port_allocate(self, RECEIVE_RIGHT, &server))) return fail("allocate", kr);
    if ((kr = mach_port_insert_right(self, server, server, MAKE_SEND)))
        return fail("insert right", kr);
    if ((kr = task_get_special_port(self, BOOTSTRAP, &old))) return fail("get bootstrap", kr);
    if ((kr = task_set_special_port(self, BOOTSTRAP, server))) return fail("set bootstrap", kr);
    printf("ok   replaced the bootstrap port\n");
    fflush(NULL);

    pid_t pid = fork();
    if (pid < 0) return fail("fork", -1);
    if (!pid) {
        char *args[] = { argv[0], "child", NULL }, *env[] = { NULL };
        execve(argv[0], args, env);
        printf("FAIL exec (start me as ./portprobe)\n");
        fflush(NULL);
        _exit(1);
    }
    task_set_special_port(self, BOOTSTRAP, old);

    /* anything else sent here is libSystem's start-up in the child: report it
     * and destroy it, so the sender gets an error instead of hanging */
    for (int i = 0; i < 20; i++) {
        struct msg m = {0};
        if ((kr = mach_msg(&m, RCV | TIMEOUT, 0, sizeof m, server, 10000, 0))) {
            fail("parent receive", kr);
            break;
        }
        if (m.id != 4242) {
            printf("note other message to the bootstrap port: id %d\n", m.id);
            mach_msg_destroy(&m);
            continue;
        }
        printf("ok   parent received: %s\n", m.text);
        m.bits = MOVE_SEND_ONCE;        /* answer on the reply port it sent */
        m.size = SIZE;
        m.local = 0;
        m.id = 4342;
        strcpy(m.text, "hello from parent");
        if ((kr = mach_msg(&m, SEND | TIMEOUT, SIZE, 0, 0, 3000, 0))) fail("parent send", kr);
        break;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (status) printf("FAIL child ended with status 0x%x\n", status);
    else printf("PASS: a private name server will work\n");
    return status != 0;
}
