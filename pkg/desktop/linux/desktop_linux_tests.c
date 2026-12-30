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

typedef struct { FakeMsg *msg; bool in_array; } FakeIter;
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
static FakeMsg *f_signal = NULL;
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
    FakeMsg *m = f_signal;
    f_signal = NULL;
    if (m != NULL) {
        char b;
        CHECK(read(f_signal_pipe[0], &b, 1) == 1);
    }
    pthread_mutex_unlock(&f_mu);
    return m;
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
    return 1;
}
static int f_arg_type(RawDBusIter *it) {
    FakeMsg *m = ITER(it)->msg;
    if (ITER(it)->in_array) return m->read_at < m->n_strings ? RAW_DBUS_TYPE_STRING : 0;
    return m->n_uints > 0 ? RAW_DBUS_TYPE_UINT32 : RAW_DBUS_TYPE_ARRAY;
}
static void f_get_basic(RawDBusIter *it, void *out) {
    FakeMsg *m = ITER(it)->msg;
    if (ITER(it)->in_array) *(const char **)out = m->strings[m->read_at];
    else *(uint32_t *)out = m->uints[0];
}
static dbus_bool_t f_next(RawDBusIter *it) { return ++ITER(it)->msg->read_at < ITER(it)->msg->n_strings; }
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
    pthread_mutex_lock(&f_mu);
    f_signal = sig;
    CHECK(write(f_signal_pipe[1], "x", 1) == 1);
    pthread_mutex_unlock(&f_mu);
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
    CHECK(__atomic_load_n(&f_live_msgs, __ATOMIC_SEQ_CST) == 0);
    puts("desktop_linux_tests=ok");
    return 0;
}
