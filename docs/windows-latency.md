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

## Frame timing

Every key marks the window for redraw before the shell has echoed it (`input_dirty` in `src/main.blood`). Blood's renderer allows one frame in flight and waits for vertical sync, so an early redraw could delay the frame that shows the character. This is the leading explanation and still needs a direct measurement.
