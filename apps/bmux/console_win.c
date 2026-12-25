// Win32 pipe-read, thread-cancel, and child-exit helpers for bmux's Windows reader thread.
// ConPTY redirection to OpenConsole.exe comes from pkg/session/console_win.c.
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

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
