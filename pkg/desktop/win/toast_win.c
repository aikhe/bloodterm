// Notifications in the Windows notification center (WinRT, called from C).
// Work runs on the thread pool, as the first notification loads a lot of Windows code.
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <stdlib.h>
#include <string.h>
#include <winstring.h>
#include <windows.data.xml.dom.h>
#include <windows.ui.notifications.h>

#include "toast_win.h"

// The Windows headers declare these ids for C but no library defines them.
DEFINE_GUID(IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics,
    0x50ac103f, 0xd235, 0x4598, 0xbb, 0xef, 0x98, 0xfe, 0x4d, 0x1a, 0x3a, 0xd4);
DEFINE_GUID(IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2,
    0x7ab93c52, 0x0e48, 0x4750, 0xba, 0x9d, 0x1a, 0x41, 0x13, 0x98, 0x18, 0x47);
DEFINE_GUID(IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory,
    0x04124b20, 0x82c6, 0x4229, 0xb1, 0x09, 0xfd, 0x9e, 0xd4, 0x66, 0x2b, 0x53);
DEFINE_GUID(IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotification2,
    0x9dfb9fd1, 0x143a, 0x490e, 0x90, 0xbf, 0xb9, 0xfb, 0xa7, 0x13, 0x2d, 0xe7);
DEFINE_GUID(IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO,
    0x6cd0e74e, 0xee65, 0x4489, 0x9e, 0xbf, 0xca, 0x43, 0xe8, 0x7b, 0xa6, 0x37);
DEFINE_GUID(IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument,
    0xf7f3a506, 0x1e87, 0x42d6, 0xbc, 0xfb, 0xb8, 0xc8, 0x09, 0xfa, 0x54, 0x94);
DEFINE_GUID(IID___FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable,
    0xab54de2d, 0x97d9, 0x5528, 0xb6, 0xad, 0x10, 0x5a, 0xfe, 0x15, 0x65, 0x30);

// The name Windows files our notifications under. The installer adds its icon.
#define TOAST_APP L"Bloodterm"
#define TOAST_KEY L"Software\\Classes\\AppUserModelId\\" TOAST_APP
#define TOAST_KEEP 64u

typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotification Toast;
typedef __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable ClickHandler;
typedef __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectableVtbl ClickHandlerVtbl;

typedef struct {
    size_t len;
    uint8_t bytes[];
} toast_id_t;

typedef struct {
    ClickHandler handler;
    LONG refs;
    DWORD ui_thread;
    toast_id_t *id;
} toast_click_t;

typedef struct {
    DWORD ui_thread;
    toast_id_t *id;
    wchar_t *xml; // NULL hides the notification instead.
} toast_job_t;

static SRWLOCK g_toast_lock = SRWLOCK_INIT;
static volatile LONG g_jobs = 0;
// Windows reports a click only while the app still holds the notification.
static Toast *g_shown[TOAST_KEEP];
static uint32_t g_shown_next;
static toast_id_t *g_clicks[TOAST_KEEP];
static volatile LONG g_click_count;

static toast_id_t *toast_id_new(const uint8_t *bytes, size_t len) {
    toast_id_t *id = malloc(sizeof(*id) + len);
    if (!id) return NULL;
    id->len = len;
    if (len) memcpy(id->bytes, bytes, len);
    return id;
}

// ---- Clicks ----

static HRESULT STDMETHODCALLTYPE click_query(ClickHandler *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject)
        || IsEqualIID(riid, &IID___FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable)) {
        *out = self;
        (void)self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE click_add_ref(ClickHandler *self) {
    return (ULONG)InterlockedIncrement(&((toast_click_t *)self)->refs);
}

static ULONG STDMETHODCALLTYPE click_release(ClickHandler *self) {
    toast_click_t *click = (toast_click_t *)self;
    LONG refs = InterlockedDecrement(&click->refs);
    if (refs == 0) {
        free(click->id);
        free(click);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE click_invoke(ClickHandler *self, Toast *sender, IInspectable *args) {
    (void)sender;
    (void)args;
    toast_click_t *click = (toast_click_t *)self;
    toast_id_t *id = toast_id_new(click->id->bytes, click->id->len);
    if (!id) return E_OUTOFMEMORY;
    AcquireSRWLockExclusive(&g_toast_lock);
    bool kept = g_click_count < (LONG)TOAST_KEEP;
    if (kept) g_clicks[g_click_count++] = id;
    ReleaseSRWLockExclusive(&g_toast_lock);
    if (!kept) free(id);
    // Wakes the app's message loop, which then takes the click.
    (void)PostThreadMessageW(click->ui_thread, WM_NULL, 0, 0);
    return S_OK;
}

static ClickHandlerVtbl g_click_vtbl = { click_query, click_add_ref, click_release, click_invoke };

bool desktop_toast_take_click(uint8_t **out_id, size_t *out_len) {
    if (g_click_count == 0) return false;
    AcquireSRWLockExclusive(&g_toast_lock);
    toast_id_t *id = g_click_count > 0 ? g_clicks[0] : NULL;
    if (id) {
        g_click_count -= 1;
        memmove(g_clicks, g_clicks + 1, (size_t)g_click_count * sizeof(g_clicks[0]));
    }
    ReleaseSRWLockExclusive(&g_toast_lock);
    if (!id) return false;
    uint8_t *bytes = malloc(id->len ? id->len : 1u);
    if (bytes && id->len) memcpy(bytes, id->bytes, id->len);
    *out_id = bytes;
    *out_len = id->len;
    free(id);
    return bytes != NULL;
}

// ---- Showing ----

static HRESULT toast_factory(const wchar_t *name, REFIID iid, void **out) {
    HSTRING_HEADER header;
    HSTRING text = NULL;
    HRESULT hr = WindowsCreateStringReference(name, (UINT32)wcslen(name), &header, &text);
    return SUCCEEDED(hr) ? RoGetActivationFactory(text, iid, out) : hr;
}

// Windows allows 64 characters, so an id becomes a short hash.
static void toast_tag(const toast_id_t *id, wchar_t out[17]) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < id->len; i++) hash = (hash ^ id->bytes[i]) * 1099511628211ull;
    for (int i = 15; i >= 0; i--, hash >>= 4) out[i] = L"0123456789abcdef"[hash & 15u];
    out[16] = 0;
}

// Windows drops notifications from names it does not know.
static void toast_register(void) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, TOAST_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) return;
    (void)RegSetValueExW(key, L"DisplayName", 0, REG_SZ, (const BYTE *)TOAST_APP, sizeof(TOAST_APP));
    (void)RegCloseKey(key);
}

static HRESULT toast_document(const wchar_t *xml, __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument **out) {
    HSTRING_HEADER header;
    HSTRING text = NULL;
    IInspectable *object = NULL;
    __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO *io = NULL;
    HRESULT hr = WindowsCreateStringReference(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument,
        (UINT32)wcslen(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument), &header, &text);
    if (SUCCEEDED(hr)) hr = RoActivateInstance(text, &object);
    if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface(object, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO, (void **)&io);
    if (SUCCEEDED(hr)) hr = WindowsCreateStringReference(xml, (UINT32)wcslen(xml), &header, &text);
    if (SUCCEEDED(hr)) hr = io->lpVtbl->LoadXml(io, text);
    if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface(object, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument, (void **)out);
    if (io) (void)io->lpVtbl->Release(io);
    if (object) (void)IInspectable_Release(object);
    return hr;
}

// Takes `job->id` on success.
static HRESULT toast_listen(Toast *toast, toast_job_t *job) {
    toast_click_t *click = malloc(sizeof(*click));
    if (!click) return E_OUTOFMEMORY;
    *click = (toast_click_t){ .handler = { &g_click_vtbl }, .refs = 1, .ui_thread = job->ui_thread, .id = job->id };
    job->id = NULL;
    EventRegistrationToken token;
    HRESULT hr = toast->lpVtbl->add_Activated(toast, &click->handler, &token);
    (void)click_release(&click->handler);
    return hr;
}

static HRESULT toast_show(toast_job_t *job, __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics *manager, HSTRING app, HSTRING tag) {
    __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument *doc = NULL;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory *factory = NULL;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotifier *notifier = NULL;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotification2 *tagged = NULL;
    Toast *toast = NULL;
    HRESULT hr = toast_document(job->xml, &doc);
    if (SUCCEEDED(hr)) hr = toast_factory(RuntimeClass_Windows_UI_Notifications_ToastNotification, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory, (void **)&factory);
    if (SUCCEEDED(hr)) hr = factory->lpVtbl->CreateToastNotification(factory, doc, &toast);
    if (SUCCEEDED(hr)) hr = toast->lpVtbl->QueryInterface(toast, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotification2, (void **)&tagged);
    if (SUCCEEDED(hr)) hr = tagged->lpVtbl->put_Tag(tagged, tag);
    if (SUCCEEDED(hr)) hr = tagged->lpVtbl->put_Group(tagged, app);
    if (SUCCEEDED(hr)) hr = toast_listen(toast, job);
    if (SUCCEEDED(hr)) hr = manager->lpVtbl->CreateToastNotifierWithId(manager, app, &notifier);
    if (SUCCEEDED(hr)) hr = notifier->lpVtbl->Show(notifier, toast);
    if (SUCCEEDED(hr)) {
        AcquireSRWLockExclusive(&g_toast_lock);
        Toast *oldest = g_shown[g_shown_next % TOAST_KEEP];
        g_shown[g_shown_next++ % TOAST_KEEP] = toast;
        ReleaseSRWLockExclusive(&g_toast_lock);
        toast = oldest;
    }
    if (toast) (void)toast->lpVtbl->Release(toast);
    if (tagged) (void)tagged->lpVtbl->Release(tagged);
    if (notifier) (void)notifier->lpVtbl->Release(notifier);
    if (factory) (void)factory->lpVtbl->Release(factory);
    if (doc) (void)doc->lpVtbl->Release(doc);
    return hr;
}

static HRESULT toast_hide(__x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics *manager, HSTRING app, HSTRING tag) {
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2 *statics = NULL;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationHistory *history = NULL;
    HRESULT hr = manager->lpVtbl->QueryInterface(manager, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2, (void **)&statics);
    if (SUCCEEDED(hr)) hr = statics->lpVtbl->get_History(statics, &history);
    if (SUCCEEDED(hr)) hr = history->lpVtbl->RemoveGroupedTagWithId(history, tag, app, app);
    if (history) (void)history->lpVtbl->Release(history);
    if (statics) (void)statics->lpVtbl->Release(statics);
    return hr;
}

static HRESULT toast_run(toast_job_t *job) {
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics *manager = NULL;
    HSTRING_HEADER app_header, tag_header;
    HSTRING app = NULL, tag = NULL;
    wchar_t tag_text[17];
    toast_tag(job->id, tag_text);
    HRESULT hr = WindowsCreateStringReference(TOAST_APP, (UINT32)wcslen(TOAST_APP), &app_header, &app);
    if (SUCCEEDED(hr)) hr = WindowsCreateStringReference(tag_text, 16, &tag_header, &tag);
    if (SUCCEEDED(hr)) hr = toast_factory(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager,
        &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics, (void **)&manager);
    if (SUCCEEDED(hr)) hr = job->xml ? toast_show(job, manager, app, tag) : toast_hide(manager, app, tag);
    if (manager) (void)manager->lpVtbl->Release(manager);
    return hr;
}

static void toast_job_free(toast_job_t *job) {
    if (!job) return;
    free(job->id);
    free(job->xml);
    free(job);
}

static DWORD WINAPI toast_worker(void *arg) {
    toast_job_t *job = arg;
    HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
    if (job->xml) toast_register();
    (void)toast_run(job);
    // The kept notifications need this thread's COM setup to stay, so it is only undone for hiding.
    if (SUCCEEDED(init) && !job->xml) RoUninitialize();
    toast_job_free(job);
    InterlockedDecrement(&g_jobs);
    return 0;
}

// Lets queued work finish when the app exits, so a removed notification does not stay behind.
static void toast_finish(void) {
    for (int i = 0; i < 100 && InterlockedCompareExchange(&g_jobs, 0, 0) > 0; i++) Sleep(5);
}

// Appends `text` with XML's special characters escaped and control characters dropped.
static wchar_t *xml_text(wchar_t *out, const wchar_t *text) {
    for (; *text; text++) {
        const wchar_t *safe = *text == L'&' ? L"&amp;" : *text == L'<' ? L"&lt;" : *text == L'>' ? L"&gt;" : NULL;
        if (safe) {
            size_t n = wcslen(safe);
            memcpy(out, safe, n * sizeof(wchar_t));
            out += n;
        } else if ((*text >= 0x20 && *text < 0xFFFE) || *text == L'\n' || *text == L'\t') {
            *out++ = *text;
        }
    }
    return out;
}

static wchar_t *xml_raw(wchar_t *out, const wchar_t *text) {
    size_t n = wcslen(text);
    memcpy(out, text, n * sizeof(wchar_t));
    return out + n;
}

static wchar_t *toast_xml(const wchar_t *title, const wchar_t *body) {
    // The longest escape is five characters. The fixed parts fit in 160.
    wchar_t *xml = malloc(((wcslen(title) + wcslen(body)) * 5u + 160u) * sizeof(wchar_t));
    if (!xml) return NULL;
    wchar_t *at = xml_raw(xml, L"<toast><visual><binding template=\"ToastGeneric\"><text>");
    at = xml_text(at, title);
    at = xml_raw(at, L"</text>");
    if (*body) {
        at = xml_raw(at, L"<text>");
        at = xml_text(at, body);
        at = xml_raw(at, L"</text>");
    }
    at = xml_raw(at, L"</binding></visual></toast>");
    *at = 0;
    return xml;
}

static bool toast_queue(wchar_t *xml, const uint8_t *id, size_t id_len) {
    toast_job_t *job = calloc(1, sizeof(*job));
    if (!job) {
        free(xml);
        return false;
    }
    *job = (toast_job_t){ .ui_thread = GetCurrentThreadId(), .id = toast_id_new(id, id_len), .xml = xml };
    // Only the UI thread queues work.
    static bool finishes = false;
    if (!finishes) finishes = atexit(toast_finish) == 0;
    InterlockedIncrement(&g_jobs);
    if (job->id && QueueUserWorkItem(toast_worker, job, WT_EXECUTELONGFUNCTION)) return true;
    InterlockedDecrement(&g_jobs);
    toast_job_free(job);
    return false;
}

bool desktop_toast_show(const wchar_t *title, const wchar_t *body, const uint8_t *id, size_t id_len) {
    wchar_t *xml = toast_xml(title, body);
    return xml && toast_queue(xml, id, id_len);
}

bool desktop_toast_hide(const uint8_t *id, size_t id_len) {
    return toast_queue(NULL, id, id_len);
}
