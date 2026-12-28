#include <windows.h>
#include <stdint.h>
#include <wchar.h>

static HANDLE child;

static uint8_t fail(const char *message, uint8_t code) {
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, (DWORD)lstrlenA(message), &written, NULL);
    return code;
}

// Ctrl+C, or closing the console, reaches both programs. The child decides what to do, and this waits for it.
static BOOL WINAPI wait_for_child(DWORD event) {
    (void)event;
    if (child) WaitForSingleObject(child, INFINITE);
    return TRUE;
}

// The command line after the program name, exactly as typed.
static const wchar_t *typed_arguments(void) {
    const wchar_t *at = GetCommandLineW();
    while (*at == L' ' || *at == L'\t') at++;
    BOOL quoted = FALSE;
    for (; *at && (quoted || (*at != L' ' && *at != L'\t')); at++)
        if (*at == L'"') quoted = !quoted;
    return at;
}

// A copy of a redirected handle that the child may use, or NULL for the console, which it opens itself.
static HANDLE redirected(DWORD which) {
    HANDLE copy = NULL, self = GetCurrentProcess(), own = GetStdHandle(which);
    DWORD mode;
    if (own && own != INVALID_HANDLE_VALUE && !GetConsoleMode(own, &mode))
        DuplicateHandle(self, own, self, &copy, 0, TRUE, DUPLICATE_SAME_ACCESS);
    return copy;
}

struct window_probe {
    DWORD pid;
    BOOL found;
    BOOL(WINAPI *is_visible)(HWND);
    DWORD(WINAPI *get_pid)(HWND, LPDWORD);
};

static BOOL CALLBACK check_window_pid(HWND hwnd, LPARAM param) {
    struct window_probe *p = (struct window_probe *)param;
    DWORD pid = 0;
    if (p->is_visible(hwnd) && p->get_pid(hwnd, &pid) && pid == p->pid) {
        p->found = TRUE;
        return FALSE;
    }
    return TRUE;
}

// Waits until the child shows a visible window. FALSE when it ended without one. Loads user32 only
// here, which keeps `bmux` quick to start.
static BOOL shows_window(DWORD pid) {
    HMODULE user32 = LoadLibraryW(L"user32.dll");
    if (!user32) return FALSE;
    DWORD(WINAPI * wait)(HANDLE, DWORD) = (void *)GetProcAddress(user32, "WaitForInputIdle");
    BOOL(WINAPI * enum_wins)(WNDENUMPROC, LPARAM) = (void *)GetProcAddress(user32, "EnumWindows");
    BOOL(WINAPI * is_visible)(HWND) = (void *)GetProcAddress(user32, "IsWindowVisible");
    DWORD(WINAPI * get_pid)(HWND, LPDWORD) = (void *)GetProcAddress(user32, "GetWindowThreadProcessId");
    if (!wait || !enum_wins || !is_visible || !get_pid) return FALSE;
    if (wait(child, INFINITE) != 0) return FALSE;
    for (;;) {
        struct window_probe probe = {pid, FALSE, is_visible, get_pid};
        enum_wins(check_window_pid, (LPARAM)&probe);
        if (probe.found) return TRUE;
        if (WaitForSingleObject(child, 10) != WAIT_TIMEOUT) return FALSE;
    }
}

// Runs the `bloodterm.exe` beside this program in this console, as bmux when this is `bmux.exe`.
// Returns its exit code, or 0 as soon as it shows a window.
uint8_t blood_launch(void) {
    static wchar_t program[32768], command[32767];
    DWORD length = GetModuleFileNameW(NULL, program, ARRAYSIZE(program));
    while (length && program[length - 1] != L'\\') length--;
    if (!length || length + 14 > ARRAYSIZE(program)) return fail("Could not find the folder of this program.\n", 1);
    BOOL bmux = lstrcmpiW(program + length, L"bmux.exe") == 0;
    lstrcpyW(program + length, L"bloodterm.exe");
    lstrcpyW(command, bmux ? L"bloodterm.exe --bmux" : L"bloodterm.exe");
    const wchar_t *args = typed_arguments();
    int prefix_len = lstrlenW(command);
    int args_len = lstrlenW(args);
    if (args_len > (int)ARRAYSIZE(command) - prefix_len - 1) return fail("The command is too long.\n", 2);
    lstrcatW(command, args);

    STARTUPINFOEXW start = {.StartupInfo = {.cb = sizeof(STARTUPINFOW), .dwFlags = STARTF_USESTDHANDLES}};
    if (bmux) start.StartupInfo.dwFlags |= STARTF_FORCEOFFFEEDBACK;
    start.StartupInfo.hStdInput = redirected(STD_INPUT_HANDLE);
    start.StartupInfo.hStdOutput = redirected(STD_OUTPUT_HANDLE);
    start.StartupInfo.hStdError = redirected(STD_ERROR_HANDLE);
    HANDLE keep[3];
    DWORD keep_n = 0;
    if (start.StartupInfo.hStdInput) keep[keep_n++] = start.StartupInfo.hStdInput;
    if (start.StartupInfo.hStdOutput) keep[keep_n++] = start.StartupInfo.hStdOutput;
    if (start.StartupInfo.hStdError) keep[keep_n++] = start.StartupInfo.hStdError;

    DWORD flags = CREATE_SUSPENDED;
    BOOL inherit = keep_n > 0;
    void *attr_buf[16];
    SIZE_T attr_size = sizeof attr_buf;
    if (keep_n > 0 && InitializeProcThreadAttributeList((LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf, 1, 0, &attr_size) &&
        UpdateProcThreadAttribute((LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, keep,
                                  keep_n * sizeof(HANDLE), NULL, NULL)) {
        start.StartupInfo.cb = sizeof start;
        start.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf;
        flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

    PROCESS_INFORMATION started;
    BOOL ok = CreateProcessW(program, command, NULL, NULL, inherit, flags, NULL, NULL, &start.StartupInfo, &started);
    DWORD err = ok ? 0 : GetLastError();
    if (start.lpAttributeList) DeleteProcThreadAttributeList(start.lpAttributeList);
    if (!ok) {
        if (start.StartupInfo.hStdInput) CloseHandle(start.StartupInfo.hStdInput);
        if (start.StartupInfo.hStdOutput) CloseHandle(start.StartupInfo.hStdOutput);
        if (start.StartupInfo.hStdError) CloseHandle(start.StartupInfo.hStdError);
        return fail(err == ERROR_FILE_NOT_FOUND ? "bloodterm.exe is missing from this program's folder.\n"
                                                : "bloodterm.exe did not start.\n",
                    1);
    }
    child = started.hProcess;
    if (bmux) {
        // Stopping this program stops bmux too, but not the background sessions bmux may start.
        HANDLE job = CreateJobObjectW(NULL, NULL);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(job, child);
    }
    SetConsoleCtrlHandler(wait_for_child, TRUE);
    ResumeThread(started.hThread);
    CloseHandle(started.hThread);
    // Only the child may keep these open, or a reader of its output would wait for this program as well.
    if (start.StartupInfo.hStdInput) CloseHandle(start.StartupInfo.hStdInput);
    if (start.StartupInfo.hStdOutput) CloseHandle(start.StartupInfo.hStdOutput);
    if (start.StartupInfo.hStdError) CloseHandle(start.StartupInfo.hStdError);
    if (!bmux && shows_window(started.dwProcessId)) return 0;
    DWORD code = 1;
    WaitForSingleObject(child, INFINITE);
    GetExitCodeProcess(child, &code);
    return code > 255 ? 1 : (uint8_t)code; // Windows uses large codes for crashes.
}
