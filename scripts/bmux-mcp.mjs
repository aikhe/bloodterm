#!/usr/bin/env node
// Minimal zero-dependency stdio MCP server wrapping bmux.exe directly (no PowerShell wrapper).
// Runs live splits, tabs, commands, and reads against the user's Bloodterm session host.

import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const SIBLING_BMUX = path.join(HERE, process.platform === "win32" ? "bmux.exe" : "bmux");
const BMUX_BIN = fs.existsSync(SIBLING_BMUX) ? SIBLING_BMUX : "bmux";

const SERVER_INFO = { name: "bmux", version: "1.0.0" };
const INSTRUCTIONS =
  "Control live panes, splits, tabs, and sessions in Bloodterm via bmux. " +
  "Use bmux_list to inspect open sessions/panes, bmux_open to create a visible split/tab for dev servers, watchers, or builds, " +
  "bmux_run to run a command in a warm pane and wait for completion in one call, bmux_send/bmux_read for interactive control, " +
  "and bmux_kill only for panes/sessions you created. Never hijack a pane the user is actively using.";

const TOOLS = [
  {
    name: "bmux_list",
    description: "List live Bloodterm sessions or panes.",
    inputSchema: {
      type: "object",
      properties: {
        panes: { type: "boolean", description: "Return panes instead of sessions (default false)." },
        session: { type: "string", description: "Filter panes by session name or id (implies panes=true)." },
      },
      additionalProperties: false,
    },
  },
  {
    name: "bmux_open",
    description: "Open a visible split, tab, or detached session in Bloodterm.",
    inputSchema: {
      type: "object",
      properties: {
        kind: { type: "string", enum: ["split", "tab", "session"], description: "What to open (default 'split')." },
        target: { type: "string", description: "Target pane (for split) or session name/id (for tab). Defaults to $BMUX_PANE / $BMUX_SESSION." },
        direction: { type: "string", enum: ["h", "v"], description: "Split direction: 'h' side-by-side (default), 'v' top/bottom." },
        percent: { type: "integer", minimum: 10, maximum: 90, description: "New split size in percent (10..90)." },
        name: { type: "string", description: "Tab title (for tab) or session name (for session)." },
        cwd: { type: "string", description: "Starting working directory." },
        command: {
          type: "array",
          items: { type: "string" },
          description: "Optional program and arguments to run instead of the default shell (e.g. ['npm', 'run', 'dev']).",
        },
      },
      additionalProperties: false,
    },
  },
  {
    name: "bmux_send",
    description: "Send UTF-8 text (piped safely via stdin) or a named control key to a Bloodterm pane.",
    inputSchema: {
      type: "object",
      properties: {
        target: { type: "string", description: "Target pane id or session:tab (default $BMUX_PANE)." },
        text: { type: "string", description: "Text/command to type into the pane." },
        enter: { type: "boolean", description: "Append Enter (CR) after text (default true when text is provided)." },
        key: { type: "string", description: "Named key (e.g. 'C-c', 'Enter', 'Esc', 'Tab', 'Up', 'Down'). Mutually exclusive with text." },
      },
      additionalProperties: false,
    },
  },
  {
    name: "bmux_read",
    description: "Read screen or scrollback text from a Bloodterm pane, optionally waiting for command completion, exit, or idle output.",
    inputSchema: {
      type: "object",
      properties: {
        target: { type: "string", description: "Target pane id (default $BMUX_PANE)." },
        lines: { type: "integer", minimum: 1, description: "Return last N lines across scrollback and screen." },
        scrollback: { type: "boolean", description: "Return full retained scrollback and screen." },
        wait: { type: "string", enum: ["none", "command", "exit", "idle"], description: "Wait condition before reading (default 'none')." },
        idle_ms: { type: "integer", minimum: 50, description: "Quiet window in ms when wait='idle' (default 800)." },
        timeout_ms: { type: "integer", minimum: 100, description: "Timeout in ms for wait conditions (default 30000)." },
      },
      additionalProperties: false,
    },
  },
  {
    name: "bmux_run",
    description: "Send a command to an existing warm shell pane and wait for it to finish (or go idle), returning its output in one call.",
    inputSchema: {
      type: "object",
      properties: {
        command: { type: "string", description: "Command line to execute in the target pane." },
        target: { type: "string", description: "Target pane id (default $BMUX_PANE)." },
        wait: { type: "string", enum: ["command", "idle"], description: "Wait mode: 'command' (OSC 133 prompt return, default) or 'idle'." },
        idle_ms: { type: "integer", minimum: 50, description: "Quiet window in ms when wait='idle' (default 800)." },
        timeout_ms: { type: "integer", minimum: 100, description: "Timeout in ms (default 60000)." },
        lines: { type: "integer", minimum: 1, description: "Last N lines to return (default 80)." },
      },
      required: ["command"],
      additionalProperties: false,
    },
  },
  {
    name: "bmux_kill",
    description: "Close a Bloodterm pane or session that you created.",
    inputSchema: {
      type: "object",
      properties: {
        target: { type: "string", description: "Pane id to close." },
        session: { type: "string", description: "Session name or id to kill." },
      },
      additionalProperties: false,
    },
  },
];

function runBmux(args, stdinText = null, hardTimeoutMs = 120000) {
  return new Promise((resolve) => {
    const child = spawn(BMUX_BIN, args, {
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true,
    });
    const out = [];
    const err = [];
    let settled = false;
    const finish = (code, timedOut = false) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      resolve({
        code: code ?? 1,
        stdout: Buffer.concat(out).toString("utf8").trim(),
        stderr: Buffer.concat(err).toString("utf8").trim(),
        timedOut,
      });
    };
    const timer = setTimeout(() => {
      try { child.kill(); } catch {}
      finish(124, true);
    }, hardTimeoutMs);
    child.stdout.on("data", (d) => out.push(d));
    child.stderr.on("data", (d) => err.push(d));
    child.on("error", (e) => {
      err.push(Buffer.from(String(e.message || e)));
      finish(1);
    });
    child.on("close", (code) => finish(code));
    if (stdinText !== null) {
      child.stdin.end(stdinText, "utf8");
    } else {
      child.stdin.end();
    }
  });
}

function asTarget(v) {
  if (v === undefined || v === null) return null;
  const s = String(v).trim();
  return s.length > 0 ? s : null;
}

function formatResult(res) {
  if (res.code === 0) {
    return { content: [{ type: "text", text: res.stdout || "{}" }] };
  }
  const msg = res.stderr || res.stdout || `bmux exited with code ${res.code}`;
  return { isError: true, content: [{ type: "text", text: `${msg} (exit ${res.code})` }] };
}

async function callTool(name, rawArgs) {
  const a = rawArgs && typeof rawArgs === "object" ? rawArgs : {};
  switch (name) {
    case "bmux_list": {
      const args = ["list"];
      if (a.panes || asTarget(a.session)) args.push("--panes");
      if (asTarget(a.session)) args.push("--session", asTarget(a.session));
      args.push("--json");
      return formatResult(await runBmux(args));
    }
    case "bmux_open": {
      const kind = a.kind || "split";
      const args = [];
      if (kind === "tab") {
        args.push("new-tab");
        if (asTarget(a.target)) args.push("-t", asTarget(a.target));
        if (asTarget(a.name)) args.push("-n", asTarget(a.name));
        if (asTarget(a.cwd)) args.push("-c", asTarget(a.cwd));
        args.push("--json");
      } else if (kind === "session") {
        args.push("new");
        if (asTarget(a.name)) args.push(asTarget(a.name));
        args.push("-d");
        if (asTarget(a.cwd)) args.push("-c", asTarget(a.cwd));
        args.push("--json");
      } else {
        args.push("split");
        if (asTarget(a.target)) args.push("-t", asTarget(a.target));
        args.push(a.direction === "v" ? "-v" : "-h");
        if (Number.isInteger(a.percent)) args.push("-p", String(a.percent));
        if (asTarget(a.cwd)) args.push("-c", asTarget(a.cwd));
        args.push("--json");
      }
      if (Array.isArray(a.command) && a.command.length > 0) {
        args.push("--", ...a.command.map(String));
      }
      return formatResult(await runBmux(args));
    }
    case "bmux_send": {
      const args = ["send"];
      if (asTarget(a.target)) args.push("-t", asTarget(a.target));
      if (asTarget(a.key)) {
        args.push("--key", asTarget(a.key), "--json");
        return formatResult(await runBmux(args));
      }
      if (typeof a.text !== "string") {
        return { isError: true, content: [{ type: "text", text: "Provide either 'text' or 'key'." }] };
      }
      if (a.enter !== false) args.push("-e");
      args.push("--json", "-");
      return formatResult(await runBmux(args, a.text));
    }
    case "bmux_read": {
      const args = ["read"];
      if (asTarget(a.target)) args.push("-t", asTarget(a.target));
      if (a.scrollback) args.push("--scrollback");
      else if (Number.isInteger(a.lines)) args.push("-n", String(a.lines));
      const wait = a.wait || "none";
      const timeoutMs = Number.isInteger(a.timeout_ms) ? a.timeout_ms : 30000;
      if (wait === "command") args.push("--wait-command", "--timeout", String(timeoutMs));
      else if (wait === "exit") args.push("--wait-exit", "--timeout", String(timeoutMs));
      else if (wait === "idle") {
        const idleMs = Number.isInteger(a.idle_ms) ? a.idle_ms : 800;
        args.push("--wait-idle", String(idleMs), "--timeout", String(timeoutMs));
      }
      args.push("--json");
      return formatResult(await runBmux(args, null, Math.max(timeoutMs + 10000, 30000)));
    }
    case "bmux_run": {
      if (typeof a.command !== "string" || a.command.length === 0) {
        return { isError: true, content: [{ type: "text", text: "'command' is required." }] };
      }
      const target = asTarget(a.target);
      const sendArgs = ["send"];
      if (target) sendArgs.push("-t", target);
      sendArgs.push("-e", "--json", "-");
      const sent = await runBmux(sendArgs, a.command);
      if (sent.code !== 0) return formatResult(sent);

      const wait = a.wait || "command";
      const timeoutMs = Number.isInteger(a.timeout_ms) ? a.timeout_ms : 60000;
      const lines = Number.isInteger(a.lines) ? a.lines : 80;
      const readArgs = ["read"];
      if (target) readArgs.push("-t", target);
      readArgs.push("-n", String(lines));
      if (wait === "idle") {
        const idleMs = Number.isInteger(a.idle_ms) ? a.idle_ms : 800;
        readArgs.push("--wait-idle", String(idleMs), "--timeout", String(timeoutMs));
      } else {
        readArgs.push("--wait-command", "--timeout", String(timeoutMs));
      }
      readArgs.push("--json");
      return formatResult(await runBmux(readArgs, null, Math.max(timeoutMs + 10000, 30000)));
    }
    case "bmux_kill": {
      const target = asTarget(a.target);
      const session = asTarget(a.session);
      if (!target && !session) {
        return { isError: true, content: [{ type: "text", text: "Provide 'target' (pane id) or 'session'." }] };
      }
      const args = ["kill"];
      if (session) args.push("--session", session);
      else args.push("-t", target);
      args.push("--json");
      return formatResult(await runBmux(args));
    }
    default:
      return { isError: true, content: [{ type: "text", text: `Unknown tool: ${name}` }] };
  }
}

let useContentLength = false;

function writeMessage(msg) {
  const json = JSON.stringify(msg);
  if (useContentLength) {
    const bytes = Buffer.byteLength(json, "utf8");
    process.stdout.write(`Content-Length: ${bytes}\r\n\r\n${json}`);
  } else {
    process.stdout.write(json + "\n");
  }
}

async function handleMessage(msg) {
  if (!msg || typeof msg !== "object") return;
  const { id, method, params } = msg;
  if (id === undefined || id === null) return; // Notification
  try {
    if (method === "initialize") {
      const proto = typeof params?.protocolVersion === "string" ? params.protocolVersion : "2025-03-26";
      writeMessage({
        jsonrpc: "2.0",
        id,
        result: {
          protocolVersion: proto,
          capabilities: { tools: {} },
          serverInfo: SERVER_INFO,
          instructions: INSTRUCTIONS,
        },
      });
    } else if (method === "ping") {
      writeMessage({ jsonrpc: "2.0", id, result: {} });
    } else if (method === "tools/list") {
      writeMessage({ jsonrpc: "2.0", id, result: { tools: TOOLS } });
    } else if (method === "tools/call") {
      const result = await callTool(params?.name, params?.arguments);
      writeMessage({ jsonrpc: "2.0", id, result });
    } else {
      writeMessage({ jsonrpc: "2.0", id, error: { code: -32601, message: `Method not found: ${method}` } });
    }
  } catch (e) {
    writeMessage({ jsonrpc: "2.0", id, error: { code: -32603, message: String(e?.message || e) } });
  }
}

let buf = Buffer.alloc(0);

function drainBuffer() {
  while (buf.length > 0) {
    // Support Content-Length framed messages if a client uses LSP framing.
    if (buf.subarray(0, 15).toString("ascii").toLowerCase().startsWith("content-length:")) {
      const sep = buf.indexOf("\r\n\r\n");
      if (sep === -1) return;
      const header = buf.subarray(0, sep).toString("ascii");
      const m = /content-length:\s*(\d+)/i.exec(header);
      if (!m) {
        buf = buf.subarray(sep + 4);
        continue;
      }
      const len = Number.parseInt(m[1], 10);
      const end = sep + 4 + len;
      if (buf.length < end) return;
      useContentLength = true;
      const body = buf.subarray(sep + 4, end).toString("utf8");
      buf = buf.subarray(end);
      try { void handleMessage(JSON.parse(body)); } catch {}
      continue;
    }

    // Standard MCP newline-delimited JSON.
    const nl = buf.indexOf(0x0a);
    if (nl === -1) return;
    const line = buf.subarray(0, nl).toString("utf8").trim();
    buf = buf.subarray(nl + 1);
    if (!line) continue;
    try { void handleMessage(JSON.parse(line)); } catch {}
  }
}

process.stdin.on("data", (chunk) => {
  buf = Buffer.concat([buf, chunk]);
  drainBuffer();
});
process.stdin.on("end", () => process.exit(0));
