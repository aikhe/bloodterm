#include <windows.h>
#include <stdint.h>
#include <wchar.h>

static HANDLE child;

static uint8_t fail(const char *message) {
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, (DWORD)lstrlenA(message), &written, NULL);
    return 1;
}

// Ctrl+C, or closing the console, reaches both programs. The child decides what to do, and this waits for it.
static BOOL WINAPI wait_for_child(DWORD event) {
    (void)event;
    WaitForSingleObject(child, INFINITE);
    return TRUE;
}

// The command line after the program name, exactly as typed.
static const wchar_t *typed_arguments(void) {
    const wchar_t *at = GetCommandLineW();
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

// Waits until the child shows a window. FALSE when it ended without one. Loads user32 only here,
// which keeps `bmux` quick to start.
static BOOL shows_window(void) {
    HMODULE user32 = LoadLibraryW(L"user32.dll");
    DWORD(WINAPI * wait)(HANDLE, DWORD) = user32 ? (void *)GetProcAddress(user32, "WaitForInputIdle") : NULL;
    return wait && wait(child, INFINITE) == 0;
}

// Runs the `bloodterm.exe` beside this program in this console, as bmux when this is `bmux.exe`.
// Returns its exit code, or 0 as soon as it shows a window.
uint8_t blood_launch(void) {
    static wchar_t program[32768], command[32768 + 64];
    DWORD length = GetModuleFileNameW(NULL, program, ARRAYSIZE(program));
    while (length && program[length - 1] != L'\\') length--;
    if (!length || length + 14 > ARRAYSIZE(program)) return fail("Could not find the folder of this program.\n");
    BOOL bmux = lstrcmpiW(program + length, L"bmux.exe") == 0;
    lstrcpyW(program + length, L"bloodterm.exe");
    lstrcpyW(command, bmux ? L"bloodterm.exe --bmux" : L"bloodterm.exe");
    if (lstrlenW(typed_arguments()) + 21 > (int)ARRAYSIZE(command)) return fail("The command is too long.\n");
    lstrcatW(command, typed_arguments());

    STARTUPINFOW start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES};
    if (bmux) start.dwFlags |= STARTF_FORCEOFFFEEDBACK;
    start.hStdInput = redirected(STD_INPUT_HANDLE);
    start.hStdOutput = redirected(STD_OUTPUT_HANDLE);
    start.hStdError = redirected(STD_ERROR_HANDLE);
    PROCESS_INFORMATION started;
    SetConsoleCtrlHandler(wait_for_child, TRUE);
    if (!CreateProcessW(program, command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &start, &started)) {
        return fail(GetLastError() == ERROR_FILE_NOT_FOUND ? "bloodterm.exe is missing from this program's folder.\n"
                                                           : "bloodterm.exe did not start.\n");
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
    ResumeThread(started.hThread);
    // Only the child may keep these open, or a reader of its output would wait for this program as well.
    if (start.hStdInput) CloseHandle(start.hStdInput);
    if (start.hStdOutput) CloseHandle(start.hStdOutput);
    if (start.hStdError) CloseHandle(start.hStdError);
    if (!bmux && shows_window()) return 0;
    DWORD code = 1;
    WaitForSingleObject(child, INFINITE);
    GetExitCodeProcess(child, &code);
    return code > 255 ? 1 : (uint8_t)code; // Windows uses large codes for crashes.
}
