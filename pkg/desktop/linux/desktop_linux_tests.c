/* Tests for `desktop_linux.c`, built and run by `desktop_tests.blood`. A fake libdbus stands in for the
 * session bus, and scripts for `notify-send` and `xdg-open`, so nothing reaches the real desktop.
 * Usage: desktop_linux_tests EMPTY_DIR */

#include "desktop_linux.c"

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1); \
        } \
    } while (0)

/* --- Fake libdbus --------------------------------------------------------- */

typedef struct {
    char method[32];
    char strings[16][256];
    int n_strings;
    uint32_t uints[2];
    int n_uints;
    int read_at;
    bool is_signal;
} FakeMsg;

typedef struct { FakeMsg *msg; bool in_array; int arg_idx; } FakeIter;
_Static_assert(sizeof(FakeIter) <= sizeof(RawDBusIter), "FakeIter must fit RawDBusIter");
#define ITER(it) ((FakeIter *)(void *)(it))

static pthread_mutex_t f_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t f_cv = PTHREAD_COND_INITIALIZER;
static FakeMsg f_sent[128];
static int f_n_sent = 0;
static bool f_hold = false;          /* Calls do not return while set. */
static const char *f_error = NULL;   /* What Notify and ShowItems fail with. */
static bool f_markup = true;
static uint32_t f_next_id = 7;
static FakeMsg *f_signals[8];
static int f_n_signals = 0;
static int f_signal_pipe[2];
static int f_live_msgs = 0;

static FakeMsg *fake_msg(const char *method) {
    FakeMsg *m = calloc(1, sizeof(*m));
    CHECK(m != NULL);
    snprintf(m->method, sizeof(m->method), "%s", method);
    __atomic_add_fetch(&f_live_msgs, 1, __ATOMIC_SEQ_CST);
    return m;
}
static void f_msg_unref(void *m) { free(m); __atomic_sub_fetch(&f_live_msgs, 1, __ATOMIC_SEQ_CST); }
static void f_error_init(RawDBusError *e) { e->name = NULL; }
static void f_error_free(RawDBusError *e) { e->name = NULL; }
static dbus_bool_t f_error_is_set(const RawDBusError *e) { return e->name != NULL; }
static dbus_bool_t f_connected(void *c) { (void)c; return 1; }
static void f_conn_noop(void *c) { (void)c; }
static dbus_bool_t f_get_fd(void *c, int *fd) { (void)c; *fd = f_signal_pipe[0]; return 1; }
static void f_add_match(void *c, const char *rule, RawDBusError *e) { (void)c; (void)rule; (void)e; }
static dbus_bool_t f_read_write(void *c, int ms) { (void)c; (void)ms; return 1; }
static void *f_pop(void *c) {
    (void)c;
    pthread_mutex_lock(&f_mu);
    FakeMsg *m = NULL;
    if (f_n_signals > 0) {
        m = f_signals[0];
        for (int i = 1; i < f_n_signals; i++) f_signals[i - 1] = f_signals[i];
        f_signals[--f_n_signals] = NULL;
        char b;
        CHECK(read(f_signal_pipe[0], &b, 1) == 1);
    }
    pthread_mutex_unlock(&f_mu);
    return m;
}
static void f_push_signal(FakeMsg *sig) {
    pthread_mutex_lock(&f_mu);
    CHECK(f_n_signals < 8);
    f_signals[f_n_signals++] = sig;
    CHECK(write(f_signal_pipe[1], "x", 1) == 1);
    pthread_mutex_unlock(&f_mu);
}
static void *f_new_call(const char *dest, const char *path, const char *iface, const char *method) {
    (void)dest; (void)path; (void)iface;
    return fake_msg(method);
}
static int f_get_type(void *m) { return ((FakeMsg *)m)->is_signal ? RAW_DBUS_MESSAGE_TYPE_SIGNAL : 1; }
static dbus_bool_t f_is_signal(void *m, const char *iface, const char *name) {
    (void)iface;
    return strcmp(((FakeMsg *)m)->method, name) == 0;
}
static void f_iter_append(void *m, RawDBusIter *it) { ITER(it)->msg = m; }
static dbus_bool_t f_append(RawDBusIter *it, int type, const void *v) {
    FakeMsg *m = ITER(it)->msg;
    if (type == RAW_DBUS_TYPE_STRING) {
        CHECK(m->n_strings < 16);
        snprintf(m->strings[m->n_strings++], sizeof(m->strings[0]), "%s", *(const char *const *)v);
    } else if (type == RAW_DBUS_TYPE_UINT32) {
        CHECK(m->n_uints < 2);
        m->uints[m->n_uints++] = *(const uint32_t *)v;
    }
    return 1;
}
static dbus_bool_t f_open(RawDBusIter *it, int type, const char *sig, RawDBusIter *sub) {
    (void)type; (void)sig;
    ITER(sub)->msg = ITER(it)->msg;
    return 1;
}
static dbus_bool_t f_close(RawDBusIter *it, RawDBusIter *sub) { (void)it; (void)sub; return 1; }
static dbus_bool_t f_iter_init(void *m, RawDBusIter *it) {
    ITER(it)->msg = m;
    ITER(it)->in_array = false;
    ITER(it)->arg_idx = 0;
    return 1;
}
static int f_arg_type(RawDBusIter *it) {
    FakeMsg *m = ITER(it)->msg;
    if (ITER(it)->in_array) return m->read_at < m->n_strings ? RAW_DBUS_TYPE_STRING : 0;
    if (ITER(it)->arg_idx == 0) return m->n_uints > 0 ? RAW_DBUS_TYPE_UINT32 : RAW_DBUS_TYPE_ARRAY;
    if (ITER(it)->arg_idx == 1 && m->n_strings > 0) return RAW_DBUS_TYPE_STRING;
    return 0;
}
static void f_get_basic(RawDBusIter *it, void *out) {
    FakeMsg *m = ITER(it)->msg;
    if (ITER(it)->in_array) *(const char **)out = m->strings[m->read_at];
    else if (ITER(it)->arg_idx == 1) *(const char **)out = m->strings[0];
    else *(uint32_t *)out = m->uints[0];
}
static dbus_bool_t f_next(RawDBusIter *it) {
    if (ITER(it)->in_array) return ++ITER(it)->msg->read_at < ITER(it)->msg->n_strings;
    ITER(it)->arg_idx++;
    return f_arg_type(it) != 0;
}
static void f_recurse(RawDBusIter *it, RawDBusIter *sub) {
    ITER(sub)->msg = ITER(it)->msg;
    ITER(sub)->in_array = true;
}

static void *f_send(void *c, void *msg, int timeout_ms, RawDBusError *e) {
    (void)c;
    CHECK(timeout_ms > 0);
    FakeMsg *m = msg;
    FakeMsg *reply = NULL;
    pthread_mutex_lock(&f_mu);
    CHECK(f_n_sent < 128);
    f_sent[f_n_sent++] = *m;
    pthread_cond_broadcast(&f_cv);
    while (f_hold) pthread_cond_wait(&f_cv, &f_mu);
    if (strcmp(m->method, "GetCapabilities") == 0) {
        reply = fake_msg("reply");
        snprintf(reply->strings[reply->n_strings++], 256, "body");
        if (f_markup) snprintf(reply->strings[reply->n_strings++], 256, "body-markup");
    } else if (f_error != NULL) {
        e->name = f_error;
    } else {
        reply = fake_msg("reply");
        reply->uints[reply->n_uints++] = m->n_uints > 0 && m->uints[0] != 0 ? m->uints[0] : f_next_id++;
    }
    pthread_mutex_unlock(&f_mu);
    return reply;
}

static void use_fake_dbus(void) {
    CHECK(pipe(f_signal_pipe) == 0);
    g_dbus = (DBusApi){
        .tried = true, .ok = true, .dl = &g_dbus, .conn = &g_dbus,
        .error_init = f_error_init, .error_free = f_error_free, .error_is_set = f_error_is_set,
        .get_is_connected = f_connected, .conn_close = f_conn_noop, .conn_unref = f_conn_noop,
        .get_unix_fd = f_get_fd, .bus_add_match = f_add_match, .send_with_reply_and_block = f_send,
        .read_write = f_read_write, .pop_message = f_pop, .new_method_call = f_new_call,
        .msg_unref = f_msg_unref, .msg_get_type = f_get_type, .msg_is_signal = f_is_signal,
        .iter_init_append = f_iter_append, .iter_append_basic = f_append, .iter_open_container = f_open,
        .iter_close_container = f_close, .iter_init = f_iter_init, .iter_get_arg_type = f_arg_type,
        .iter_get_basic = f_get_basic, .iter_next = f_next, .iter_recurse = f_recurse,
    };
}

/* --- Helpers -------------------------------------------------------------- */

static void set_fake(const char *error, bool markup, bool hold) {
    pthread_mutex_lock(&f_mu);
    f_error = error;
    f_markup = markup;
    f_hold = hold;
    f_n_sent = 0;
    pthread_cond_broadcast(&f_cv);
    pthread_mutex_unlock(&f_mu);
}

/* The `nth` (from 0) call of `method`, once it was sent. */
static FakeMsg wait_sent(const char *method, int nth) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 10;
    pthread_mutex_lock(&f_mu);
    for (;;) {
        int seen = 0;
        for (int i = 0; i < f_n_sent; i++) {
            if (strcmp(f_sent[i].method, method) == 0 && seen++ == nth) {
                FakeMsg m = f_sent[i];
                pthread_mutex_unlock(&f_mu);
                return m;
            }
        }
        CHECK(pthread_cond_timedwait(&f_cv, &f_mu, &until) == 0);
    }
}

static int count_sent(const char *method) {
    int n = 0;
    pthread_mutex_lock(&f_mu);
    for (int i = 0; i < f_n_sent; i++) n += strcmp(f_sent[i].method, method) == 0;
    pthread_mutex_unlock(&f_mu);
    return n;
}

static int32_t notify(const char *title, const char *body, const char *id) {
    return blood_ui_desktop_notify(
        (const uint8_t *)title, strlen(title), (const uint8_t *)body, strlen(body), 0, NULL, 0,
        id != NULL, (const uint8_t *)id, id != NULL ? strlen(id) : 0
    );
}
static int32_t dismiss(const char *id) {
    return blood_ui_desktop_dismiss_notification((const uint8_t *)id, strlen(id));
}
static int32_t reveal(const char *path) {
    return blood_ui_desktop_reveal_file((const uint8_t *)path, strlen(path));
}

static char g_log[PATH_MAX];

static void write_script(const char *dir, const char *name) {
    char path[PATH_MAX];
    CHECK(snprintf(path, sizeof(path), "%s/%s", dir, name) < (int)sizeof(path));
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    /* One write, so that two scripts never mix their lines. */
    fprintf(f, "#!/bin/sh\nwhile read -r k v; do [ \"$k\" = SigBlk: ] && mask=$k$v; done < /proc/$$/status\n"
               "out=$(printf '[%%s]' \"$@\")\nprintf '%s %%s %%s\\n' \"$mask\" \"$out\" >> \"$FAKE_LOG\"\n", name);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, 0700) == 0);
}

static void read_log(char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(g_log, "r");
    if (f == NULL) return;
    size_t n = fread(out, 1, cap - 1, f);
    out[n] = '\0';
    fclose(f);
}

static int log_lines(void) {
    char buf[8192];
    read_log(buf, sizeof(buf));
    int n = 0;
    for (char *p = buf; *p != '\0'; p++) n += *p == '\n';
    return n;
}

static void wait_log_lines(int n) {
    for (int i = 0; i < 1000 && log_lines() < n; i++) usleep(10000);
    CHECK(log_lines() == n);
}

/* --- Tests ---------------------------------------------------------------- */

static void check_escape(const char *in, bool for_notify_send, const char *want) {
    char *got = escape_markup(in, for_notify_send);
    CHECK(got != NULL && strcmp(got, want) == 0);
    free(got);
}

static void test_escape_markup(void) {
    check_escape("", false, "");
    check_escape("plain \"text\" caf\xc3\xa9 \\n", false, "plain \"text\" caf\xc3\xa9 \\n");
    check_escape("<a href=\"https://evil.example\">x</a> if x<y && z", false,
                 "&lt;a href=\"https://evil.example\"&gt;x&lt;/a&gt; if x&lt;y &amp;&amp; z");
    check_escape("&lt;", false, "&amp;lt;");
    check_escape("\\074b\\076 <", true, "\\\\074b\\\\076 &lt;");
}

static void test_error_kinds(void) {
    CHECK(dbus_error_means_unavailable("org.freedesktop.DBus.Error.ServiceUnknown"));
    CHECK(dbus_error_means_unavailable("org.freedesktop.DBus.Error.UnknownMethod"));
    CHECK(dbus_error_means_unavailable("org.freedesktop.DBus.Error.Spawn.ExecFailed"));
    CHECK(!dbus_error_means_unavailable("org.freedesktop.DBus.Error.NoReply"));
    CHECK(!dbus_error_means_unavailable("org.freedesktop.DBus.Error.Timeout"));
    CHECK(!dbus_error_means_unavailable("org.freedesktop.DBus.Error.TimedOut"));
    CHECK(!dbus_error_means_unavailable("org.freedesktop.DBus.Error.Disconnected"));
    CHECK(!dbus_error_means_unavailable("org.freedesktop.Notifications.Error.ExcessNotificationGeneration"));
    CHECK(!dbus_error_means_unavailable(NULL));
}

static Job *test_job(JobKind kind, const char *id, const char *text) {
    return job_new(kind, id != NULL ? strdup(id) : NULL, strdup(text), NULL);
}

/* Runs before the worker starts, so the queue can be looked at. */
static void test_queue(void) {
    int wait = 0;
    for (int i = 0; i < 1000; i++) {
        char id[16];
        snprintf(id, sizeof(id), "id-%d", i);
        jobs_push_locked(test_job(JOB_POST, id, id));
        jobs_push_locked(test_job(JOB_DISMISS, id, "other-kind"));
        jobs_push_locked(test_job(JOB_POST, id, id));
        jobs_push_locked(test_job(JOB_REVEAL, NULL, id));
    }
    CHECK(g_jobs[JOB_POST].len == 32 && g_jobs[JOB_DISMISS].len == 64 && g_jobs[JOB_REVEAL].len == 8);
    CHECK(strcmp(g_jobs[JOB_POST].head->text, "id-968") == 0);

    /* The same identifier replaces the waiting post in place, and a dismissal drops it. */
    jobs_push_locked(test_job(JOB_POST, "id-968", "newer"));
    CHECK(g_jobs[JOB_POST].len == 32 && strcmp(g_jobs[JOB_POST].head->text, "newer") == 0);
    jobs_push_locked(test_job(JOB_DISMISS, "id-968", ""));
    CHECK(g_jobs[JOB_POST].len == 31 && strcmp(g_jobs[JOB_POST].head->text, "id-969") == 0);

    /* Reveals, then dismissals, then posts: a burst of them, then one an interval. */
    for (int i = 0; i < 8 + 64 + NOTIF_BURST; i++) {
        Job *job = jobs_take_locked(1000, &wait);
        CHECK(job != NULL && job->kind == (i < 8 ? JOB_REVEAL : i < 72 ? JOB_DISMISS : JOB_POST));
        job_free(job);
    }
    CHECK(jobs_take_locked(1000, &wait) == NULL && wait == NOTIF_INTERVAL_MS);
    CHECK(jobs_take_locked(1100, &wait) == NULL && wait == NOTIF_INTERVAL_MS - 100);
    Job *next = jobs_take_locked(1000 + NOTIF_INTERVAL_MS, &wait);
    CHECK(next != NULL);
    job_free(next);
    CHECK(jobs_take_locked(1000 + NOTIF_INTERVAL_MS, &wait) == NULL && wait == NOTIF_INTERVAL_MS);

    for (int kind = 0; kind < JOB_KINDS; kind++) {
        for (Job *job; (job = list_pop(&g_jobs[kind])) != NULL;) job_free(job);
        CHECK(g_jobs[kind].head == NULL && g_jobs[kind].len == 0);
    }
    CHECK(jobs_take_locked(5000, &wait) == NULL && wait == -1);
    g_post_full_at_ms = 0;
}

static void test_flood_does_not_block(void) {
    uint64_t token = 1, len = 1;
    set_fake(NULL, true, true);
    CHECK(notify("t", "first", "flood") == BLOOD_DESKTOP_OK);
    (void)wait_sent("Notify", 0);
    /* The service now sits on the first call. Were any of these waiting for it, the test would hang. */
    for (int i = 0; i < 1000; i++) {
        char body[16];
        snprintf(body, sizeof(body), "n%d", i);
        CHECK(notify("t", body, "flood") == BLOOD_DESKTOP_OK);
        CHECK(blood_ui_desktop_poll_notification_click(&token, &len) == BLOOD_DESKTOP_OK && token == 0);
    }
    CHECK(dismiss("unknown") == BLOOD_DESKTOP_OK);
    CHECK(reveal(g_log) == BLOOD_DESKTOP_ERR_FAILED); /* Not there yet: still told at once. */
    CHECK(count_sent("Notify") == 1);
    pthread_mutex_lock(&f_mu);
    f_hold = false;
    pthread_cond_broadcast(&f_cv);
    pthread_mutex_unlock(&f_mu);
    FakeMsg last = wait_sent("Notify", 1);
    CHECK(strcmp(last.strings[3], "n999") == 0);
    CHECK(last.uints[0] == 7); /* Updates the first one instead of adding another. */
    usleep(2 * NOTIF_INTERVAL_MS * 1000);
    CHECK(count_sent("Notify") == 2);
}

static void test_click_and_dismiss(void) {
    set_fake(NULL, true, false);
    FakeMsg *sig = fake_msg("ActionInvoked");
    sig->is_signal = true;
    sig->uints[sig->n_uints++] = 7;
    f_push_signal(sig);
    uint64_t token = 0, len = 0;
    for (int i = 0; i < 1000 && token == 0; i++) {
        CHECK(blood_ui_desktop_poll_notification_click(&token, &len) == BLOOD_DESKTOP_OK);
        usleep(10000);
    }
    uint8_t buf[16];
    CHECK(len == 5 && blood_ui_desktop_result_copy(token, buf, sizeof(buf)) == 5 && memcmp(buf, "flood", 5) == 0);
    blood_ui_desktop_result_free(token);

    CHECK(dismiss("flood") == BLOOD_DESKTOP_OK);
    CHECK(wait_sent("CloseNotification", 0).uints[0] == 7);
}

static void test_body_markup(void) {
    set_fake(NULL, true, false);
    CHECK(notify("a < b", "<b>x</b> & y", "m1") == BLOOD_DESKTOP_OK);
    FakeMsg m = wait_sent("Notify", 0);
    CHECK(strcmp(m.strings[2], "a < b") == 0);
    CHECK(strcmp(m.strings[3], "&lt;b&gt;x&lt;/b&gt; &amp; y") == 0);
    set_fake(NULL, false, false);
    CHECK(notify("t", "<b>x</b> & y", "m2") == BLOOD_DESKTOP_OK);
    CHECK(strcmp(wait_sent("Notify", 0).strings[3], "<b>x</b> & y") == 0);
}

static void test_fallbacks(const char *dir) {
    char file[PATH_MAX], want[PATH_MAX + 64], got[8192];
    CHECK(snprintf(file, sizeof(file), "%s/notify-send", dir) < (int)sizeof(file));

    set_fake("org.freedesktop.DBus.Error.NoReply", true, false);
    CHECK(notify("t", "slow", "s1") == BLOOD_DESKTOP_OK);
    CHECK(reveal(file) == BLOOD_DESKTOP_OK);
    (void)wait_sent("Notify", 0);
    (void)wait_sent("ShowItems", 0);
    usleep(300000);
    CHECK(log_lines() == 0 && count_sent("Notify") == 1 && count_sent("ShowItems") == 1);

    set_fake("org.freedesktop.DBus.Error.ServiceUnknown", true, false);
    CHECK(notify("-t", "<b> \\074", "s2") == BLOOD_DESKTOP_OK);
    wait_log_lines(1);
    CHECK(reveal(file) == BLOOD_DESKTOP_OK);
    wait_log_lines(2);
    usleep(300000);
    CHECK(log_lines() == 2);
    read_log(got, sizeof(got));
    /* The children must not inherit the worker's blocked signals. */
    snprintf(want, sizeof(want),
             "notify-send SigBlk:0000000000000000 [-a][Bloodterm][-i][bloodterm][--][-t][&lt;b&gt; \\\\074]\n"
             "xdg-open SigBlk:0000000000000000 [%s]\n", dir);
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "got:\n%swant:\n%s", got, want);
        exit(1);
    }
}

/* --- Fake Wayland & XCB for window maximize, activate, and position ------- */

#include <stdarg.h>

typedef struct {
    const char *cls;
    uint32_t ver;
    void (**impl)(void);
    void *data;
    void *queue;
    bool destroyed;
} FakeWlProxy;

static const RawWlInterface fw_reg_iface = { "wl_registry", 1, 0, NULL, 0, NULL };
static const RawWlInterface fw_surf_iface = { "wl_surface", 4, 0, NULL, 0, NULL };
static const RawWlInterface fw_seat_iface = { "wl_seat", 5, 0, NULL, 0, NULL };

static FakeWlProxy fw_proxies[32];
static int fw_n_proxies = 0;
static int fw_dpy_seq = 0;
static int fw_flush_count = 0;
static int fw_queue_destroy_count = 0;
static int fw_act_destroy_count = 0;
static int fw_set_max_count = 0;
static int fw_unset_max_count = 0;
static int fw_activate_count = 0;
static char fw_last_activate_token[128];
static void *fw_last_activate_surface = NULL;
static uint32_t fw_last_mint_serial = 0;
static void *fw_last_mint_seat = NULL;
static void *fw_last_mint_surface = NULL;
static bool fw_has_activation_global = true;
static const char *fw_minted_token = "minted-wl-tok";
static FakeWlProxy *fw_pending_reg = NULL;
static FakeWlProxy *fw_pending_tok = NULL;

static FakeWlProxy *fw_alloc(const char *cls, uint32_t ver) {
    CHECK(fw_n_proxies < 32);
    FakeWlProxy *p = &fw_proxies[fw_n_proxies++];
    memset(p, 0, sizeof(*p));
    p->cls = cls;
    p->ver = ver;
    return p;
}

static void *fw_connect(const char *name) {
    (void)name;
    return (void *)(uintptr_t)(0x1000u + (uintptr_t)(++fw_dpy_seq));
}
static void fw_disconnect(void *dpy) { (void)dpy; }
static void *fw_create_queue(void *dpy) { (void)dpy; return fw_alloc("wl_event_queue", 1u); }
static void fw_queue_destroy(void *q) {
    FakeWlProxy *p = (FakeWlProxy *)q;
    p->destroyed = true;
    fw_queue_destroy_count++;
}
static int fw_flush(void *dpy) { (void)dpy; fw_flush_count++; return 0; }
static int fw_get_error(void *dpy) { (void)dpy; return 0; }
static int fw_add_listener(void *proxy, void (**impl)(void), void *data) {
    FakeWlProxy *p = (FakeWlProxy *)proxy;
    p->impl = impl;
    p->data = data;
    return 0;
}
static void *fw_create_wrapper(void *proxy) { (void)proxy; return fw_alloc("wrapper", 1u); }
static void fw_wrapper_destroy(void *wrap) { ((FakeWlProxy *)wrap)->destroyed = true; }
static void fw_set_queue(void *proxy, void *q) { ((FakeWlProxy *)proxy)->queue = q; }
static void fw_destroy(void *proxy) { ((FakeWlProxy *)proxy)->destroyed = true; }
static const char *fw_get_class(void *proxy) { return ((FakeWlProxy *)proxy)->cls; }
static uint32_t fw_get_version(void *proxy) { return ((FakeWlProxy *)proxy)->ver; }

static void *fw_marshal_flags(
    void *proxy, uint32_t opcode, const RawWlInterface *iface, uint32_t version, uint32_t flags, ...
) {
    (void)version;
    FakeWlProxy *p = (FakeWlProxy *)proxy;
    va_list ap;
    va_start(ap, flags);
    void *ret = NULL;
    if (strcmp(p->cls, "wrapper") == 0 && opcode == RAW_WL_DISPLAY_GET_REGISTRY && iface == &fw_reg_iface) {
        FakeWlProxy *r = fw_alloc("wl_registry", 1u);
        fw_pending_reg = r;
        ret = r;
    } else if (strcmp(p->cls, "wrapper") == 0 && opcode == RAW_XDG_ACTIVATION_GET_TOKEN) {
        FakeWlProxy *t = fw_alloc("xdg_activation_token_v1", 1u);
        fw_pending_tok = t;
        ret = t;
    } else if (strcmp(p->cls, "wl_registry") == 0 && opcode == RAW_WL_REGISTRY_BIND) {
        (void)va_arg(ap, uint32_t);
        const char *name = va_arg(ap, const char *);
        (void)va_arg(ap, uint32_t);
        (void)va_arg(ap, void *);
        ret = fw_alloc(name, 1u);
    } else if (strcmp(p->cls, "xdg_toplevel") == 0) {
        if (opcode == RAW_XDG_TOPLEVEL_SET_MAXIMIZED) fw_set_max_count++;
        else if (opcode == RAW_XDG_TOPLEVEL_UNSET_MAXIMIZED) fw_unset_max_count++;
    } else if (strcmp(p->cls, "xdg_activation_v1") == 0) {
        if (opcode == RAW_XDG_ACTIVATION_ACTIVATE) {
            const char *tok = va_arg(ap, const char *);
            void *surf = va_arg(ap, void *);
            snprintf(fw_last_activate_token, sizeof(fw_last_activate_token), "%s", tok != NULL ? tok : "");
            fw_last_activate_surface = surf;
            fw_activate_count++;
        } else if (opcode == RAW_XDG_ACTIVATION_DESTROY) {
            p->destroyed = true;
            fw_act_destroy_count++;
        }
    } else if (strcmp(p->cls, "xdg_activation_token_v1") == 0) {
        if (opcode == RAW_XDG_ACT_TOKEN_SET_SERIAL) {
            fw_last_mint_serial = va_arg(ap, uint32_t);
            fw_last_mint_seat = va_arg(ap, void *);
        } else if (opcode == RAW_XDG_ACT_TOKEN_SET_APP_ID) {
            (void)va_arg(ap, const char *);
        } else if (opcode == RAW_XDG_ACT_TOKEN_SET_SURFACE) {
            fw_last_mint_surface = va_arg(ap, void *);
        } else if (opcode == RAW_XDG_ACT_TOKEN_DESTROY) {
            p->destroyed = true;
        }
    }
    va_end(ap);
    return ret;
}

static int fw_roundtrip_queue(void *dpy, void *queue) {
    (void)dpy; (void)queue;
    if (fw_pending_reg != NULL) {
        FakeWlProxy *r = fw_pending_reg;
        fw_pending_reg = NULL;
        if (fw_has_activation_global && r->impl != NULL) {
            typedef void (*GlobalFn)(void *, void *, uint32_t, const char *, uint32_t);
            ((GlobalFn)r->impl[0])(r->data, r, 42u, "xdg_activation_v1", 1u);
        }
    }
    if (fw_pending_tok != NULL) {
        FakeWlProxy *t = fw_pending_tok;
        fw_pending_tok = NULL;
        if (fw_minted_token != NULL && t->impl != NULL) {
            typedef void (*DoneFn)(void *, void *, const char *);
            ((DoneFn)t->impl[0])(t->data, t, fw_minted_token);
        }
    }
    return 0;
}

static void use_fake_wayland(void) {
    fw_n_proxies = 0;
    fw_dpy_seq = 0;
    fw_flush_count = 0;
    fw_queue_destroy_count = 0;
    fw_act_destroy_count = 0;
    fw_set_max_count = 0;
    fw_unset_max_count = 0;
    fw_activate_count = 0;
    fw_last_activate_token[0] = '\0';
    fw_last_activate_surface = NULL;
    fw_last_mint_serial = 0;
    fw_last_mint_seat = NULL;
    fw_last_mint_surface = NULL;
    fw_has_activation_global = true;
    fw_pending_reg = NULL;
    fw_pending_tok = NULL;
    memset(g_wins, 0, sizeof(g_wins));
    g_wl = (WlApi){
        .tried = true, .ok = true, .dl = &g_wl,
        .display_connect = fw_connect, .display_disconnect = fw_disconnect,
        .display_create_queue = fw_create_queue, .display_roundtrip_queue = fw_roundtrip_queue,
        .display_flush = fw_flush, .display_get_error = fw_get_error,
        .event_queue_destroy = fw_queue_destroy, .proxy_add_listener = fw_add_listener,
        .proxy_create_wrapper = fw_create_wrapper, .proxy_wrapper_destroy = fw_wrapper_destroy,
        .proxy_set_queue = fw_set_queue, .proxy_destroy = fw_destroy,
        .proxy_get_class = fw_get_class, .proxy_get_version = fw_get_version,
        .proxy_marshal_flags = fw_marshal_flags,
        .registry_iface = &fw_reg_iface, .surface_iface = &fw_surf_iface, .seat_iface = &fw_seat_iface,
    };
    wl_init_interfaces_locked();
}

static int fw_orig_configure_calls = 0;
static void fw_orig_top_configure(void *d, void *t, int32_t w, int32_t h, RawWlArray *st) {
    (void)d; (void)t; (void)w; (void)h; (void)st;
    fw_orig_configure_calls++;
}
static void fw_orig_top_close(void *d, void *t) { (void)d; (void)t; }
static void (*fw_orig_top_l[4])(void) = {
    (void (*)(void))fw_orig_top_configure, (void (*)(void))fw_orig_top_close, NULL, NULL,
};
static void fw_orig_noop(void) {}
static void (*fw_orig_kbd_l[6])(void) = { fw_orig_noop, fw_orig_noop, fw_orig_noop, fw_orig_noop, fw_orig_noop, fw_orig_noop };

static void test_wayland_maximize_and_activation(void) {
    use_fake_wayland();

    /* Window 1: open, adopt, toggle maximize based on compositor configure states. */
    int shell1_tag = 1;
    void *dpy1 = wl_display_connect(NULL);
    FakeWlProxy *seat1 = fw_alloc("wl_seat", 5u);
    FakeWlProxy *surf1 = fw_alloc("wl_surface", 4u);
    FakeWlProxy *kbd1 = fw_alloc("wl_keyboard", 5u);
    FakeWlProxy *top1 = fw_alloc("xdg_toplevel", 2u);
    CHECK(wl_proxy_add_listener(seat1, fw_orig_kbd_l, &shell1_tag) == 0);
    CHECK(wl_proxy_add_listener(surf1, fw_orig_kbd_l, &shell1_tag) == 0);
    CHECK(wl_proxy_add_listener(kbd1, fw_orig_kbd_l, &shell1_tag) == 0);
    CHECK(wl_proxy_add_listener(top1, fw_orig_top_l, &shell1_tag) == 0);

    uint64_t h1 = blood_ui_desktop_adopt_window();
    CHECK(h1 != 0 && blood_ui_desktop_adopt_window() == 0);

    /* Initially unmaximized -> set_maximized. */
    blood_ui_desktop_window_maximize(h1);
    CHECK(fw_set_max_count == 1 && fw_unset_max_count == 0 && fw_flush_count == 1);

    /* Compositor sends configure with MAXIMIZED -> original listener still fires, next toggle unmaximizes. */
    uint32_t max_states[2] = { RAW_XDG_TOPLEVEL_STATE_MAXIMIZED, RAW_XDG_TOPLEVEL_STATE_ACTIVATED };
    RawWlArray arr_max = { .size = sizeof(max_states), .alloc = sizeof(max_states), .data = max_states };
    ((WlTopConfigureFn)top1->impl[0])(top1->data, top1, 1920, 1080, &arr_max);
    CHECK(fw_orig_configure_calls == 1);
    blood_ui_desktop_window_maximize(h1);
    CHECK(fw_set_max_count == 1 && fw_unset_max_count == 1);

    /* Compositor restores (empty states) -> next toggle maximizes again. */
    RawWlArray arr_empty = { .size = 0, .alloc = 0, .data = NULL };
    ((WlTopConfigureFn)top1->impl[0])(top1->data, top1, 800, 600, &arr_empty);
    blood_ui_desktop_window_maximize(h1);
    CHECK(fw_set_max_count == 2 && fw_unset_max_count == 1);

    /* Activate with no D-Bus token and no focused window does nothing. */
    blood_ui_desktop_window_activate(h1);
    CHECK(fw_activate_count == 0);

    /* D-Bus ActivationToken + ActionInvoked activates h1 with the daemon's token. */
    set_fake(NULL, true, false);
    CHECK(notify("Build", "Done", "win1:pane2:agent") == BLOOD_DESKTOP_OK);
    (void)wait_sent("Notify", 0);
    uint32_t assigned_id = f_next_id - 1u;

    FakeMsg *tok_sig = fake_msg("ActivationToken");
    tok_sig->is_signal = true;
    tok_sig->uints[tok_sig->n_uints++] = assigned_id;
    snprintf(tok_sig->strings[tok_sig->n_strings++], 256, "dbus-xdg-token-123");
    f_push_signal(tok_sig);

    FakeMsg *act_sig = fake_msg("ActionInvoked");
    act_sig->is_signal = true;
    act_sig->uints[act_sig->n_uints++] = assigned_id;
    f_push_signal(act_sig);

    uint64_t rtok = 0, rlen = 0;
    for (int i = 0; i < 1000 && rtok == 0; i++) {
        CHECK(blood_ui_desktop_poll_notification_click(&rtok, &rlen) == BLOOD_DESKTOP_OK);
        usleep(5000);
    }
    CHECK(rtok != 0 && rlen == strlen("win1:pane2:agent"));
    blood_ui_desktop_result_free(rtok);

    blood_ui_desktop_window_activate(h1);
    CHECK(fw_activate_count == 1);
    CHECK(strcmp(fw_last_activate_token, "dbus-xdg-token-123") == 0);
    CHECK(fw_last_activate_surface == surf1);

    /* Token is single-use: a second activate without a token or focused window does nothing. */
    blood_ui_desktop_window_activate(h1);
    CHECK(fw_activate_count == 1);

    /* Unused token is cleared on the next empty poll so it cannot leak to a later activation. */
    FakeMsg *tok_sig2 = fake_msg("ActivationToken");
    tok_sig2->is_signal = true;
    tok_sig2->uints[tok_sig2->n_uints++] = assigned_id;
    snprintf(tok_sig2->strings[tok_sig2->n_strings++], 256, "stale-token");
    f_push_signal(tok_sig2);
    FakeMsg *act_sig2 = fake_msg("ActionInvoked");
    act_sig2->is_signal = true;
    act_sig2->uints[act_sig2->n_uints++] = assigned_id;
    f_push_signal(act_sig2);
    rtok = 0;
    for (int i = 0; i < 1000 && rtok == 0; i++) {
        CHECK(blood_ui_desktop_poll_notification_click(&rtok, &rlen) == BLOOD_DESKTOP_OK);
        usleep(5000);
    }
    CHECK(rtok != 0);
    blood_ui_desktop_result_free(rtok);
    /* Next empty poll clears the unused token. */
    CHECK(blood_ui_desktop_poll_notification_click(&rtok, &rlen) == BLOOD_DESKTOP_OK && rtok == 0);
    blood_ui_desktop_window_activate(h1);
    CHECK(fw_activate_count == 1);

    /* Window 2: when Window 1 has keyboard focus + serial, activating Window 2 mints a token. */
    int shell2_tag = 2;
    void *dpy2 = wl_display_connect(NULL);
    FakeWlProxy *surf2 = fw_alloc("wl_surface", 4u);
    FakeWlProxy *top2 = fw_alloc("xdg_toplevel", 2u);
    CHECK(wl_proxy_add_listener(surf2, fw_orig_kbd_l, &shell2_tag) == 0);
    CHECK(wl_proxy_add_listener(top2, fw_orig_top_l, &shell2_tag) == 0);
    uint64_t h2 = blood_ui_desktop_adopt_window();
    CHECK(h2 != 0 && h2 != h1);

    ((WlKbdEnterFn)kbd1->impl[1])(kbd1->data, kbd1, 77u, surf1, &arr_empty);
    ((WlKbdKeyFn)kbd1->impl[3])(kbd1->data, kbd1, 88u, 1000u, 36u, 1u);
    blood_ui_desktop_window_activate(h2);
    CHECK(fw_activate_count == 2);
    CHECK(fw_last_mint_serial == 88u && fw_last_mint_seat == seat1 && fw_last_mint_surface == surf1);
    CHECK(strcmp(fw_last_activate_token, "minted-wl-tok") == 0);
    CHECK(fw_last_activate_surface == surf2);

    /* Closing windows cleans up activation proxy & queue and invalidates stale handles. */
    wl_display_disconnect(dpy1);
    wl_display_disconnect(dpy2);
    CHECK(fw_act_destroy_count == 2 && fw_queue_destroy_count == 2);
    blood_ui_desktop_window_maximize(h1);
    blood_ui_desktop_window_activate(h2);
    CHECK(fw_set_max_count == 2 && fw_unset_max_count == 1 && fw_activate_count == 2);
}

/* --- Fake XCB ------------------------------------------------------------- */

static uint32_t fx_atoms_state[4];
static uint32_t fx_n_state_atoms = 0;
static uint32_t fx_hints[18];
static bool fx_has_hints = false;
static RawXcbClientMessage fx_last_cm;
static int fx_send_count = 0;
static uint32_t fx_cfg_x = 0, fx_cfg_y = 0;
static int fx_cfg_count = 0;
static RawXcbScreen fx_screen = { .root = 100u, .width_in_pixels = 1920u, .height_in_pixels = 1080u };

enum {
    FX_ATOM_NET_STATE = 201u,
    FX_ATOM_MAX_V = 202u,
    FX_ATOM_MAX_H = 203u,
    FX_ATOM_NET_ACTIVE = 204u,
};

static RawXcbCookie fx_create_win(
    void *c, uint8_t d, uint32_t w, uint32_t p, int16_t x, int16_t y,
    uint16_t ww, uint16_t hh, uint16_t bw, uint16_t cl, uint32_t v, uint32_t vm, const void *vl
) {
    (void)c; (void)d; (void)w; (void)p; (void)x; (void)y; (void)ww; (void)hh;
    (void)bw; (void)cl; (void)v; (void)vm; (void)vl;
    return (RawXcbCookie){ .sequence = 1u };
}
static RawXcbCookie fx_destroy_win(void *c, uint32_t w) { (void)c; (void)w; return (RawXcbCookie){1u}; }
static void fx_disconnect(void *c) { (void)c; }
static int fx_has_err(void *c) { (void)c; return 0; }
static int fx_flush(void *c) { (void)c; return 1; }
static const void *fx_get_setup(void *c) { (void)c; return &fx_screen; }
static RawXcbScreenIter fx_roots_iter(const void *s) { (void)s; return (RawXcbScreenIter){ .data = &fx_screen, .rem = 1, .index = 0 }; }
static void fx_screen_next(RawXcbScreenIter *it) { it->rem = 0; it->data = NULL; }
static RawXcbCookie fx_intern_atom(void *c, uint8_t only, uint16_t len, const char *name) {
    (void)c; (void)only; (void)len;
    if (strcmp(name, "_NET_WM_STATE") == 0) return (RawXcbCookie){ FX_ATOM_NET_STATE };
    if (strcmp(name, "_NET_WM_STATE_MAXIMIZED_VERT") == 0) return (RawXcbCookie){ FX_ATOM_MAX_V };
    if (strcmp(name, "_NET_WM_STATE_MAXIMIZED_HORZ") == 0) return (RawXcbCookie){ FX_ATOM_MAX_H };
    if (strcmp(name, "_NET_ACTIVE_WINDOW") == 0) return (RawXcbCookie){ FX_ATOM_NET_ACTIVE };
    return (RawXcbCookie){ 0u };
}
static RawXcbInternAtomReply *fx_intern_reply(void *c, RawXcbCookie ck, void **err) {
    (void)c; (void)err;
    RawXcbInternAtomReply *r = calloc(1, sizeof(*r));
    CHECK(r != NULL);
    r->atom = ck.sequence;
    return r;
}
static RawXcbCookie fx_get_prop(void *c, uint8_t del, uint32_t w, uint32_t prop, uint32_t type, uint32_t off, uint32_t len) {
    (void)c; (void)del; (void)w; (void)type; (void)off; (void)len;
    return (RawXcbCookie){ prop };
}
static RawXcbGetPropertyReply *fx_get_prop_reply(void *c, RawXcbCookie ck, void **err) {
    (void)c; (void)err;
    RawXcbGetPropertyReply *r = calloc(1, sizeof(*r));
    CHECK(r != NULL);
    if (ck.sequence == FX_ATOM_NET_STATE) {
        r->type = RAW_XCB_ATOM_ATOM;
        r->format = 32u;
        r->value_len = fx_n_state_atoms;
    } else if (ck.sequence == RAW_XCB_ATOM_WM_NORMAL_HINTS && fx_has_hints) {
        r->type = RAW_XCB_ATOM_WM_SIZE_HINTS;
        r->format = 32u;
        r->value_len = 18u;
    }
    return r;
}
static void *fx_get_prop_val(const RawXcbGetPropertyReply *r) {
    if (r->type == RAW_XCB_ATOM_ATOM) return fx_atoms_state;
    if (r->type == RAW_XCB_ATOM_WM_SIZE_HINTS) return fx_hints;
    return NULL;
}
static int fx_get_prop_len(const RawXcbGetPropertyReply *r) { return (int)(r->value_len * 4u); }
static RawXcbCookie fx_get_geom(void *c, uint32_t d) { (void)c; (void)d; return (RawXcbCookie){1u}; }
static RawXcbGetGeometryReply *fx_get_geom_reply(void *c, RawXcbCookie ck, void **err) {
    (void)c; (void)ck; (void)err;
    RawXcbGetGeometryReply *r = calloc(1, sizeof(*r));
    CHECK(r != NULL);
    r->width = 800u;
    r->height = 600u;
    return r;
}
static RawXcbCookie fx_configure(void *c, uint32_t w, uint16_t mask, const void *vals) {
    (void)c; (void)w;
    CHECK(mask == (RAW_XCB_CONFIG_WINDOW_X | RAW_XCB_CONFIG_WINDOW_Y));
    const uint32_t *v = (const uint32_t *)vals;
    fx_cfg_x = v[0];
    fx_cfg_y = v[1];
    fx_cfg_count++;
    return (RawXcbCookie){1u};
}
static RawXcbCookie fx_change_prop(void *c, uint8_t m, uint32_t w, uint32_t p, uint32_t t, uint8_t fmt, uint32_t len, const void *data) {
    (void)c; (void)m; (void)w; (void)t; (void)fmt;
    if (p == RAW_XCB_ATOM_WM_NORMAL_HINTS && len == 18u) {
        memcpy(fx_hints, data, sizeof(fx_hints));
        fx_has_hints = true;
    }
    return (RawXcbCookie){1u};
}
static RawXcbCookie fx_send_event(void *c, uint8_t prop, uint32_t dest, uint32_t mask, const char *ev) {
    (void)c; (void)prop;
    CHECK(dest == 100u);
    CHECK(mask == (RAW_XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | RAW_XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY));
    memcpy(&fx_last_cm, ev, sizeof(fx_last_cm));
    fx_send_count++;
    return (RawXcbCookie){1u};
}

static void use_fake_xcb(void) {
    fx_n_state_atoms = 0;
    memset(fx_hints, 0, sizeof(fx_hints));
    fx_hints[0] = (1u << 4); /* PMinSize */
    fx_hints[5] = 280u;
    fx_hints[6] = 160u;
    fx_has_hints = true;
    fx_send_count = 0;
    fx_cfg_count = 0;
    memset(&fx_last_cm, 0, sizeof(fx_last_cm));
    memset(g_wins, 0, sizeof(g_wins));
    g_xcb = (XcbApi){
        .tried = true, .ok = true, .dl = &g_xcb,
        .create_window_aux_checked = fx_create_win, .destroy_window = fx_destroy_win,
        .disconnect = fx_disconnect, .connection_has_error = fx_has_err, .flush = fx_flush,
        .get_setup = fx_get_setup, .setup_roots_iterator = fx_roots_iter, .screen_next = fx_screen_next,
        .intern_atom = fx_intern_atom, .intern_atom_reply = fx_intern_reply,
        .get_property = fx_get_prop, .get_property_reply = fx_get_prop_reply,
        .get_property_value = fx_get_prop_val, .get_property_value_length = fx_get_prop_len,
        .get_geometry = fx_get_geom, .get_geometry_reply = fx_get_geom_reply,
        .configure_window = fx_configure, .change_property = fx_change_prop, .send_event = fx_send_event,
    };
}

static void test_x11_maximize_activate_position(void) {
    use_fake_xcb();
    void *conn = (void *)(uintptr_t)0x2000u;
    (void)xcb_create_window_aux_checked(conn, 24u, 777u, 100u, 0, 0, 800u, 600u, 0u, 1u, 0u, 0u, NULL);
    uint64_t h = blood_ui_desktop_adopt_window();
    CHECK(h != 0 && blood_ui_desktop_adopt_window() == 0);

    /* Maximize when not maximized -> _NET_WM_STATE_ADD (1). */
    blood_ui_desktop_window_maximize(h);
    CHECK(fx_send_count == 1 && fx_last_cm.window == 777u && fx_last_cm.type == FX_ATOM_NET_STATE);
    CHECK(fx_last_cm.data32[0] == 1u && fx_last_cm.data32[1] == FX_ATOM_MAX_V && fx_last_cm.data32[2] == FX_ATOM_MAX_H);

    /* Maximize when already maximized -> _NET_WM_STATE_REMOVE (0). */
    fx_atoms_state[0] = FX_ATOM_MAX_V;
    fx_atoms_state[1] = FX_ATOM_MAX_H;
    fx_n_state_atoms = 2u;
    blood_ui_desktop_window_maximize(h);
    CHECK(fx_send_count == 2 && fx_last_cm.data32[0] == 0u);

    /* Activate -> _NET_ACTIVE_WINDOW. */
    blood_ui_desktop_window_activate(h);
    CHECK(fx_send_count == 3 && fx_last_cm.window == 777u && fx_last_cm.type == FX_ATOM_NET_ACTIVE && fx_last_cm.data32[0] == 1u);

    /* Position clamps to screen (1920-800=1120, 1080-600=480) and preserves PMinSize. */
    blood_ui_desktop_window_position(h, 5000, -40);
    CHECK(fx_cfg_count == 1 && fx_cfg_x == 1120u && fx_cfg_y == 0u);
    CHECK((fx_hints[0] & ((1u << 0) | (1u << 4) | (1u << 9))) == ((1u << 0) | (1u << 4) | (1u << 9)));
    CHECK(fx_hints[1] == 1120u && fx_hints[2] == 0u);
    CHECK(fx_hints[5] == 280u && fx_hints[6] == 160u && fx_hints[17] == RAW_XCB_GRAVITY_STATIC);

    /* Destroy invalidates stale handle. */
    (void)xcb_destroy_window(conn, 777u);
    blood_ui_desktop_window_activate(h);
    CHECK(fx_send_count == 3);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    char path[PATH_MAX + 64];
    CHECK(snprintf(g_log, sizeof(g_log), "%s/log", argv[1]) < (int)sizeof(g_log));
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", argv[1]);
    write_script(argv[1], "notify-send");
    write_script(argv[1], "xdg-open");
    setenv("PATH", path, 1);
    setenv("FAKE_LOG", g_log, 1);
    setenv("DISPLAY", ":fake", 1);

    use_fake_dbus();
    test_escape_markup();
    test_error_kinds();
    test_queue();
    test_flood_does_not_block();
    test_click_and_dismiss();
    test_body_markup();
    test_fallbacks(argv[1]);
    test_wayland_maximize_and_activation();
    test_x11_maximize_activate_position();
    CHECK(__atomic_load_n(&f_live_msgs, __ATOMIC_SEQ_CST) == 0);
    puts("desktop_linux_tests=ok");
    return 0;
}
