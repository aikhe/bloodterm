# Windows typing latency

Notes from experiments, so failed ideas are not repeated. Measured on a Core i5-3470, Radeon R7 200, Windows 10 19045, 60 Hz.

## Background output worker: tried, not kept (24 December 2026)

bterm reads shell output on the UI thread on Windows. We enabled its existing background worker there, with fast polling while a pane is active.

| Measure | UI thread | Worker |
| --- | --- | --- |
| Typing while another pane floods output, median | 59.2 ms | 59.0 ms |
| Typing idle, median | 34.1 ms | 32.4 ms |
| Private memory, idle | 74.0 MB | 76.5 MB |

Reading the pipe is not the bottleneck. Parsing and drawing stay on the UI thread either way, and the extra threads cost 2.5 MB. Revisit only if parsing moves off the UI thread too.

## Timers

`WSAPoll` with a 1 ms timeout really takes about 15 ms. `Clock.sleep` of 1 ms takes about 1.6 ms because it uses a high-resolution timer.

## Frame timing: fixed (24 December 2026)

Per-key tracing confirmed three causes in `src/main.blood`:

1. Setting `input_dirty` on pass-through keys triggered a `Rebuild` present on 25/25 keys before the shell echoed (`key -> pty_tx` ~0.04–0.09 ms). While another pane flooded, that pre-echo present blocked 13.7 ms in `wait_frame_latency` and pushed the echo to the next 60 Hz vblank (32.3 ms key to echo present end). Idle, it armed the 8 ms frame spacing and pushed the echo into a 12–15 ms `MsgWaitForMultipleObjectsEx` sleep (15.6 ms key to echo present end).
2. `win.last_present_ns` was stamped before `present()` returned, defeating `dm_MIN_FRAME_NS` (8 ms) during floods and keeping the UI thread blocked in `present()` ~14 ms of every 16.7 ms frame.
3. On Windows with inline PTYs, `sh.poll(wait_ms)` quantizes non-zero timeouts to the ~15.6 ms system tick, delaying echo pickup and frame-paced redraws.

Fix: only set `input_dirty` when input changes local UI state; stamp `last_present_ns` after `present()`; hold flood-only redraws up to 6 ms (`bt_ECHO_WAIT_NS`, never extended across keys) after PTY writes and let the awaited echo bypass `dm_MIN_FRAME_NS`; use `sh.poll(0)` plus `Clock.sleep(1 ms)` on Windows inline PTYs only while awaiting an echo or pacing a dirty pane.

| Measure | Before | After |
| --- | --- | --- |
| Typing while another pane floods output, median / p95 | 57.9 ms / 63.3 ms | 33.3 ms / 40.4 ms |
| Typing idle, median / p95 | 30.5 ms / 38.5 ms | 19.1 ms / 26.8 ms |
| Throughput (1 MB consumed), median | 818.8 ms | 808.8 ms |
| Startup (to shell prompt), median | 212.9 ms | 220.4 ms |
| Private memory, idle / post-corpus | 74.0 MB / 83.0 MB | 74.0 MB / 83.0 MB |

Earlier typing runs sometimes reported "no pixel change after key #0" on both builds. In the case we captured, the terminal had focus but was no longer at the recorded position, most likely moved by a tiling window manager. The harness now waits for the window to settle and reports later moves as aborted runs.
