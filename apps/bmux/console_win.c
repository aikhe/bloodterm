// Runs inner shells on Microsoft's newer console when conpty.dll and OpenConsole.exe sit beside
// bmux.exe, and on the inbox Windows console otherwise (same shim as pkg/desktop/win/console_win.c).
// Also provides tiny Win32 pipe-read / thread-cancel / child-exit helpers for the Windows reader
// thread without duplicating kernel32 extern signatures in Blood.
#define CreatePseudoConsole system_CreatePseudoConsole
#define ResizePseudoConsole system_ResizePseudoConsole
#define ClosePseudoConsole system_ClosePseudoConsole
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>
#undef CreatePseudoConsole
#undef ResizePseudoConsole
#undef ClosePseudoConsole
#include <wchar.h>

typedef HRESULT(WINAPI *create_fn)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
typedef HRESULT(WINAPI *resize_fn)(HPCON, COORD);
typedef void(WINAPI *close_fn)(HPCON);

static struct {
    create_fn create;
    resize_fn resize;
    close_fn close;
} console;

static bool use_console(HMODULE from, const char *create, const char *resize, const char *close) {
    if (!from) return false;
    console.create = (create_fn)(void *)GetProcAddress(from, create);
    console.resize = (resize_fn)(void *)GetProcAddress(from, resize);
    console.close = (close_fn)(void *)GetProcAddress(from, close);
    return console.create && console.resize && console.close;
}

static bool beside_app(const wchar_t *name, wchar_t *path, size_t cap) {
    DWORD n = GetModuleFileNameW(NULL, path, (DWORD)cap);
    if (n == 0 || n >= cap) return false;
    wchar_t *slash = wcsrchr(path, L'\\');
    if (!slash || (size_t)(slash + 1 - path) + wcslen(name) >= cap) return false;
    wmemcpy(slash + 1, name, wcslen(name) + 1);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL CALLBACK pick_console(PINIT_ONCE once, void *param, void **out) {
    (void)once, (void)param, (void)out;
    static wchar_t path[32768];
    if (beside_app(L"OpenConsole.exe", path, ARRAYSIZE(path)) && beside_app(L"conpty.dll", path, ARRAYSIZE(path)) &&
        use_console(LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32), "ConptyCreatePseudoConsole",
                    "ConptyResizePseudoConsole", "ConptyClosePseudoConsole")) {
        return TRUE;
    }
    if (!use_console(GetModuleHandleW(L"kernel32.dll"), "CreatePseudoConsole", "ResizePseudoConsole", "ClosePseudoConsole")) {
        console.create = NULL;
    }
    return TRUE;
}

static bool ready(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, pick_console, NULL, NULL);
    return console.create != NULL;
}

HRESULT WINAPI CreatePseudoConsole(COORD size, HANDLE input, HANDLE output, DWORD flags, HPCON *out) {
    return ready() ? console.create(size, input, output, flags, out) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

HRESULT WINAPI ResizePseudoConsole(HPCON pc, COORD size) {
    return ready() ? console.resize(pc, size) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

void WINAPI ClosePseudoConsole(HPCON pc) {
    if (ready()) console.close(pc);
}

// --- Reader-thread and child-exit Win32 helpers ---

uint64_t bmux_win_dup_cur_thread(void) {
    HANDLE dup = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &dup, 0, FALSE,
                         DUPLICATE_SAME_ACCESS)) {
        return 0;
    }
    return (uint64_t)(uintptr_t)dup;
}

int32_t bmux_win_cancel_io(uint64_t thread_h) {
    if (!thread_h) return 0;
    return CancelSynchronousIo((HANDLE)(uintptr_t)thread_h) ? 1 : 0;
}

// Blocking read from the anonymous ConPTY output pipe.
// Returns >0 bytes read, 0 on EOF/broken pipe, -2 on ERROR_OPERATION_ABORTED (cancelled), -1 on other error.
int64_t bmux_win_read_pipe(uint64_t pipe_h, uint8_t *buf, size_t len) {
    if (!pipe_h || !buf || len == 0) return -1;
    DWORD want = len > 65536u ? 65536u : (DWORD)len;
    DWORD got = 0;
    if (ReadFile((HANDLE)(uintptr_t)pipe_h, buf, want, &got, NULL)) {
        return (int64_t)got;
    }
    DWORD err = GetLastError();
    if (err == ERROR_OPERATION_ABORTED) return -2;
    if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == ERROR_HANDLE_EOF ||
        err == ERROR_NO_DATA) {
        return 0;
    }
    return -1;
}

uint64_t bmux_win_create_event(void) {
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    return (uint64_t)(uintptr_t)ev;
}

void bmux_win_set_event(uint64_t ev) {
    if (ev) SetEvent((HANDLE)(uintptr_t)ev);
}

// Waits until either `pid` exits (returns 1) or `stop_ev` is signaled (returns 0).
int32_t bmux_win_wait_pid_or_event(uint32_t pid, uint64_t stop_ev) {
    HANDLE h_proc = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    if (!h_proc) return 1;
    HANDLE hs[2] = {h_proc, (HANDLE)(uintptr_t)stop_ev};
    DWORD count = stop_ev ? 2u : 1u;
    DWORD w = WaitForMultipleObjects(count, hs, FALSE, INFINITE);
    CloseHandle(h_proc);
    return (w == WAIT_OBJECT_0) ? 1 : 0;
}

void bmux_win_close_handle(uint64_t h) {
    if (h) CloseHandle((HANDLE)(uintptr_t)h);
}
