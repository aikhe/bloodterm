/* Linux desktop integration for `pkg/desktop`:
 * - `open_url`, `open_file`: scheme/path validated, detached `xdg-open` (no shell, no zombies).
 * - `reveal_file`: D-Bus `org.freedesktop.FileManager1.ShowItems` via runtime-loaded
 *   `libdbus-1.so.3`, falling back to detached `xdg-open` on the parent directory.
 * - `notify`, `dismiss_notification`, `poll_notification_click`: D-Bus
 *   `org.freedesktop.Notifications` (`Notify`, `CloseNotification`, `ActionInvoked` click signal)
 *   via `libdbus-1.so.3`, with `notify-send` fallback when a graphical session is active.
 * - Everything that talks to D-Bus runs on one worker thread behind a bounded queue, so a slow or
 *   flooded service never blocks the caller. `BLOOD_DESKTOP_OK` means the request was queued. The
 *   fallbacks run only when the service cannot have received the call, never after a timeout.
 * - Thread-safe result token table (`result_copy` / `result_free`).
 * - Windows-only window-chrome and WIC image-decoding symbols return unsupported / no-op.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../desktop_abi.h"

/* ---------------------------------------------------------------------------
 * Thread-safe result token table
 * --------------------------------------------------------------------------- */

#define RESULT_SLOTS 64

typedef struct {
    uint64_t token;
    uint8_t *data;
    uint64_t len;
} ResultSlot;

static pthread_mutex_t g_result_mu = PTHREAD_MUTEX_INITIALIZER;
static ResultSlot g_results[RESULT_SLOTS];
static uint64_t g_next_token = 1;

static uint64_t result_store(const uint8_t *data, uint64_t len) {
    if (data == NULL || len == 0 || len > BLOOD_DESKTOP_MAX_INPUT_BYTES) {
        return 0;
    }
    uint8_t *copy = (uint8_t *)malloc((size_t)len);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, data, (size_t)len);

    pthread_mutex_lock(&g_result_mu);
    int slot = -1;
    for (int i = 0; i < RESULT_SLOTS; i++) {
        if (g_results[i].token == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        /* Evict oldest slot if callers leaked tokens. */
        slot = 0;
        for (int i = 1; i < RESULT_SLOTS; i++) {
            if (g_results[i].token < g_results[slot].token) {
                slot = i;
            }
        }
        free(g_results[slot].data);
        g_results[slot].data = NULL;
        g_results[slot].token = 0;
        g_results[slot].len = 0;
    }
    uint64_t tok = g_next_token++;
    if (tok == 0) {
        tok = g_next_token++;
    }
    g_results[slot].token = tok;
    g_results[slot].data = copy;
    g_results[slot].len = len;
    pthread_mutex_unlock(&g_result_mu);
    return tok;
}

uint64_t blood_ui_desktop_result_copy(uint64_t token, uint8_t *out, uint64_t out_cap) {
    if (token == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    uint64_t copied = 0;
    pthread_mutex_lock(&g_result_mu);
    for (int i = 0; i < RESULT_SLOTS; i++) {
        if (g_results[i].token == token) {
            if (g_results[i].len <= out_cap) {
                memcpy(out, g_results[i].data, (size_t)g_results[i].len);
                copied = g_results[i].len;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_result_mu);
    return copied;
}

void blood_ui_desktop_result_free(uint64_t token) {
    if (token == 0) {
        return;
    }
    pthread_mutex_lock(&g_result_mu);
    for (int i = 0; i < RESULT_SLOTS; i++) {
        if (g_results[i].token == token) {
            free(g_results[i].data);
            g_results[i].data = NULL;
            g_results[i].token = 0;
            g_results[i].len = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_result_mu);
}

/* ---------------------------------------------------------------------------
 * Validation & detached process launch helpers
 * --------------------------------------------------------------------------- */

static char *dup_validated_text(const uint8_t *ptr, uint64_t len, uint64_t max_len, bool allow_empty) {
    if (len > max_len) {
        return NULL;
    }
    if (len == 0) {
        if (!allow_empty) {
            return NULL;
        }
        char *empty = (char *)malloc(1);
        if (empty != NULL) {
            empty[0] = '\0';
        }
        return empty;
    }
    if (ptr == NULL || memchr(ptr, 0, (size_t)len) != NULL) {
        return NULL;
    }
    char *s = (char *)malloc((size_t)len + 1);
    if (s == NULL) {
        return NULL;
    }
    memcpy(s, ptr, (size_t)len);
    s[len] = '\0';
    return s;
}

static bool has_prefix_ci(const char *s, const char *prefix) {
    while (*prefix != '\0') {
        if (*s == '\0' || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) {
            return false;
        }
        s++;
        prefix++;
    }
    return true;
}

static bool validate_url_str(const char *url, size_t len) {
    if (url == NULL || len == 0 || len > BLOOD_DESKTOP_MAX_URL_BYTES) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7F || c == '\\') {
            return false;
        }
    }
    return has_prefix_ci(url, "https://") || has_prefix_ci(url, "http://") || has_prefix_ci(url, "mailto:");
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

static int spawn_detached_execvp(char *const argv[]) {
    int err_pipe[2] = {-1, -1};
    if (pipe2(err_pipe, O_CLOEXEC) != 0) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }

    pid_t pid1 = fork();
    if (pid1 < 0) {
        close(err_pipe[0]);
        close(err_pipe[1]);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    if (pid1 == 0) {
        close(err_pipe[0]);
        (void)setsid();
        pid_t pid2 = fork();
        if (pid2 < 0) {
            int32_t e = errno;
            ssize_t _ = write(err_pipe[1], &e, sizeof(e));
            (void)_;
            _exit(127);
        }
        if (pid2 > 0) {
            close(err_pipe[1]);
            _exit(0);
        }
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
        signal(SIGPIPE, SIG_DFL);
        /* The worker thread blocks every signal, and a blocked mask survives exec. */
        sigset_t none;
        sigemptyset(&none);
        (void)sigprocmask(SIG_SETMASK, &none, NULL);
        execvp(argv[0], argv);
        int32_t e = errno;
        ssize_t _ = write(err_fd, &e, sizeof(e));
        (void)_;
        close(err_fd);
        _exit(127);
    }

    close(err_pipe[1]);
    int wstatus = 0;
    while (waitpid(pid1, &wstatus, 0) < 0 && errno == EINTR) {
    }
    int32_t exec_err = 0;
    ssize_t got = read(err_pipe[0], &exec_err, sizeof(exec_err));
    close(err_pipe[0]);
    if (got == (ssize_t)sizeof(exec_err) && exec_err != 0) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    return BLOOD_DESKTOP_OK;
}

static char *encode_file_uri(const char *path) {
    size_t len = strlen(path);
    size_t cap = 7 + len * 3 + 1;
    char *out = (char *)malloc(cap);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, "file://", 7);
    size_t pos = 7;
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            out[pos++] = (char)c;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[(c >> 4) & 0xF];
            out[pos++] = hex[c & 0xF];
        }
    }
    out[pos] = '\0';
    return out;
}

/* ---------------------------------------------------------------------------
 * Runtime-loaded libdbus-1.so.3 bridge (zero build-time or hard link dep)
 * --------------------------------------------------------------------------- */

/* `DBusError` starts with these two public fields; the rest is private to libdbus. */
typedef struct {
    const char *name;
    const char *message;
    char opaque[112];
} RawDBusError;
typedef struct { char opaque[128]; } RawDBusIter;
typedef uint32_t dbus_bool_t;

enum {
    RAW_DBUS_BUS_SESSION = 0,
    RAW_DBUS_MESSAGE_TYPE_SIGNAL = 4,
    RAW_DBUS_TYPE_INT32 = 'i',
    RAW_DBUS_TYPE_UINT32 = 'u',
    RAW_DBUS_TYPE_STRING = 's',
    RAW_DBUS_TYPE_ARRAY = 'a',
    RAW_DBUS_TYPE_VARIANT = 'v',
    RAW_DBUS_TYPE_DICT_ENTRY = 'e',
};

typedef struct {
    bool tried;
    bool ok;
    void *dl;
    void *conn;
    bool match_added;

    void (*error_init)(RawDBusError *);
    void (*error_free)(RawDBusError *);
    dbus_bool_t (*error_is_set)(const RawDBusError *);
    void *(*bus_get_private)(int, RawDBusError *);
    void (*set_exit_on_disconnect)(void *, dbus_bool_t);
    dbus_bool_t (*get_is_connected)(void *);
    void (*conn_close)(void *);
    void (*conn_unref)(void *);
    dbus_bool_t (*get_unix_fd)(void *, int *);
    void (*bus_add_match)(void *, const char *, RawDBusError *);
    void *(*send_with_reply_and_block)(void *, void *, int, RawDBusError *);
    dbus_bool_t (*read_write)(void *, int);
    void *(*pop_message)(void *);
    void *(*new_method_call)(const char *, const char *, const char *, const char *);
    void (*msg_unref)(void *);
    int (*msg_get_type)(void *);
    dbus_bool_t (*msg_is_signal)(void *, const char *, const char *);
    void (*iter_init_append)(void *, RawDBusIter *);
    dbus_bool_t (*iter_append_basic)(RawDBusIter *, int, const void *);
    dbus_bool_t (*iter_open_container)(RawDBusIter *, int, const char *, RawDBusIter *);
    dbus_bool_t (*iter_close_container)(RawDBusIter *, RawDBusIter *);
    dbus_bool_t (*iter_init)(void *, RawDBusIter *);
    int (*iter_get_arg_type)(RawDBusIter *);
    void (*iter_get_basic)(RawDBusIter *, void *);
    dbus_bool_t (*iter_next)(RawDBusIter *);
    void (*iter_recurse)(RawDBusIter *, RawDBusIter *);
} DBusApi;

/* Only the worker thread touches this. */
static DBusApi g_dbus;

#define LOAD_SYM(field, sym) \
    do { \
        *(void **)(&g_dbus.field) = dlsym(g_dbus.dl, sym); \
        if (g_dbus.field == NULL) { \
            dlclose(g_dbus.dl); \
            g_dbus.dl = NULL; \
            return false; \
        } \
    } while (0)

static void dbus_drop_connection(void) {
    if (g_dbus.conn != NULL) {
        g_dbus.conn_close(g_dbus.conn);
        g_dbus.conn_unref(g_dbus.conn);
    }
    g_dbus.conn = NULL;
    g_dbus.match_added = false;
    g_dbus.ok = false;
}

static bool dbus_ensure(void) {
    if (g_dbus.ok && g_dbus.conn != NULL) {
        if (g_dbus.get_is_connected(g_dbus.conn)) {
            return true;
        }
        /* The session bus went away: drop the dead connection and connect again below. */
        dbus_drop_connection();
    }
    if (!g_dbus.tried) {
        g_dbus.tried = true;
        g_dbus.dl = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
        if (g_dbus.dl == NULL) {
            return false;
        }
        LOAD_SYM(error_init, "dbus_error_init");
        LOAD_SYM(error_free, "dbus_error_free");
        LOAD_SYM(error_is_set, "dbus_error_is_set");
        LOAD_SYM(bus_get_private, "dbus_bus_get_private");
        LOAD_SYM(set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect");
        LOAD_SYM(get_is_connected, "dbus_connection_get_is_connected");
        LOAD_SYM(conn_close, "dbus_connection_close");
        LOAD_SYM(conn_unref, "dbus_connection_unref");
        LOAD_SYM(get_unix_fd, "dbus_connection_get_unix_fd");
        LOAD_SYM(bus_add_match, "dbus_bus_add_match");
        LOAD_SYM(send_with_reply_and_block, "dbus_connection_send_with_reply_and_block");
        LOAD_SYM(read_write, "dbus_connection_read_write");
        LOAD_SYM(pop_message, "dbus_connection_pop_message");
        LOAD_SYM(new_method_call, "dbus_message_new_method_call");
        LOAD_SYM(msg_unref, "dbus_message_unref");
        LOAD_SYM(msg_get_type, "dbus_message_get_type");
        LOAD_SYM(msg_is_signal, "dbus_message_is_signal");
        LOAD_SYM(iter_init_append, "dbus_message_iter_init_append");
        LOAD_SYM(iter_append_basic, "dbus_message_iter_append_basic");
        LOAD_SYM(iter_open_container, "dbus_message_iter_open_container");
        LOAD_SYM(iter_close_container, "dbus_message_iter_close_container");
        LOAD_SYM(iter_init, "dbus_message_iter_init");
        LOAD_SYM(iter_get_arg_type, "dbus_message_iter_get_arg_type");
        LOAD_SYM(iter_get_basic, "dbus_message_iter_get_basic");
        LOAD_SYM(iter_next, "dbus_message_iter_next");
        LOAD_SYM(iter_recurse, "dbus_message_iter_recurse");
        /* libdbus before 1.7.4 is not thread-safe until asked; the UI thread uses it for accessibility. */
        dbus_bool_t (*threads_init)(void) = NULL;
        *(void **)(&threads_init) = dlsym(g_dbus.dl, "dbus_threads_init_default");
        if (threads_init != NULL) {
            (void)threads_init();
        }
    }
    if (g_dbus.dl == NULL) {
        return false;
    }
    if (g_dbus.conn == NULL) {
        RawDBusError err;
        memset(&err, 0, sizeof(err));
        g_dbus.error_init(&err);
        /* Private, because draining signals from the shared connection would take other users' messages. */
        g_dbus.conn = g_dbus.bus_get_private(RAW_DBUS_BUS_SESSION, &err);
        bool failed = g_dbus.error_is_set(&err) || g_dbus.conn == NULL;
        g_dbus.error_free(&err);
        if (failed) {
            g_dbus.conn = NULL;
            return false;
        }
        /* By default libdbus ends the whole process when the session bus goes away. */
        g_dbus.set_exit_on_disconnect(g_dbus.conn, 0u);
    }
    g_dbus.ok = true;
    return true;
}

typedef enum {
    CALL_OK,
    /* The service may have received the call, so repeating it another way could show it twice. */
    CALL_FAILED,
    /* The call reached nobody who could act on it. */
    CALL_UNAVAILABLE,
} CallResult;

static bool dbus_error_means_unavailable(const char *name) {
    static const char *const names[] = {
        "org.freedesktop.DBus.Error.ServiceUnknown",
        "org.freedesktop.DBus.Error.NameHasNoOwner",
        "org.freedesktop.DBus.Error.UnknownMethod",
        "org.freedesktop.DBus.Error.UnknownObject",
        "org.freedesktop.DBus.Error.UnknownInterface",
        "org.freedesktop.DBus.Error.AccessDenied",
    };
    static const char spawn[] = "org.freedesktop.DBus.Error.Spawn.";
    if (name == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(name, names[i]) == 0) {
            return true;
        }
    }
    return strncmp(name, spawn, sizeof(spawn) - 1) == 0;
}

/* Sends `msg` and releases it. On `CALL_OK` the caller owns `*out_reply`. */
static CallResult dbus_call(void *msg, int timeout_ms, void **out_reply) {
    RawDBusError err;
    memset(&err, 0, sizeof(err));
    g_dbus.error_init(&err);
    void *reply = g_dbus.send_with_reply_and_block(g_dbus.conn, msg, timeout_ms, &err);
    CallResult result = CALL_OK;
    if (reply == NULL || g_dbus.error_is_set(&err)) {
        result = dbus_error_means_unavailable(err.name) ? CALL_UNAVAILABLE : CALL_FAILED;
        if (reply != NULL) {
            g_dbus.msg_unref(reply);
            reply = NULL;
        }
    }
    g_dbus.error_free(&err);
    g_dbus.msg_unref(msg);
    *out_reply = reply;
    return result;
}

#define DBUS_CALL_TIMEOUT_MS 1500
/* Longer, because the reply carries the id that a click, an update or a dismissal needs. */
#define DBUS_NOTIFY_TIMEOUT_MS 5000

static CallResult dbus_reveal_show_items(const char *uri) {
    if (!dbus_ensure()) {
        return CALL_UNAVAILABLE;
    }
    void *msg = g_dbus.new_method_call(
        "org.freedesktop.FileManager1",
        "/org/freedesktop/FileManager1",
        "org.freedesktop.FileManager1",
        "ShowItems"
    );
    if (msg == NULL) {
        return CALL_UNAVAILABLE;
    }
    RawDBusIter args, arr;
    g_dbus.iter_init_append(msg, &args);
    g_dbus.iter_open_container(&args, RAW_DBUS_TYPE_ARRAY, "s", &arr);
    g_dbus.iter_append_basic(&arr, RAW_DBUS_TYPE_STRING, &uri);
    g_dbus.iter_close_container(&args, &arr);
    const char *startup_id = "";
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &startup_id);

    void *reply = NULL;
    CallResult result = dbus_call(msg, DBUS_CALL_TIMEOUT_MS, &reply);
    if (reply != NULL) {
        g_dbus.msg_unref(reply);
    }
    return result;
}

/* ---------------------------------------------------------------------------
 * Notification tracking & click FIFO queue
 * --------------------------------------------------------------------------- */

#define NOTIF_MAP_CAP 64

typedef struct {
    uint32_t dbus_id;
    char *identifier;
} NotifEntry;

/* Only the worker thread touches the map. */
static NotifEntry g_notif_map[NOTIF_MAP_CAP];
/* Clicks go from the worker to the caller's poll. Never held across a D-Bus call. */
static pthread_mutex_t g_click_mu = PTHREAD_MUTEX_INITIALIZER;
static char *g_click_queue[BLOOD_DESKTOP_NOTIF_CLICK_CAP];
static uint32_t g_click_head = 0;
static uint32_t g_click_count = 0;

static void notif_push_click(const char *identifier) {
    if (identifier == NULL || identifier[0] == '\0') {
        return;
    }
    char *copy = strdup(identifier);
    if (copy == NULL) {
        return;
    }
    pthread_mutex_lock(&g_click_mu);
    if (g_click_count >= BLOOD_DESKTOP_NOTIF_CLICK_CAP) {
        free(g_click_queue[g_click_head]);
        g_click_queue[g_click_head] = NULL;
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
    }
    uint32_t tail = (g_click_head + g_click_count) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
    g_click_queue[tail] = copy;
    g_click_count++;
    pthread_mutex_unlock(&g_click_mu);
}

static uint32_t notif_find_id(const char *identifier) {
    if (identifier == NULL) {
        return 0;
    }
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].dbus_id != 0 && g_notif_map[i].identifier != NULL
            && strcmp(g_notif_map[i].identifier, identifier) == 0) {
            return g_notif_map[i].dbus_id;
        }
    }
    return 0;
}

static void notif_record(const char *identifier, uint32_t dbus_id) {
    if (identifier == NULL || identifier[0] == '\0' || dbus_id == 0) {
        return;
    }
    int free_slot = -1;
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].identifier != NULL && strcmp(g_notif_map[i].identifier, identifier) == 0) {
            g_notif_map[i].dbus_id = dbus_id;
            return;
        }
        if (free_slot < 0 && g_notif_map[i].dbus_id == 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        free_slot = 0;
        free(g_notif_map[0].identifier);
    }
    g_notif_map[free_slot].dbus_id = dbus_id;
    g_notif_map[free_slot].identifier = strdup(identifier);
}

static void notif_remove_by_dbus_id(uint32_t dbus_id) {
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].dbus_id == dbus_id) {
            free(g_notif_map[i].identifier);
            g_notif_map[i].identifier = NULL;
            g_notif_map[i].dbus_id = 0;
        }
    }
}

static void notif_drain_dbus_signals(void) {
    if (!g_dbus.ok || g_dbus.conn == NULL) {
        return;
    }
    (void)g_dbus.read_write(g_dbus.conn, 0);
    /* Empty the queue: a message left in it would not make the socket readable again. */
    void *msg;
    while ((msg = g_dbus.pop_message(g_dbus.conn)) != NULL) {
        if (g_dbus.msg_get_type(msg) == RAW_DBUS_MESSAGE_TYPE_SIGNAL) {
            if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "ActionInvoked")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
                        if (g_notif_map[i].dbus_id == nid && g_notif_map[i].identifier != NULL) {
                            notif_push_click(g_notif_map[i].identifier);
                            break;
                        }
                    }
                }
            } else if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "NotificationClosed")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    notif_remove_by_dbus_id(nid);
                }
            }
        }
        g_dbus.msg_unref(msg);
    }
    if (!g_dbus.get_is_connected(g_dbus.conn)) {
        dbus_drop_connection();
    }
}

static bool has_graphical_session(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    return (wl != NULL && wl[0] != '\0') || (x11 != NULL && x11[0] != '\0');
}

/* `text` with the characters that start markup written as entities. With `for_notify_send`, backslashes are
 * doubled too, because `notify-send` expands escapes such as `\074` (`<`) in the body. NULL when out of memory. */
static char *escape_markup(const char *text, bool for_notify_send) {
    size_t cap = 1;
    for (const char *p = text; *p != '\0'; p++) {
        cap += *p == '&' ? 5 : (*p == '<' || *p == '>') ? 4 : (*p == '\\' && for_notify_send) ? 2 : 1;
    }
    char *out = (char *)malloc(cap);
    if (out == NULL) {
        return NULL;
    }
    char *w = out;
    for (const char *p = text; *p != '\0'; p++) {
        const char *entity = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
        if (entity != NULL) {
            size_t n = strlen(entity);
            memcpy(w, entity, n);
            w += n;
        } else {
            if (*p == '\\' && for_notify_send) {
                *w++ = '\\';
            }
            *w++ = *p;
        }
    }
    *w = '\0';
    return out;
}

static void *notif_method(const char *method) {
    return g_dbus.new_method_call(
        "org.freedesktop.Notifications",
        "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications",
        method
    );
}

/* Whether the running notification service reads the body as markup. Asked every time, as the service
 * can be replaced while the app runs. A service that does not answer is taken to read markup. */
static bool notif_server_reads_markup(void) {
    void *msg = notif_method("GetCapabilities");
    if (msg == NULL) {
        return true;
    }
    void *reply = NULL;
    if (dbus_call(msg, DBUS_CALL_TIMEOUT_MS, &reply) != CALL_OK) {
        return true;
    }
    bool found = true;
    RawDBusIter it, item;
    if (g_dbus.iter_init(reply, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_ARRAY) {
        found = false;
        g_dbus.iter_recurse(&it, &item);
        while (!found && g_dbus.iter_get_arg_type(&item) == RAW_DBUS_TYPE_STRING) {
            const char *cap = NULL;
            g_dbus.iter_get_basic(&item, &cap);
            found = cap != NULL && strcmp(cap, "body-markup") == 0;
            (void)g_dbus.iter_next(&item);
        }
    }
    g_dbus.msg_unref(reply);
    return found;
}

static CallResult dbus_notify(const char *title, const char *body, const char *identifier) {
    if (!dbus_ensure()) {
        return CALL_UNAVAILABLE;
    }
    if (!g_dbus.match_added) {
        RawDBusError merr;
        memset(&merr, 0, sizeof(merr));
        g_dbus.error_init(&merr);
        g_dbus.bus_add_match(g_dbus.conn, "type='signal',interface='org.freedesktop.Notifications'", &merr);
        g_dbus.match_added = !g_dbus.error_is_set(&merr);
        g_dbus.error_free(&merr);
    }

    char *escaped = NULL;
    if (strpbrk(body, "&<>") != NULL && notif_server_reads_markup()) {
        escaped = escape_markup(body, false);
        if (escaped == NULL) {
            return CALL_FAILED;
        }
    }
    void *msg = notif_method("Notify");
    if (msg == NULL) {
        free(escaped);
        return CALL_UNAVAILABLE;
    }
    const char *body_arg = escaped != NULL ? escaped : body;
    const char *app_name = "Bloodterm";
    uint32_t replaces_id = notif_find_id(identifier);
    const char *app_icon = "bloodterm";
    int32_t expire_timeout = -1;

    RawDBusIter args, actions, hints, entry, var;
    g_dbus.iter_init_append(msg, &args);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &app_name);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_UINT32, &replaces_id);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &app_icon);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &title);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &body_arg);

    g_dbus.iter_open_container(&args, RAW_DBUS_TYPE_ARRAY, "s", &actions);
    if (identifier != NULL) {
        const char *act_key = "default";
        const char *act_lbl = "Open";
        g_dbus.iter_append_basic(&actions, RAW_DBUS_TYPE_STRING, &act_key);
        g_dbus.iter_append_basic(&actions, RAW_DBUS_TYPE_STRING, &act_lbl);
    }
    g_dbus.iter_close_container(&args, &actions);

    g_dbus.iter_open_container(&args, RAW_DBUS_TYPE_ARRAY, "{sv}", &hints);
    g_dbus.iter_open_container(&hints, RAW_DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    const char *hk = "desktop-entry";
    const char *hv = "bloodterm";
    g_dbus.iter_append_basic(&entry, RAW_DBUS_TYPE_STRING, &hk);
    g_dbus.iter_open_container(&entry, RAW_DBUS_TYPE_VARIANT, "s", &var);
    g_dbus.iter_append_basic(&var, RAW_DBUS_TYPE_STRING, &hv);
    g_dbus.iter_close_container(&entry, &var);
    g_dbus.iter_close_container(&hints, &entry);
    g_dbus.iter_close_container(&args, &hints);

    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_INT32, &expire_timeout);

    void *reply = NULL;
    CallResult result = dbus_call(msg, DBUS_NOTIFY_TIMEOUT_MS, &reply);
    free(escaped);
    if (reply != NULL) {
        RawDBusIter rit;
        uint32_t out_id = 0;
        if (g_dbus.iter_init(reply, &rit) && g_dbus.iter_get_arg_type(&rit) == RAW_DBUS_TYPE_UINT32) {
            g_dbus.iter_get_basic(&rit, &out_id);
        }
        notif_record(identifier, out_id);
        g_dbus.msg_unref(reply);
    }
    return result;
}

static void dbus_close_notification(const char *identifier) {
    uint32_t nid = notif_find_id(identifier);
    if (nid == 0) {
        return;
    }
    notif_remove_by_dbus_id(nid);
    if (!dbus_ensure()) {
        return;
    }
    void *msg = notif_method("CloseNotification");
    if (msg == NULL) {
        return;
    }
    RawDBusIter args;
    g_dbus.iter_init_append(msg, &args);
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_UINT32, &nid);
    void *reply = NULL;
    (void)dbus_call(msg, DBUS_CALL_TIMEOUT_MS, &reply);
    if (reply != NULL) {
        g_dbus.msg_unref(reply);
    }
}

/* ---------------------------------------------------------------------------
 * Worker thread & bounded job queue
 * --------------------------------------------------------------------------- */

/* In the order the worker takes them. A dismissal can pass any waiting post, as queueing it already
 * removed the older post with its identifier. */
typedef enum { JOB_REVEAL, JOB_DISMISS, JOB_POST, JOB_KINDS } JobKind;

typedef struct Job {
    struct Job *next;
    JobKind kind;
    char *identifier; /* Post (may be NULL) and dismiss. */
    char *text;       /* Title of a post, or path to reveal. */
    char *body;       /* Post. */
} Job;

typedef struct {
    Job *head;
    uint32_t len;
} JobList;

static const uint32_t JOB_CAPS[JOB_KINDS] = {[JOB_REVEAL] = 8, [JOB_DISMISS] = 64, [JOB_POST] = 32};

/* Posts go out at most NOTIF_BURST at once, then one every NOTIF_INTERVAL_MS. */
#define NOTIF_BURST 5
#define NOTIF_INTERVAL_MS 250

/* Guards everything below. Never held across a D-Bus call or a process launch. */
static pthread_mutex_t g_job_mu = PTHREAD_MUTEX_INITIALIZER;
static JobList g_jobs[JOB_KINDS];
static bool g_worker_running = false;
static int g_wake_fd = -1;
/* When the post allowance is full again. Each post moves it one interval later. */
static int64_t g_post_full_at_ms = 0;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void job_free(Job *job) {
    if (job == NULL) {
        return;
    }
    free(job->identifier);
    free(job->text);
    free(job->body);
    free(job);
}

/* Takes ownership of the strings, also on failure. */
static Job *job_new(JobKind kind, char *identifier, char *text, char *body) {
    Job *job = (Job *)calloc(1, sizeof(Job));
    if (job == NULL) {
        free(identifier);
        free(text);
        free(body);
        return NULL;
    }
    job->kind = kind;
    job->identifier = identifier;
    job->text = text;
    job->body = body;
    return job;
}

static Job *list_pop(JobList *list) {
    Job *job = list->head;
    if (job != NULL) {
        list->head = job->next;
        list->len--;
        job->next = NULL;
    }
    return job;
}

/* The link that points at the job for `identifier`, or at the end of the list. */
static Job **list_find(JobList *list, const char *identifier) {
    Job **at = &list->head;
    while (*at != NULL
           && (identifier == NULL || (*at)->identifier == NULL || strcmp((*at)->identifier, identifier) != 0)) {
        at = &(*at)->next;
    }
    return at;
}

/* Adds `job`, taking the place of a waiting one with the same kind and identifier. When the list is
 * full, the oldest job makes room. */
static void jobs_push_locked(Job *job) {
    if (job->kind == JOB_DISMISS) {
        Job **post = list_find(&g_jobs[JOB_POST], job->identifier);
        if (*post != NULL) {
            Job *stale = *post;
            *post = stale->next;
            g_jobs[JOB_POST].len--;
            job_free(stale);
        }
    }
    JobList *list = &g_jobs[job->kind];
    Job **at = list_find(list, job->identifier);
    if (*at != NULL) {
        Job *old = *at;
        job->next = old->next;
        *at = job;
        job_free(old);
        return;
    }
    *at = job;
    if (++list->len > JOB_CAPS[job->kind]) {
        job_free(list_pop(list));
    }
}

/* The next job to run now, or NULL with how long to wait for one (-1: until woken). */
static Job *jobs_take_locked(int64_t now, int *wait_ms) {
    *wait_ms = -1;
    for (int kind = 0; kind < JOB_KINDS; kind++) {
        if (g_jobs[kind].head == NULL) {
            continue;
        }
        if (kind == JOB_POST) {
            int64_t full_at = g_post_full_at_ms > now ? g_post_full_at_ms : now;
            int64_t early = full_at - now - (int64_t)(NOTIF_BURST - 1) * NOTIF_INTERVAL_MS;
            if (early > 0) {
                *wait_ms = (int)early;
                return NULL;
            }
            g_post_full_at_ms = full_at + NOTIF_INTERVAL_MS;
        }
        return list_pop(&g_jobs[kind]);
    }
    return NULL;
}

static void run_reveal(char *path) {
    char *uri = encode_file_uri(path);
    CallResult result = uri != NULL ? dbus_reveal_show_items(uri) : CALL_UNAVAILABLE;
    free(uri);
    if (result != CALL_UNAVAILABLE) {
        return;
    }
    /* Fallback: open the containing directory via xdg-open. */
    char *slash = strrchr(path, '/');
    if (slash != NULL) {
        slash[slash == path ? 1 : 0] = '\0';
    }
    char *argv[] = {"xdg-open", path, NULL};
    (void)spawn_detached_execvp(argv);
}

static void run_post(const Job *job) {
    if (dbus_notify(job->text, job->body, job->identifier) != CALL_UNAVAILABLE || !has_graphical_session()) {
        return;
    }
    char *body = escape_markup(job->body, true);
    if (body != NULL) {
        char *argv[] = {"notify-send", "-a", "Bloodterm", "-i", "bloodterm", "--", job->text, body, NULL};
        (void)spawn_detached_execvp(argv);
        free(body);
    }
}

static void *worker_main(void *arg) {
    (void)arg;
    for (;;) {
        int wait_ms = -1;
        pthread_mutex_lock(&g_job_mu);
        Job *job = jobs_take_locked(now_ms(), &wait_ms);
        pthread_mutex_unlock(&g_job_mu);

        if (job != NULL) {
            switch (job->kind) {
                case JOB_REVEAL: run_reveal(job->text); break;
                case JOB_DISMISS: dbus_close_notification(job->identifier); break;
                default: run_post(job); break;
            }
            job_free(job);
            /* A call reads signals off the socket while it waits for its reply. */
            notif_drain_dbus_signals();
            continue;
        }

        struct pollfd fds[2] = {{.fd = g_wake_fd, .events = POLLIN}, {.fd = -1, .events = POLLIN}};
        int bus_fd = -1;
        if (g_dbus.ok && g_dbus.conn != NULL && g_dbus.get_unix_fd(g_dbus.conn, &bus_fd)) {
            fds[1].fd = bus_fd;
        }
        if (poll(fds, 2, wait_ms) <= 0) {
            continue;
        }
        if (fds[0].revents != 0) {
            uint64_t count;
            ssize_t _ = read(g_wake_fd, &count, sizeof(count));
            (void)_;
        }
        if (fds[1].revents != 0) {
            notif_drain_dbus_signals();
        }
    }
    return NULL;
}

static bool worker_ensure_locked(void) {
    if (g_worker_running) {
        return true;
    }
    if (g_wake_fd < 0) {
        g_wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (g_wake_fd < 0) {
            return false;
        }
    }
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        return false;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    /* Signals belong to the app's own threads. */
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    pthread_t thread;
    g_worker_running = pthread_create(&thread, &attr, worker_main, NULL) == 0;
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    pthread_attr_destroy(&attr);
    return g_worker_running;
}

/* Hands `job` to the worker. Takes ownership of it, also on failure. */
static int32_t worker_submit(Job *job) {
    if (job == NULL) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    pthread_mutex_lock(&g_job_mu);
    if (!worker_ensure_locked()) {
        pthread_mutex_unlock(&g_job_mu);
        job_free(job);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    jobs_push_locked(job);
    pthread_mutex_unlock(&g_job_mu);
    uint64_t one = 1;
    ssize_t _ = write(g_wake_fd, &one, sizeof(one));
    (void)_;
    return BLOOD_DESKTOP_OK;
}

/* ---------------------------------------------------------------------------
 * Public `desktop_abi.h` entry points
 * --------------------------------------------------------------------------- */

int32_t blood_ui_desktop_set_dock_badge(uint32_t has_label, const uint8_t *label, uint64_t label_len) {
    (void)has_label;
    (void)label;
    (void)label_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_open_url(const uint8_t *url, uint64_t url_len) {
    char *s = dup_validated_text(url, url_len, BLOOD_DESKTOP_MAX_URL_BYTES, false);
    if (s == NULL) {
        return BLOOD_DESKTOP_ERR_INVALID_URL;
    }
    if (!validate_url_str(s, (size_t)url_len)) {
        free(s);
        return BLOOD_DESKTOP_ERR_INVALID_URL;
    }
    char *argv[] = {"xdg-open", s, NULL};
    int32_t rc = spawn_detached_execvp(argv);
    free(s);
    return rc;
}

int32_t blood_ui_desktop_open_file(const uint8_t *path, uint64_t path_len) {
    char *s = dup_validated_text(path, path_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false);
    if (s == NULL || s[0] != '/') {
        free(s);
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    struct stat st;
    if (stat(s, &st) != 0) {
        free(s);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    char *argv[] = {"xdg-open", s, NULL};
    int32_t rc = spawn_detached_execvp(argv);
    free(s);
    return rc;
}

int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len) {
    char *s = dup_validated_text(path, path_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false);
    if (s == NULL || s[0] != '/') {
        free(s);
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    struct stat st;
    if (stat(s, &st) != 0) {
        free(s);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    if (S_ISDIR(st.st_mode)) {
        char *argv[] = {"xdg-open", s, NULL};
        int32_t rc = spawn_detached_execvp(argv);
        free(s);
        return rc;
    }

    return worker_submit(job_new(JOB_REVEAL, NULL, s, NULL));
}

int32_t blood_ui_desktop_notify(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len,
    uint32_t has_subtitle, const uint8_t *subtitle, uint64_t subtitle_len,
    uint32_t has_identifier, const uint8_t *identifier, uint64_t identifier_len
) {
    char *title_s = dup_validated_text(title, title_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, true);
    char *body_s = dup_validated_text(body, body_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, true);
    char *sub_s = (has_subtitle != 0 && subtitle_len > 0)
        ? dup_validated_text(subtitle, subtitle_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false)
        : NULL;
    char *id_s = (has_identifier != 0)
        ? dup_validated_text(identifier, identifier_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false)
        : NULL;

    if (title_s == NULL || body_s == NULL
        || (has_subtitle != 0 && subtitle_len > 0 && sub_s == NULL)
        || (has_identifier != 0 && id_s == NULL)) {
        free(title_s);
        free(body_s);
        free(sub_s);
        free(id_s);
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }

    /* The service has no subtitle, so it becomes the first line of the body. */
    if (sub_s != NULL) {
        char *full_body = NULL;
        if (asprintf(&full_body, "%s%s%s", sub_s, body_s[0] != '\0' ? "\n" : "", body_s) < 0) {
            full_body = NULL;
        }
        free(sub_s);
        free(body_s);
        if (full_body == NULL) {
            free(title_s);
            free(id_s);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        body_s = full_body;
    }
    return worker_submit(job_new(JOB_POST, id_s, title_s, body_s));
}

int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len) {
    char *id_s = dup_validated_text(identifier, identifier_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false);
    if (id_s == NULL) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }

    return worker_submit(job_new(JOB_DISMISS, id_s, NULL, NULL));
}

int32_t blood_ui_desktop_poll_notification_click(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0;
    *out_len = 0;

    char *clicked = NULL;
    pthread_mutex_lock(&g_click_mu);
    if (g_click_count > 0) {
        clicked = g_click_queue[g_click_head];
        g_click_queue[g_click_head] = NULL;
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
    }
    pthread_mutex_unlock(&g_click_mu);

    if (clicked == NULL) {
        return BLOOD_DESKTOP_OK;
    }
    uint64_t len = (uint64_t)strlen(clicked);
    uint64_t tok = result_store((const uint8_t *)clicked, len);
    free(clicked);
    if (tok == 0) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    *out_token = tok;
    *out_len = len;
    return BLOOD_DESKTOP_OK;
}

/* ---------------------------------------------------------------------------
 * Windows-only stubs kept linked cleanly on Linux
 * --------------------------------------------------------------------------- */

void blood_ui_desktop_use_app_icon(void) {}
uint64_t blood_ui_desktop_adopt_window(void) { return 0; }
void blood_ui_desktop_window_frame(
    uint64_t window, uint32_t title_bar, uint32_t see_through, uint32_t light,
    float bar_h, float drag_left, float drag_right, float keep_left, float keep_right
) {
    (void)window; (void)title_bar; (void)see_through; (void)light;
    (void)bar_h; (void)drag_left; (void)drag_right; (void)keep_left; (void)keep_right;
}
void blood_ui_desktop_window_style(
    uint64_t window, uint32_t corners, uint32_t has_border, uint32_t border_rgb,
    uint32_t has_caption, uint32_t caption_rgb, uint32_t blur
) {
    (void)window; (void)corners; (void)has_border; (void)border_rgb;
    (void)has_caption; (void)caption_rgb; (void)blur;
}
void blood_ui_desktop_window_minimize(uint64_t window) { (void)window; }
void blood_ui_desktop_window_maximize(uint64_t window) { (void)window; }
void blood_ui_desktop_window_position(uint64_t window, int32_t x, int32_t y) { (void)window; (void)x; (void)y; }
void blood_ui_desktop_window_activate(uint64_t window) { (void)window; }
void blood_ui_desktop_window_progress(uint64_t window, uint32_t state, uint32_t percent) { (void)window; (void)state; (void)percent; }
uint32_t blood_ui_desktop_window_click(uint64_t window, float *out_x, float *out_y) {
    (void)window;
    if (out_x != NULL) *out_x = 0.0f;
    if (out_y != NULL) *out_y = 0.0f;
    return 0;
}
float blood_ui_desktop_window_overhang(uint64_t window) { (void)window; return 0.0f; }

int32_t blood_ui_desktop_decode_image(
    const uint8_t *path, uint64_t path_len,
    uint32_t max_w, uint32_t max_h, uint32_t cover,
    uint64_t *out_token, uint64_t *out_len,
    uint32_t *out_w, uint32_t *out_h,
    uint32_t *out_src_w, uint32_t *out_src_h
) {
    (void)path; (void)path_len; (void)max_w; (void)max_h; (void)cover;
    if (out_token != NULL) *out_token = 0;
    if (out_len != NULL) *out_len = 0;
    if (out_w != NULL) *out_w = 0;
    if (out_h != NULL) *out_h = 0;
    if (out_src_w != NULL) *out_src_w = 0;
    if (out_src_h != NULL) *out_src_h = 0;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}
