/* Linux desktop integration for `pkg/desktop`:
 * - `open_url`, `open_file`: scheme/path validated, detached `xdg-open` (no shell, no zombies).
 * - `reveal_file`: D-Bus `org.freedesktop.FileManager1.ShowItems` via runtime-loaded
 *   `libdbus-1.so.3`, falling back to detached `xdg-open` on the parent directory.
 * - `notify`, `dismiss_notification`, `poll_notification_click`: D-Bus
 *   `org.freedesktop.Notifications` (`Notify`, `CloseNotification`, `ActionInvoked`,
 *   `ActivationToken`) via `libdbus-1.so.3`, with `notify-send` fallback when a graphical session
 *   is active.
 * - `adopt_window`, `window_maximize`, `window_activate`, `window_position`: Wayland (`xdg-shell`
 *   maximize, `xdg-activation-v1` using D-Bus `ActivationToken` or focused-window token minting)
 *   and X11 (EWMH `_NET_WM_STATE_MAXIMIZED_*`, `_NET_ACTIVE_WINDOW`, and `WM_NORMAL_HINTS` +
 *   `xcb_configure_window`) via runtime-loaded `libwayland-client.so.0` and `libxcb.so.1`.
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

#if defined(__GNUC__) || defined(__clang__)
extern void blood_linux_wake_ui(void) __attribute__((weak));
#endif

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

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
 * Notification tracking, activation tokens & click FIFO queue
 * --------------------------------------------------------------------------- */

#define NOTIF_MAP_CAP 64
#define ACTIVATION_TOKEN_TTL_MS 10000

typedef struct {
    uint32_t dbus_id;
    char *identifier;
    char *activation_token;
} NotifEntry;

typedef struct {
    char *identifier;
    char *activation_token;
    uint32_t dbus_id;
} ClickEntry;

/* Only the worker thread touches the map. */
static NotifEntry g_notif_map[NOTIF_MAP_CAP];
/* Clicks and activation tokens go from the worker to the caller's poll/activate.
 * Never held across a D-Bus call. */
static pthread_mutex_t g_click_mu = PTHREAD_MUTEX_INITIALIZER;
static ClickEntry g_click_queue[BLOOD_DESKTOP_NOTIF_CLICK_CAP];
static uint32_t g_click_head = 0;
static uint32_t g_click_count = 0;
static char *g_pending_activation_token = NULL;
static int64_t g_pending_activation_ts_ms = 0;
static uint32_t g_last_click_dbus_id = 0;

static void notif_wake_ui(void) {
#if defined(__GNUC__) || defined(__clang__)
    if (blood_linux_wake_ui != NULL) {
        blood_linux_wake_ui();
    }
#endif
}

/* Takes ownership of `activation_token` (may be NULL). */
static void notif_push_click(const char *identifier, uint32_t dbus_id, char *activation_token) {
    if (identifier == NULL || identifier[0] == '\0') {
        free(activation_token);
        return;
    }
    char *copy = strdup(identifier);
    if (copy == NULL) {
        free(activation_token);
        return;
    }
    pthread_mutex_lock(&g_click_mu);
    if (g_click_count >= BLOOD_DESKTOP_NOTIF_CLICK_CAP) {
        free(g_click_queue[g_click_head].identifier);
        free(g_click_queue[g_click_head].activation_token);
        g_click_queue[g_click_head] = (ClickEntry){0};
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
    }
    uint32_t tail = (g_click_head + g_click_count) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
    g_click_queue[tail].identifier = copy;
    g_click_queue[tail].activation_token = activation_token;
    g_click_queue[tail].dbus_id = dbus_id;
    g_click_count++;
    pthread_mutex_unlock(&g_click_mu);
    notif_wake_ui();
}

static char *notif_take_activation_token(void) {
    pthread_mutex_lock(&g_click_mu);
    char *tok = g_pending_activation_token;
    int64_t ts = g_pending_activation_ts_ms;
    g_pending_activation_token = NULL;
    g_pending_activation_ts_ms = 0;
    pthread_mutex_unlock(&g_click_mu);
    if (tok != NULL && (now_ms() - ts) > ACTIVATION_TOKEN_TTL_MS) {
        free(tok);
        return NULL;
    }
    return tok;
}

static void notif_record_activation_token(uint32_t dbus_id, const char *token) {
    if (dbus_id == 0 || token == NULL || token[0] == '\0') {
        return;
    }
    bool known = false;
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].dbus_id == dbus_id && g_notif_map[i].identifier != NULL) {
            char *copy = strdup(token);
            if (copy != NULL) {
                free(g_notif_map[i].activation_token);
                g_notif_map[i].activation_token = copy;
            }
            known = true;
            break;
        }
    }
    /* Handle daemons that emit ActivationToken after ActionInvoked. */
    pthread_mutex_lock(&g_click_mu);
    bool attached = false;
    for (uint32_t k = 0; k < g_click_count; k++) {
        uint32_t idx = (g_click_head + k) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        if (g_click_queue[idx].dbus_id == dbus_id && g_click_queue[idx].activation_token == NULL) {
            g_click_queue[idx].activation_token = strdup(token);
            attached = true;
            break;
        }
    }
    if (!attached && g_last_click_dbus_id == dbus_id && g_pending_activation_token == NULL) {
        g_pending_activation_token = strdup(token);
        g_pending_activation_ts_ms = now_ms();
    }
    pthread_mutex_unlock(&g_click_mu);
    (void)known;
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
            free(g_notif_map[i].activation_token);
            g_notif_map[i].activation_token = NULL;
            return;
        }
        if (free_slot < 0 && g_notif_map[i].dbus_id == 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        free_slot = 0;
        free(g_notif_map[0].identifier);
        free(g_notif_map[0].activation_token);
        g_notif_map[0].activation_token = NULL;
    }
    g_notif_map[free_slot].dbus_id = dbus_id;
    g_notif_map[free_slot].identifier = strdup(identifier);
    g_notif_map[free_slot].activation_token = NULL;
}

static void notif_remove_by_dbus_id(uint32_t dbus_id) {
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].dbus_id == dbus_id) {
            free(g_notif_map[i].identifier);
            free(g_notif_map[i].activation_token);
            g_notif_map[i].identifier = NULL;
            g_notif_map[i].activation_token = NULL;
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
            if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "ActivationToken")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    if (g_dbus.iter_next(&it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_STRING) {
                        const char *tok = NULL;
                        g_dbus.iter_get_basic(&it, &tok);
                        notif_record_activation_token(nid, tok);
                    }
                }
            } else if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "ActionInvoked")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
                        if (g_notif_map[i].dbus_id == nid && g_notif_map[i].identifier != NULL) {
                            char *tok = g_notif_map[i].activation_token;
                            g_notif_map[i].activation_token = NULL;
                            notif_push_click(g_notif_map[i].identifier, nid, tok);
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
    free(g_pending_activation_token);
    g_pending_activation_token = NULL;
    g_pending_activation_ts_ms = 0;
    g_last_click_dbus_id = 0;
    if (g_click_count > 0) {
        ClickEntry entry = g_click_queue[g_click_head];
        g_click_queue[g_click_head] = (ClickEntry){0};
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
        clicked = entry.identifier;
        g_last_click_dbus_id = entry.dbus_id;
        if (entry.activation_token != NULL) {
            g_pending_activation_token = entry.activation_token;
            g_pending_activation_ts_ms = now_ms();
        }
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
 * Linux Wayland (xdg-shell / xdg-activation-v1) & X11 (EWMH) window bridge
 *
 * `pkg/ui`'s Linux host opens its own per-window `wl_display` / `xcb_connection_t`
 * and keeps its shell table static. Thin symbol wrappers on the non-variadic
 * libwayland-client and libxcb lifecycle functions let `pkg/desktop` track each
 * window's native surface/toplevel/XID cleanly with zero build-time link deps.
 * --------------------------------------------------------------------------- */

#define MAX_LINUX_WINS 32
#define RAW_WL_MARSHAL_FLAG_DESTROY (1u << 0)

#define RAW_WL_DISPLAY_GET_REGISTRY 1u
#define RAW_WL_REGISTRY_BIND 0u
#define RAW_XDG_TOPLEVEL_STATE_MAXIMIZED 1u
#define RAW_XDG_TOPLEVEL_STATE_ACTIVATED 4u
#define RAW_XDG_TOPLEVEL_SET_MAXIMIZED 9u
#define RAW_XDG_TOPLEVEL_UNSET_MAXIMIZED 10u
#define RAW_XDG_ACTIVATION_DESTROY 0u
#define RAW_XDG_ACTIVATION_GET_TOKEN 1u
#define RAW_XDG_ACTIVATION_ACTIVATE 2u
#define RAW_XDG_ACT_TOKEN_SET_SERIAL 0u
#define RAW_XDG_ACT_TOKEN_SET_APP_ID 1u
#define RAW_XDG_ACT_TOKEN_SET_SURFACE 2u
#define RAW_XDG_ACT_TOKEN_COMMIT 3u
#define RAW_XDG_ACT_TOKEN_DESTROY 4u

typedef struct {
    size_t size;
    size_t alloc;
    void *data;
} RawWlArray;

typedef struct RawWlInterface RawWlInterface;

typedef struct {
    const char *name;
    const char *signature;
    const RawWlInterface **types;
} RawWlMessage;

struct RawWlInterface {
    const char *name;
    int version;
    int method_count;
    const RawWlMessage *methods;
    int event_count;
    const RawWlMessage *events;
};

typedef struct {
    bool tried;
    bool ok;
    void *dl;

    void *(*display_connect)(const char *name);
    void (*display_disconnect)(void *display);
    void *(*display_create_queue)(void *display);
    int (*display_roundtrip_queue)(void *display, void *queue);
    int (*display_flush)(void *display);
    int (*display_get_error)(void *display);
    void (*event_queue_destroy)(void *queue);
    int (*proxy_add_listener)(void *proxy, void (**implementation)(void), void *data);
    void *(*proxy_create_wrapper)(void *proxy);
    void (*proxy_wrapper_destroy)(void *wrapper);
    void (*proxy_set_queue)(void *proxy, void *queue);
    void (*proxy_destroy)(void *proxy);
    const char *(*proxy_get_class)(void *proxy);
    uint32_t (*proxy_get_version)(void *proxy);
    void *(*proxy_marshal_flags)(
        void *proxy, uint32_t opcode, const RawWlInterface *interface,
        uint32_t version, uint32_t flags, ...
    );
    const RawWlInterface *registry_iface;
    const RawWlInterface *surface_iface;
    const RawWlInterface *seat_iface;
} WlApi;

typedef struct { uint32_t sequence; } RawXcbCookie;

typedef struct {
    uint32_t root;
    uint32_t default_colormap;
    uint32_t white_pixel;
    uint32_t black_pixel;
    uint32_t current_input_masks;
    uint16_t width_in_pixels;
    uint16_t height_in_pixels;
    uint16_t width_in_millimeters;
    uint16_t height_in_millimeters;
    uint16_t min_installed_maps;
    uint16_t max_installed_maps;
    uint32_t root_visual;
    uint8_t backing_stores;
    uint8_t save_unders;
    uint8_t root_depth;
    uint8_t allowed_depths_len;
} RawXcbScreen;

typedef struct {
    RawXcbScreen *data;
    int rem;
    int index;
} RawXcbScreenIter;

typedef struct {
    uint8_t response_type;
    uint8_t depth;
    uint16_t sequence;
    uint32_t length;
    uint32_t root;
    int16_t x;
    int16_t y;
    uint16_t width;
    uint16_t height;
    uint16_t border_width;
    uint8_t pad0[2];
} RawXcbGetGeometryReply;

typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t atom;
} RawXcbInternAtomReply;

typedef struct {
    uint8_t response_type;
    uint8_t format;
    uint16_t sequence;
    uint32_t length;
    uint32_t type;
    uint32_t bytes_after;
    uint32_t value_len;
    uint8_t pad0[12];
} RawXcbGetPropertyReply;

typedef struct {
    uint8_t response_type;
    uint8_t format;
    uint16_t sequence;
    uint32_t window;
    uint32_t type;
    uint32_t data32[5];
} RawXcbClientMessage;

typedef struct {
    bool tried;
    bool ok;
    void *dl;

    RawXcbCookie (*create_window_aux_checked)(
        void *c, uint8_t depth, uint32_t wid, uint32_t parent,
        int16_t x, int16_t y, uint16_t width, uint16_t height,
        uint16_t border_width, uint16_t wclass, uint32_t visual,
        uint32_t value_mask, const void *value_list
    );
    RawXcbCookie (*destroy_window)(void *c, uint32_t window);
    void (*disconnect)(void *c);
    int (*connection_has_error)(void *c);
    int (*flush)(void *c);
    const void *(*get_setup)(void *c);
    RawXcbScreenIter (*setup_roots_iterator)(const void *setup);
    void (*screen_next)(RawXcbScreenIter *i);
    RawXcbCookie (*intern_atom)(void *c, uint8_t only_if_exists, uint16_t name_len, const char *name);
    RawXcbInternAtomReply *(*intern_atom_reply)(void *c, RawXcbCookie cookie, void **err);
    RawXcbCookie (*get_property)(
        void *c, uint8_t del, uint32_t window, uint32_t property,
        uint32_t type, uint32_t long_offset, uint32_t long_length
    );
    RawXcbGetPropertyReply *(*get_property_reply)(void *c, RawXcbCookie cookie, void **err);
    void *(*get_property_value)(const RawXcbGetPropertyReply *r);
    int (*get_property_value_length)(const RawXcbGetPropertyReply *r);
    RawXcbCookie (*get_geometry)(void *c, uint32_t drawable);
    RawXcbGetGeometryReply *(*get_geometry_reply)(void *c, RawXcbCookie cookie, void **err);
    RawXcbCookie (*configure_window)(void *c, uint32_t window, uint16_t value_mask, const void *value_list);
    RawXcbCookie (*change_property)(
        void *c, uint8_t mode, uint32_t window, uint32_t property,
        uint32_t type, uint8_t format, uint32_t data_len, const void *data
    );
    RawXcbCookie (*send_event)(
        void *c, uint8_t propagate, uint32_t destination, uint32_t event_mask, const char *event
    );
} XcbApi;

typedef enum {
    LINUX_WIN_NONE = 0,
    LINUX_WIN_WAYLAND = 1,
    LINUX_WIN_X11 = 2,
} LinuxWinKind;

typedef struct {
    LinuxWinKind kind;
    uint32_t gen;
    bool adopted;
    pthread_t owner_tid;

    /* Wayland */
    void *wl_dpy;
    void *shell_key;
    void *wl_surf;
    void *xdg_top;
    uint32_t xdg_top_ver;
    void (**orig_top_impl)(void);
    void *orig_top_data;
    void *wl_seat;
    void (**orig_kbd_impl)(void);
    void *orig_kbd_data;
    void (**orig_ptr_impl)(void);
    void *orig_ptr_data;
    uint32_t wl_ptr_ver;
    uint32_t last_serial;
    bool has_serial;
    bool focused;
    bool activated;
    bool maximized;
    void *wl_queue;
    void *xdg_act;

    /* X11 */
    void *xcb;
    uint32_t xwin;
    uint32_t xroot;
} LinuxWin;

static pthread_mutex_t g_win_mu = PTHREAD_MUTEX_INITIALIZER;
static LinuxWin g_wins[MAX_LINUX_WINS];
static uint32_t g_win_next_gen = 1;
static WlApi g_wl;
static XcbApi g_xcb;
static _Thread_local void *tl_opening_wl_dpy = NULL;

/* Runtime-wired Wayland protocol interfaces for `xdg_activation_v1`. */
static const RawWlInterface *g_xdg_act_types_null[1] = { NULL };
static const RawWlInterface *g_xdg_act_token_types_serial[2] = { NULL, NULL };
static const RawWlInterface *g_xdg_act_token_types_surface[1] = { NULL };
static const RawWlInterface *g_xdg_act_types_activate[2] = { NULL, NULL };
static const RawWlInterface *g_xdg_act_types_get_token[1];

static const RawWlMessage g_xdg_act_token_methods[5] = {
    { "set_serial", "uo", g_xdg_act_token_types_serial },
    { "set_app_id", "s", g_xdg_act_types_null },
    { "set_surface", "o", g_xdg_act_token_types_surface },
    { "commit", "", g_xdg_act_types_null },
    { "destroy", "", g_xdg_act_types_null },
};
static const RawWlMessage g_xdg_act_token_events[1] = {
    { "done", "s", g_xdg_act_types_null },
};
static const RawWlInterface g_xdg_act_token_iface = {
    "xdg_activation_token_v1", 1,
    5, g_xdg_act_token_methods,
    1, g_xdg_act_token_events,
};

static const RawWlInterface *g_xdg_act_types_get_token[1] = { &g_xdg_act_token_iface };
static const RawWlMessage g_xdg_act_methods[3] = {
    { "destroy", "", g_xdg_act_types_null },
    { "get_activation_token", "n", g_xdg_act_types_get_token },
    { "activate", "so", g_xdg_act_types_activate },
};
static const RawWlInterface g_xdg_act_iface = {
    "xdg_activation_v1", 1,
    3, g_xdg_act_methods,
    0, NULL,
};

static void wl_init_interfaces_locked(void) {
    g_xdg_act_token_types_serial[1] = g_wl.seat_iface;
    g_xdg_act_token_types_surface[0] = g_wl.surface_iface;
    g_xdg_act_types_activate[1] = g_wl.surface_iface;
}

#define LOAD_WL_SYM(field, sym) \
    do { \
        *(void **)(&g_wl.field) = dlsym(g_wl.dl, sym); \
        if (g_wl.field == NULL) { \
            dlclose(g_wl.dl); \
            g_wl.dl = NULL; \
            return false; \
        } \
    } while (0)

static bool wl_ensure_locked(void) {
    if (g_wl.ok) {
        wl_init_interfaces_locked();
        return true;
    }
    if (g_wl.tried) {
        return false;
    }
    g_wl.tried = true;
    g_wl.dl = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (g_wl.dl == NULL) {
        return false;
    }
    LOAD_WL_SYM(display_connect, "wl_display_connect");
    LOAD_WL_SYM(display_disconnect, "wl_display_disconnect");
    LOAD_WL_SYM(display_create_queue, "wl_display_create_queue");
    LOAD_WL_SYM(display_roundtrip_queue, "wl_display_roundtrip_queue");
    LOAD_WL_SYM(display_flush, "wl_display_flush");
    LOAD_WL_SYM(display_get_error, "wl_display_get_error");
    LOAD_WL_SYM(event_queue_destroy, "wl_event_queue_destroy");
    LOAD_WL_SYM(proxy_add_listener, "wl_proxy_add_listener");
    LOAD_WL_SYM(proxy_create_wrapper, "wl_proxy_create_wrapper");
    LOAD_WL_SYM(proxy_wrapper_destroy, "wl_proxy_wrapper_destroy");
    LOAD_WL_SYM(proxy_set_queue, "wl_proxy_set_queue");
    LOAD_WL_SYM(proxy_destroy, "wl_proxy_destroy");
    LOAD_WL_SYM(proxy_get_class, "wl_proxy_get_class");
    LOAD_WL_SYM(proxy_get_version, "wl_proxy_get_version");
    LOAD_WL_SYM(proxy_marshal_flags, "wl_proxy_marshal_flags");
    g_wl.registry_iface = (const RawWlInterface *)dlsym(g_wl.dl, "wl_registry_interface");
    g_wl.surface_iface = (const RawWlInterface *)dlsym(g_wl.dl, "wl_surface_interface");
    g_wl.seat_iface = (const RawWlInterface *)dlsym(g_wl.dl, "wl_seat_interface");
    if (g_wl.registry_iface == NULL || g_wl.surface_iface == NULL || g_wl.seat_iface == NULL) {
        dlclose(g_wl.dl);
        g_wl.dl = NULL;
        return false;
    }
    wl_init_interfaces_locked();
    g_wl.ok = true;
    return true;
}

#define LOAD_XCB_SYM(field, sym) \
    do { \
        *(void **)(&g_xcb.field) = dlsym(g_xcb.dl, sym); \
        if (g_xcb.field == NULL) { \
            dlclose(g_xcb.dl); \
            g_xcb.dl = NULL; \
            return false; \
        } \
    } while (0)

static bool xcb_ensure_locked(void) {
    if (g_xcb.ok) {
        return true;
    }
    if (g_xcb.tried) {
        return false;
    }
    g_xcb.tried = true;
    g_xcb.dl = dlopen("libxcb.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (g_xcb.dl == NULL) {
        return false;
    }
    LOAD_XCB_SYM(create_window_aux_checked, "xcb_create_window_aux_checked");
    LOAD_XCB_SYM(destroy_window, "xcb_destroy_window");
    LOAD_XCB_SYM(disconnect, "xcb_disconnect");
    LOAD_XCB_SYM(connection_has_error, "xcb_connection_has_error");
    LOAD_XCB_SYM(flush, "xcb_flush");
    LOAD_XCB_SYM(get_setup, "xcb_get_setup");
    LOAD_XCB_SYM(setup_roots_iterator, "xcb_setup_roots_iterator");
    LOAD_XCB_SYM(screen_next, "xcb_screen_next");
    LOAD_XCB_SYM(intern_atom, "xcb_intern_atom");
    LOAD_XCB_SYM(intern_atom_reply, "xcb_intern_atom_reply");
    LOAD_XCB_SYM(get_property, "xcb_get_property");
    LOAD_XCB_SYM(get_property_reply, "xcb_get_property_reply");
    LOAD_XCB_SYM(get_property_value, "xcb_get_property_value");
    LOAD_XCB_SYM(get_property_value_length, "xcb_get_property_value_length");
    LOAD_XCB_SYM(get_geometry, "xcb_get_geometry");
    LOAD_XCB_SYM(get_geometry_reply, "xcb_get_geometry_reply");
    LOAD_XCB_SYM(configure_window, "xcb_configure_window");
    LOAD_XCB_SYM(change_property, "xcb_change_property");
    LOAD_XCB_SYM(send_event, "xcb_send_event");
    g_xcb.ok = true;
    return true;
}

static uint64_t linux_win_make_handle(int idx, uint32_t gen) {
    return ((uint64_t)gen << 16) | (uint64_t)(idx + 1);
}

static LinuxWin *linux_win_lookup_locked(uint64_t handle) {
    if (handle == 0) {
        return NULL;
    }
    uint32_t idx_plus = (uint32_t)(handle & 0xFFFFu);
    uint32_t gen = (uint32_t)(handle >> 16);
    if (idx_plus == 0 || idx_plus > MAX_LINUX_WINS || gen == 0) {
        return NULL;
    }
    LinuxWin *w = &g_wins[idx_plus - 1u];
    if (w->kind == LINUX_WIN_NONE || w->gen != gen) {
        return NULL;
    }
    return w;
}

static LinuxWin *linux_win_alloc_locked(LinuxWinKind kind) {
    for (int i = 0; i < MAX_LINUX_WINS; i++) {
        if (g_wins[i].kind == LINUX_WIN_NONE) {
            uint32_t gen = g_win_next_gen++;
            if (gen == 0) {
                gen = g_win_next_gen++;
            }
            memset(&g_wins[i], 0, sizeof(g_wins[i]));
            g_wins[i].kind = kind;
            g_wins[i].gen = gen;
            g_wins[i].owner_tid = pthread_self();
            return &g_wins[i];
        }
    }
    return NULL;
}

static LinuxWin *linux_win_find_wl_locked(void *shell_key) {
    if (shell_key != NULL) {
        for (int i = 0; i < MAX_LINUX_WINS; i++) {
            if (g_wins[i].kind == LINUX_WIN_WAYLAND && g_wins[i].shell_key == shell_key) {
                return &g_wins[i];
            }
        }
    }
    if (tl_opening_wl_dpy != NULL) {
        for (int i = 0; i < MAX_LINUX_WINS; i++) {
            if (g_wins[i].kind == LINUX_WIN_WAYLAND && g_wins[i].wl_dpy == tl_opening_wl_dpy) {
                return &g_wins[i];
            }
        }
    }
    return NULL;
}

/* --- Wayland listener wrappers ------------------------------------------- */

typedef void (*WlTopConfigureFn)(void *, void *, int32_t, int32_t, RawWlArray *);
typedef void (*WlTopCloseFn)(void *, void *);
typedef void (*WlTopBoundsFn)(void *, void *, int32_t, int32_t);
typedef void (*WlTopCapsFn)(void *, void *, RawWlArray *);

static void wrap_top_configure(void *d, void *top, int32_t w, int32_t h, RawWlArray *states) {
    LinuxWin *slot = (LinuxWin *)d;
    bool is_max = false;
    bool is_act = false;
    if (states != NULL && states->data != NULL) {
        size_t n = states->size / sizeof(uint32_t);
        const uint32_t *st = (const uint32_t *)states->data;
        for (size_t i = 0; i < n; i++) {
            if (st[i] == RAW_XDG_TOPLEVEL_STATE_MAXIMIZED) is_max = true;
            if (st[i] == RAW_XDG_TOPLEVEL_STATE_ACTIVATED) is_act = true;
        }
    }
    WlTopConfigureFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->xdg_top == top) {
        slot->maximized = is_max;
        slot->activated = is_act;
        if (slot->orig_top_impl != NULL) {
            orig = (WlTopConfigureFn)slot->orig_top_impl[0];
            orig_data = slot->orig_top_data;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) {
        orig(orig_data, top, w, h, states);
    }
}

static void wrap_top_close(void *d, void *top) {
    LinuxWin *slot = (LinuxWin *)d;
    WlTopCloseFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->xdg_top == top && slot->orig_top_impl != NULL) {
        orig = (WlTopCloseFn)slot->orig_top_impl[1];
        orig_data = slot->orig_top_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) {
        orig(orig_data, top);
    }
}

static void wrap_top_configure_bounds(void *d, void *top, int32_t w, int32_t h) {
    LinuxWin *slot = (LinuxWin *)d;
    WlTopBoundsFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->xdg_top == top
        && slot->xdg_top_ver >= 4u && slot->orig_top_impl != NULL) {
        orig = (WlTopBoundsFn)slot->orig_top_impl[2];
        orig_data = slot->orig_top_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) {
        orig(orig_data, top, w, h);
    }
}

static void wrap_top_wm_capabilities(void *d, void *top, RawWlArray *caps) {
    LinuxWin *slot = (LinuxWin *)d;
    WlTopCapsFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->xdg_top == top
        && slot->xdg_top_ver >= 5u && slot->orig_top_impl != NULL) {
        orig = (WlTopCapsFn)slot->orig_top_impl[3];
        orig_data = slot->orig_top_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) {
        orig(orig_data, top, caps);
    }
}

static void (*g_wrap_top_listener[4])(void) = {
    (void (*)(void))wrap_top_configure,
    (void (*)(void))wrap_top_close,
    (void (*)(void))wrap_top_configure_bounds,
    (void (*)(void))wrap_top_wm_capabilities,
};

typedef void (*WlKbdKeymapFn)(void *, void *, uint32_t, int32_t, uint32_t);
typedef void (*WlKbdEnterFn)(void *, void *, uint32_t, void *, RawWlArray *);
typedef void (*WlKbdLeaveFn)(void *, void *, uint32_t, void *);
typedef void (*WlKbdKeyFn)(void *, void *, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*WlKbdModsFn)(void *, void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*WlKbdRepeatFn)(void *, void *, int32_t, int32_t);

static void wrap_kbd_keymap(void *d, void *k, uint32_t fmt, int32_t fd, uint32_t sz) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdKeymapFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_kbd_impl != NULL) {
        orig = (WlKbdKeymapFn)slot->orig_kbd_impl[0];
        orig_data = slot->orig_kbd_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, fmt, fd, sz);
}

static void wrap_kbd_enter(void *d, void *k, uint32_t ser, void *surf, RawWlArray *keys) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdEnterFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND) {
        slot->focused = true;
        slot->last_serial = ser;
        slot->has_serial = true;
        if (slot->orig_kbd_impl != NULL) {
            orig = (WlKbdEnterFn)slot->orig_kbd_impl[1];
            orig_data = slot->orig_kbd_data;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, ser, surf, keys);
}

static void wrap_kbd_leave(void *d, void *k, uint32_t ser, void *surf) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdLeaveFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND) {
        slot->focused = false;
        if (slot->orig_kbd_impl != NULL) {
            orig = (WlKbdLeaveFn)slot->orig_kbd_impl[2];
            orig_data = slot->orig_kbd_data;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, ser, surf);
}

static void wrap_kbd_key(void *d, void *k, uint32_t ser, uint32_t time, uint32_t key, uint32_t state) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdKeyFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND) {
        slot->last_serial = ser;
        slot->has_serial = true;
        if (slot->orig_kbd_impl != NULL) {
            orig = (WlKbdKeyFn)slot->orig_kbd_impl[3];
            orig_data = slot->orig_kbd_data;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, ser, time, key, state);
}

static void wrap_kbd_mods(void *d, void *k, uint32_t ser, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdModsFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_kbd_impl != NULL) {
        orig = (WlKbdModsFn)slot->orig_kbd_impl[4];
        orig_data = slot->orig_kbd_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, ser, dep, lat, lock, grp);
}

static void wrap_kbd_repeat(void *d, void *k, int32_t rate, int32_t delay) {
    LinuxWin *slot = (LinuxWin *)d;
    WlKbdRepeatFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_kbd_impl != NULL) {
        orig = (WlKbdRepeatFn)slot->orig_kbd_impl[5];
        orig_data = slot->orig_kbd_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, k, rate, delay);
}

static void (*g_wrap_kbd_listener[6])(void) = {
    (void (*)(void))wrap_kbd_keymap,
    (void (*)(void))wrap_kbd_enter,
    (void (*)(void))wrap_kbd_leave,
    (void (*)(void))wrap_kbd_key,
    (void (*)(void))wrap_kbd_mods,
    (void (*)(void))wrap_kbd_repeat,
};

typedef void (*WlPtrEnterFn)(void *, void *, uint32_t, void *, int32_t, int32_t);
typedef void (*WlPtrLeaveFn)(void *, void *, uint32_t, void *);
typedef void (*WlPtrMotionFn)(void *, void *, uint32_t, int32_t, int32_t);
typedef void (*WlPtrButtonFn)(void *, void *, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*WlPtrAxisFn)(void *, void *, uint32_t, uint32_t, int32_t);
typedef void (*WlPtrFrameFn)(void *, void *);
typedef void (*WlPtrAxisSrcFn)(void *, void *, uint32_t);
typedef void (*WlPtrAxisStopFn)(void *, void *, uint32_t, uint32_t);
typedef void (*WlPtrAxisDiscFn)(void *, void *, uint32_t, int32_t);

static void wrap_ptr_enter(void *d, void *p, uint32_t ser, void *s, int32_t x, int32_t y) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrEnterFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrEnterFn)slot->orig_ptr_impl[0];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, ser, s, x, y);
}

static void wrap_ptr_leave(void *d, void *p, uint32_t ser, void *s) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrLeaveFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrLeaveFn)slot->orig_ptr_impl[1];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, ser, s);
}

static void wrap_ptr_motion(void *d, void *p, uint32_t t, int32_t x, int32_t y) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrMotionFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrMotionFn)slot->orig_ptr_impl[2];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, t, x, y);
}

static void wrap_ptr_button(void *d, void *p, uint32_t ser, uint32_t t, uint32_t btn, uint32_t st) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrButtonFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND) {
        slot->last_serial = ser;
        slot->has_serial = true;
        if (slot->orig_ptr_impl != NULL) {
            orig = (WlPtrButtonFn)slot->orig_ptr_impl[3];
            orig_data = slot->orig_ptr_data;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, ser, t, btn, st);
}

static void wrap_ptr_axis(void *d, void *p, uint32_t t, uint32_t axis, int32_t val) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrAxisFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrAxisFn)slot->orig_ptr_impl[4];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, t, axis, val);
}

static void wrap_ptr_frame(void *d, void *p) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrFrameFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->wl_ptr_ver >= 5u && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrFrameFn)slot->orig_ptr_impl[5];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p);
}

static void wrap_ptr_axis_source(void *d, void *p, uint32_t src) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrAxisSrcFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->wl_ptr_ver >= 5u && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrAxisSrcFn)slot->orig_ptr_impl[6];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, src);
}

static void wrap_ptr_axis_stop(void *d, void *p, uint32_t t, uint32_t axis) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrAxisStopFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->wl_ptr_ver >= 5u && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrAxisStopFn)slot->orig_ptr_impl[7];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, t, axis);
}

static void wrap_ptr_axis_discrete(void *d, void *p, uint32_t axis, int32_t disc) {
    LinuxWin *slot = (LinuxWin *)d;
    WlPtrAxisDiscFn orig = NULL;
    void *orig_data = NULL;
    pthread_mutex_lock(&g_win_mu);
    if (slot->kind == LINUX_WIN_WAYLAND && slot->wl_ptr_ver >= 5u && slot->orig_ptr_impl != NULL) {
        orig = (WlPtrAxisDiscFn)slot->orig_ptr_impl[8];
        orig_data = slot->orig_ptr_data;
    }
    pthread_mutex_unlock(&g_win_mu);
    if (orig != NULL) orig(orig_data, p, axis, disc);
}

static void (*g_wrap_ptr_listener[9])(void) = {
    (void (*)(void))wrap_ptr_enter,
    (void (*)(void))wrap_ptr_leave,
    (void (*)(void))wrap_ptr_motion,
    (void (*)(void))wrap_ptr_button,
    (void (*)(void))wrap_ptr_axis,
    (void (*)(void))wrap_ptr_frame,
    (void (*)(void))wrap_ptr_axis_source,
    (void (*)(void))wrap_ptr_axis_stop,
    (void (*)(void))wrap_ptr_axis_discrete,
};

/* --- Wayland & XCB lifecycle interceptors -------------------------------- */

void *wl_display_connect(const char *name) {
    pthread_mutex_lock(&g_win_mu);
    bool ok = wl_ensure_locked();
    void *(*real_connect)(const char *) = ok ? g_wl.display_connect : NULL;
    pthread_mutex_unlock(&g_win_mu);
    if (real_connect == NULL) {
        return NULL;
    }
    void *dpy = real_connect(name);
    if (dpy != NULL) {
        pthread_mutex_lock(&g_win_mu);
        LinuxWin *slot = linux_win_alloc_locked(LINUX_WIN_WAYLAND);
        if (slot != NULL) {
            slot->wl_dpy = dpy;
        }
        pthread_mutex_unlock(&g_win_mu);
        tl_opening_wl_dpy = dpy;
    }
    return dpy;
}

void wl_display_disconnect(void *display) {
    void *act = NULL;
    void *queue = NULL;
    void (*real_disconnect)(void *) = NULL;
    void *(*real_marshal)(void *, uint32_t, const RawWlInterface *, uint32_t, uint32_t, ...) = NULL;
    void (*real_queue_destroy)(void *) = NULL;

    pthread_mutex_lock(&g_win_mu);
    if (wl_ensure_locked()) {
        real_disconnect = g_wl.display_disconnect;
        real_marshal = g_wl.proxy_marshal_flags;
        real_queue_destroy = g_wl.event_queue_destroy;
    }
    for (int i = 0; i < MAX_LINUX_WINS; i++) {
        if (g_wins[i].kind == LINUX_WIN_WAYLAND && g_wins[i].wl_dpy == display) {
            act = g_wins[i].xdg_act;
            queue = g_wins[i].wl_queue;
            memset(&g_wins[i], 0, sizeof(g_wins[i]));
            break;
        }
    }
    pthread_mutex_unlock(&g_win_mu);

    if (tl_opening_wl_dpy == display) {
        tl_opening_wl_dpy = NULL;
    }
    if (act != NULL && real_marshal != NULL) {
        (void)real_marshal(act, RAW_XDG_ACTIVATION_DESTROY, NULL, 1u, RAW_WL_MARSHAL_FLAG_DESTROY);
    }
    if (queue != NULL && real_queue_destroy != NULL) {
        real_queue_destroy(queue);
    }
    if (real_disconnect != NULL) {
        real_disconnect(display);
    }
}

int wl_proxy_add_listener(void *proxy, void (**implementation)(void), void *data) {
    pthread_mutex_lock(&g_win_mu);
    if (!wl_ensure_locked()) {
        pthread_mutex_unlock(&g_win_mu);
        return -1;
    }
    int (*real_add)(void *, void (**)(void), void *) = g_wl.proxy_add_listener;
    const char *(*real_class)(void *) = g_wl.proxy_get_class;
    uint32_t (*real_ver)(void *) = g_wl.proxy_get_version;
    pthread_mutex_unlock(&g_win_mu);

    if (proxy != NULL && implementation != NULL && real_class != NULL) {
        const char *cls = real_class(proxy);
        if (cls != NULL) {
            if (strcmp(cls, "wl_surface") == 0) {
                pthread_mutex_lock(&g_win_mu);
                LinuxWin *slot = linux_win_find_wl_locked(data);
                if (slot != NULL && slot->wl_surf == NULL) {
                    slot->shell_key = data;
                    slot->wl_surf = proxy;
                }
                pthread_mutex_unlock(&g_win_mu);
            } else if (strcmp(cls, "wl_seat") == 0) {
                pthread_mutex_lock(&g_win_mu);
                LinuxWin *slot = linux_win_find_wl_locked(data);
                if (slot != NULL) {
                    if (slot->shell_key == NULL) {
                        slot->shell_key = data;
                    }
                    slot->wl_seat = proxy;
                }
                pthread_mutex_unlock(&g_win_mu);
            } else if (strcmp(cls, "xdg_toplevel") == 0) {
                uint32_t ver = real_ver != NULL ? real_ver(proxy) : 1u;
                pthread_mutex_lock(&g_win_mu);
                LinuxWin *slot = linux_win_find_wl_locked(data);
                if (slot != NULL) {
                    slot->shell_key = data;
                    slot->xdg_top = proxy;
                    slot->xdg_top_ver = ver;
                    slot->orig_top_impl = implementation;
                    slot->orig_top_data = data;
                    slot->maximized = false;
                    slot->activated = false;
                    pthread_mutex_unlock(&g_win_mu);
                    return real_add(proxy, g_wrap_top_listener, slot);
                }
                pthread_mutex_unlock(&g_win_mu);
            } else if (strcmp(cls, "wl_keyboard") == 0) {
                pthread_mutex_lock(&g_win_mu);
                LinuxWin *slot = linux_win_find_wl_locked(data);
                if (slot != NULL) {
                    slot->orig_kbd_impl = implementation;
                    slot->orig_kbd_data = data;
                    pthread_mutex_unlock(&g_win_mu);
                    return real_add(proxy, g_wrap_kbd_listener, slot);
                }
                pthread_mutex_unlock(&g_win_mu);
            } else if (strcmp(cls, "wl_pointer") == 0) {
                uint32_t ver = real_ver != NULL ? real_ver(proxy) : 1u;
                if (ver <= 5u) {
                    pthread_mutex_lock(&g_win_mu);
                    LinuxWin *slot = linux_win_find_wl_locked(data);
                    if (slot != NULL) {
                        slot->wl_ptr_ver = ver;
                        slot->orig_ptr_impl = implementation;
                        slot->orig_ptr_data = data;
                        pthread_mutex_unlock(&g_win_mu);
                        return real_add(proxy, g_wrap_ptr_listener, slot);
                    }
                    pthread_mutex_unlock(&g_win_mu);
                }
            }
        }
    }
    return real_add(proxy, implementation, data);
}

RawXcbCookie xcb_create_window_aux_checked(
    void *c, uint8_t depth, uint32_t wid, uint32_t parent,
    int16_t x, int16_t y, uint16_t width, uint16_t height,
    uint16_t border_width, uint16_t wclass, uint32_t visual,
    uint32_t value_mask, const void *value_list
) {
    pthread_mutex_lock(&g_win_mu);
    bool ok = xcb_ensure_locked();
    RawXcbCookie (*real_create)(
        void *, uint8_t, uint32_t, uint32_t, int16_t, int16_t,
        uint16_t, uint16_t, uint16_t, uint16_t, uint32_t, uint32_t, const void *
    ) = ok ? g_xcb.create_window_aux_checked : NULL;
    pthread_mutex_unlock(&g_win_mu);
    if (real_create == NULL) {
        return (RawXcbCookie){0};
    }
    RawXcbCookie ck = real_create(
        c, depth, wid, parent, x, y, width, height,
        border_width, wclass, visual, value_mask, value_list
    );
    if (c != NULL && wid != 0) {
        pthread_mutex_lock(&g_win_mu);
        LinuxWin *slot = NULL;
        for (int i = 0; i < MAX_LINUX_WINS; i++) {
            if (g_wins[i].kind == LINUX_WIN_X11 && !g_wins[i].adopted && g_wins[i].xcb == c) {
                slot = &g_wins[i];
                break;
            }
        }
        if (slot == NULL) {
            slot = linux_win_alloc_locked(LINUX_WIN_X11);
        }
        if (slot != NULL) {
            slot->xcb = c;
            slot->xwin = wid;
            slot->xroot = parent;
        }
        pthread_mutex_unlock(&g_win_mu);
    }
    return ck;
}

RawXcbCookie xcb_destroy_window(void *c, uint32_t window) {
    pthread_mutex_lock(&g_win_mu);
    bool ok = xcb_ensure_locked();
    RawXcbCookie (*real_destroy)(void *, uint32_t) = ok ? g_xcb.destroy_window : NULL;
    for (int i = 0; i < MAX_LINUX_WINS; i++) {
        if (g_wins[i].kind == LINUX_WIN_X11 && g_wins[i].xcb == c && g_wins[i].xwin == window) {
            memset(&g_wins[i], 0, sizeof(g_wins[i]));
            break;
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (real_destroy == NULL) {
        return (RawXcbCookie){0};
    }
    return real_destroy(c, window);
}

void xcb_disconnect(void *c) {
    pthread_mutex_lock(&g_win_mu);
    bool ok = xcb_ensure_locked();
    void (*real_disconnect)(void *) = ok ? g_xcb.disconnect : NULL;
    for (int i = 0; i < MAX_LINUX_WINS; i++) {
        if (g_wins[i].kind == LINUX_WIN_X11 && g_wins[i].xcb == c) {
            memset(&g_wins[i], 0, sizeof(g_wins[i]));
        }
    }
    pthread_mutex_unlock(&g_win_mu);
    if (real_disconnect != NULL) {
        real_disconnect(c);
    }
}

/* --- Wayland activation & maximize helpers ------------------------------- */

typedef struct {
    void *act;
} WlActBindCtx;

static void wl_act_reg_global(void *d, void *reg, uint32_t name, const char *iface, uint32_t ver) {
    (void)ver;
    WlActBindCtx *ctx = (WlActBindCtx *)d;
    if (ctx->act == NULL && iface != NULL && strcmp(iface, "xdg_activation_v1") == 0) {
        ctx->act = g_wl.proxy_marshal_flags(
            reg, RAW_WL_REGISTRY_BIND, &g_xdg_act_iface, 1u, 0u,
            name, g_xdg_act_iface.name, 1u, NULL
        );
    }
}

static void wl_act_reg_remove(void *d, void *reg, uint32_t name) {
    (void)d; (void)reg; (void)name;
}

static void (*g_wl_act_reg_listener[2])(void) = {
    (void (*)(void))wl_act_reg_global,
    (void (*)(void))wl_act_reg_remove,
};

static void wl_bind_activation(void *dpy, void **out_queue, void **out_act) {
    *out_queue = NULL;
    *out_act = NULL;
    if (dpy == NULL || !g_wl.ok || g_wl.display_get_error(dpy) != 0) {
        return;
    }
    void *q = g_wl.display_create_queue(dpy);
    if (q == NULL) {
        return;
    }
    void *wrap = g_wl.proxy_create_wrapper(dpy);
    if (wrap == NULL) {
        g_wl.event_queue_destroy(q);
        return;
    }
    g_wl.proxy_set_queue(wrap, q);
    void *reg = g_wl.proxy_marshal_flags(
        wrap, RAW_WL_DISPLAY_GET_REGISTRY, g_wl.registry_iface, 1u, 0u, NULL
    );
    g_wl.proxy_wrapper_destroy(wrap);
    if (reg == NULL) {
        g_wl.event_queue_destroy(q);
        return;
    }
    WlActBindCtx ctx = { .act = NULL };
    if (g_wl.proxy_add_listener(reg, g_wl_act_reg_listener, &ctx) == 0) {
        (void)g_wl.display_roundtrip_queue(dpy, q);
    }
    g_wl.proxy_destroy(reg);
    if (ctx.act == NULL) {
        g_wl.event_queue_destroy(q);
        return;
    }
    *out_queue = q;
    *out_act = ctx.act;
}

typedef struct {
    char *token;
} WlTokenCtx;

static void wl_act_token_done(void *d, void *tok_obj, const char *token) {
    (void)tok_obj;
    WlTokenCtx *ctx = (WlTokenCtx *)d;
    if (ctx->token == NULL && token != NULL && token[0] != '\0') {
        ctx->token = strdup(token);
    }
}

static void (*g_wl_act_token_listener[1])(void) = {
    (void (*)(void))wl_act_token_done,
};

static char *wl_mint_activation_token(
    void *dpy, void *queue, void *xdg_act, void *src_surf,
    void *seat, bool has_serial, uint32_t serial
) {
    if (dpy == NULL || queue == NULL || xdg_act == NULL || src_surf == NULL
        || !g_wl.ok || g_wl.display_get_error(dpy) != 0) {
        return NULL;
    }
    void *wrap = g_wl.proxy_create_wrapper(xdg_act);
    if (wrap == NULL) {
        return NULL;
    }
    g_wl.proxy_set_queue(wrap, queue);
    void *tok_obj = g_wl.proxy_marshal_flags(
        wrap, RAW_XDG_ACTIVATION_GET_TOKEN, &g_xdg_act_token_iface, 1u, 0u, NULL
    );
    g_wl.proxy_wrapper_destroy(wrap);
    if (tok_obj == NULL) {
        return NULL;
    }
    WlTokenCtx ctx = { .token = NULL };
    if (g_wl.proxy_add_listener(tok_obj, g_wl_act_token_listener, &ctx) == 0) {
        if (has_serial && seat != NULL) {
            (void)g_wl.proxy_marshal_flags(tok_obj, RAW_XDG_ACT_TOKEN_SET_SERIAL, NULL, 1u, 0u, serial, seat);
        }
        (void)g_wl.proxy_marshal_flags(tok_obj, RAW_XDG_ACT_TOKEN_SET_APP_ID, NULL, 1u, 0u, "bloodterm");
        (void)g_wl.proxy_marshal_flags(tok_obj, RAW_XDG_ACT_TOKEN_SET_SURFACE, NULL, 1u, 0u, src_surf);
        (void)g_wl.proxy_marshal_flags(tok_obj, RAW_XDG_ACT_TOKEN_COMMIT, NULL, 1u, 0u);
        (void)g_wl.display_roundtrip_queue(dpy, queue);
    }
    (void)g_wl.proxy_marshal_flags(tok_obj, RAW_XDG_ACT_TOKEN_DESTROY, NULL, 1u, RAW_WL_MARSHAL_FLAG_DESTROY);
    return ctx.token;
}

/* --- X11 EWMH maximize, activate, and position helpers ------------------- */

#define RAW_XCB_ATOM_ATOM 4u
#define RAW_XCB_ATOM_WM_NORMAL_HINTS 40u
#define RAW_XCB_ATOM_WM_SIZE_HINTS 41u
#define RAW_XCB_PROP_MODE_REPLACE 0u
#define RAW_XCB_CLIENT_MESSAGE 33u
#define RAW_XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY (1u << 19)
#define RAW_XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT (1u << 20)
#define RAW_XCB_CONFIG_WINDOW_X 1u
#define RAW_XCB_CONFIG_WINDOW_Y 2u
#define RAW_XCB_GRAVITY_STATIC 10u

static uint32_t x11_intern_atom(void *xcb, const char *name) {
    RawXcbCookie ck = g_xcb.intern_atom(xcb, 0u, (uint16_t)strlen(name), name);
    RawXcbInternAtomReply *r = g_xcb.intern_atom_reply(xcb, ck, NULL);
    uint32_t atom = r != NULL ? r->atom : 0u;
    free(r);
    return atom;
}

static bool x11_window_is_maximized(void *xcb, uint32_t xwin, uint32_t net_state, uint32_t max_v, uint32_t max_h) {
    RawXcbCookie ck = g_xcb.get_property(xcb, 0u, xwin, net_state, RAW_XCB_ATOM_ATOM, 0u, 64u);
    RawXcbGetPropertyReply *r = g_xcb.get_property_reply(xcb, ck, NULL);
    if (r == NULL) {
        return false;
    }
    bool has_v = false;
    bool has_h = false;
    if (r->type == RAW_XCB_ATOM_ATOM && r->format == 32u) {
        int vlen = g_xcb.get_property_value_length(r);
        const uint8_t *raw = (const uint8_t *)g_xcb.get_property_value(r);
        if (raw != NULL && vlen >= 4) {
            uint32_t count = (uint32_t)vlen / 4u;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t a = 0;
                memcpy(&a, raw + (size_t)i * 4u, 4u);
                if (a == max_v) has_v = true;
                if (a == max_h) has_h = true;
            }
        }
    }
    free(r);
    return has_v && has_h;
}

static void x11_window_maximize(void *xcb, uint32_t xwin, uint32_t xroot) {
    if (xcb == NULL || xwin == 0 || xroot == 0 || !g_xcb.ok || g_xcb.connection_has_error(xcb)) {
        return;
    }
    uint32_t net_state = x11_intern_atom(xcb, "_NET_WM_STATE");
    uint32_t max_v = x11_intern_atom(xcb, "_NET_WM_STATE_MAXIMIZED_VERT");
    uint32_t max_h = x11_intern_atom(xcb, "_NET_WM_STATE_MAXIMIZED_HORZ");
    if (net_state == 0 || max_v == 0 || max_h == 0) {
        return;
    }
    bool is_max = x11_window_is_maximized(xcb, xwin, net_state, max_v, max_h);
    RawXcbClientMessage cm;
    memset(&cm, 0, sizeof(cm));
    cm.response_type = RAW_XCB_CLIENT_MESSAGE;
    cm.format = 32u;
    cm.window = xwin;
    cm.type = net_state;
    cm.data32[0] = is_max ? 0u : 1u; /* _NET_WM_STATE_REMOVE / _NET_WM_STATE_ADD */
    cm.data32[1] = max_v;
    cm.data32[2] = max_h;
    cm.data32[3] = 1u; /* normal application source indication */
    (void)g_xcb.send_event(
        xcb, 0u, xroot,
        RAW_XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | RAW_XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
        (const char *)&cm
    );
    (void)g_xcb.flush(xcb);
}

static void x11_window_activate(void *xcb, uint32_t xwin, uint32_t xroot) {
    if (xcb == NULL || xwin == 0 || xroot == 0 || !g_xcb.ok || g_xcb.connection_has_error(xcb)) {
        return;
    }
    uint32_t net_active = x11_intern_atom(xcb, "_NET_ACTIVE_WINDOW");
    if (net_active == 0) {
        return;
    }
    RawXcbClientMessage cm;
    memset(&cm, 0, sizeof(cm));
    cm.response_type = RAW_XCB_CLIENT_MESSAGE;
    cm.format = 32u;
    cm.window = xwin;
    cm.type = net_active;
    cm.data32[0] = 1u; /* application source indication */
    cm.data32[1] = 0u; /* CurrentTime */
    cm.data32[2] = 0u; /* active window unknown */
    (void)g_xcb.send_event(
        xcb, 0u, xroot,
        RAW_XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | RAW_XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
        (const char *)&cm
    );
    (void)g_xcb.flush(xcb);
}

static void x11_window_position(void *xcb, uint32_t xwin, uint32_t xroot, int32_t x, int32_t y) {
    if (xcb == NULL || xwin == 0 || xroot == 0 || !g_xcb.ok || g_xcb.connection_has_error(xcb)) {
        return;
    }
    int32_t scr_w = 0;
    int32_t scr_h = 0;
    const void *setup = g_xcb.get_setup(xcb);
    if (setup != NULL) {
        RawXcbScreenIter it = g_xcb.setup_roots_iterator(setup);
        while (it.rem > 0 && it.data != NULL) {
            if (it.data->root == xroot || scr_w == 0) {
                scr_w = (int32_t)it.data->width_in_pixels;
                scr_h = (int32_t)it.data->height_in_pixels;
                if (it.data->root == xroot) {
                    break;
                }
            }
            g_xcb.screen_next(&it);
        }
    }
    int32_t win_w = 0;
    int32_t win_h = 0;
    RawXcbGetGeometryReply *gr = g_xcb.get_geometry_reply(xcb, g_xcb.get_geometry(xcb, xwin), NULL);
    if (gr != NULL) {
        win_w = (int32_t)gr->width;
        win_h = (int32_t)gr->height;
        free(gr);
    }
    if (scr_w > 0 && scr_h > 0) {
        int32_t max_x = scr_w > win_w ? scr_w - win_w : 0;
        int32_t max_y = scr_h > win_h ? scr_h - win_h : 0;
        if (x < 0) x = 0;
        else if (x > max_x) x = max_x;
        if (y < 0) y = 0;
        else if (y > max_y) y = max_y;
    }
    if (x < INT16_MIN) x = INT16_MIN;
    if (x > INT16_MAX) x = INT16_MAX;
    if (y < INT16_MIN) y = INT16_MIN;
    if (y > INT16_MAX) y = INT16_MAX;

    uint32_t hints[18];
    memset(hints, 0, sizeof(hints));
    RawXcbGetPropertyReply *hr = g_xcb.get_property_reply(
        xcb,
        g_xcb.get_property(xcb, 0u, xwin, RAW_XCB_ATOM_WM_NORMAL_HINTS, RAW_XCB_ATOM_WM_SIZE_HINTS, 0u, 18u),
        NULL
    );
    if (hr != NULL) {
        if (hr->type == RAW_XCB_ATOM_WM_SIZE_HINTS && hr->format == 32u) {
            int hlen = g_xcb.get_property_value_length(hr);
            const void *hval = g_xcb.get_property_value(hr);
            if (hval != NULL && hlen > 0) {
                size_t copy_n = (size_t)hlen < sizeof(hints) ? (size_t)hlen : sizeof(hints);
                memcpy(hints, hval, copy_n);
            }
        }
        free(hr);
    }
    hints[0] |= (1u << 0) | (1u << 9); /* USPosition | PWinGravity */
    hints[1] = (uint32_t)x;
    hints[2] = (uint32_t)y;
    hints[17] = RAW_XCB_GRAVITY_STATIC;
    (void)g_xcb.change_property(
        xcb, RAW_XCB_PROP_MODE_REPLACE, xwin,
        RAW_XCB_ATOM_WM_NORMAL_HINTS, RAW_XCB_ATOM_WM_SIZE_HINTS, 32u, 18u, hints
    );
    uint32_t vals[2] = { (uint32_t)x, (uint32_t)y };
    (void)g_xcb.configure_window(xcb, xwin, RAW_XCB_CONFIG_WINDOW_X | RAW_XCB_CONFIG_WINDOW_Y, vals);
    (void)g_xcb.flush(xcb);
}

/* ---------------------------------------------------------------------------
 * Window entry points & Windows-only stubs kept linked cleanly on Linux
 * --------------------------------------------------------------------------- */

void blood_ui_desktop_use_app_icon(void) {}

uint64_t blood_ui_desktop_adopt_window(void) {
    pthread_t self = pthread_self();
    uint64_t handle = 0;
    void *wl_dpy = NULL;
    uint32_t gen = 0;
    int chosen = -1;

    uint32_t best_gen = 0;

    pthread_mutex_lock(&g_win_mu);
    for (int i = 0; i < MAX_LINUX_WINS; i++) {
        LinuxWin *w = &g_wins[i];
        if (w->kind == LINUX_WIN_NONE || w->adopted || !pthread_equal(w->owner_tid, self)) {
            continue;
        }
        bool ready = (w->kind == LINUX_WIN_WAYLAND && w->wl_dpy != NULL && w->wl_surf != NULL && w->xdg_top != NULL)
            || (w->kind == LINUX_WIN_X11 && w->xcb != NULL && w->xwin != 0);
        if (ready && w->gen > best_gen) {
            best_gen = w->gen;
            chosen = i;
        }
    }
    if (chosen >= 0) {
        g_wins[chosen].adopted = true;
        gen = g_wins[chosen].gen;
        handle = linux_win_make_handle(chosen, gen);
        if (g_wins[chosen].kind == LINUX_WIN_WAYLAND) {
            wl_dpy = g_wins[chosen].wl_dpy;
            if (tl_opening_wl_dpy == wl_dpy) {
                tl_opening_wl_dpy = NULL;
            }
        }
    }
    pthread_mutex_unlock(&g_win_mu);

    if (wl_dpy != NULL) {
        void *q = NULL;
        void *act = NULL;
        wl_bind_activation(wl_dpy, &q, &act);
        if (q != NULL || act != NULL) {
            pthread_mutex_lock(&g_win_mu);
            if (g_wins[chosen].kind == LINUX_WIN_WAYLAND && g_wins[chosen].gen == gen) {
                g_wins[chosen].wl_queue = q;
                g_wins[chosen].xdg_act = act;
                q = NULL;
                act = NULL;
            }
            pthread_mutex_unlock(&g_win_mu);
            if (act != NULL && g_wl.ok) {
                (void)g_wl.proxy_marshal_flags(act, RAW_XDG_ACTIVATION_DESTROY, NULL, 1u, RAW_WL_MARSHAL_FLAG_DESTROY);
            }
            if (q != NULL && g_wl.ok) {
                g_wl.event_queue_destroy(q);
            }
        }
    }
    return handle;
}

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

void blood_ui_desktop_window_maximize(uint64_t window) {
    LinuxWinKind kind = LINUX_WIN_NONE;
    void *wl_dpy = NULL;
    void *xdg_top = NULL;
    uint32_t xdg_top_ver = 1u;
    bool maximized = false;
    void *xcb = NULL;
    uint32_t xwin = 0;
    uint32_t xroot = 0;

    pthread_mutex_lock(&g_win_mu);
    LinuxWin *w = linux_win_lookup_locked(window);
    if (w != NULL) {
        kind = w->kind;
        if (kind == LINUX_WIN_WAYLAND) {
            wl_dpy = w->wl_dpy;
            xdg_top = w->xdg_top;
            xdg_top_ver = w->xdg_top_ver;
            maximized = w->maximized;
        } else if (kind == LINUX_WIN_X11) {
            xcb = w->xcb;
            xwin = w->xwin;
            xroot = w->xroot;
        }
    }
    pthread_mutex_unlock(&g_win_mu);

    if (kind == LINUX_WIN_WAYLAND) {
        if (wl_dpy != NULL && xdg_top != NULL && g_wl.ok && g_wl.display_get_error(wl_dpy) == 0) {
            uint32_t op = maximized ? RAW_XDG_TOPLEVEL_UNSET_MAXIMIZED : RAW_XDG_TOPLEVEL_SET_MAXIMIZED;
            (void)g_wl.proxy_marshal_flags(xdg_top, op, NULL, xdg_top_ver, 0u);
            (void)g_wl.display_flush(wl_dpy);
        }
    } else if (kind == LINUX_WIN_X11) {
        x11_window_maximize(xcb, xwin, xroot);
    }
}

void blood_ui_desktop_window_position(uint64_t window, int32_t x, int32_t y) {
    void *xcb = NULL;
    uint32_t xwin = 0;
    uint32_t xroot = 0;

    pthread_mutex_lock(&g_win_mu);
    LinuxWin *w = linux_win_lookup_locked(window);
    if (w != NULL && w->kind == LINUX_WIN_X11) {
        xcb = w->xcb;
        xwin = w->xwin;
        xroot = w->xroot;
    }
    pthread_mutex_unlock(&g_win_mu);

    if (xcb != NULL && xwin != 0) {
        x11_window_position(xcb, xwin, xroot, x, y);
    }
}

void blood_ui_desktop_window_activate(uint64_t window) {
    char *tok = notif_take_activation_token();

    LinuxWinKind kind = LINUX_WIN_NONE;
    void *wl_dpy = NULL;
    void *wl_surf = NULL;
    void *xdg_act = NULL;
    void *src_dpy = NULL;
    void *src_queue = NULL;
    void *src_act = NULL;
    void *src_surf = NULL;
    void *src_seat = NULL;
    bool src_has_serial = false;
    uint32_t src_serial = 0;
    void *xcb = NULL;
    uint32_t xwin = 0;
    uint32_t xroot = 0;

    pthread_mutex_lock(&g_win_mu);
    LinuxWin *w = linux_win_lookup_locked(window);
    if (w != NULL) {
        kind = w->kind;
        if (kind == LINUX_WIN_WAYLAND) {
            wl_dpy = w->wl_dpy;
            wl_surf = w->wl_surf;
            xdg_act = w->xdg_act;
            if (tok == NULL) {
                for (int i = 0; i < MAX_LINUX_WINS; i++) {
                    LinuxWin *cand = &g_wins[i];
                    if (cand->kind == LINUX_WIN_WAYLAND && (cand->focused || cand->activated)
                        && cand->wl_dpy != NULL && cand->wl_queue != NULL
                        && cand->xdg_act != NULL && cand->wl_surf != NULL) {
                        src_dpy = cand->wl_dpy;
                        src_queue = cand->wl_queue;
                        src_act = cand->xdg_act;
                        src_surf = cand->wl_surf;
                        src_seat = cand->wl_seat;
                        src_has_serial = cand->has_serial;
                        src_serial = cand->last_serial;
                        break;
                    }
                }
            }
        } else if (kind == LINUX_WIN_X11) {
            xcb = w->xcb;
            xwin = w->xwin;
            xroot = w->xroot;
        }
    }
    pthread_mutex_unlock(&g_win_mu);

    if (kind == LINUX_WIN_WAYLAND) {
        if (tok == NULL && src_dpy != NULL) {
            tok = wl_mint_activation_token(
                src_dpy, src_queue, src_act, src_surf, src_seat, src_has_serial, src_serial
            );
        }
        if (tok != NULL && wl_dpy != NULL && wl_surf != NULL && xdg_act != NULL
            && g_wl.ok && g_wl.display_get_error(wl_dpy) == 0) {
            (void)g_wl.proxy_marshal_flags(xdg_act, RAW_XDG_ACTIVATION_ACTIVATE, NULL, 1u, 0u, tok, wl_surf);
            (void)g_wl.display_flush(wl_dpy);
        }
    } else if (kind == LINUX_WIN_X11) {
        x11_window_activate(xcb, xwin, xroot);
    }
    free(tok);
}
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
