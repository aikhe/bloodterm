# desktop

Optional desktop integration sibling package (`namespace desktop`; `caps: []`) providing dock badge updates, scheme-validated external URL opening, file-manager reveal, user notifications (with dismissal and click routing), and Windows title-bar, font, click, and taskbar-progress helpers.

## Key files

- `package.blood` — package manifest and per-OS FFI link rules
- `desktop.blood` — public desktop integration API
- `system.blood` — native `Host.Live` layer over `desktop_abi.h` (short-circuits to `Unsupported` on WebAssembly)
- `memory.blood` — deterministic in-memory `Host.Memory` test double and `MemoryDesktopCtrl`
- `desktop_abi.h`, `desktop_stub.c` — C ABI header and `Unsupported` stub linked on Linux
- `mac/` — macOS implementation (`desktop_mac.m`) and native test files (`desktop_mac_test_hooks.h`, `desktop_mac_tests.m`)
- `win/` — Windows C23 Win32/COM/WinRT implementation (`desktop_win.c`, `font_win.c`, `toast_win.c`)
- `desktop_tests.blood` — unit tests

## Check & test

```sh
blood check pkg/desktop/
blood test pkg/desktop/
```
