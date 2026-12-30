/* Linux desktop integration for `pkg/desktop`:
 * - `open_url`, `open_file`: scheme/path validated, detached `xdg-open` (no shell, no zombies).
 * - `reveal_file`: D-Bus `org.freedesktop.FileManager1.ShowItems` via runtime-loaded
 *   `libdbus-1.so.3`, falling back to detached `xdg-open` on the parent directory.
 * - `notify`, `dismiss_notification`, `poll_notification_click`: D-Bus
 *   `org.freedesktop.Notifications` (`Notify`, `CloseNotification`, `ActionInvoked` click signal)
 *   via `libdbus-1.so.3`, with `notify-send` fallback when a graphical session is active.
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
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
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

typedef struct { char opaque[128]; } RawDBusError;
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
    void *(*bus_get)(int, RawDBusError *);
    void (*set_exit_on_disconnect)(void *, dbus_bool_t);
    dbus_bool_t (*get_is_connected)(void *);
    void (*conn_unref)(void *);
    void (*bus_add_match)(void *, const char *, RawDBusError *);
    void *(*send_with_reply_and_block)(void *, void *, int, RawDBusError *);
    dbus_bool_t (*read_write)(void *, int);
    void *(*pop_message)(void *);
    void (*flush)(void *);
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
} DBusApi;

static pthread_mutex_t g_dbus_mu = PTHREAD_MUTEX_INITIALIZER;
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

static bool dbus_ensure_locked(void) {
    if (g_dbus.ok && g_dbus.conn != NULL) {
        if (g_dbus.get_is_connected(g_dbus.conn)) {
            return true;
        }
        /* The session bus went away: drop the dead connection and connect again below. */
        g_dbus.conn_unref(g_dbus.conn);
        g_dbus.conn = NULL;
        g_dbus.match_added = false;
        g_dbus.ok = false;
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
        LOAD_SYM(bus_get, "dbus_bus_get");
        LOAD_SYM(set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect");
        LOAD_SYM(get_is_connected, "dbus_connection_get_is_connected");
        LOAD_SYM(conn_unref, "dbus_connection_unref");
        LOAD_SYM(bus_add_match, "dbus_bus_add_match");
        LOAD_SYM(send_with_reply_and_block, "dbus_connection_send_with_reply_and_block");
        LOAD_SYM(read_write, "dbus_connection_read_write");
        LOAD_SYM(pop_message, "dbus_connection_pop_message");
        LOAD_SYM(flush, "dbus_connection_flush");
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
    }
    if (g_dbus.dl == NULL) {
        return false;
    }
    if (g_dbus.conn == NULL) {
        RawDBusError err;
        memset(&err, 0, sizeof(err));
        g_dbus.error_init(&err);
        g_dbus.conn = g_dbus.bus_get(RAW_DBUS_BUS_SESSION, &err);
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

static bool dbus_reveal_show_items(const char *uri) {
    pthread_mutex_lock(&g_dbus_mu);
    if (!dbus_ensure_locked()) {
        pthread_mutex_unlock(&g_dbus_mu);
        return false;
    }
    void *msg = g_dbus.new_method_call(
        "org.freedesktop.FileManager1",
        "/org/freedesktop/FileManager1",
        "org.freedesktop.FileManager1",
        "ShowItems"
    );
    if (msg == NULL) {
        pthread_mutex_unlock(&g_dbus_mu);
        return false;
    }
    RawDBusIter args, arr;
    g_dbus.iter_init_append(msg, &args);
    g_dbus.iter_open_container(&args, RAW_DBUS_TYPE_ARRAY, "s", &arr);
    g_dbus.iter_append_basic(&arr, RAW_DBUS_TYPE_STRING, &uri);
    g_dbus.iter_close_container(&args, &arr);
    const char *startup_id = "";
    g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &startup_id);

    RawDBusError err;
    memset(&err, 0, sizeof(err));
    g_dbus.error_init(&err);
    void *reply = g_dbus.send_with_reply_and_block(g_dbus.conn, msg, 1500, &err);
    bool ok = (reply != NULL && !g_dbus.error_is_set(&err));
    if (reply != NULL) {
        g_dbus.msg_unref(reply);
    }
    g_dbus.error_free(&err);
    g_dbus.msg_unref(msg);
    pthread_mutex_unlock(&g_dbus_mu);
    return ok;
}

/* ---------------------------------------------------------------------------
 * Notification tracking & click FIFO queue
 * --------------------------------------------------------------------------- */

#define NOTIF_MAP_CAP 64

typedef struct {
    uint32_t dbus_id;
    char *identifier;
} NotifEntry;

static NotifEntry g_notif_map[NOTIF_MAP_CAP];
static char *g_click_queue[BLOOD_DESKTOP_NOTIF_CLICK_CAP];
static uint32_t g_click_head = 0;
static uint32_t g_click_count = 0;

static void notif_push_click_locked(const char *identifier) {
    if (identifier == NULL || identifier[0] == '\0') {
        return;
    }
    char *copy = strdup(identifier);
    if (copy == NULL) {
        return;
    }
    if (g_click_count >= BLOOD_DESKTOP_NOTIF_CLICK_CAP) {
        free(g_click_queue[g_click_head]);
        g_click_queue[g_click_head] = NULL;
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
    }
    uint32_t tail = (g_click_head + g_click_count) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
    g_click_queue[tail] = copy;
    g_click_count++;
}

static uint32_t notif_find_id_locked(const char *identifier) {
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

static void notif_record_locked(const char *identifier, uint32_t dbus_id) {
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

static void notif_remove_by_dbus_id_locked(uint32_t dbus_id) {
    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
        if (g_notif_map[i].dbus_id == dbus_id) {
            free(g_notif_map[i].identifier);
            g_notif_map[i].identifier = NULL;
            g_notif_map[i].dbus_id = 0;
        }
    }
}

static void notif_drain_dbus_signals_locked(void) {
    if (!g_dbus.ok || g_dbus.conn == NULL || !g_dbus.match_added) {
        return;
    }
    (void)g_dbus.read_write(g_dbus.conn, 0);
    for (int iter = 0; iter < 64; iter++) {
        void *msg = g_dbus.pop_message(g_dbus.conn);
        if (msg == NULL) {
            break;
        }
        if (g_dbus.msg_get_type(msg) == RAW_DBUS_MESSAGE_TYPE_SIGNAL) {
            if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "ActionInvoked")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    for (int i = 0; i < NOTIF_MAP_CAP; i++) {
                        if (g_notif_map[i].dbus_id == nid && g_notif_map[i].identifier != NULL) {
                            notif_push_click_locked(g_notif_map[i].identifier);
                            break;
                        }
                    }
                }
            } else if (g_dbus.msg_is_signal(msg, "org.freedesktop.Notifications", "NotificationClosed")) {
                RawDBusIter it;
                if (g_dbus.iter_init(msg, &it) && g_dbus.iter_get_arg_type(&it) == RAW_DBUS_TYPE_UINT32) {
                    uint32_t nid = 0;
                    g_dbus.iter_get_basic(&it, &nid);
                    notif_remove_by_dbus_id_locked(nid);
                }
            }
        }
        g_dbus.msg_unref(msg);
    }
}

static bool has_graphical_session(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    return (wl != NULL && wl[0] != '\0') || (x11 != NULL && x11[0] != '\0');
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

    char *uri = encode_file_uri(s);
    if (uri != NULL) {
        bool shown = dbus_reveal_show_items(uri);
        free(uri);
        if (shown) {
            free(s);
            return BLOOD_DESKTOP_OK;
        }
    }

    /* Fallback: open the containing directory via xdg-open. */
    char *slash = strrchr(s, '/');
    if (slash != NULL) {
        if (slash == s) {
            s[1] = '\0';
        } else {
            *slash = '\0';
        }
    }
    char *argv[] = {"xdg-open", s, NULL};
    int32_t rc = spawn_detached_execvp(argv);
    free(s);
    return rc;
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

    char *full_body = NULL;
    if (sub_s != NULL && sub_s[0] != '\0') {
        size_t sl = strlen(sub_s);
        size_t bl = strlen(body_s);
        full_body = (char *)malloc(sl + (bl > 0 ? 1 : 0) + bl + 1);
        if (full_body != NULL) {
            memcpy(full_body, sub_s, sl);
            if (bl > 0) {
                full_body[sl] = '\n';
                memcpy(full_body + sl + 1, body_s, bl + 1);
            } else {
                full_body[sl] = '\0';
            }
        }
    }
    const char *body_arg = full_body != NULL ? full_body : body_s;

    bool sent = false;
    pthread_mutex_lock(&g_dbus_mu);
    if (dbus_ensure_locked()) {
        if (!g_dbus.match_added) {
            RawDBusError merr;
            memset(&merr, 0, sizeof(merr));
            g_dbus.error_init(&merr);
            g_dbus.bus_add_match(
                g_dbus.conn,
                "type='signal',interface='org.freedesktop.Notifications'",
                &merr
            );
            g_dbus.error_free(&merr);
            g_dbus.match_added = true;
        }
        void *msg = g_dbus.new_method_call(
            "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "Notify"
        );
        if (msg != NULL) {
            const char *app_name = "Bloodterm";
            uint32_t replaces_id = id_s != NULL ? notif_find_id_locked(id_s) : 0u;
            const char *app_icon = "bloodterm";
            const char *summary = title_s;
            int32_t expire_timeout = -1;

            RawDBusIter args, actions, hints, entry, var;
            g_dbus.iter_init_append(msg, &args);
            g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &app_name);
            g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_UINT32, &replaces_id);
            g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &app_icon);
            g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &summary);
            g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_STRING, &body_arg);

            g_dbus.iter_open_container(&args, RAW_DBUS_TYPE_ARRAY, "s", &actions);
            if (id_s != NULL) {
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

            RawDBusError err;
            memset(&err, 0, sizeof(err));
            g_dbus.error_init(&err);
            void *reply = g_dbus.send_with_reply_and_block(g_dbus.conn, msg, 1500, &err);
            if (reply != NULL && !g_dbus.error_is_set(&err)) {
                RawDBusIter rit;
                uint32_t out_id = 0;
                if (g_dbus.iter_init(reply, &rit) && g_dbus.iter_get_arg_type(&rit) == RAW_DBUS_TYPE_UINT32) {
                    g_dbus.iter_get_basic(&rit, &out_id);
                }
                if (id_s != NULL && out_id != 0) {
                    notif_record_locked(id_s, out_id);
                }
                sent = true;
            }
            if (reply != NULL) {
                g_dbus.msg_unref(reply);
            }
            g_dbus.error_free(&err);
            g_dbus.msg_unref(msg);
        }
    }
    pthread_mutex_unlock(&g_dbus_mu);

    int32_t rc = sent ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
    if (!sent && has_graphical_session()) {
        char *argv[] = {"notify-send", "-a", "Bloodterm", "-i", "bloodterm", "--", title_s, (char *)body_arg, NULL};
        rc = spawn_detached_execvp(argv);
    }

    free(full_body);
    free(title_s);
    free(body_s);
    free(sub_s);
    free(id_s);
    return rc;
}

int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len) {
    char *id_s = dup_validated_text(identifier, identifier_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, false);
    if (id_s == NULL) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }

    pthread_mutex_lock(&g_dbus_mu);
    uint32_t nid = notif_find_id_locked(id_s);
    if (nid != 0) {
        notif_remove_by_dbus_id_locked(nid);
        if (dbus_ensure_locked()) {
            void *msg = g_dbus.new_method_call(
                "org.freedesktop.Notifications",
                "/org/freedesktop/Notifications",
                "org.freedesktop.Notifications",
                "CloseNotification"
            );
            if (msg != NULL) {
                RawDBusIter args;
                g_dbus.iter_init_append(msg, &args);
                g_dbus.iter_append_basic(&args, RAW_DBUS_TYPE_UINT32, &nid);
                RawDBusError err;
                memset(&err, 0, sizeof(err));
                g_dbus.error_init(&err);
                void *reply = g_dbus.send_with_reply_and_block(g_dbus.conn, msg, 1000, &err);
                if (reply != NULL) {
                    g_dbus.msg_unref(reply);
                }
                g_dbus.error_free(&err);
                g_dbus.msg_unref(msg);
            }
        }
    }
    pthread_mutex_unlock(&g_dbus_mu);

    free(id_s);
    return BLOOD_DESKTOP_OK;
}

int32_t blood_ui_desktop_poll_notification_click(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0;
    *out_len = 0;

    char *clicked = NULL;
    pthread_mutex_lock(&g_dbus_mu);
    notif_drain_dbus_signals_locked();
    if (g_click_count > 0) {
        clicked = g_click_queue[g_click_head];
        g_click_queue[g_click_head] = NULL;
        g_click_head = (g_click_head + 1u) % BLOOD_DESKTOP_NOTIF_CLICK_CAP;
        g_click_count--;
    }
    pthread_mutex_unlock(&g_dbus_mu);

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
