// Runs shells on Microsoft's newer console when conpty.dll and OpenConsole.exe sit beside the app, and
// on the one built into Windows otherwise. Older Windows consoles print questions they don't know, such
// as the ones Neovim asks at startup, and can't pass on newer terminal features.
// Blood's pty library calls these three functions by name, so defining them here replaces them.
#define CreatePseudoConsole system_CreatePseudoConsole
#define ResizePseudoConsole system_ResizePseudoConsole
#define ClosePseudoConsole system_ClosePseudoConsole
#include <stdbool.h>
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

// Finds a file beside the app by its full path, so a file elsewhere is never loaded in its place.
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

// Windows 11 saves power by running programs without a window in front on slower cores and with coarser
// timers, which made shells print at half speed on laptops. This opts a process out. It only matters
// while the process has work, so an idle one still sleeps.
static void run_at_full_speed(HANDLE process) {
    PROCESS_POWER_THROTTLING_STATE state = {.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION};
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4; // 0x4: IGNORE_TIMER_RESOLUTION
    if (SetProcessInformation(process, ProcessPowerThrottling, &state, sizeof state)) return;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED; // Windows 10 knows only this one
    SetProcessInformation(process, ProcessPowerThrottling, &state, sizeof state);
}

// Runs before main, in the window as well as in the background program.
__attribute__((constructor)) static void run_self_at_full_speed(void) {
    run_at_full_speed(GetCurrentProcess());
}

// The console is a program of its own. Its handle points at three handles, the last one being that program,
// in Windows and in conpty.dll alike. Should that ever change, GetProcessId turns the wrong handle down.
static void run_console_at_full_speed(HPCON pc) {
    HANDLE process = ((HANDLE *)pc)[2];
    if (GetProcessId(process)) run_at_full_speed(process);
}

HRESULT WINAPI CreatePseudoConsole(COORD size, HANDLE input, HANDLE output, DWORD flags, HPCON *out) {
    if (!ready()) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    HRESULT result = console.create(size, input, output, flags, out);
    if (SUCCEEDED(result)) run_console_at_full_speed(*out);
    return result;
}

HRESULT WINAPI ResizePseudoConsole(HPCON pc, COORD size) {
    return ready() ? console.resize(pc, size) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

void WINAPI ClosePseudoConsole(HPCON pc) {
    if (ready()) console.close(pc);
}
