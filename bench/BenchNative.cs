using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace BloodtermBench {

    public sealed class StartupResult {
        public bool Ok;
        public string Error = "";
        public double VisibleMs;
        public double PromptMs;
        public string CaptureBackend = "";
    }

    public sealed class ThroughputResult {
        public bool Ok;
        public string Error = "";
        public long Bytes;
        public double WriteMs;
        public double Cpr6nMs;
        public string CprReply = "";
        public double TitleConsumedMs;
        public double FrameRenderedMs;
        public double ThroughputMBs;
        public long PostCorpusPrivateBytes;
        public long PostCorpusWorkingSetBytes;
        public string CaptureBackend = "";
    }

    public sealed class MemoryResult {
        public bool Ok;
        public string Error = "";
        public long PrivateBytes;
        public long WorkingSetBytes;
    }

    public sealed class TypingResult {
        public bool Ok;
        public bool Aborted;
        public string Error = "";
        public string LoadedMode = "second_pane_flood";
        public string CaptureBackend = "";
        public double[] IdleSamplesMs = new double[0];
        public double IdleP50Ms;
        public double IdleP95Ms;
        public double[] LoadedSamplesMs = new double[0];
        public double LoadedP50Ms;
        public double LoadedP95Ms;
        public int LeftFloodDiffPixels;
        public int RightQuietDiffPixels;
    }

    internal static class Win32 {
        [DllImport("winmm.dll")]
        public static extern uint timeBeginPeriod(uint uPeriod);

        [DllImport("winmm.dll")]
        public static extern uint timeEndPeriod(uint uPeriod);

        [DllImport("user32.dll")]
        public static extern IntPtr SetProcessDpiAwarenessContext(IntPtr value);

        [DllImport("user32.dll")]
        public static extern bool SetProcessDPIAware();

        public static void EnsureDpiAware() {
            try {
                // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
                if (SetProcessDpiAwarenessContext(new IntPtr(-4)) != IntPtr.Zero) return;
            } catch { }
            try { SetProcessDPIAware(); } catch { }
        }

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        public static extern IntPtr CreateJobObjectW(IntPtr lpJobAttributes, string lpName);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool SetInformationJobObject(IntPtr hJob, int infoClass, ref JOBOBJECT_EXTENDED_LIMIT_INFORMATION info, uint length);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool AssignProcessToJobObject(IntPtr hJob, IntPtr hProcess);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool QueryInformationJobObject(IntPtr hJob, int infoClass, [Out] ulong[] info, uint length, IntPtr returnLength);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool TerminateProcess(IntPtr hProcess, uint exitCode);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool TerminateJobObject(IntPtr hJob, uint exitCode);

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        public static extern bool CreateProcessW(
            string lpApplicationName,
            StringBuilder lpCommandLine,
            IntPtr lpProcessAttributes,
            IntPtr lpThreadAttributes,
            bool bInheritHandles,
            uint dwCreationFlags,
            IntPtr lpEnvironment,
            string lpCurrentDirectory,
            ref STARTUPINFO lpStartupInfo,
            out PROCESS_INFORMATION lpProcessInformation);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern uint ResumeThread(IntPtr hThread);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern uint WaitForSingleObject(IntPtr hHandle, uint dwMilliseconds);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CloseHandle(IntPtr hObject);

        [DllImport("user32.dll")]
        public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);
        public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [DllImport("user32.dll")]
        public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll")]
        public static extern bool IsWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern bool IsWindowVisible(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern bool IsIconic(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll")]
        public static extern bool SetForegroundWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern bool AllowSetForegroundWindow(uint dwProcessId);

        [DllImport("user32.dll")]
        public static extern bool BringWindowToTop(IntPtr hWnd);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

        [DllImport("user32.dll")]
        public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);

        [DllImport("user32.dll")]
        public static extern bool ClientToScreen(IntPtr hWnd, ref POINT lpPoint);

        [DllImport("user32.dll")]
        public static extern IntPtr WindowFromPoint(POINT point);

        [DllImport("user32.dll")]
        public static extern IntPtr GetAncestor(IntPtr hWnd, uint gaFlags);

        public const uint GA_ROOT = 2;

        [DllImport("user32.dll")]
        public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern uint SendInput(uint nInputs, INPUT[] pInputs, int cbSize);

        [DllImport("user32.dll")]
        public static extern uint MapVirtualKeyW(uint uCode, uint uMapType);

        [DllImport("user32.dll")]
        public static extern IntPtr GetDC(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);

        [DllImport("gdi32.dll")]
        public static extern IntPtr CreateCompatibleDC(IntPtr hDC);

        [DllImport("gdi32.dll")]
        public static extern bool DeleteDC(IntPtr hDC);

        [DllImport("gdi32.dll")]
        public static extern IntPtr CreateDIBSection(IntPtr hDC, ref BITMAPINFO pbmi, uint usage, out IntPtr ppvBits, IntPtr hSection, uint offset);

        [DllImport("gdi32.dll")]
        public static extern IntPtr SelectObject(IntPtr hDC, IntPtr hObj);

        [DllImport("gdi32.dll")]
        public static extern bool DeleteObject(IntPtr hObj);

        [DllImport("gdi32.dll")]
        public static extern bool BitBlt(IntPtr hdcDest, int xDest, int yDest, int w, int h, IntPtr hdcSrc, int xSrc, int ySrc, uint rop);

        public const uint CREATE_SUSPENDED = 0x00000004;
        public const uint DETACHED_PROCESS = 0x00000008;
        public const uint CREATE_UNICODE_ENVIRONMENT = 0x00000400;
        public const uint JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x00002000;
        public const int JobObjectExtendedLimitInformation = 9;
        public const int JobObjectBasicProcessIdList = 3;
        public const uint WM_CLOSE = 0x0010;
        public const uint SRCCOPY = 0x00CC0020;

        [StructLayout(LayoutKind.Sequential)]
        public struct RECT { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential)]
        public struct POINT { public int X, Y; }

        [StructLayout(LayoutKind.Sequential)]
        public struct IO_COUNTERS {
            public ulong ReadOperationCount, WriteOperationCount, OtherOperationCount;
            public ulong ReadTransferCount, WriteTransferCount, OtherTransferCount;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct JOBOBJECT_BASIC_LIMIT_INFORMATION {
            public long PerProcessUserTimeLimit;
            public long PerJobUserTimeLimit;
            public uint LimitFlags;
            public UIntPtr MinimumWorkingSetSize;
            public UIntPtr MaximumWorkingSetSize;
            public uint ActiveProcessLimit;
            public UIntPtr Affinity;
            public uint PriorityClass;
            public uint SchedulingClass;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION {
            public JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation;
            public IO_COUNTERS IoInfo;
            public UIntPtr ProcessMemoryLimit;
            public UIntPtr JobMemoryLimit;
            public UIntPtr PeakProcessMemoryUsed;
            public UIntPtr PeakJobMemoryUsed;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        public struct STARTUPINFO {
            public uint cb;
            public string lpReserved;
            public string lpDesktop;
            public string lpTitle;
            public uint dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
            public ushort wShowWindow, cbReserved2;
            public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PROCESS_INFORMATION {
            public IntPtr hProcess;
            public IntPtr hThread;
            public uint dwProcessId;
            public uint dwThreadId;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct BITMAPINFOHEADER {
            public uint biSize;
            public int biWidth, biHeight;
            public ushort biPlanes, biBitCount;
            public uint biCompression, biSizeImage;
            public int biXPelsPerMeter, biYPelsPerMeter;
            public uint biClrUsed, biClrImportant;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct BITMAPINFO {
            public BITMAPINFOHEADER bmiHeader;
            public uint bmiColors;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct INPUT {
            public uint type;
            public INPUTUNION u;
        }

        [StructLayout(LayoutKind.Explicit)]
        public struct INPUTUNION {
            [FieldOffset(0)] public MOUSEINPUT mi;
            [FieldOffset(0)] public KEYBDINPUT ki;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct MOUSEINPUT {
            public int dx, dy;
            public uint mouseData, dwFlags, time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct KEYBDINPUT {
            public ushort wVk;
            public ushort wScan;
            public uint dwFlags;
            public uint time;
            public IntPtr dwExtraInfo;
        }

        public static string GetTitle(IntPtr hwnd) {
            var sb = new StringBuilder(512);
            GetWindowTextW(hwnd, sb, sb.Capacity);
            return sb.ToString();
        }

        public static IntPtr FindVisibleWindowForPid(uint pid) {
            IntPtr found = IntPtr.Zero;
            EnumWindows((h, l) => {
                uint p;
                GetWindowThreadProcessId(h, out p);
                if (p == pid && IsWindowVisible(h) && !IsIconic(h)) {
                    RECT cr;
                    if (GetClientRect(h, out cr) && (cr.Right - cr.Left) >= 100 && (cr.Bottom - cr.Top) >= 80) {
                        found = h;
                        return false;
                    }
                }
                return true;
            }, IntPtr.Zero);
            return found;
        }

        public static bool IsClientPointUnobstructed(IntPtr hwnd, int clientX, int clientY) {
            var pt = new POINT { X = clientX, Y = clientY };
            if (!ClientToScreen(hwnd, ref pt)) return false;
            IntPtr hit = WindowFromPoint(pt);
            if (hit == IntPtr.Zero) return false;
            IntPtr root = GetAncestor(hit, GA_ROOT);
            return hit == hwnd || root == hwnd;
        }

        public static bool IsForegroundOwnedBy(IntPtr expectedHwnd, uint expectedPid) {
            IntPtr fg = GetForegroundWindow();
            if (fg == IntPtr.Zero || fg != expectedHwnd) return false;
            uint fgPid;
            GetWindowThreadProcessId(fg, out fgPid);
            return fgPid == expectedPid;
        }

        public static INPUT MakeKeyInput(ushort vk, bool keyUp) {
            return new INPUT {
                type = 1,
                u = new INPUTUNION {
                    ki = new KEYBDINPUT {
                        wVk = vk,
                        wScan = (ushort)MapVirtualKeyW(vk, 0),
                        dwFlags = keyUp ? 2u : 0u
                    }
                }
            };
        }
    }

    /// <summary>
    /// Owns a single spawned terminal process inside a Win32 Job Object so teardown never kills
    /// unrelated processes by name and always cleans up child shells / conhost.
    /// </summary>
    internal sealed class ManagedTerminal : IDisposable {
        public IntPtr JobHandle;
        public IntPtr ProcessHandle;
        public uint Pid;
        public long LaunchQpc;
        public IntPtr Hwnd;
        private bool _disposed;

        private static IntPtr BuildUnicodeEnvBlock(Dictionary<string, string> overrides) {
            var merged = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (System.Collections.DictionaryEntry de in Environment.GetEnvironmentVariables()) {
                string k = de.Key as string;
                string v = de.Value as string;
                if (!string.IsNullOrEmpty(k) && v != null) merged[k] = v;
            }
            if (overrides != null) {
                foreach (var kv in overrides) {
                    if (kv.Value == null) merged.Remove(kv.Key);
                    else merged[kv.Key] = kv.Value;
                }
            }
            var sb = new StringBuilder(8192);
            foreach (var kv in merged) {
                sb.Append(kv.Key).Append('=').Append(kv.Value).Append('\0');
            }
            sb.Append('\0');
            byte[] bytes = Encoding.Unicode.GetBytes(sb.ToString());
            IntPtr mem = Marshal.AllocHGlobal(bytes.Length);
            Marshal.Copy(bytes, 0, mem, bytes.Length);
            return mem;
        }

        /// <summary>
        /// Bloodterm keeps shells in a background host that cannot leave this job, so the host is
        /// started first, inside the job.
        /// </summary>
        private static void StartSessionHost(IntPtr job, string exePath, string pipeName, string workDir) {
            string bmux = Path.Combine(Path.GetDirectoryName(exePath), "bmux.exe");
            string program = File.Exists(bmux) ? bmux : exePath;
            var si = new Win32.STARTUPINFO();
            si.cb = (uint)Marshal.SizeOf(si);
            Win32.PROCESS_INFORMATION host;
            if (!Win32.CreateProcessW(program, new StringBuilder("\"" + program + "\" --session-host --session-pipe " + pipeName),
                IntPtr.Zero, IntPtr.Zero, false, Win32.CREATE_SUSPENDED | Win32.DETACHED_PROCESS, IntPtr.Zero, workDir, ref si, out host)) {
                throw new InvalidOperationException("The session host did not start: " + Marshal.GetLastWin32Error());
            }
            bool joined = Win32.AssignProcessToJobObject(job, host.hProcess);
            if (joined) Win32.ResumeThread(host.hThread); else Win32.TerminateProcess(host.hProcess, 1);
            Win32.CloseHandle(host.hThread);
            Win32.CloseHandle(host.hProcess);
            if (!joined) throw new InvalidOperationException("The session host could not join the job.");
            var ready = Stopwatch.StartNew();
            while (!File.Exists(pipeName)) {
                if (ready.ElapsedMilliseconds > 5000) throw new InvalidOperationException("The session host did not start.");
                Thread.Sleep(1);
            }
        }

        public static ManagedTerminal Launch(string exePath, string arguments, string workDir, Dictionary<string, string> envOverrides) {
            IntPtr job = Win32.CreateJobObjectW(IntPtr.Zero, null);
            if (job == IntPtr.Zero) throw new InvalidOperationException("CreateJobObjectW failed: " + Marshal.GetLastWin32Error());

            var info = new Win32.JOBOBJECT_EXTENDED_LIMIT_INFORMATION();
            info.BasicLimitInformation.LimitFlags = Win32.JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!Win32.SetInformationJobObject(job, Win32.JobObjectExtendedLimitInformation, ref info, (uint)Marshal.SizeOf(info))) {
                Win32.CloseHandle(job);
                throw new InvalidOperationException("SetInformationJobObject failed: " + Marshal.GetLastWin32Error());
            }

            long launchQpc = Stopwatch.GetTimestamp();
            Match pipe = Regex.Match(arguments, @"--session-pipe (\S+)");
            if (pipe.Success) StartSessionHost(job, exePath, pipe.Groups[1].Value, workDir);
            var si = new Win32.STARTUPINFO();
            si.cb = (uint)Marshal.SizeOf(si);
            var cmdLine = new StringBuilder("\"" + exePath + "\" " + arguments);
            IntPtr envBlock = BuildUnicodeEnvBlock(envOverrides);
            Win32.PROCESS_INFORMATION pi;
            bool ok;
            int err = 0;
            try {
                ok = Win32.CreateProcessW(
                    exePath,
                    cmdLine,
                    IntPtr.Zero,
                    IntPtr.Zero,
                    false,
                    Win32.CREATE_SUSPENDED | Win32.CREATE_UNICODE_ENVIRONMENT,
                    envBlock,
                    workDir,
                    ref si,
                    out pi);
                if (!ok) err = Marshal.GetLastWin32Error();
            } finally {
                Marshal.FreeHGlobal(envBlock);
            }

            if (!ok) {
                Win32.CloseHandle(job);
                throw new InvalidOperationException("CreateProcessW failed (" + err + ") for " + exePath);
            }

            if (!Win32.AssignProcessToJobObject(job, pi.hProcess)) {
                int jerr = Marshal.GetLastWin32Error();
                Win32.TerminateJobObject(job, 1);
                Win32.CloseHandle(pi.hThread);
                Win32.CloseHandle(pi.hProcess);
                Win32.CloseHandle(job);
                throw new InvalidOperationException("AssignProcessToJobObject failed: " + jerr);
            }

            Win32.AllowSetForegroundWindow(pi.dwProcessId);
            Win32.ResumeThread(pi.hThread);
            Win32.CloseHandle(pi.hThread);

            return new ManagedTerminal {
                JobHandle = job,
                ProcessHandle = pi.hProcess,
                Pid = pi.dwProcessId,
                LaunchQpc = launchQpc
            };
        }

        public bool HasExited {
            get {
                if (ProcessHandle == IntPtr.Zero) return true;
                return Win32.WaitForSingleObject(ProcessHandle, 0) == 0;
            }
        }

        /// <summary>
        /// Adds up every process the terminal started, such as consoles and background hosts, but
        /// not the shell and the helper that run inside it.
        /// </summary>
        public bool TryReadMemory(out long privateBytes, out long workingSetBytes) {
            privateBytes = 0;
            workingSetBytes = 0;
            var ids = new ulong[1 + 64];
            if (!Win32.QueryInformationJobObject(JobHandle, Win32.JobObjectBasicProcessIdList, ids, (uint)(ids.Length * 8), IntPtr.Zero)) return false;
            int count = (int)(ids[0] >> 32);
            for (int i = 1; i <= count; i++) {
                using (var p = Process.GetProcessById((int)ids[i])) {
                    if (p.ProcessName == "cmd" || p.ProcessName == "BenchHelper") continue;
                    privateBytes += p.PrivateMemorySize64;
                    workingSetBytes += p.WorkingSet64;
                }
            }
            return count > 0;
        }

        public void CloseAndKill(int gracefulWaitMs) {
            if (_disposed) return;
            if (Hwnd != IntPtr.Zero && Win32.IsWindow(Hwnd) && !HasExited) {
                Win32.PostMessageW(Hwnd, Win32.WM_CLOSE, IntPtr.Zero, IntPtr.Zero);
            }
            if (ProcessHandle != IntPtr.Zero && gracefulWaitMs > 0) {
                Win32.WaitForSingleObject(ProcessHandle, (uint)gracefulWaitMs);
            }
            if (JobHandle != IntPtr.Zero) {
                Win32.TerminateJobObject(JobHandle, 0);
            }
            Dispose();
        }

        public void Dispose() {
            if (_disposed) return;
            _disposed = true;
            if (JobHandle != IntPtr.Zero) {
                Win32.TerminateJobObject(JobHandle, 0);
                Win32.CloseHandle(JobHandle);
                JobHandle = IntPtr.Zero;
            }
            if (ProcessHandle != IntPtr.Zero) {
                Win32.CloseHandle(ProcessHandle);
                ProcessHandle = IntPtr.Zero;
            }
        }
    }

    /// <summary>
    /// High-precision screen region capturer using DXGI Desktop Duplication (event-driven DWM
    /// frames with hardware LastPresentTime QPC timestamps), falling back to GDI BitBlt if DXGI
    /// is unavailable.
    /// </summary>
    internal sealed class ScreenCapturer : IDisposable {
        [DllImport("d3d11.dll")]
        static extern int D3D11CreateDevice(
            IntPtr pAdapter, int driverType, IntPtr software, uint flags,
            IntPtr featureLevels, uint featureLevelsCount, uint sdkVersion,
            out IntPtr ppDevice, out int pFeatureLevel, out IntPtr ppImmediateContext);

        static Guid IID_IDXGIDevice = new Guid("54ec77fa-1377-44e6-8c32-88fd5f44c84c");
        static Guid IID_IDXGIOutput1 = new Guid("00cddea8-939b-4b83-a340-a685226666cc");
        static Guid IID_ID3D11Texture2D = new Guid("6f15aaf2-d208-4e89-9ab4-489535d34f9c");

        const int DXGI_ERROR_WAIT_TIMEOUT = unchecked((int)0x887A0027);
        const int DXGI_ERROR_ACCESS_LOST = unchecked((int)0x887A0026);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int QIFn(IntPtr self, ref Guid riid, out IntPtr ppv);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint ReleaseFn(IntPtr self);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetAdapterFn(IntPtr self, out IntPtr adapter);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int EnumOutputsFn(IntPtr self, uint idx, out IntPtr output);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetOutputDescFn(IntPtr self, out DXGI_OUTPUT_DESC desc);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DuplicateOutputFn(IntPtr self, IntPtr device, out IntPtr dupl);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int AcquireNextFrameFn(IntPtr self, uint timeoutMs, out DXGI_OUTDUPL_FRAME_INFO info, out IntPtr res);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ReleaseFrameFn(IntPtr self);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateTexture2DFn(IntPtr self, ref D3D11_TEXTURE2D_DESC desc, IntPtr initData, out IntPtr tex);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopyResourceFn(IntPtr self, IntPtr dst, IntPtr src);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopySubresourceRegionFn(IntPtr self, IntPtr dst, uint dstSub, uint dx, uint dy, uint dz, IntPtr src, uint srcSub, ref D3D11_BOX box);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int MapFn(IntPtr self, IntPtr res, uint sub, uint mapType, uint mapFlags, out D3D11_MAPPED_SUBRESOURCE mapped);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void UnmapFn(IntPtr self, IntPtr res, uint sub);

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct DXGI_OUTPUT_DESC {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
            public string DeviceName;
            public Win32.RECT DesktopCoordinates;
            public int AttachedToDesktop;
            public int Rotation;
            public IntPtr Monitor;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct DXGI_OUTDUPL_FRAME_INFO {
            public long LastPresentTime;
            public long LastMouseUpdateTime;
            public uint AccumulatedFrames;
            public int RectsCoalesced;
            public int ProtectedContentMaskedOut;
            public int PointerX, PointerY, PointerVisible;
            public uint TotalMetadataBufferSize;
            public uint PointerShapeBufferSize;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct D3D11_TEXTURE2D_DESC {
            public uint Width, Height, MipLevels, ArraySize, Format;
            public uint SampleCount, SampleQuality;
            public uint Usage, BindFlags, CpuAccessFlags, MiscFlags;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct D3D11_BOX {
            public uint Left, Top, Front, Right, Bottom, Back;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct D3D11_MAPPED_SUBRESOURCE {
            public IntPtr pData;
            public uint RowPitch;
            public uint DepthPitch;
        }

        static T VCall<T>(IntPtr obj, int slot) where T : class {
            IntPtr vtbl = Marshal.ReadIntPtr(obj);
            IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
            return Marshal.GetDelegateForFunctionPointer(fn, typeof(T)) as T;
        }

        static void SafeRelease(ref IntPtr obj) {
            if (obj != IntPtr.Zero) {
                VCall<ReleaseFn>(obj, 2)(obj);
                obj = IntPtr.Zero;
            }
        }

        public bool UseDxgi { get; private set; }
        public string BackendName { get { return UseDxgi ? "DXGI_DesktopDuplication" : "GDI_BitBlt"; } }
        public Win32.RECT OutputBounds { get; private set; }
        public long LastPresentQpc { get; private set; }

        private IntPtr _dev, _ctx, _dupl, _desktopTex, _stagingTex;
        private int _stagingW, _stagingH;
        private uint _outputIndex;

        public ScreenCapturer(int targetCenterX, int targetCenterY) {
            InitDxgi(targetCenterX, targetCenterY);
        }

        private void InitDxgi(int cx, int cy) {
            CleanupDxgi();
            IntPtr dxgiDev = IntPtr.Zero, adapter = IntPtr.Zero, output = IntPtr.Zero, output1 = IntPtr.Zero;
            try {
                int fl;
                int hr = D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0, IntPtr.Zero, 0, 7, out _dev, out fl, out _ctx);
                if (hr < 0) { CleanupDxgi(); return; }
                hr = VCall<QIFn>(_dev, 0)(_dev, ref IID_IDXGIDevice, out dxgiDev);
                if (hr < 0) { CleanupDxgi(); return; }
                hr = VCall<GetAdapterFn>(dxgiDev, 7)(dxgiDev, out adapter);
                if (hr < 0) { CleanupDxgi(); return; }

                // Find output containing (cx, cy), defaulting to output 0
                uint chosen = 0;
                DXGI_OUTPUT_DESC chosenDesc = new DXGI_OUTPUT_DESC();
                bool foundAny = false;
                for (uint i = 0; i < 8; i++) {
                    IntPtr cand;
                    if (VCall<EnumOutputsFn>(adapter, 7)(adapter, i, out cand) < 0) break;
                    DXGI_OUTPUT_DESC d;
                    if (VCall<GetOutputDescFn>(cand, 7)(cand, out d) >= 0) {
                        if (!foundAny) { foundAny = true; chosen = i; chosenDesc = d; }
                        if (cx >= d.DesktopCoordinates.Left && cx < d.DesktopCoordinates.Right &&
                            cy >= d.DesktopCoordinates.Top && cy < d.DesktopCoordinates.Bottom) {
                            chosen = i;
                            chosenDesc = d;
                            SafeRelease(ref cand);
                            break;
                        }
                    }
                    SafeRelease(ref cand);
                }
                if (!foundAny) { CleanupDxgi(); return; }

                _outputIndex = chosen;
                OutputBounds = chosenDesc.DesktopCoordinates;
                hr = VCall<EnumOutputsFn>(adapter, 7)(adapter, _outputIndex, out output);
                if (hr < 0) { CleanupDxgi(); return; }
                hr = VCall<QIFn>(output, 0)(output, ref IID_IDXGIOutput1, out output1);
                if (hr < 0) { CleanupDxgi(); return; }
                hr = VCall<DuplicateOutputFn>(output1, 22)(output1, _dev, out _dupl);
                if (hr < 0) { CleanupDxgi(); return; }

                int dw = OutputBounds.Right - OutputBounds.Left;
                int dh = OutputBounds.Bottom - OutputBounds.Top;
                var td = new D3D11_TEXTURE2D_DESC {
                    Width = (uint)dw,
                    Height = (uint)dh,
                    MipLevels = 1,
                    ArraySize = 1,
                    Format = 87, // DXGI_FORMAT_B8G8R8A8_UNORM
                    SampleCount = 1,
                    SampleQuality = 0,
                    Usage = 0, // D3D11_USAGE_DEFAULT
                    BindFlags = 0,
                    CpuAccessFlags = 0,
                    MiscFlags = 0
                };
                hr = VCall<CreateTexture2DFn>(_dev, 5)(_dev, ref td, IntPtr.Zero, out _desktopTex);
                if (hr < 0) { CleanupDxgi(); return; }

                UseDxgi = true;
                // Prime initial desktop copy so cached texture has valid pixels immediately.
                WaitNextFrame(100);
            } catch {
                CleanupDxgi();
            } finally {
                SafeRelease(ref output1);
                SafeRelease(ref output);
                SafeRelease(ref adapter);
                SafeRelease(ref dxgiDev);
            }
        }

        /// <summary>
        /// Waits up to timeoutMs for a new DWM desktop frame and updates the cached desktop texture.
        /// Returns true if a new frame was acquired.
        /// </summary>
        public bool WaitNextFrame(uint timeoutMs) {
            if (!UseDxgi) return false;
            DXGI_OUTDUPL_FRAME_INFO info;
            IntPtr res;
            int hr = VCall<AcquireNextFrameFn>(_dupl, 8)(_dupl, timeoutMs, out info, out res);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) return false;
            if (hr == DXGI_ERROR_ACCESS_LOST) {
                int cx = (OutputBounds.Left + OutputBounds.Right) / 2;
                int cy = (OutputBounds.Top + OutputBounds.Bottom) / 2;
                InitDxgi(cx, cy);
                return false;
            }
            if (hr < 0) return false;

            IntPtr tex = IntPtr.Zero;
            try {
                if (VCall<QIFn>(res, 0)(res, ref IID_ID3D11Texture2D, out tex) >= 0) {
                    VCall<CopyResourceFn>(_ctx, 47)(_ctx, _desktopTex, tex);
                }
                LastPresentQpc = info.LastPresentTime > 0 ? info.LastPresentTime : Stopwatch.GetTimestamp();
            } finally {
                SafeRelease(ref tex);
                SafeRelease(ref res);
                VCall<ReleaseFrameFn>(_dupl, 14)(_dupl);
            }
            return true;
        }

        public void DrainPendingFrames(int maxFrames) {
            if (!UseDxgi) return;
            for (int i = 0; i < maxFrames; i++) {
                if (!WaitNextFrame(0)) break;
            }
        }

        public bool ReadRegion(int screenX, int screenY, int w, int h, out byte[] pixels) {
            pixels = null;
            if (w <= 0 || h <= 0) return false;
            if (UseDxgi) {
                int relX = screenX - OutputBounds.Left;
                int relY = screenY - OutputBounds.Top;
                int maxW = OutputBounds.Right - OutputBounds.Left;
                int maxH = OutputBounds.Bottom - OutputBounds.Top;
                if (relX < 0) { w += relX; relX = 0; }
                if (relY < 0) { h += relY; relY = 0; }
                if (relX + w > maxW) w = maxW - relX;
                if (relY + h > maxH) h = maxH - relY;
                if (w <= 0 || h <= 0) return false;

                if (_stagingTex == IntPtr.Zero || _stagingW != w || _stagingH != h) {
                    SafeRelease(ref _stagingTex);
                    var sd = new D3D11_TEXTURE2D_DESC {
                        Width = (uint)w,
                        Height = (uint)h,
                        MipLevels = 1,
                        ArraySize = 1,
                        Format = 87,
                        SampleCount = 1,
                        SampleQuality = 0,
                        Usage = 3, // D3D11_USAGE_STAGING
                        BindFlags = 0,
                        CpuAccessFlags = 0x20000, // D3D11_CPU_ACCESS_READ
                        MiscFlags = 0
                    };
                    if (VCall<CreateTexture2DFn>(_dev, 5)(_dev, ref sd, IntPtr.Zero, out _stagingTex) < 0) return false;
                    _stagingW = w;
                    _stagingH = h;
                }

                var box = new D3D11_BOX {
                    Left = (uint)relX,
                    Top = (uint)relY,
                    Front = 0,
                    Right = (uint)(relX + w),
                    Bottom = (uint)(relY + h),
                    Back = 1
                };
                VCall<CopySubresourceRegionFn>(_ctx, 46)(_ctx, _stagingTex, 0, 0, 0, 0, _desktopTex, 0, ref box);

                D3D11_MAPPED_SUBRESOURCE mapped;
                if (VCall<MapFn>(_ctx, 14)(_ctx, _stagingTex, 0, 1, 0, out mapped) < 0) return false;
                try {
                    int rowBytes = w * 4;
                    pixels = new byte[rowBytes * h];
                    for (int y = 0; y < h; y++) {
                        IntPtr srcRow = IntPtr.Add(mapped.pData, y * (int)mapped.RowPitch);
                        Marshal.Copy(srcRow, pixels, y * rowBytes, rowBytes);
                    }
                } finally {
                    VCall<UnmapFn>(_ctx, 15)(_ctx, _stagingTex, 0);
                }
                return true;
            } else {
                IntPtr sdc = Win32.GetDC(IntPtr.Zero);
                IntPtr mdc = Win32.CreateCompatibleDC(sdc);
                var bmi = new Win32.BITMAPINFO();
                bmi.bmiHeader.biSize = (uint)Marshal.SizeOf(typeof(Win32.BITMAPINFOHEADER));
                bmi.bmiHeader.biWidth = w;
                bmi.bmiHeader.biHeight = -h;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                IntPtr bits;
                IntPtr hbmp = Win32.CreateDIBSection(mdc, ref bmi, 0, out bits, IntPtr.Zero, 0);
                IntPtr old = Win32.SelectObject(mdc, hbmp);
                Win32.BitBlt(mdc, 0, 0, w, h, sdc, screenX, screenY, Win32.SRCCOPY);
                LastPresentQpc = Stopwatch.GetTimestamp();
                pixels = new byte[w * h * 4];
                Marshal.Copy(bits, pixels, 0, pixels.Length);
                Win32.SelectObject(mdc, old);
                Win32.DeleteObject(hbmp);
                Win32.DeleteDC(mdc);
                Win32.ReleaseDC(IntPtr.Zero, sdc);
                return true;
            }
        }

        private void CleanupDxgi() {
            UseDxgi = false;
            SafeRelease(ref _stagingTex);
            SafeRelease(ref _desktopTex);
            SafeRelease(ref _dupl);
            SafeRelease(ref _ctx);
            SafeRelease(ref _dev);
            _stagingW = 0;
            _stagingH = 0;
        }

        public void Dispose() {
            CleanupDxgi();
        }
    }

    public static class Runner {
        static Runner() {
            Win32.EnsureDpiAware();
        }

        /// <summary>
        /// Builds the command line for one 100x30 window. WezTerm takes its own options and reads the
        /// .lua file that run.ps1 writes beside the TOML config. A null cmd opens cmd.exe.
        /// </summary>
        private static string LaunchArgs(string exePath, string configPath, string workDir, string cmd) {
            if (Path.GetFileNameWithoutExtension(exePath).Equals("wezterm-gui", StringComparison.OrdinalIgnoreCase)) {
                return string.Format("--config-file \"{0}\" start --always-new-process --cwd \"{1}\" -- {2}",
                    Path.ChangeExtension(configPath, ".lua"), workDir, cmd ?? @"C:\Windows\System32\cmd.exe");
            }
            if (Path.GetFileNameWithoutExtension(exePath).Equals("noctty", StringComparison.OrdinalIgnoreCase)) {
                string dir = string.Format("\"--working-directory={0}\"", workDir);
                return cmd == null ? dir : dir + " -e " + cmd;
            }
            if (Path.GetFileNameWithoutExtension(exePath).Equals("WindowsTerminal", StringComparison.OrdinalIgnoreCase)) {
                return string.Format("--size 100,30 -d \"{0}\" {1}", workDir, cmd ?? @"C:\Windows\System32\cmd.exe");
            }
            string args = string.Format("--config \"{0}\" --cols 100 --rows 30 --dir \"{1}\"", configPath, workDir);
            if (Path.GetFileNameWithoutExtension(exePath).Equals("bloodterm", StringComparison.OrdinalIgnoreCase)) {
                args += @" --session-pipe \\.\pipe\bt-bench-" + Guid.NewGuid().ToString("N");
            }
            return cmd == null ? args : args + string.Format(" --cmd \"{0}\"", cmd);
        }

        /// <summary>
        /// Windows Terminal has no setting for a steady cursor, and a blink would count as a typed
        /// character. Its prompt asks for a steady block instead.
        /// </summary>
        private static string PromptFor(string exePath, string prompt) {
            bool blinks = Path.GetFileNameWithoutExtension(exePath).Equals("WindowsTerminal", StringComparison.OrdinalIgnoreCase);
            return blinks ? "$E[2 q" + prompt : prompt;
        }

        private static double QpcToMs(long deltaQpc) {
            return deltaQpc * 1000.0 / Stopwatch.Frequency;
        }

        private static double Percentile(double[] sorted, double p) {
            if (sorted == null || sorted.Length == 0) return 0.0;
            if (sorted.Length == 1) return sorted[0];
            double rank = (p / 100.0) * (sorted.Length - 1);
            int lo = (int)Math.Floor(rank);
            int hi = (int)Math.Ceiling(rank);
            if (lo == hi) return sorted[lo];
            double frac = rank - lo;
            return sorted[lo] + (sorted[hi] - sorted[lo]) * frac;
        }

        private static int CountChangedPixels(byte[] a, byte[] b, int rgbThreshold) {
            if (a == null || b == null || a.Length != b.Length) return 0;
            int diff = 0;
            for (int i = 0; i < a.Length; i += 4) {
                int db = Math.Abs(a[i] - b[i]);
                int dg = Math.Abs(a[i + 1] - b[i + 1]);
                int dr = Math.Abs(a[i + 2] - b[i + 2]);
                if (db + dg + dr > rgbThreshold) diff++;
            }
            return diff;
        }

        /// <summary>
        /// Checks whether a captured client-area image shows rendered shell prompt text on top of
        /// a uniform dark terminal background (not a blank window and not just a single cursor cell).
        /// </summary>
        private static bool HasRenderedShellPrompt(byte[] pixels, int w, int h) {
            if (pixels == null || w < 160 || h < 80) return false;
            // Sample bottom-right interior to confirm dark uniform terminal background.
            int bgX = w - 24;
            int bgY = h - 24;
            int baseIdx = (bgY * w + bgX) * 4;
            int bgB = pixels[baseIdx], bgG = pixels[baseIdx + 1], bgR = pixels[baseIdx + 2];
            if (bgR > 70 || bgG > 70 || bgB > 70) return false;

            for (int dy = -6; dy <= 6; dy += 6) {
                for (int dx = -6; dx <= 6; dx += 6) {
                    int idx = ((bgY + dy) * w + (bgX + dx)) * 4;
                    int d = Math.Abs(pixels[idx] - bgB) + Math.Abs(pixels[idx + 1] - bgG) + Math.Abs(pixels[idx + 2] - bgR);
                    if (d > 24) return false;
                }
            }

            int scanW = Math.Min(w - 8, 720);
            int scanH = Math.Min(h - 8, 260);
            int fgCount = 0;
            int minX = int.MaxValue, maxX = -1;
            for (int y = 4; y < scanH; y++) {
                int rowOff = y * w * 4;
                for (int x = 4; x < scanW; x++) {
                    int idx = rowOff + x * 4;
                    int d = Math.Abs(pixels[idx] - bgB) + Math.Abs(pixels[idx + 1] - bgG) + Math.Abs(pixels[idx + 2] - bgR);
                    if (d > 60) {
                        fgCount++;
                        if (x < minX) minX = x;
                        if (x > maxX) maxX = x;
                    }
                }
            }
            return fgCount >= 160 && (maxX - minX) >= 120;
        }

        private static bool GetClientScreenBox(IntPtr hwnd, out int sx, out int sy, out int cw, out int ch) {
            sx = sy = cw = ch = 0;
            Win32.RECT cr;
            if (!Win32.GetClientRect(hwnd, out cr)) return false;
            cw = cr.Right - cr.Left;
            ch = cr.Bottom - cr.Top;
            if (cw < 100 || ch < 80) return false;
            var pt = new Win32.POINT { X = 0, Y = 0 };
            if (!Win32.ClientToScreen(hwnd, ref pt)) return false;
            sx = pt.X;
            sy = pt.Y;
            return true;
        }

        private static bool WaitForWindowAndPrompt(
            ManagedTerminal term,
            ScreenCapturer cap,
            int timeoutMs,
            bool requireUnobstructed,
            out double visibleMs,
            out double promptMs,
            out bool occluded)
        {
            visibleMs = -1;
            promptMs = -1;
            occluded = false;
            var sw = Stopwatch.StartNew();

            IntPtr hwnd = IntPtr.Zero;
            long visibleQpc = 0;
            while (sw.ElapsedMilliseconds < timeoutMs) {
                if (term.HasExited) return false;
                hwnd = Win32.FindVisibleWindowForPid(term.Pid);
                if (hwnd != IntPtr.Zero) {
                    visibleQpc = Stopwatch.GetTimestamp();
                    visibleMs = QpcToMs(visibleQpc - term.LaunchQpc);
                    term.Hwnd = hwnd;
                    break;
                }
                Thread.Sleep(1);
            }
            if (hwnd == IntPtr.Zero) return false;

            int occludedStreak = 0;
            long minValidPresentQpc = Math.Max(term.LaunchQpc + (Stopwatch.Frequency / 50), visibleQpc - (Stopwatch.Frequency / 20));
            bool sawFreshFrame = !cap.UseDxgi || (cap.LastPresentQpc >= minValidPresentQpc);
            var sinceVisSw = Stopwatch.StartNew();
            while (sw.ElapsedMilliseconds < timeoutMs) {
                if (term.HasExited) return false;
                int sx, sy, cw, ch;
                if (!GetClientScreenBox(hwnd, out sx, out sy, out cw, out ch)) {
                    Thread.Sleep(2);
                    continue;
                }

                // Verify top-left prompt area and bottom-right background sample are not covered by another window.
                bool topClear = Win32.IsClientPointUnobstructed(hwnd, Math.Min(cw / 4, 160), Math.Min(ch / 6, 60));
                bool botClear = Win32.IsClientPointUnobstructed(hwnd, Math.Min(cw - 24, 770), Math.Min(ch - 24, 290));
                if (!topClear || !botClear) {
                    occludedStreak++;
                    if (requireUnobstructed && occludedStreak > 25) {
                        occluded = true;
                        return false;
                    }
                    Thread.Sleep(10);
                    continue;
                }
                occludedStreak = 0;

                if (cap.UseDxgi) {
                    if (cap.WaitNextFrame(15) && cap.LastPresentQpc >= minValidPresentQpc) {
                        sawFreshFrame = true;
                    }
                    if (!sawFreshFrame && sinceVisSw.ElapsedMilliseconds < 120) continue;
                }

                int rx = sx + 6;
                int ry = sy + 6;
                int rw = Math.Min(cw - 12, 800);
                int rh = Math.Min(ch - 12, 320);
                byte[] px;
                if (cap.ReadRegion(rx, ry, rw, rh, out px) && HasRenderedShellPrompt(px, rw, rh)) {
                    long ts = (cap.LastPresentQpc >= minValidPresentQpc) ? cap.LastPresentQpc : Stopwatch.GetTimestamp();
                    promptMs = QpcToMs(ts - term.LaunchQpc);
                    return true;
                }
                if (!cap.UseDxgi) Thread.Sleep(4);
            }
            return false;
        }

        /// <summary>
        /// Waits until the client area has stayed in one place for quietMs, since a tiling window
        /// manager may move a new window after it first appears.
        /// </summary>
        private static bool WaitForSettledClientBox(IntPtr hwnd, int quietMs, int timeoutMs, out int sx, out int sy, out int cw, out int ch) {
            if (!GetClientScreenBox(hwnd, out sx, out sy, out cw, out ch)) return false;
            var total = Stopwatch.StartNew();
            var quiet = Stopwatch.StartNew();
            while (quiet.ElapsedMilliseconds < quietMs) {
                if (total.ElapsedMilliseconds > timeoutMs) return false;
                Thread.Sleep(15);
                int nx, ny, nw, nh;
                if (!GetClientScreenBox(hwnd, out nx, out ny, out nw, out nh)) return false;
                if (nx != sx || ny != sy || nw != cw || nh != ch) {
                    sx = nx; sy = ny; cw = nw; ch = nh;
                    quiet.Restart();
                }
            }
            return true;
        }

        private static bool WaitForPixelsStable(ScreenCapturer cap, int rx, int ry, int rw, int rh, int quietMs, int timeoutMs) {
            var totalSw = Stopwatch.StartNew();
            var quietSw = Stopwatch.StartNew();
            if (cap.UseDxgi) cap.DrainPendingFrames(4);
            byte[] prev;
            if (!cap.ReadRegion(rx, ry, rw, rh, out prev)) return false;
            while (totalSw.ElapsedMilliseconds < timeoutMs) {
                if (cap.UseDxgi) {
                    if (!cap.WaitNextFrame(25)) {
                        if (quietSw.ElapsedMilliseconds >= quietMs) return true;
                        continue;
                    }
                } else {
                    Thread.Sleep(25);
                }
                byte[] cur;
                if (!cap.ReadRegion(rx, ry, rw, rh, out cur)) continue;
                int diff = CountChangedPixels(prev, cur, 30);
                if (diff >= 6) {
                    prev = cur;
                    quietSw.Restart();
                } else if (quietSw.ElapsedMilliseconds >= quietMs) {
                    return true;
                }
            }
            return true;
        }

        public static StartupResult MeasureStartup(string exePath, string configPath, string workDir) {
            var res = new StartupResult();
            var env = new Dictionary<string, string> {
                { "SHELL", @"C:\Windows\System32\cmd.exe" },
                { "PROMPT", PromptFor(exePath, "BENCH_PROMPT_READY_0123456789$G ") }
            };
            string args = LaunchArgs(exePath, configPath, workDir, null);

            Win32.timeBeginPeriod(1);
            try {
                using (var cap = new ScreenCapturer(100, 100)) {
                    res.CaptureBackend = cap.BackendName;
                    cap.DrainPendingFrames(4);
                    using (var term = ManagedTerminal.Launch(exePath, args, workDir, env)) {
                        try {
                            double visMs, promptMs;
                            bool occluded;
                            if (WaitForWindowAndPrompt(term, cap, 15000, true, out visMs, out promptMs, out occluded)) {
                                res.Ok = true;
                                res.VisibleMs = visMs;
                                res.PromptMs = promptMs;
                            } else {
                                res.VisibleMs = visMs;
                                if (visMs < 0) res.Error = "Window never became visible within 15s";
                                else if (occluded) res.Error = "Window opened behind another window (occluded); prompt frame could not be observed";
                                else res.Error = "Shell prompt pixels did not appear within 15s";
                            }
                        } finally {
                            term.CloseAndKill(1000);
                        }
                    }
                }
            } finally {
                Win32.timeEndPeriod(1);
            }
            return res;
        }

        public static MemoryResult MeasureIdleMemory(string exePath, string configPath, string workDir, int idleMs) {
            var res = new MemoryResult();
            var env = new Dictionary<string, string> {
                { "SHELL", @"C:\Windows\System32\cmd.exe" },
                { "PROMPT", PromptFor(exePath, "BENCH_PROMPT_READY_0123456789$G ") }
            };
            string args = LaunchArgs(exePath, configPath, workDir, null);

            using (var cap = new ScreenCapturer(100, 100))
            using (var term = ManagedTerminal.Launch(exePath, args, workDir, env)) {
                try {
                    double visMs, promptMs;
                    bool occluded;
                    if (!WaitForWindowAndPrompt(term, cap, 15000, true, out visMs, out promptMs, out occluded)) {
                        if (occluded && visMs >= 0) {
                            // Memory counters do not require unobstructed pixels; give shell 1s to settle.
                            Thread.Sleep(1000);
                        } else {
                            res.Error = "Terminal did not reach shell prompt for idle memory measurement";
                            return res;
                        }
                    }
                    Thread.Sleep(idleMs);
                    if (term.HasExited) {
                        res.Error = "Terminal exited prematurely during idle wait";
                        return res;
                    }
                    long priv, ws;
                    if (term.TryReadMemory(out priv, out ws)) {
                        res.Ok = true;
                        res.PrivateBytes = priv;
                        res.WorkingSetBytes = ws;
                    } else {
                        res.Error = "Could not read the terminal's memory";
                    }
                } finally {
                    term.CloseAndKill(1000);
                }
            }
            return res;
        }

        private static bool IsGreenSentinelFrame(byte[] px) {
            if (px == null || px.Length < 400) return false;
            int total = px.Length / 4;
            int green = 0;
            for (int i = 0; i < px.Length; i += 16) {
                int b = px[i], g = px[i + 1], r = px[i + 2];
                if (g > 160 && r < 60 && b > 30 && b < 140) green++;
            }
            return green * 4 > total / 2;
        }

        public static ThroughputResult MeasureThroughputAndMemory(
            string exePath,
            string configPath,
            string workDir,
            string helperExe,
            string corpusPath,
            string tempDir,
            int timeoutMs)
        {
            var res = new ThroughputResult();
            string nonce = Guid.NewGuid().ToString("N").Substring(0, 10);
            string timingPath = Path.Combine(tempDir, "tp_" + nonce + ".txt");
            string doneEvName = "Local\\bloodterm_bench_done_" + nonce;

            var env = new Dictionary<string, string> {
                { "SHELL", @"C:\Windows\System32\cmd.exe" }
            };
            string cmd = string.Format("{0} throughput {1} {2} {3} {4}", helperExe, corpusPath, nonce, timingPath, doneEvName);
            string args = LaunchArgs(exePath, configPath, workDir, cmd);

            Win32.timeBeginPeriod(1);
            try {
            using (var doneEv = new EventWaitHandle(false, EventResetMode.ManualReset, doneEvName))
            using (var cap = new ScreenCapturer(100, 100)) {
                res.CaptureBackend = cap.BackendName;
                using (var term = ManagedTerminal.Launch(exePath, args, workDir, env)) {
                    try {
                        var sw = Stopwatch.StartNew();
                        IntPtr hwnd = IntPtr.Zero;
                        while (sw.ElapsedMilliseconds < 15000) {
                            if (term.HasExited) {
                                res.Error = "Terminal exited before window appeared";
                                return res;
                            }
                            hwnd = Win32.FindVisibleWindowForPid(term.Pid);
                            if (hwnd != IntPtr.Zero) {
                                term.Hwnd = hwnd;
                                break;
                            }
                            Thread.Sleep(5);
                        }
                        if (hwnd == IntPtr.Zero) {
                            res.Error = "Terminal window did not appear";
                            return res;
                        }

                        string doneMarker = "BENCH_DONE_" + nonce;
                        long tTitleDone = 0;
                        long tFrameDone = 0;

                        while (sw.ElapsedMilliseconds < timeoutMs) {
                            if (term.HasExited) {
                                res.Error = "Terminal exited before corpus completion";
                                return res;
                            }
                            if (tTitleDone == 0) {
                                string title = Win32.GetTitle(hwnd);
                                if (title.IndexOf(doneMarker, StringComparison.Ordinal) >= 0) {
                                    tTitleDone = Stopwatch.GetTimestamp();
                                }
                            }
                            if (tTitleDone > 0 && tFrameDone == 0) {
                                int sx, sy, cw, ch;
                                if (GetClientScreenBox(hwnd, out sx, out sy, out cw, out ch)) {
                                    if (cap.UseDxgi) cap.WaitNextFrame(15);
                                    byte[] px;
                                    if (cap.ReadRegion(sx + cw / 3, sy + ch / 3, 64, 64, out px) && IsGreenSentinelFrame(px)) {
                                        tFrameDone = (cap.LastPresentQpc > tTitleDone) ? cap.LastPresentQpc : Stopwatch.GetTimestamp();
                                    }
                                }
                            }
                            if (tTitleDone > 0 && (tFrameDone > 0 || (Stopwatch.GetTimestamp() - tTitleDone) > Stopwatch.Frequency / 2)) {
                                break;
                            }
                            if (tTitleDone == 0) Thread.Sleep(1);
                        }

                        if (tTitleDone == 0) {
                            res.Error = "Timed out waiting for terminal to consume 20 MB corpus (OSC 0 title sync)";
                            return res;
                        }

                        // Wait briefly for BenchHelper to flush its timing file (after ESC[6n] reply)
                        // and for memory to settle after the corpus.
                        var waitTiming = Stopwatch.StartNew();
                        while (!File.Exists(timingPath) && waitTiming.ElapsedMilliseconds < 12000) {
                            Thread.Sleep(10);
                        }
                        Thread.Sleep(200);

                        long priv, ws;
                        if (term.TryReadMemory(out priv, out ws)) {
                            res.PostCorpusPrivateBytes = priv;
                            res.PostCorpusWorkingSetBytes = ws;
                        }

                        // Allow BenchHelper to exit 0 so terminal closes cleanly.
                        doneEv.Set();

                        if (!File.Exists(timingPath)) {
                            res.Error = "Helper timing file was not written";
                            return res;
                        }

                        var kv = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                        foreach (string line in File.ReadAllLines(timingPath)) {
                            int eq = line.IndexOf('=');
                            if (eq > 0) kv[line.Substring(0, eq)] = line.Substring(eq + 1);
                        }

                        long tEmitStart = long.Parse(kv["t_emit_start"], CultureInfo.InvariantCulture);
                        long tWriteDone = long.Parse(kv["t_write_done"], CultureInfo.InvariantCulture);
                        long tCprDone = long.Parse(kv["t_cpr_done"], CultureInfo.InvariantCulture);
                        long bytes = long.Parse(kv["bytes"], CultureInfo.InvariantCulture);

                        res.Bytes = bytes;
                        res.WriteMs = QpcToMs(tWriteDone - tEmitStart);
                        res.Cpr6nMs = tCprDone > 0 ? QpcToMs(tCprDone - tEmitStart) : -1;
                        res.CprReply = kv.ContainsKey("cpr_reply") ? kv["cpr_reply"] : "";
                        res.TitleConsumedMs = QpcToMs(tTitleDone - tEmitStart);
                        res.FrameRenderedMs = tFrameDone > 0 ? QpcToMs(tFrameDone - tEmitStart) : -1;
                        double mb = bytes / (1024.0 * 1024.0);
                        res.ThroughputMBs = res.TitleConsumedMs > 0 ? (mb / (res.TitleConsumedMs / 1000.0)) : 0;
                        res.Ok = true;
                    } finally {
                        doneEv.Set();
                        try { if (File.Exists(timingPath)) File.Delete(timingPath); } catch { }
                        term.CloseAndKill(1500);
                    }
                }
            }
            } finally { Win32.timeEndPeriod(1); }
            return res;
        }

        private static bool EnsureForeground(IntPtr hwnd, uint pid, int timeoutMs) {
            var sw = Stopwatch.StartNew();
            while (sw.ElapsedMilliseconds < timeoutMs) {
                if (Win32.IsForegroundOwnedBy(hwnd, pid)) return true;
                Win32.BringWindowToTop(hwnd);
                Win32.SetForegroundWindow(hwnd);
                Thread.Sleep(20);
            }
            return Win32.IsForegroundOwnedBy(hwnd, pid);
        }

        private static bool SafeSendKeys(IntPtr targetHwnd, uint targetPid, Win32.INPUT[] inputs) {
            // Hard safety requirement: verify foreground window belongs to our launched PID
            // immediately before EVERY injected key.
            if (!Win32.IsForegroundOwnedBy(targetHwnd, targetPid)) {
                return false;
            }
            uint sent = Win32.SendInput((uint)inputs.Length, inputs, Marshal.SizeOf(typeof(Win32.INPUT)));
            return sent == inputs.Length;
        }

        private static bool MeasureKeySeries(
            IntPtr hwnd,
            uint pid,
            ScreenCapturer cap,
            int rx, int ry, int rw, int rh,
            int keyCount,
            bool loaded,
            out double[] samplesMs,
            out bool aborted,
            out string error)
        {
            samplesMs = new double[0];
            aborted = false;
            error = "";
            var list = new List<double>(keyCount);
            int startX, startY, startW, startH;
            if (!GetClientScreenBox(hwnd, out startX, out startY, out startW, out startH)) {
                error = "Failed to get client rect before typing";
                return false;
            }

            for (int k = 0; k < keyCount; k++) {
                // Every 25 keys, clear the cmd.exe line with Escape (unmeasured) so text never wraps.
                if (k > 0 && (k % 25) == 0) {
                    var esc = new[] { Win32.MakeKeyInput(0x1B, false), Win32.MakeKeyInput(0x1B, true) };
                    if (!SafeSendKeys(hwnd, pid, esc)) {
                        aborted = true;
                        error = "Foreground focus lost before Escape reset; run aborted for safety";
                        return false;
                    }
                    Thread.Sleep(140);
                }

                // Capture current pixels of the watched region as baseline.
                if (cap.UseDxgi) {
                    cap.DrainPendingFrames(loaded ? 2 : 4);
                }
                byte[] baseline;
                if (!cap.ReadRegion(rx, ry, rw, rh, out baseline)) {
                    error = "Failed to capture baseline frame";
                    return false;
                }

                ushort vk = (ushort)(0x41 + (k % 25)); // 'A'..'Y'
                var keyPress = new[] { Win32.MakeKeyInput(vk, false), Win32.MakeKeyInput(vk, true) };

                long tInject = Stopwatch.GetTimestamp();
                if (!SafeSendKeys(hwnd, pid, keyPress)) {
                    aborted = true;
                    error = "Foreground window did not match launched PID immediately before key injection; run aborted";
                    return false;
                }

                double sampleMs = -1;
                var waitSw = Stopwatch.StartNew();
                while (waitSw.ElapsedMilliseconds < 1500) {
                    if (!Win32.IsForegroundOwnedBy(hwnd, pid)) {
                        aborted = true;
                        error = string.Format("Foreground focus lost while awaiting pixel change after key #{0}; aborted", k);
                        return false;
                    }
                    if (cap.UseDxgi) {
                        if (!cap.WaitNextFrame(25)) continue;
                    }
                    byte[] cur;
                    if (!cap.ReadRegion(rx, ry, rw, rh, out cur)) continue;
                    int changed = CountChangedPixels(baseline, cur, 30);
                    if (changed >= 6) {
                        long presentQpc = (cap.LastPresentQpc > tInject) ? cap.LastPresentQpc : Stopwatch.GetTimestamp();
                        sampleMs = QpcToMs(presentQpc - tInject);
                        break;
                    }
                    if (!cap.UseDxgi) Thread.Sleep(1);
                }

                if (sampleMs < 0) {
                    int nx, ny, nw, nh;
                    if (!GetClientScreenBox(hwnd, out nx, out ny, out nw, out nh)
                        || nx != startX || ny != startY || nw != startW || nh != startH
                        || !Win32.IsClientPointUnobstructed(hwnd, rx - nx + rw / 2, ry - ny + rh / 4)) {
                        aborted = true;
                        error = string.Format("Window moved or was covered while awaiting key #{0}; aborted", k);
                        return false;
                    }
                    error = string.Format("No pixel change detected within 1500ms after key #{0} (vk=0x{1:X2})", k, vk);
                    return false;
                }
                list.Add(sampleMs);

                // Deterministic spread across 0..16ms avoids phase-locking to 60Hz VSync.
                Thread.Sleep(55 + ((k * 7) % 17));
            }

            samplesMs = list.ToArray();
            return true;
        }

        public static TypingResult MeasureTypingLatency(
            string exePath,
            string configPath,
            string workDir,
            string helperExe,
            int keyCount)
        {
            var res = new TypingResult();
            var env = new Dictionary<string, string> {
                { "SHELL", @"C:\Windows\System32\cmd.exe" },
                { "PROMPT", PromptFor(exePath, "BENCH_TYPING$G ") }
            };

            // Part A: Idle typing latency in single pane
            string idleArgs = LaunchArgs(exePath, configPath, workDir, null);
            using (var cap = new ScreenCapturer(100, 100)) {
                res.CaptureBackend = cap.BackendName;
                using (var term = ManagedTerminal.Launch(exePath, idleArgs, workDir, env)) {
                    try {
                        var visSw = Stopwatch.StartNew();
                        IntPtr hwnd = IntPtr.Zero;
                        while (visSw.ElapsedMilliseconds < 15000) {
                            if (term.HasExited) {
                                res.Error = "Idle typing terminal exited before window appeared";
                                return res;
                            }
                            hwnd = Win32.FindVisibleWindowForPid(term.Pid);
                            if (hwnd != IntPtr.Zero) { term.Hwnd = hwnd; break; }
                            Thread.Sleep(5);
                        }
                        if (hwnd == IntPtr.Zero) {
                            res.Error = "Idle typing window never appeared";
                            return res;
                        }
                        if (!EnsureForeground(hwnd, term.Pid, 1500)) {
                            res.Aborted = true;
                            res.Error = "Could not verify foreground focus on launched terminal (idle); aborted";
                            return res;
                        }

                        double visMs, promptMs;
                        bool occluded;
                        if (!WaitForWindowAndPrompt(term, cap, 10000, true, out visMs, out promptMs, out occluded)) {
                            res.Aborted = occluded;
                            res.Error = occluded ? "Idle typing window was occluded; aborted" : "Idle typing window did not reach shell prompt";
                            return res;
                        }
                        int sx, sy, cw, ch;
                        if (!WaitForSettledClientBox(term.Hwnd, 400, 4000, out sx, out sy, out cw, out ch)) {
                            res.Error = "Idle typing window did not settle in one place";
                            return res;
                        }
                        int rx = sx + 8, ry = sy + 8, rw = Math.Min(cw - 16, 900), rh = Math.Min(ch - 16, 400);
                        WaitForPixelsStable(cap, rx, ry, rw, rh, 250, 3000);

                        double[] idleSamples;
                        bool aborted;
                        string err;
                        if (!MeasureKeySeries(term.Hwnd, term.Pid, cap, rx, ry, rw, rh, keyCount, false, out idleSamples, out aborted, out err)) {
                            res.Aborted = aborted;
                            res.Error = "Idle typing failed: " + err;
                            return res;
                        }
                        res.IdleSamplesMs = idleSamples;
                        double[] sorted = (double[])idleSamples.Clone();
                        Array.Sort(sorted);
                        res.IdleP50Ms = Percentile(sorted, 50);
                        res.IdleP95Ms = Percentile(sorted, 95);
                    } finally {
                        term.CloseAndKill(1000);
                    }
                }
            }

            // Part B: Loaded typing latency while a second split pane floods output
            string stopEvName = "Local\\bloodterm_bench_flood_" + Guid.NewGuid().ToString("N").Substring(0, 10);
            string floodCmd = string.Format("{0} flood {1}", helperExe, stopEvName);
            string floodArgs = LaunchArgs(exePath, configPath, workDir, floodCmd);

            using (var stopEv = new EventWaitHandle(false, EventResetMode.ManualReset, stopEvName))
            using (var cap = new ScreenCapturer(100, 100))
            using (var term = ManagedTerminal.Launch(exePath, floodArgs, workDir, env)) {
                try {
                    var sw = Stopwatch.StartNew();
                    IntPtr hwnd = IntPtr.Zero;
                    while (sw.ElapsedMilliseconds < 15000) {
                        if (term.HasExited) {
                            res.Error = "Loaded typing terminal exited before window appeared";
                            return res;
                        }
                        hwnd = Win32.FindVisibleWindowForPid(term.Pid);
                        if (hwnd != IntPtr.Zero) { term.Hwnd = hwnd; break; }
                        Thread.Sleep(5);
                    }
                    if (hwnd == IntPtr.Zero) {
                        res.Error = "Loaded typing window never appeared";
                        return res;
                    }
                    if (!EnsureForeground(hwnd, term.Pid, 1500)) {
                        res.Aborted = true;
                        res.Error = "Could not verify foreground focus on launched terminal (loaded); aborted";
                        return res;
                    }
                    Thread.Sleep(1500);

                    // Split right (Ctrl+Shift+O on Windows default keymap) to open a focused interactive shell
                    // in the right pane while the left pane keeps flooding output.
                    var splitChord = new[] {
                        Win32.MakeKeyInput(0x11, false), // VK_CONTROL
                        Win32.MakeKeyInput(0x10, false), // VK_SHIFT
                        Win32.MakeKeyInput(0x4F, false), // 'O'
                        Win32.MakeKeyInput(0x4F, true),
                        Win32.MakeKeyInput(0x10, true),
                        Win32.MakeKeyInput(0x11, true)
                    };
                    if (!SafeSendKeys(hwnd, term.Pid, splitChord)) {
                        res.Aborted = true;
                        res.Error = "Foreground focus lost before split chord; aborted";
                        return res;
                    }

                    // Wait up to 4s for the right split pane shell prompt to appear.
                    int sx = 0, sy = 0, cw = 0, ch = 0;
                    int lx = 0, ly = 0, lw = 0, lh = 0;
                    int rx = 0, ry = 0, rw = 0, rh = 0;
                    var splitSw = Stopwatch.StartNew();
                    bool rightPromptReady = false;
                    while (splitSw.ElapsedMilliseconds < 4000) {
                        if (GetClientScreenBox(hwnd, out sx, out sy, out cw, out ch)) {
                            lx = sx + 8; ly = sy + 8; lw = (cw / 2) - 16; lh = Math.Min(ch - 16, 400);
                            rx = sx + (cw / 2) + 8; ry = sy + 8; rw = (cw / 2) - 16; rh = Math.Min(ch - 16, 400);
                            if (cap.UseDxgi) cap.WaitNextFrame(40);
                            byte[] rpx;
                            if (cap.ReadRegion(rx, ry, rw, rh, out rpx) && HasRenderedShellPrompt(rpx, rw, rh)) {
                                rightPromptReady = true;
                                break;
                            }
                        }
                        Thread.Sleep(25);
                    }
                    if (!rightPromptReady) {
                        res.Error = "Right split pane shell prompt did not render within 4s after Ctrl+Shift+O";
                        return res;
                    }
                    if (!WaitForSettledClientBox(hwnd, 400, 4000, out sx, out sy, out cw, out ch)) {
                        res.Error = "Loaded typing window did not settle in one place";
                        return res;
                    }
                    lx = sx + 8; ly = sy + 8; lw = (cw / 2) - 16; lh = Math.Min(ch - 16, 400);
                    rx = sx + (cw / 2) + 8; ry = sy + 8; rw = (cw / 2) - 16; rh = Math.Min(ch - 16, 400);
                    WaitForPixelsStable(cap, rx, ry, rw, rh, 250, 3000);

                    // Empirically verify left pane is flooding AND right pane is static before typing.
                    if (cap.UseDxgi) cap.DrainPendingFrames(2);
                    byte[] left1, right1;
                    cap.ReadRegion(lx, ly, lw, lh, out left1);
                    cap.ReadRegion(rx, ry, rw, rh, out right1);
                    int bestLeftDiff = 0;
                    int worstRightDiff = 0;
                    var verifySw = Stopwatch.StartNew();
                    while (verifySw.ElapsedMilliseconds < 450) {
                        Thread.Sleep(90);
                        if (cap.UseDxgi) cap.WaitNextFrame(80);
                        byte[] left2, right2;
                        cap.ReadRegion(lx, ly, lw, lh, out left2);
                        cap.ReadRegion(rx, ry, rw, rh, out right2);
                        int ld = CountChangedPixels(left1, left2, 30);
                        int rd = CountChangedPixels(right1, right2, 30);
                        if (ld > bestLeftDiff) bestLeftDiff = ld;
                        if (rd > worstRightDiff) worstRightDiff = rd;
                        if (bestLeftDiff >= 500 && verifySw.ElapsedMilliseconds >= 180) break;
                    }

                    res.LeftFloodDiffPixels = bestLeftDiff;
                    res.RightQuietDiffPixels = worstRightDiff;

                    if (res.LeftFloodDiffPixels < 200) {
                        res.Error = string.Format("Left flood pane did not visibly flood output (diff={0} px)", res.LeftFloodDiffPixels);
                        return res;
                    }
                    if (res.RightQuietDiffPixels > 20) {
                        res.Error = string.Format("Right split pane was not visually isolated from flood (quiet diff={0} px)", res.RightQuietDiffPixels);
                        return res;
                    }

                    double[] loadedSamples;
                    bool aborted;
                    string err;
                    if (!MeasureKeySeries(hwnd, term.Pid, cap, rx, ry, rw, rh, keyCount, true, out loadedSamples, out aborted, out err)) {
                        res.Aborted = aborted;
                        res.Error = "Loaded typing failed: " + err;
                        return res;
                    }
                    res.LoadedSamplesMs = loadedSamples;
                    double[] sorted = (double[])loadedSamples.Clone();
                    Array.Sort(sorted);
                    res.LoadedP50Ms = Percentile(sorted, 50);
                    res.LoadedP95Ms = Percentile(sorted, 95);
                    res.Ok = true;
                } finally {
                    stopEv.Set();
                    Thread.Sleep(100);
                    term.CloseAndKill(1000);
                }
            }
            return res;
        }
    }
}
