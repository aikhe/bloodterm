// Reports coding agent state to Bloodterm via OSC 7501 (program-status) over the attached console.
// Silent and exits 0 in hook modes so host agents never treat output or errors as instructions.
import fs from "node:fs";
import cp from "node:child_process";

const MAX_MSG_CHARS = 140;

function inBloodterm() {
    if (process.env.BMUX_PANE) return true;
    const tp = (process.env.TERM_PROGRAM || "").toLowerCase();
    return tp === "bloodterm" || tp === "bterm";
}

function cleanMessage(raw) {
    if (!raw || typeof raw !== "string") return "";
    const single = raw.replace(/[\r\n\t]+/g, " ").replace(/\s+/g, " ").trim();
    return single.length > MAX_MSG_CHARS ? single.slice(0, MAX_MSG_CHARS - 1) + "…" : single;
}

function buildOsc7501({ state, app = "", kind = "", msg = "", id = "" }) {
    const parts = [`state=${state}`];
    if (app) parts.push(`app=${app}`);
    if (kind) parts.push(`kind=${kind}`);
    if (id) parts.push(`id=${id}`);
    const cleaned = cleanMessage(msg);
    if (cleaned) {
        parts.push(`msg=${Buffer.from(cleaned, "utf8").toString("base64")}`);
    }
    return `\x1b]7501;${parts.join(":")}\x1b\\`;
}

function writeTty(seq) {
    const target = process.platform === "win32" ? "\\\\.\\CONOUT$" : "/dev/tty";
    const fd = fs.openSync(target, "w");
    try {
        fs.writeSync(fd, seq, null, "utf8");
    } finally {
        fs.closeSync(fd);
    }
}

function emitStatus(fields, force = false) {
    if (!force && !inBloodterm()) return false;
    try {
        writeTty(buildOsc7501(fields));
        return true;
    } catch {
        return false;
    }
}

function readStdinUtf8() {
    try {
        return fs.readFileSync(0, "utf8");
    } catch {
        return "";
    }
}

function summarizeTool(toolName, toolInput) {
    if (!toolName) return "";
    if (!toolInput || typeof toolInput !== "object") return toolName;
    const detail =
        toolInput.command ||
        toolInput.file_path ||
        toolInput.path ||
        toolInput.pattern ||
        toolInput.url ||
        "";
    if (typeof detail === "string" && detail.trim()) {
        return `${toolName}: ${detail.trim()}`;
    }
    return toolName;
}

function handleClaude() {
    if (!inBloodterm()) return;
    const raw = readStdinUtf8();
    if (!raw.trim()) return;
    let payload;
    try {
        payload = JSON.parse(raw);
    } catch {
        return;
    }
    const event = payload.hook_event_name || "";
    const app = "claude-code";

    switch (event) {
        case "UserPromptSubmit":
            emitStatus({ state: "working", app });
            break;
        case "PreToolUse": {
            const label = payload.tool_name ? `Running ${payload.tool_name}` : "";
            emitStatus({ state: "working", app, msg: label });
            break;
        }
        case "PostToolUse":
        case "PostToolUseFailure":
            emitStatus({ state: "working", app });
            break;
        case "PermissionRequest": {
            const summary = summarizeTool(payload.tool_name, payload.tool_input);
            emitStatus({
                state: "blocked",
                app,
                kind: "permission",
                msg: summary ? `Approve ${summary}` : "Asks for permission",
            });
            break;
        }
        case "Notification": {
            const ntype = payload.notification_type || "";
            const msg = payload.message || payload.title || "";
            if (ntype === "permission_prompt") {
                emitStatus({ state: "blocked", app, kind: "permission", msg });
            } else if (ntype === "elicitation_dialog" || ntype === "idle_prompt") {
                emitStatus({ state: "blocked", app, kind: "question", msg: msg || "Waiting for input" });
            } else if (ntype === "auth_success") {
                emitStatus({ state: "working", app });
            }
            break;
        }
        case "Stop":
            emitStatus({ state: "done", app });
            break;
        case "SessionEnd":
            emitStatus({ state: "clear", app });
            break;
        default:
            break;
    }
}

function handleCodex(args) {
    // Optional `--chain <exe> <fixed-args...> -- <codex-payload-args...>` preserves existing Codex notify hooks.
    let chainCmd = null;
    let chainArgs = [];
    let rest = args;

    if (args[0] === "--chain") {
        const sep = args.indexOf("--");
        if (sep > 1) {
            chainCmd = args[1];
            chainArgs = args.slice(2, sep);
            rest = args.slice(sep + 1);
        }
    }

    if (chainCmd) {
        try {
            const child = cp.spawn(chainCmd, [...chainArgs, ...rest], {
                stdio: "ignore",
                detached: true,
                windowsHide: true,
            });
            child.unref();
        } catch {
            // Do not block status reporting if chained binary is missing.
        }
    }

    if (!inBloodterm()) return;

    const jsonArg = rest.find((a) => a && a.trim().startsWith("{")) || readStdinUtf8();
    let payload = null;
    try {
        payload = jsonArg ? JSON.parse(jsonArg) : null;
    } catch {
        payload = null;
    }

    const type = payload?.type || "agent-turn-complete";
    const app = "codex";
    if (type === "agent-turn-complete") {
        const msg = payload?.["last-assistant-message"] || "";
        emitStatus({ state: "done", app, msg });
    } else if (type.includes("approval") || type.includes("permission")) {
        emitStatus({ state: "blocked", app, kind: "permission", msg: payload?.message || "" });
    } else if (type.includes("fail") || type.includes("error")) {
        emitStatus({ state: "failed", app, msg: payload?.message || "" });
    } else {
        emitStatus({ state: "done", app });
    }
}

function handleEmit(args) {
    const state = args[0];
    if (!state) process.exit(2);
    const opts = { state, app: "", kind: "", msg: "", id: "" };
    let force = false;
    for (let i = 1; i < args.length; i++) {
        const a = args[i];
        if (a === "--app" && args[i + 1]) opts.app = args[++i];
        else if (a === "--kind" && args[i + 1]) opts.kind = args[++i];
        else if (a === "--msg" && args[i + 1]) opts.msg = args[++i];
        else if (a === "--id" && args[i + 1]) opts.id = args[++i];
        else if (a === "--force") force = true;
    }
    emitStatus(opts, force);
}

try {
    const [mode, ...rest] = process.argv.slice(2);
    if (mode === "claude") handleClaude();
    else if (mode === "codex") handleCodex(rest);
    else if (mode === "emit") handleEmit(rest);
} catch {
    // Always exit 0 so hooks never fail or confuse parent agents.
}
process.exit(0);
