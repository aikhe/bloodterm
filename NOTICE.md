# Notices

Bloodterm is MIT licensed (see [LICENSE](LICENSE)).

The application started from `apps/bterm` in [Blood](https://github.com/anomalyco/blood) v0.0.21, commit `37743b769c9addf5c6ed0357caede6d6e8979992`, and links Blood's libraries from [a fork](https://github.com/aikhe/blood/tree/fast-windows) with a faster Windows renderer.

`pkg/desktop` is a copy of Blood's `pkg/ui/desktop` from the same commit, with its namespace changed to `desktop`.

- Blood: MIT, Copyright (c) 2026 Anomaly. [License](licenses/blood-LICENSE.txt)
- Windows console (`conpty.dll` and `OpenConsole.exe`), which the installer downloads from Microsoft's [NuGet package](https://www.nuget.org/packages/Microsoft.Windows.Console.ConPTY): MIT, Copyright (c) Microsoft Corporation. [License](licenses/microsoft-terminal-LICENSE.txt)
- Works included in Blood: [notices](licenses/blood-THIRD-PARTY-NOTICES.md) and [Unicode license](licenses/UNICODE-LICENSE.txt)
