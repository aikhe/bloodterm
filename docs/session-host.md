# Session host

Shells run in a background process, so closing or crashing the window does not end them. This is the design for M2.

## Processes

One executable, two roles. `bloodterm` opens a window. `bloodterm --session-host` runs without a window or console and owns every shell. The window starts the host when none is running.

The host exits on its own once it has had no sessions and no clients for 10 seconds.

## Connection

A named pipe, one per Windows user, privilege level and protocol version. The host is the only server.

- Only the current user may open it, remote clients are rejected, and the host refuses to start if the pipe name is already taken.
- Windows opened as administrator get their own host. A normal program must never reach an administrator shell through the pipe.
- Both sides check that the other process runs as the same user at the same privilege level before exchanging anything.
- Reads and writes never block the window. A client that stops reading is disconnected once its queue is full; its shells keep running.

`pkg/pipe` holds the Windows binding and knows nothing about terminals.

## Messages

Each frame is a 4-byte little-endian length, a 1-byte type, then the payload. Frames over 1 MiB are refused. Larger data is split.

| From window | Meaning |
| --- | --- |
| Hello | Protocol version. Must come first |
| List | Ask for all sessions |
| Spawn | Start a shell: program, arguments, folder, environment, size |
| Attach | Start receiving one session |
| Detach | Stop receiving it, keep it running |
| Input | Bytes for the shell |
| Resize | New size |
| Close | End the shell |
| AckExit | The exit code has been shown |
| SetLayout | Save the window's tabs and splits as opaque bytes |

| From host | Meaning |
| --- | --- |
| Welcome | Version and saved layout |
| Sessions | Id, folder, title, size, running or exited |
| Spawned / Failed | Reply to a request, by request number |
| Snapshot | Bytes that redraw the screen and history |
| Output | New bytes from the shell |
| Password | Whether the shell is hiding input |
| Exited | Exit code |

## Rules

- The host feeds all output through its own `vt.Terminal`, so it can build a Snapshot at any time. Snapshot always comes before the first Output, with no byte lost or repeated between them.
- A session has at most one attached window. A second Attach takes it over, and the first window is told.
- Only the attached window answers terminal queries. The host answers them while nobody is attached, so programs do not hang.
- An exit code is kept until a window sends AckExit, so it is reported exactly once.
- An unknown message type or a bad length ends that connection, never the host.

## Order of work

1. `pkg/pipe`, and message encoding with session state, side by side.
2. The host loop, tested with real shells and no window.
3. The window as a client, behind a `persist_sessions` setting that is off by default.
4. Turn it on by default once the M2 check passes and typing latency stays within noise.
