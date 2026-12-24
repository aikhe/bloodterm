using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

/// <summary>
/// Console helper launched inside the terminal under test for deterministic corpus generation,
/// throughput emission + ConPTY/terminal sync, and second-pane output flooding.
/// </summary>
public static class BenchHelper {
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr GetStdHandle(int nStdHandle);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetConsoleMode(IntPtr hConsoleHandle, out uint lpMode);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetConsoleMode(IntPtr hConsoleHandle, uint dwMode);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetConsoleOutputCP(uint wCodePageID);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool WriteFile(IntPtr hFile, byte[] lpBuffer, uint nNumberOfBytesToWrite, out uint lpNumberOfBytesWritten, IntPtr lpOverlapped);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetNumberOfConsoleInputEvents(IntPtr hConsoleInput, out uint lpcNumberOfEvents);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern uint WaitForSingleObject(IntPtr hHandle, uint dwMilliseconds);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool ReadConsoleInputW(IntPtr hConsoleInput, [Out] INPUT_RECORD[] lpBuffer, uint nLength, out uint lpNumberOfEventsRead);

    [StructLayout(LayoutKind.Explicit)]
    struct INPUT_RECORD {
        [FieldOffset(0)] public ushort EventType;
        [FieldOffset(4)] public int bKeyDown;
        [FieldOffset(8)] public ushort wRepeatCount;
        [FieldOffset(10)] public ushort wVirtualKeyCode;
        [FieldOffset(12)] public ushort wVirtualScanCode;
        [FieldOffset(14)] public char UnicodeChar;
        [FieldOffset(16)] public uint dwControlKeyState;
    }

    const int STD_INPUT_HANDLE = -10;
    const int STD_OUTPUT_HANDLE = -11;
    const uint ENABLE_PROCESSED_INPUT = 0x0001;
    const uint ENABLE_LINE_INPUT = 0x0002;
    const uint ENABLE_ECHO_INPUT = 0x0004;
    const uint ENABLE_VIRTUAL_TERMINAL_INPUT = 0x0200;
    const uint ENABLE_VIRTUAL_TERMINAL_PROCESSING = 0x0004;
    const uint DISABLE_NEWLINE_AUTO_RETURN = 0x0008;

    static ulong NextU64(ref ulong state) {
        ulong z = (state += 0x9E3779B97F4A7C15UL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
        return z ^ (z >> 31);
    }

    static int GenerateCorpus(ulong seed, long targetBytes, string outPath) {
        string[] asciiTokens = {
            "INFO", "WARN", "DEBUG", "TRACE", "worker", "render", "parser", "grid",
            "frame", "scrollback", "latency", "throughput", "dispatch", "pipeline",
            "glyph", "atlas", "buffer", "surface", "swapchain", "commit"
        };
        string[] unicodeSamples = {
            "caf\u00E9 na\u00EFve \u00FCber stra\u00DFe \u03B1\u03B2\u03B3\u03B4 \u041F\u0440\u0438\u0432\u0435\u0442",
            "\u65E5\u672C\u8A9E\u30C6\u30B9\u30C8 \u4E2D\u6587\u6F22\u5B57 \uD55C\uAD6D\uC5B4\uBB38\uC790",
            "\u250C\u2500\u252C\u2500\u2510\u2502box\u2502\u2514\u2500\u2534\u2500\u2518 \u2554\u2550\u2557\u255A\u2550\u255D \u2192\u2190\u2191\u2193",
            "status \u2705 ok \u26A1 fast \uD83D\uDE80 build \uD83D\uDD25 diff \u2248 0.0%"
        };

        ulong state = seed;
        long written = 0;
        long lineNo = 0;
        long asciiBytes = 0, sgrBytes = 0, uniBytes = 0;
        var sb = new StringBuilder(131072);
        var enc = new UTF8Encoding(false);

        using (var fs = new FileStream(outPath, FileMode.Create, FileAccess.Write, FileShare.Read, 131072)) {
            while (written < targetBytes) {
                sb.Clear();
                while (sb.Length < 60000 && written + sb.Length < targetBytes) {
                    ulong r = NextU64(ref state);
                    int kind = (int)(r % 20UL);
                    int before = sb.Length;
                    if (kind < 8) {
                        // ~40% plain ASCII
                        string t1 = asciiTokens[NextU64(ref state) % (ulong)asciiTokens.Length];
                        string t2 = asciiTokens[NextU64(ref state) % (ulong)asciiTokens.Length];
                        uint v1 = (uint)(NextU64(ref state) & 0xFFFFUL);
                        uint v2 = (uint)(NextU64(ref state) & 0xFFFFFFUL);
                        sb.AppendFormat(CultureInfo.InvariantCulture,
                            "[{0:D7}] {1,-10} {2,-10} seq={3:D5} hash={4:x6} payload=abcdefghijklmnopqrstuvwxyz0123456789\r\n",
                            lineNo, t1, t2, v1, v2);
                        asciiBytes += (sb.Length - before);
                    } else if (kind < 15) {
                        // ~35% SGR color (16-color, 256-color, truecolor, attributes)
                        int fg256 = 16 + (int)(NextU64(ref state) % 216UL);
                        int cr = (int)(NextU64(ref state) & 0xFFUL);
                        int cg = (int)(NextU64(ref state) & 0xFFUL);
                        int cb = (int)(NextU64(ref state) & 0xFFUL);
                        int style = 1 + (int)(NextU64(ref state) % 4UL);
                        string t1 = asciiTokens[NextU64(ref state) % (ulong)asciiTokens.Length];
                        sb.AppendFormat(CultureInfo.InvariantCulture,
                            "\x1b[{0};38;5;{1}m[{2:D7}]\x1b[0m \x1b[38;2;{3};{4};{5}m{6}\x1b[0m \x1b[32mPASS\x1b[0m \x1b[33m{7:x8}\x1b[0m\r\n",
                            style, fg256, lineNo, cr, cg, cb, t1, (uint)(NextU64(ref state) & 0xFFFFFFFFUL));
                        sgrBytes += (sb.Length - before);
                    } else {
                        // ~25% Unicode UTF-8 (accented Latin, Greek/Cyrillic, CJK, box-drawing, emoji)
                        string u1 = unicodeSamples[NextU64(ref state) % (ulong)unicodeSamples.Length];
                        string u2 = unicodeSamples[NextU64(ref state) % (ulong)unicodeSamples.Length];
                        int fg256 = 20 + (int)(NextU64(ref state) % 200UL);
                        sb.AppendFormat(CultureInfo.InvariantCulture,
                            "\x1b[38;5;{0}m[{1:D7}]\x1b[0m {2} | {3}\r\n",
                            fg256, lineNo, u1, u2);
                        uniBytes += enc.GetByteCount(sb.ToString(before, sb.Length - before));
                    }
                    lineNo++;
                }
                byte[] bytes = enc.GetBytes(sb.ToString());
                fs.Write(bytes, 0, bytes.Length);
                written += bytes.Length;
            }
        }

        string shaHex;
        using (var sha = SHA256.Create())
        using (var fs = File.OpenRead(outPath)) {
            shaHex = BitConverter.ToString(sha.ComputeHash(fs)).Replace("-", "").ToLowerInvariant();
        }
        Console.WriteLine(string.Format(CultureInfo.InvariantCulture,
            "bytes={0};lines={1};sha256={2};ascii={3};sgr={4};unicode={5}",
            written, lineNo, shaHex, asciiBytes, sgrBytes, uniBytes));
        return 0;
    }

    static void WriteAll(IntPtr hOut, byte[] data) {
        const int chunk = 65536;
        int offset = 0;
        byte[] slice = new byte[chunk];
        while (offset < data.Length) {
            int n = Math.Min(chunk, data.Length - offset);
            Buffer.BlockCopy(data, offset, slice, 0, n);
            uint written;
            if (!WriteFile(hOut, slice, (uint)n, out written, IntPtr.Zero)) break;
            if (written == 0) break;
            offset += (int)written;
        }
    }

    static void DrainConsoleInput(IntPtr hIn) {
        var recs = new INPUT_RECORD[64];
        for (int i = 0; i < 8; i++) {
            uint cnt;
            if (!GetNumberOfConsoleInputEvents(hIn, out cnt) || cnt == 0) break;
            uint read;
            if (!ReadConsoleInputW(hIn, recs, (uint)recs.Length, out read) || read == 0) break;
        }
    }

    static string ReadCprReply(IntPtr hIn, int timeoutMs, out long replyQpc) {
        replyQpc = 0;
        var sb = new StringBuilder(32);
        var sw = Stopwatch.StartNew();
        var recs = new INPUT_RECORD[64];
        while (sw.ElapsedMilliseconds < timeoutMs) {
            uint cnt;
            if (GetNumberOfConsoleInputEvents(hIn, out cnt) && cnt > 0) {
                uint read;
                if (ReadConsoleInputW(hIn, recs, (uint)recs.Length, out read)) {
                    for (int i = 0; i < read; i++) {
                        if (recs[i].EventType == 1 && recs[i].bKeyDown != 0 && recs[i].UnicodeChar != '\0') {
                            char c = recs[i].UnicodeChar;
                            sb.Append(c);
                            if (c == 'R') {
                                replyQpc = Stopwatch.GetTimestamp();
                                return sb.ToString();
                            }
                        }
                    }
                }
            } else {
                WaitForSingleObject(hIn, 2);
            }
        }
        return sb.ToString();
    }

    static string EscapeReply(string s) {
        var sb = new StringBuilder(s.Length * 2);
        foreach (char c in s) {
            if (c < 32 || c > 126) sb.AppendFormat("\\x{0:x2}", (int)c);
            else sb.Append(c);
        }
        return sb.ToString();
    }

    static int RunThroughput(string corpusPath, string nonce, string outPath, string doneEventName) {
        byte[] corpus = File.ReadAllBytes(corpusPath);

        IntPtr hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        IntPtr hIn = GetStdHandle(STD_INPUT_HANDLE);
        uint outMode, inMode;
        GetConsoleMode(hOut, out outMode);
        GetConsoleMode(hIn, out inMode);
        SetConsoleOutputCP(65001);
        SetConsoleMode(hOut, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);
        SetConsoleMode(hIn, (inMode & ~ENABLE_LINE_INPUT & ~ENABLE_ECHO_INPUT & ~ENABLE_PROCESSED_INPUT) | ENABLE_VIRTUAL_TERMINAL_INPUT);

        DrainConsoleInput(hIn);

        byte[] startSeq = Encoding.ASCII.GetBytes("\x1b]0;BENCH_START_" + nonce + "\x07");
        WriteAll(hOut, startSeq);
        Thread.Sleep(60);

        long tEmitStart = Stopwatch.GetTimestamp();
        WriteAll(hOut, corpus);
        long tWriteDone = Stopwatch.GetTimestamp();

        // Send OSC 0 title sync + bright green visual sentinel first so the terminal's
        // VT parser and renderer process the end marker immediately after the corpus.
        byte[] endSeq = Encoding.ASCII.GetBytes(
            "\x1b[0m\x1b[48;2;0;220;80m\x1b[2J\x1b[H\x1b]0;BENCH_DONE_" + nonce + "\x07");
        WriteAll(hOut, endSeq);

        // Also send ESC[6n] (DSR CPR) to record when ConPTY answers CPR locally.
        byte[] cprSeq = Encoding.ASCII.GetBytes("\x1b[6n");
        WriteAll(hOut, cprSeq);
        long tCprDone;
        string cprReply = ReadCprReply(hIn, 10000, out tCprDone);

        string payload = string.Format(CultureInfo.InvariantCulture,
            "qpc_freq={0}\nt_emit_start={1}\nt_write_done={2}\nt_cpr_done={3}\ncpr_reply={4}\nbytes={5}\n",
            Stopwatch.Frequency, tEmitStart, tWriteDone, tCprDone, EscapeReply(cprReply), corpus.Length);
        File.WriteAllText(outPath, payload, Encoding.ASCII);

        if (!string.IsNullOrEmpty(doneEventName)) {
            try {
                using (var ev = EventWaitHandle.OpenExisting(doneEventName)) {
                    ev.WaitOne(15000);
                }
            } catch {
                Thread.Sleep(500);
            }
        }
        return 0;
    }

    static int RunFlood(string stopEventName) {
        IntPtr hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        uint outMode;
        GetConsoleMode(hOut, out outMode);
        SetConsoleOutputCP(65001);
        SetConsoleMode(hOut, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);

        EventWaitHandle stopEv = null;
        try {
            stopEv = EventWaitHandle.OpenExisting(stopEventName);
        } catch {
            stopEv = new EventWaitHandle(false, EventResetMode.ManualReset, stopEventName);
        }

        using (stopEv) {
            var sw = Stopwatch.StartNew();
            var sb = new StringBuilder(8192);
            long batch = 0;
            while (!stopEv.WaitOne(0) && sw.ElapsedMilliseconds < 60000) {
                sb.Clear();
                for (int i = 0; i < 24; i++) {
                    long seq = batch * 24 + i;
                    int color = 17 + (int)((seq * 7) % 210);
                    sb.AppendFormat(CultureInfo.InvariantCulture,
                        "\x1b[38;5;{0}mFLOOD {1:D8} abcdefghijklmnopqrstuvwxyz 0123456789 \u2500\u2502\u253C\x1b[0m\r\n",
                        color, seq);
                }
                byte[] buf = Encoding.UTF8.GetBytes(sb.ToString());
                uint w;
                if (!WriteFile(hOut, buf, (uint)buf.Length, out w, IntPtr.Zero)) break;
                batch++;
            }
        }
        return 0;
    }

    public static int Main(string[] args) {
        if (args.Length < 1) return 2;
        string mode = args[0];
        if (mode == "generate" && args.Length >= 4) {
            ulong seed = ulong.Parse(args[1], CultureInfo.InvariantCulture);
            long bytes = long.Parse(args[2], CultureInfo.InvariantCulture);
            return GenerateCorpus(seed, bytes, args[3]);
        }
        if (mode == "throughput" && args.Length >= 5) {
            return RunThroughput(args[1], args[2], args[3], args[4]);
        }
        if (mode == "flood" && args.Length >= 2) {
            return RunFlood(args[1]);
        }
        return 2;
    }
}
