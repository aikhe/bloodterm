/* Linux Unix domain socket backend for Bloodterm's `pkg/pipe`.
 *
 * Security invariants:
 * - Default socket directory is `$XDG_RUNTIME_DIR/bloodterm` (mode 0700, owned by euid),
 *   falling back to `/tmp/bloodterm-<euid>` (mode 0700, verified non-symlink and euid-owned).
 * - Listener sockets are created mode 0600 before `listen()`, protected from concurrent
 *   bind/unlink races by an exclusive `flock(LOCK_EX | LOCK_NB)` on `<path>.lock`.
 * - Both `accept4` and `connect` verify `SO_PEERCRED` (`cred.uid == geteuid()` and `cred.pid > 0`),
 *   failing closed on any mismatch or query error.
 * - All socket, lock, and wake descriptors use `CLOEXEC` (`SOCK_CLOEXEC` / `O_CLOEXEC` /
 *   `EFD_CLOEXEC`), and `send()` uses `MSG_NOSIGNAL` so peer disconnects never raise `SIGPIPE`.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    PIPE_OK = 0,
    PIPE_ERR_INVALID = -1,
    PIPE_ERR_ALREADY_EXISTS = -2,
    PIPE_ERR_NOT_FOUND = -3,
    PIPE_ERR_BUSY = -4,
    PIPE_ERR_PERMISSION_DENIED = -5,
    PIPE_ERR_PEER_MISMATCH = -6,
    PIPE_ERR_CLOSED = -7,
    PIPE_ERR_WOULD_BLOCK = -8,
};

static int64_t monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void sleep_ns(int64_t ns) {
    if (ns <= 0) {
        return;
    }
    struct timespec req;
    req.tv_sec = (time_t)(ns / 1000000000LL);
    req.tv_nsec = (long)(ns % 1000000000LL);
    while (nanosleep(&req, &req) != 0 && errno == EINTR) {
    }
}

static int copy_cstr(const uint8_t *ptr, uint64_t len, char *out, size_t cap) {
    if (len == 0 || len >= cap) {
        return 0;
    }
    if (ptr == NULL) {
        return 0;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return 0;
    }
    memcpy(out, ptr, (size_t)len);
    out[len] = '\0';
    return 1;
}

static int validate_socket_path(const uint8_t *ptr, uint64_t len, struct sockaddr_un *addr_out) {
    size_t max_len = sizeof(addr_out->sun_path) - 1;
    if (len < 2 || len > max_len || ptr == NULL) {
        return 0;
    }
    if (ptr[0] != '/' || ptr[len - 1] == '/') {
        return 0;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return 0;
    }
    memset(addr_out, 0, sizeof(*addr_out));
    addr_out->sun_family = AF_UNIX;
    memcpy(addr_out->sun_path, ptr, (size_t)len);
    addr_out->sun_path[len] = '\0';
    return 1;
}

static int ensure_private_dir(const char *path, uid_t uid) {
    struct stat st;
    if (lstat(path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        if (st.st_uid != uid) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        if ((st.st_mode & 0077) != 0) {
            if (chmod(path, 0700) != 0) {
                return PIPE_ERR_PERMISSION_DENIED;
            }
        }
        return PIPE_OK;
    }
    if (errno != ENOENT) {
        return (errno == EACCES || errno == EPERM) ? PIPE_ERR_PERMISSION_DENIED : errno;
    }
    if (mkdir(path, 0700) != 0 && errno != EEXIST) {
        return (errno == EACCES || errno == EPERM) ? PIPE_ERR_PERMISSION_DENIED : errno;
    }
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != uid) {
        return PIPE_ERR_PERMISSION_DENIED;
    }
    if ((st.st_mode & 0077) != 0 && chmod(path, 0700) != 0) {
        return PIPE_ERR_PERMISSION_DENIED;
    }
    return PIPE_OK;
}

static int check_peer_cred(int fd, uint32_t *out_pid) {
    struct ucred cred;
    socklen_t len = sizeof(cred);
    memset(&cred, 0, sizeof(cred));
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof(cred)) {
        return 0;
    }
    if (cred.uid != geteuid() || cred.pid <= 0) {
        return 0;
    }
    if (out_pid != NULL) {
        *out_pid = (uint32_t)cred.pid;
    }
    return 1;
}

static int map_errno_connect(int err) {
    if (err == ENOENT || err == ECONNREFUSED || err == ENOTDIR) {
        return PIPE_ERR_NOT_FOUND;
    }
    if (err == EAGAIN || err == EWOULDBLOCK) {
        return PIPE_ERR_BUSY;
    }
    if (err == EACCES || err == EPERM) {
        return PIPE_ERR_PERMISSION_DENIED;
    }
    if (err == ENAMETOOLONG || err == EINVAL) {
        return PIPE_ERR_INVALID;
    }
    return err > 0 ? err : EIO;
}

uint32_t blood_pipe_current_uid(void) {
    return (uint32_t)geteuid();
}

uint32_t blood_pipe_current_pid(void) {
    return (uint32_t)getpid();
}

int32_t blood_pipe_default_dir(uint8_t *buf, uint64_t cap, uint64_t *out_len) {
    if (buf == NULL || cap == 0 || out_len == NULL) {
        return PIPE_ERR_INVALID;
    }
    uid_t uid = geteuid();
    char candidate[PATH_MAX];
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg != NULL && xdg[0] == '/') {
        struct stat st;
        if (stat(xdg, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == uid) {
            size_t xlen = strlen(xdg);
            while (xlen > 1 && xdg[xlen - 1] == '/') {
                xlen--;
            }
            int n = snprintf(candidate, sizeof(candidate), "%.*s/bloodterm", (int)xlen, xdg);
            if (n > 0 && (size_t)n < sizeof(candidate)) {
                if (ensure_private_dir(candidate, uid) == PIPE_OK) {
                    if ((uint64_t)n > cap) {
                        return PIPE_ERR_INVALID;
                    }
                    memcpy(buf, candidate, (size_t)n);
                    *out_len = (uint64_t)n;
                    return PIPE_OK;
                }
            }
        }
    }

    int n = snprintf(candidate, sizeof(candidate), "/tmp/bloodterm-%u", (unsigned)uid);
    if (n <= 0 || (size_t)n >= sizeof(candidate)) {
        return PIPE_ERR_INVALID;
    }
    int rc = ensure_private_dir(candidate, uid);
    if (rc != PIPE_OK) {
        return rc;
    }
    if ((uint64_t)n > cap) {
        return PIPE_ERR_INVALID;
    }
    memcpy(buf, candidate, (size_t)n);
    *out_len = (uint64_t)n;
    return PIPE_OK;
}

int32_t blood_pipe_listen(
    const uint8_t *path_ptr,
    uint64_t path_len,
    int32_t *out_listen_fd,
    int32_t *out_lock_fd
) {
    if (out_listen_fd == NULL || out_lock_fd == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_listen_fd = -1;
    *out_lock_fd = -1;

    struct sockaddr_un addr;
    if (!validate_socket_path(path_ptr, path_len, &addr)) {
        return PIPE_ERR_INVALID;
    }

    /* Ensure immediate parent directory exists if it is missing. */
    char parent[sizeof(addr.sun_path)];
    memcpy(parent, addr.sun_path, (size_t)path_len + 1);
    char *slash = strrchr(parent, '/');
    if (slash != NULL && slash != parent) {
        *slash = '\0';
        struct stat pst;
        if (stat(parent, &pst) != 0 && errno == ENOENT) {
            if (mkdir(parent, 0700) != 0 && errno != EEXIST) {
                int err = errno;
                return (err == EACCES || err == EPERM) ? PIPE_ERR_PERMISSION_DENIED : err;
            }
        }
    }

    char lock_path[sizeof(addr.sun_path) + 8];
    int ln = snprintf(lock_path, sizeof(lock_path), "%s.lock", addr.sun_path);
    if (ln <= 0 || (size_t)ln >= sizeof(lock_path)) {
        return PIPE_ERR_INVALID;
    }

    int lock_fd = -1;
    for (int lock_try = 0; lock_try < 8; lock_try++) {
        lock_fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock_fd < 0) {
            int err = errno;
            if (err == EACCES || err == EPERM || err == ELOOP) {
                return PIPE_ERR_PERMISSION_DENIED;
            }
            if (err == ENOENT || err == ENOTDIR) {
                return PIPE_ERR_NOT_FOUND;
            }
            return err;
        }

        struct stat lst;
        if (fstat(lock_fd, &lst) != 0 || !S_ISREG(lst.st_mode) || lst.st_uid != geteuid()) {
            close(lock_fd);
            return PIPE_ERR_PERMISSION_DENIED;
        }

        if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
            int err = errno;
            close(lock_fd);
            if (err == EWOULDBLOCK || err == EAGAIN) {
                return PIPE_ERR_ALREADY_EXISTS;
            }
            return err;
        }

        /* Confirm the locked inode is still linked at `lock_path` (guards against a closing
         * server unlinking the previous lock inode right before we acquired `flock`). */
        struct stat pst;
        if (lstat(lock_path, &pst) == 0 && pst.st_dev == lst.st_dev && pst.st_ino == lst.st_ino) {
            break;
        }
        close(lock_fd);
        lock_fd = -1;
    }
    if (lock_fd < 0) {
        return PIPE_ERR_ALREADY_EXISTS;
    }

    /* Holding the exclusive lock: inspect any existing entry at `addr.sun_path`. */
    struct stat st;
    if (lstat(addr.sun_path, &st) == 0) {
        if (st.st_uid != geteuid()) {
            close(lock_fd);
            return PIPE_ERR_PERMISSION_DENIED;
        }
        if (!S_ISSOCK(st.st_mode)) {
            close(lock_fd);
            return PIPE_ERR_ALREADY_EXISTS;
        }
        /* Probe whether an unlocked listener is still actively serving this socket. */
        int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (probe >= 0) {
            int prc = connect(probe, (struct sockaddr *)&addr, sizeof(addr));
            int perr = errno;
            close(probe);
            if (prc == 0 || perr == EAGAIN || perr == EINPROGRESS) {
                close(lock_fd);
                return PIPE_ERR_ALREADY_EXISTS;
            }
        }
        if (unlink(addr.sun_path) != 0 && errno != ENOENT) {
            int err = errno;
            close(lock_fd);
            return (err == EACCES || err == EPERM) ? PIPE_ERR_PERMISSION_DENIED : err;
        }
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        int err = errno;
        close(lock_fd);
        return err;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int err = errno;
        close(fd);
        close(lock_fd);
        if (err == EADDRINUSE) {
            return PIPE_ERR_ALREADY_EXISTS;
        }
        if (err == EACCES || err == EPERM) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        return err;
    }

    /* Enforce owner-only permissions before opening the listen queue. */
    if (chmod(addr.sun_path, 0600) != 0) {
        int err = errno;
        close(fd);
        unlink(addr.sun_path);
        close(lock_fd);
        return (err == EACCES || err == EPERM) ? PIPE_ERR_PERMISSION_DENIED : err;
    }

    if (listen(fd, 128) != 0) {
        int err = errno;
        close(fd);
        unlink(addr.sun_path);
        close(lock_fd);
        return err;
    }

    *out_listen_fd = fd;
    *out_lock_fd = lock_fd;
    return PIPE_OK;
}

void blood_pipe_close_server(
    int32_t listen_fd,
    int32_t lock_fd,
    const uint8_t *path_ptr,
    uint64_t path_len
) {
    if (listen_fd >= 0) {
        close(listen_fd);
    }
    struct sockaddr_un addr;
    if (lock_fd >= 0 && validate_socket_path(path_ptr, path_len, &addr)) {
        unlink(addr.sun_path);
        char lock_path[sizeof(addr.sun_path) + 8];
        int ln = snprintf(lock_path, sizeof(lock_path), "%s.lock", addr.sun_path);
        if (ln > 0 && (size_t)ln < sizeof(lock_path)) {
            unlink(lock_path);
        }
    }
    if (lock_fd >= 0) {
        close(lock_fd);
    }
}

int32_t blood_pipe_accept(int32_t listen_fd, int32_t *out_conn_fd, uint32_t *out_peer_pid) {
    if (listen_fd < 0 || out_conn_fd == NULL || out_peer_pid == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_conn_fd = -1;
    *out_peer_pid = 0;

    for (;;) {
        int cfd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            int err = errno;
            if (err == EINTR || err == ECONNABORTED) {
                continue;
            }
            if (err == EAGAIN || err == EWOULDBLOCK) {
                return PIPE_ERR_WOULD_BLOCK;
            }
            return err;
        }
        uint32_t pid = 0;
        if (!check_peer_cred(cfd, &pid)) {
            close(cfd);
            return PIPE_ERR_PEER_MISMATCH;
        }
        *out_conn_fd = cfd;
        *out_peer_pid = pid;
        return PIPE_OK;
    }
}

int32_t blood_pipe_connect(
    const uint8_t *path_ptr,
    uint64_t path_len,
    int32_t timeout_ms,
    int32_t *out_conn_fd,
    uint32_t *out_peer_pid
) {
    if (out_conn_fd == NULL || out_peer_pid == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_conn_fd = -1;
    *out_peer_pid = 0;

    struct sockaddr_un addr;
    if (!validate_socket_path(path_ptr, path_len, &addr)) {
        return PIPE_ERR_INVALID;
    }

    int64_t start_ns = monotonic_ns();
    int64_t budget_ns = timeout_ms > 0 ? (int64_t)timeout_ms * 1000000LL : 0LL;
    int64_t deadline_ns = start_ns + budget_ns;

    for (;;) {
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return errno;
        }
        int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
        int err = (rc == 0) ? 0 : errno;

        if (rc != 0 && err == EINPROGRESS) {
            int64_t now_ns = monotonic_ns();
            int64_t rem_ns = deadline_ns - now_ns;
            if (rem_ns < 0) {
                rem_ns = 0;
            }
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            struct timespec ts;
            ts.tv_sec = (time_t)(rem_ns / 1000000000LL);
            ts.tv_nsec = (long)(rem_ns % 1000000000LL);
            int prc = ppoll(&pfd, 1, &ts, NULL);
            if (prc > 0) {
                int so_err = 0;
                socklen_t slen = sizeof(so_err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                    rc = 0;
                    err = 0;
                } else {
                    err = so_err != 0 ? so_err : ECONNREFUSED;
                }
            } else if (prc == 0) {
                close(fd);
                return PIPE_ERR_BUSY;
            } else {
                err = errno;
            }
        }

        if (rc == 0) {
            uint32_t pid = 0;
            if (!check_peer_cred(fd, &pid)) {
                close(fd);
                return PIPE_ERR_PEER_MISMATCH;
            }
            *out_conn_fd = fd;
            *out_peer_pid = pid;
            return PIPE_OK;
        }

        close(fd);
        if (err == ENOENT || err == ECONNREFUSED || err == EAGAIN || err == EWOULDBLOCK) {
            int64_t now_ns = monotonic_ns();
            if (budget_ns <= 0 || now_ns >= deadline_ns) {
                return map_errno_connect(err);
            }
            int64_t rem_ns = deadline_ns - now_ns;
            int64_t slice_ns = (err == EAGAIN || err == EWOULDBLOCK) ? 10000000LL : 15000000LL;
            sleep_ns(rem_ns < slice_ns ? rem_ns : slice_ns);
            continue;
        }
        return map_errno_connect(err);
    }
}

int32_t blood_pipe_read(int32_t fd, uint8_t *buf, uint64_t cap, uint64_t *out_n) {
    if (fd < 0 || buf == NULL || cap == 0 || out_n == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_n = 0;
    for (;;) {
        ssize_t n = recv(fd, buf, (size_t)cap, MSG_DONTWAIT);
        if (n > 0) {
            *out_n = (uint64_t)n;
            return PIPE_OK;
        }
        if (n == 0) {
            return PIPE_ERR_CLOSED;
        }
        int err = errno;
        if (err == EINTR) {
            continue;
        }
        if (err == EAGAIN || err == EWOULDBLOCK) {
            return PIPE_ERR_WOULD_BLOCK;
        }
        if (err == ECONNRESET || err == EPIPE) {
            return PIPE_ERR_CLOSED;
        }
        return err;
    }
}

int32_t blood_pipe_write(int32_t fd, const uint8_t *buf, uint64_t len, uint64_t *out_n) {
    if (fd < 0 || out_n == NULL || (len > 0 && buf == NULL)) {
        return PIPE_ERR_INVALID;
    }
    *out_n = 0;
    if (len == 0) {
        return PIPE_OK;
    }
    for (;;) {
        ssize_t n = send(fd, buf, (size_t)len, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n >= 0) {
            *out_n = (uint64_t)n;
            return PIPE_OK;
        }
        int err = errno;
        if (err == EINTR) {
            continue;
        }
        if (err == EAGAIN || err == EWOULDBLOCK) {
            return PIPE_ERR_WOULD_BLOCK;
        }
        if (err == EPIPE || err == ECONNRESET) {
            return PIPE_ERR_CLOSED;
        }
        return err;
    }
}

void blood_pipe_close_fd(int32_t fd) {
    if (fd >= 0) {
        close(fd);
    }
}

int32_t blood_pipe_wake_new(uint64_t *out_handle) {
    if (out_handle == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_handle = 0;
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
        return errno;
    }
    /* Guarantee raw_handle is always >= 3 (never 0 / stdin / stdout / stderr). */
    if (fd < 3) {
        int nfd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        int err = errno;
        close(fd);
        if (nfd < 0) {
            return err;
        }
        fd = nfd;
    }
    *out_handle = (uint64_t)fd;
    return PIPE_OK;
}

void blood_pipe_wake_signal(uint64_t handle) {
    if (handle == 0 || handle > (uint64_t)INT_MAX) {
        return;
    }
    uint64_t one = 1;
    ssize_t rc = write((int)handle, &one, sizeof(one));
    (void)rc;
}

void blood_pipe_wake_reset(uint64_t handle) {
    if (handle == 0 || handle > (uint64_t)INT_MAX) {
        return;
    }
    uint64_t val = 0;
    ssize_t rc = read((int)handle, &val, sizeof(val));
    (void)rc;
}

void blood_pipe_wake_close(uint64_t handle) {
    if (handle > 0 && handle <= (uint64_t)INT_MAX) {
        close((int)handle);
    }
}

int32_t blood_pipe_poll(
    const int32_t *fds,
    const int16_t *events,
    uint64_t count,
    int64_t timeout_ns,
    int32_t *out_ready
) {
    if (out_ready == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_ready = 0;
    if (count > 0 && (fds == NULL || events == NULL)) {
        return PIPE_ERR_INVALID;
    }

    struct pollfd stack_pfds[64];
    struct pollfd *pfds = stack_pfds;
    if (count > 64) {
        pfds = (struct pollfd *)malloc((size_t)count * sizeof(struct pollfd));
        if (pfds == NULL) {
            return ENOMEM;
        }
    }

    for (uint64_t i = 0; i < count; i++) {
        pfds[i].fd = fds[i];
        short ev = 0;
        if ((events[i] & 1) != 0) {
            ev |= POLLIN;
        }
        if ((events[i] & 2) != 0) {
            ev |= POLLOUT;
        }
        pfds[i].events = ev;
        pfds[i].revents = 0;
    }

    int64_t clamped_ns = timeout_ns < 0 ? 0 : timeout_ns;
    int64_t deadline_ns = clamped_ns > 0 ? (monotonic_ns() + clamped_ns) : 0;

    int32_t ret = PIPE_OK;
    for (;;) {
        int64_t rem_ns = 0;
        if (clamped_ns > 0) {
            int64_t now_ns = monotonic_ns();
            rem_ns = deadline_ns - now_ns;
            if (rem_ns < 0) {
                rem_ns = 0;
            }
        }
        struct timespec ts;
        ts.tv_sec = (time_t)(rem_ns / 1000000000LL);
        ts.tv_nsec = (long)(rem_ns % 1000000000LL);

        int rc = ppoll(count > 0 ? pfds : NULL, (nfds_t)count, &ts, NULL);
        if (rc > 0) {
            *out_ready = 1;
            ret = PIPE_OK;
            break;
        }
        if (rc == 0) {
            *out_ready = 0;
            ret = PIPE_OK;
            break;
        }
        int err = errno;
        if (err == EINTR) {
            if (clamped_ns == 0 || monotonic_ns() >= deadline_ns) {
                *out_ready = 0;
                ret = PIPE_OK;
                break;
            }
            continue;
        }
        ret = err;
        break;
    }

    if (pfds != stack_pfds) {
        free(pfds);
    }
    return ret;
}

int32_t blood_pipe_set_cwd(const uint8_t *path_ptr, uint64_t path_len) {
    char buf[PATH_MAX];
    if (!copy_cstr(path_ptr, path_len, buf, sizeof(buf))) {
        return PIPE_ERR_INVALID;
    }
    if (chdir(buf) != 0) {
        return errno;
    }
    return PIPE_OK;
}

static void close_fds_except(int keep_fd) {
#ifdef __NR_close_range
    if (keep_fd > 3) {
        long r1 = syscall(__NR_close_range, 3U, (unsigned)(keep_fd - 1), 0U);
        long r2 = syscall(__NR_close_range, (unsigned)(keep_fd + 1), ~0U, 0U);
        if (r1 == 0 && r2 == 0) {
            return;
        }
    } else if (keep_fd == 3) {
        if (syscall(__NR_close_range, 4U, ~0U, 0U) == 0) {
            return;
        }
    } else {
        if (syscall(__NR_close_range, 3U, ~0U, 0U) == 0) {
            return;
        }
    }
#endif
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 65536) {
        max_fd = 65536;
    }
    for (int fd = 3; fd < (int)max_fd; fd++) {
        if (fd != keep_fd) {
            close(fd);
        }
    }
}

static ssize_t read_full(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r == 0) {
            return (ssize_t)got;
        }
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        got += (size_t)r;
    }
    return (ssize_t)got;
}

static void write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) {
                continue;
            }
            return;
        }
        sent += (size_t)w;
    }
}

int32_t blood_pipe_spawn_detached(
    const uint8_t *prog_ptr,
    uint64_t prog_len,
    const uint8_t *args_packed,
    uint64_t args_packed_len,
    uint64_t argc,
    uint32_t *out_pid
) {
    if (out_pid == NULL) {
        return PIPE_ERR_INVALID;
    }
    *out_pid = 0;

    char prog[PATH_MAX];
    if (!copy_cstr(prog_ptr, prog_len, prog, sizeof(prog)) || prog[0] != '/') {
        return PIPE_ERR_INVALID;
    }
    const char *slash = strrchr(prog, '/');
    if (slash == NULL || slash[1] == '\0' || strcmp(slash + 1, ".") == 0 || strcmp(slash + 1, "..") == 0) {
        return PIPE_ERR_INVALID;
    }

    struct stat st;
    if (stat(prog, &st) != 0) {
        int err = errno;
        if (err == ENOENT || err == ENOTDIR) {
            return PIPE_ERR_NOT_FOUND;
        }
        if (err == EACCES || err == EPERM) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        return err;
    }
    if (S_ISDIR(st.st_mode) || !S_ISREG(st.st_mode)) {
        return PIPE_ERR_INVALID;
    }
    if (access(prog, X_OK) != 0) {
        int err = errno;
        if (err == EACCES || err == EPERM) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        return err;
    }

    char prog_dir[PATH_MAX];
    if (slash == prog) {
        prog_dir[0] = '/';
        prog_dir[1] = '\0';
    } else {
        size_t dlen = (size_t)(slash - prog);
        memcpy(prog_dir, prog, dlen);
        prog_dir[dlen] = '\0';
    }

    /* Build argv before fork() so the child performs zero heap allocations. */
    char *args_copy = NULL;
    char **argv = (char **)malloc(((size_t)argc + 2) * sizeof(char *));
    if (argv == NULL) {
        return ENOMEM;
    }
    argv[0] = prog;
    if (argc > 0) {
        if (args_packed == NULL || args_packed_len == 0) {
            free(argv);
            return PIPE_ERR_INVALID;
        }
        args_copy = (char *)malloc((size_t)args_packed_len);
        if (args_copy == NULL) {
            free(argv);
            return ENOMEM;
        }
        memcpy(args_copy, args_packed, (size_t)args_packed_len);
        uint64_t pos = 0;
        for (uint64_t i = 0; i < argc; i++) {
            if (pos >= args_packed_len) {
                free(args_copy);
                free(argv);
                return PIPE_ERR_INVALID;
            }
            argv[i + 1] = args_copy + pos;
            void *nul = memchr(args_copy + pos, 0, (size_t)(args_packed_len - pos));
            if (nul == NULL) {
                free(args_copy);
                free(argv);
                return PIPE_ERR_INVALID;
            }
            pos = (uint64_t)((char *)nul - args_copy) + 1;
        }
    }
    argv[argc + 1] = NULL;

    int pid_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe2(pid_pipe, O_CLOEXEC) != 0) {
        int err = errno;
        free(args_copy);
        free(argv);
        return err;
    }
    if (pipe2(err_pipe, O_CLOEXEC) != 0) {
        int err = errno;
        close(pid_pipe[0]);
        close(pid_pipe[1]);
        free(args_copy);
        free(argv);
        return err;
    }

    pid_t pid1 = fork();
    if (pid1 < 0) {
        int err = errno;
        close(pid_pipe[0]);
        close(pid_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        free(args_copy);
        free(argv);
        return err;
    }

    if (pid1 == 0) {
        /* Intermediate child: start a new session and double-fork so grandchild is reparented. */
        close(pid_pipe[0]);
        close(err_pipe[0]);
        (void)setsid();

        pid_t pid2 = fork();
        if (pid2 < 0) {
            int32_t neg_err = -errno;
            write_full(pid_pipe[1], &neg_err, sizeof(neg_err));
            close(pid_pipe[1]);
            close(err_pipe[1]);
            _exit(127);
        }
        if (pid2 > 0) {
            int32_t gpid = (int32_t)pid2;
            write_full(pid_pipe[1], &gpid, sizeof(gpid));
            close(pid_pipe[1]);
            close(err_pipe[1]);
            _exit(0);
        }

        /* Grandchild: detach stdio, close every other fd, chdir to program's folder, execv. */
        close(pid_pipe[1]);

        int err_fd = err_pipe[1];
        if (err_fd < 3) {
            int nfd = fcntl(err_fd, F_DUPFD_CLOEXEC, 3);
            if (nfd >= 0) {
                close(err_fd);
                err_fd = nfd;
            }
        }

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) {
                close(devnull);
            }
        }

        close_fds_except(err_fd);
        (void)chdir(prog_dir);

        /* Reset SIGPIPE to default so child processes behave normally. */
        signal(SIGPIPE, SIG_DFL);

        execv(prog, argv);
        int32_t e = errno;
        write_full(err_fd, &e, sizeof(e));
        close(err_fd);
        _exit(127);
    }

    /* Parent: read grandchild pid, reap intermediate child, check exec error pipe. */
    close(pid_pipe[1]);
    close(err_pipe[1]);
    free(args_copy);
    free(argv);

    int32_t gpid_msg = 0;
    ssize_t pr = read_full(pid_pipe[0], &gpid_msg, sizeof(gpid_msg));
    close(pid_pipe[0]);

    int wstatus = 0;
    while (waitpid(pid1, &wstatus, 0) < 0 && errno == EINTR) {
    }

    int32_t exec_err = 0;
    ssize_t er = read_full(err_pipe[0], &exec_err, sizeof(exec_err));
    close(err_pipe[0]);

    if (pr != (ssize_t)sizeof(gpid_msg)) {
        return EIO;
    }
    if (gpid_msg <= 0) {
        return gpid_msg < 0 ? -gpid_msg : EIO;
    }
    if (er == (ssize_t)sizeof(exec_err) && exec_err != 0) {
        if (exec_err == ENOENT || exec_err == ENOTDIR) {
            return PIPE_ERR_NOT_FOUND;
        }
        if (exec_err == EACCES || exec_err == EPERM) {
            return PIPE_ERR_PERMISSION_DENIED;
        }
        return exec_err;
    }

    *out_pid = (uint32_t)gpid_msg;
    return PIPE_OK;
}

/* ---------------------------------------------------------------------------
 * Test & inspection helpers
 * --------------------------------------------------------------------------- */

int32_t blood_pipe_stat_mode(
    const uint8_t *path_ptr,
    uint64_t path_len,
    uint32_t *out_mode,
    uint32_t *out_uid
) {
    if (out_mode == NULL || out_uid == NULL) {
        return PIPE_ERR_INVALID;
    }
    char buf[PATH_MAX];
    if (!copy_cstr(path_ptr, path_len, buf, sizeof(buf))) {
        return PIPE_ERR_INVALID;
    }
    struct stat st;
    if (lstat(buf, &st) != 0) {
        return errno;
    }
    *out_mode = (uint32_t)st.st_mode;
    *out_uid = (uint32_t)st.st_uid;
    return PIPE_OK;
}

int32_t blood_pipe_fd_has_cloexec(int32_t fd) {
    if (fd < 0) {
        return 0;
    }
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0) {
        return 0;
    }
    return (flags & FD_CLOEXEC) != 0 ? 1 : 0;
}

int32_t blood_pipe_fd_clear_cloexec(int32_t fd) {
    if (fd < 0) {
        return 0;
    }
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0) {
        return 0;
    }
    return fcntl(fd, F_SETFD, flags & ~FD_CLOEXEC) == 0 ? 1 : 0;
}

int32_t blood_pipe_kill_pid(uint32_t pid) {
    if (pid == 0 || pid > (uint32_t)INT_MAX) {
        return 0;
    }
    return kill((pid_t)pid, SIGTERM) == 0 ? 1 : 0;
}

int32_t blood_pipe_pid_alive(uint32_t pid) {
    if (pid == 0 || pid > (uint32_t)INT_MAX) {
        return 0;
    }
    if (kill((pid_t)pid, 0) == 0) {
        return 1;
    }
    return errno == EPERM ? 1 : 0;
}

uint64_t blood_pipe_process_cpu_ns(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return 0;
    }
    uint64_t u = (uint64_t)ru.ru_utime.tv_sec * 1000000000ULL + (uint64_t)ru.ru_utime.tv_usec * 1000ULL;
    uint64_t s = (uint64_t)ru.ru_stime.tv_sec * 1000000000ULL + (uint64_t)ru.ru_stime.tv_usec * 1000ULL;
    return u + s;
}

void blood_pipe_sleep_ms(uint32_t ms) {
    sleep_ns((int64_t)ms * 1000000LL);
}
