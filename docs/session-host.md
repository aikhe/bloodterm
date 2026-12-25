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

`pkg/pipe` holds the Windows binding and knows nothing about terminals. `pkg/session` holds the wire protocol, session store, host loop, and client transport without depending on `ui`, `desktop`, or `http`.

## Messages

Each frame is a 4-byte little-endian payload length, a 1-byte type, then the payload. The length does not count the 5 header bytes. Frames over 4 MiB + 13 bytes in total (large enough for one 4 MiB Input message) are refused; host Snapshot and Output pieces stay within 1 MiB. Larger shell data is split; a saved layout must fit in one frame.

List, Spawn, Attach, Detach, Close and SetLayout carry a request number. Sessions, Spawned and Failed repeat it. A successful Attach is answered by the Snapshot itself; Detach, Close and SetLayout answer only when they fail.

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
| Sessions | Id, folder, title, size, running or exited, attached |
| Spawned / Failed | Reply to a request, by request number |
| Snapshot | Bytes that redraw the screen and history, with a flag on every part but the last |
| Output | New bytes from the shell |
| Password | Whether the shell is hiding input |
| Exited | Exit code |
| Detached | This window lost the session: taken over, or closed |

## Rules

- The host feeds all output through its own `vt.Terminal`, so it can build a Snapshot at any time. Snapshot always comes before the first Output, with no byte lost or repeated between them.
- A session has at most one attached window. A second Attach takes it over, and the first window is told.
- Only the attached window answers terminal queries. The host answers them while nobody is attached, so programs do not hang.
- An exit code is kept until a window sends AckExit, so it is reported exactly once.
- An unknown message type or a bad length ends that connection, never the host.
- Requests sent just before a window exits still count, even though their replies can no longer be delivered.
- Input waiting for one shell is limited to 4 MiB. A message that does not fit is dropped whole.
- A window that takes nothing for 5 seconds is disconnected. It must connect and attach again by itself, for example after the PC wakes from sleep.

## Waiting

Windows cannot signal when a shell prints, so the host checks: every 0.5 ms for 100 ms after typing or output, otherwise every 20 ms. Messages from a window wake it at once. With no sessions it only sleeps.

## Limits

Sessions end when the user signs out or Windows shuts down. The host has no window, so it gets no warning first.

If `persist_sessions` is turned off in the config file while no window is open, shells that are already running keep running, unseen, until the setting is turned on again or the user signs out. Turning it off in an open window ends its shells when that window closes.

When two bloodterm processes save their tabs, the last one wins. A shell missing from the saved tabs comes back as its own tab, so none is lost, but its split may be.

## Limits of a snapshot

A window that reattaches gets the screen, history, alternate screen, modes, title, folder and any half-finished sequence. It does not get inline images, prompt marks from before the attach, or keyboard modes below the current one.

The window must ignore query replies its terminal produces while it reads a Snapshot.

A Snapshot of 10,000 lines is about 0.9 MB, and longer histories are larger than the pipe's write queue. The host therefore sends it in pieces as the queue drains, and holds that session's new output until the last piece is queued.

## Order of work

1. `pkg/pipe`, and message encoding with session state, side by side.
2. The host loop, tested with real shells and no window.
3. The window as a client, behind the `persist_sessions` setting.
4. The setting on by default.
