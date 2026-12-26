#include <windows.h>
#include <stdint.h>
#include <wchar.h>

static HANDLE child;

static uint8_t fail(const char *message) {
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, (DWORD)lstrlenA(message), &written, NULL);
    return 1;
}

// Ctrl+C, or closing the window, reaches both programs. bmux decides what to do, and this waits for it.
static BOOL WINAPI wait_for_bmux(DWORD event) {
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

// A copy of a standard handle that the started program may use.
static HANDLE shared_handle(DWORD which) {
    HANDLE copy = NULL, self = GetCurrentProcess(), own = GetStdHandle(which);
    if (own && own != INVALID_HANDLE_VALUE) DuplicateHandle(self, own, self, &copy, 0, TRUE, DUPLICATE_SAME_ACCESS);
    return copy;
}

// Runs `bloodterm.exe --bmux <arguments>` in this console and returns its exit code.
uint8_t bmux_launch(void) {
    static wchar_t program[32768], command[32768 + 64];
    DWORD length = GetModuleFileNameW(NULL, program, ARRAYSIZE(program));
    while (length && program[length - 1] != L'\\') length--;
    if (!length || length + 14 > ARRAYSIZE(program)) return fail("bmux: could not find its own folder\n");
    lstrcpyW(program + length, L"bloodterm.exe");
    lstrcpyW(command, L"bloodterm.exe --bmux");
    if (lstrlenW(typed_arguments()) + 21 > (int)ARRAYSIZE(command)) return fail("bmux: the command is too long\n");
    lstrcatW(command, typed_arguments());

    // Stopping this program stops bmux too, but not the background sessions bmux may start.
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);

    STARTUPINFOW start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES | STARTF_FORCEOFFFEEDBACK};
    start.hStdInput = shared_handle(STD_INPUT_HANDLE);
    start.hStdOutput = shared_handle(STD_OUTPUT_HANDLE);
    start.hStdError = shared_handle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION started;
    SetConsoleCtrlHandler(wait_for_bmux, TRUE);
    if (!CreateProcessW(program, command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &start, &started)) {
        return fail(GetLastError() == ERROR_FILE_NOT_FOUND ? "bmux: bloodterm.exe is missing from the folder of bmux.exe\n"
                                                           : "bmux: bloodterm.exe did not start\n");
    }
    child = started.hProcess;
    AssignProcessToJobObject(job, child);
    ResumeThread(started.hThread);
    // Only bmux may keep these open, or a reader of its output would wait for this program as well.
    if (start.hStdInput) CloseHandle(start.hStdInput);
    if (start.hStdOutput) CloseHandle(start.hStdOutput);
    if (start.hStdError) CloseHandle(start.hStdError);
    DWORD code = 1;
    WaitForSingleObject(child, INFINITE);
    GetExitCodeProcess(child, &code);
    return code > 255 ? 1 : (uint8_t)code; // Windows uses large codes for crashes.
}
