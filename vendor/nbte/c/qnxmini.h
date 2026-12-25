/* qnxmini.h - the slice of the QNX 6.5 C library our helpers use, without the QNX SDP headers.
 *
 * Built with -DQNX_TARGET (clang --target=armv7-none-eabi -ffreestanding): declarations with QNX's own
 * constant values. Built without it (host tests on macOS/Linux): plain system headers. Code that uses this
 * header must stick to the functions declared here, so both builds behave the same.
 */
#ifndef QNXMINI_H
#define QNXMINI_H

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#ifdef QNX_TARGET

#ifdef __cplusplus
extern "C" {
#endif

typedef int ssize_t;
typedef int off_t;          /* 32-bit file offsets (no _FILE_OFFSET_BITS=64) */
typedef unsigned mode_t;
typedef int pid_t;
typedef long time_t;
typedef void DIR;

/* <fcntl.h> - QNX values, not Linux/BSD ones */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_APPEND    0x0008
#define O_NONBLOCK  0x0080
#define O_CREAT     0x0100
#define O_TRUNC     0x0200
#define O_EXCL      0x0400
#define F_GETFL     3
#define F_SETFL     4
#define SEEK_SET    0
#define SEEK_END    2
#define W_OK        2
#define F_OK        0
#define X_OK        1

int open(const char *path, int flags, ...);
int close(int fd);
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
off_t lseek(int fd, off_t off, int whence);
int ftruncate(int fd, off_t len);
int fsync(int fd);
int fcntl(int fd, int cmd, ...);
int ioctl(int fd, int request, ...);
int rename(const char *from, const char *to);
int unlink(const char *path);
int mkdir(const char *path, mode_t mode);
int rmdir(const char *path);
int access(const char *path, int mode);
void sync(void);
pid_t getpid(void);
int kill(pid_t pid, int sig);
unsigned sleep(unsigned s);
int usleep(unsigned us);
time_t time(time_t *t);

DIR *opendir(const char *path);
void *readdir(DIR *d);      /* struct dirent *, see qm_dirent_name() */
int closedir(DIR *d);

int system(const char *cmd);
char *getenv(const char *name);
int setenv(const char *name, const char *value, int overwrite);

/* <spawn.h> QNX 6.5: spawn() reads only the fields whose flag is set; the tail (stack, policy, nd, runmask,
 * sched_param) stays zero and is over-allocated here. system() fails inside HmiMain3D (returns -1), spawn() with an
 * explicit signal mask / defaults and its own process group is what ID6Term uses on the car. */
struct qm_inheritance {
    unsigned long flags;
    pid_t pgroup;
    unsigned long sigmask[2];
    unsigned long sigdefault[2];
    unsigned long sigignore[2];
    unsigned long tail[16];
};
#define QM_SPAWN_SETGROUP   0x0001
#define QM_SPAWN_SETSIGMASK 0x0002
#define QM_SPAWN_SETSIGDEF  0x0004
#define QM_SPAWN_NEWPGROUP  0
pid_t spawn(const char *path, int fd_count, const int fd_map[], const struct qm_inheritance *inherit,
            char *const argv[], char *const envp[]);
pid_t waitpid(pid_t pid, int *status, int options);
#define QM_WNOHANG 0x0040
int *__get_errno_ptr(void);
#define qm_errno (*__get_errno_ptr())
void *malloc(size_t n);
void free(void *p);
void exit(int code);

size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *h, const char *n);
char *strpbrk(const char *s, const char *accept);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
void *memchr(const void *s, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int snprintf(char *buf, size_t n, const char *fmt, ...);
int printf(const char *fmt, ...);
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
long strtol(const char *s, char **end, int base);

/* struct dirent in QNX 6.5 keeps 64-bit ino/offset slots even for the 32-bit API:
 * { ino lo, ino hi, offset lo, offset hi, int16 reclen, int16 namelen, char name[] } -> name at 20.
 * Older layouts put the name at 12; pick the one whose namelen matches. */
static inline const char *qm_dirent_name(void *ent) {
    const unsigned char *e = (const unsigned char *)ent;
    unsigned nl20 = (unsigned)(e[18] | (e[19] << 8));
    unsigned nl12 = (unsigned)(e[10] | (e[11] << 8));
    if (nl20 && strlen((const char *)e + 20) == nl20) return (const char *)e + 20;
    if (nl12 && strlen((const char *)e + 12) == nl12) return (const char *)e + 12;
    return (const char *)e + 20;
}

void *dlsym(void *handle, const char *name);
void *dlopen(const char *path, int mode);
char *dlerror(void);
#define QM_RTLD_DEFAULT ((void *)-2)   /* QNX value */
#define QM_RTLD_NOW     0x0002         /* QNX value */

/* <signal.h> / <unistd.h> */
#define QM_SIGALRM 14
typedef void (*qm_sighandler)(int);
qm_sighandler signal(int sig, qm_sighandler handler);
unsigned alarm(unsigned seconds);
void _exit(int code);

/* <pthread.h> / <unistd.h>: pthread_t is an int on QNX; threads live in libc.so.3 */
typedef int qm_thread;
int pthread_create(qm_thread *thread, const void *attr, void *(*start)(void *), void *arg);
int pipe(int fds[2]);

/* <sys/mman.h>: QNX 6.5 values (not POSIX/Linux ones) */
#define QM_PROT_READ   0x0100
#define QM_PROT_WRITE  0x0200
#define QM_PROT_EXEC   0x0400
#define QM_MAP_PRIVATE 0x0002
#define QM_MAP_SHARED  0x0001
#define QM_MAP_FIXED   0x0010
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset);

/* <devctl.h>: `info` gets the driver's extra result (for a map list: the number of entries) */
int devctl(int fd, int command, void *data, size_t size, int *info);

#ifdef __cplusplus
}
#endif

#else  /* host build */

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/mman.h>
#include <errno.h>

typedef pthread_t qm_thread;
#define QM_PROT_READ PROT_READ
#define QM_PROT_WRITE PROT_WRITE
#define QM_PROT_EXEC PROT_EXEC
#define QM_MAP_PRIVATE MAP_PRIVATE
#define QM_MAP_SHARED MAP_SHARED
#define QM_MAP_FIXED MAP_FIXED
#define qm_errno errno
#define QM_RTLD_NOW RTLD_NOW
#define QM_RTLD_DEFAULT RTLD_DEFAULT
#define QM_SIGALRM SIGALRM

static inline const char *qm_dirent_name(void *ent) { return ((struct dirent *)ent)->d_name; }

#endif

#endif
