#!/usr/bin/env python3
"""Minimal zero-dependency Language Server (LSP) for Roca (.rca).

Hooks textDocument/didOpen, didChange, and didSave to `roca check` so editors
like VS Code and Neovim get live type and compile-time safety diagnostics.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
from urllib.parse import unquote, urlparse

DIAG_RE = re.compile(
    r"^(Hata|Sema Hatasi|Guvenlik Hatasi|Guvenlik Uyarisi)\s+(?:\[([A-Z]\d{4})\]\s+)?\[(\d+):(\d+)\]:\s*(.+)$"
)


def uri_to_path(uri: str) -> str:
    parsed = urlparse(uri)
    path = unquote(parsed.path)
    if os.name == "nt" and len(path) >= 3 and path[0] == "/" and path[2] == ":":
        path = path[1:]
    return path


def read_message():
    headers = {}
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            return None
        if line in (b"\r\n", b"\n"):
            break
        text = line.decode("ascii", errors="ignore").strip()
        if ":" in text:
            k, v = text.split(":", 1)
            headers[k.strip().lower()] = v.strip()
    length = int(headers.get("content-length", "0"))
    if length <= 0:
        return None
    body = sys.stdin.buffer.read(length)
    return json.loads(body.decode("utf-8"))


def send_message(payload: dict):
    data = json.dumps(payload).encode("utf-8")
    header = f"Content-Length: {len(data)}\r\n\r\n".encode("ascii")
    sys.stdout.buffer.write(header + data)
    sys.stdout.buffer.flush()


def find_roca_bin() -> str:
    env_bin = os.environ.get("ROCA_BIN")
    if env_bin:
        return env_bin
    build_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "build"))
    candidates = [
        "roca_v02_stage3",
        "roca.exe" if os.name == "nt" else "roca",
    ]
    for name in candidates:
        p = os.path.join(build_dir, name)
        if os.path.exists(p):
            return p
    return "roca"


def run_check(uri: str, text: str = None):
    roca = find_roca_bin()
    target = uri_to_path(uri)
    tmp_path = None
    try:
        if text is not None:
            parent_dir = os.path.dirname(os.path.abspath(target)) if target else None
            try:
                if parent_dir and os.path.isdir(parent_dir):
                    fd, tmp_path = tempfile.mkstemp(prefix=".roca_lsp_", suffix=".rca", dir=parent_dir)
                else:
                    fd, tmp_path = tempfile.mkstemp(suffix=".rca")
            except OSError:
                fd, tmp_path = tempfile.mkstemp(suffix=".rca")
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                f.write(text)
            target = tmp_path
        proc = subprocess.run(
            [roca, "check", target],
            capture_output=True,
            text=True,
            timeout=5,
        )
        diags = []
        combined = ((proc.stderr or "") + "\n" + (proc.stdout or "")).splitlines()
        for raw_line in combined:
            stripped = raw_line.strip()
            m = DIAG_RE.match(stripped)
            if m:
                kind, code, line_s, col_s, msg = m.groups()
                line_no = max(0, int(line_s) - 1)
                col_no = max(0, int(col_s) - 1)
                severity = 2 if "Uyarisi" in kind else 1
                diag = {
                    "range": {
                        "start": {"line": line_no, "character": col_no},
                        "end": {"line": line_no, "character": col_no + 1},
                    },
                    "severity": severity,
                    "source": "roca",
                    "message": msg,
                }
                if code:
                    diag["code"] = code
                diags.append(diag)
            elif stripped.startswith("ipucu:") and diags:
                diags[-1]["message"] += "\n" + stripped
        send_message(
            {
                "jsonrpc": "2.0",
                "method": "textDocument/publishDiagnostics",
                "params": {"uri": uri, "diagnostics": diags},
            }
        )
    except Exception as exc:
        send_message(
            {
                "jsonrpc": "2.0",
                "method": "window/logMessage",
                "params": {"type": 2, "message": f"roca_lsp error: {exc}"},
            }
        )
    finally:
        if tmp_path and os.path.exists(tmp_path):
            try:
                os.unlink(tmp_path)
            except OSError:
                pass


def main():
    while True:
        msg = read_message()
        if msg is None:
            break
        method = msg.get("method")
        msg_id = msg.get("id")
        params = msg.get("params") or {}

        if method == "initialize":
            send_message(
                {
                    "jsonrpc": "2.0",
                    "id": msg_id,
                    "result": {
                        "capabilities": {
                            "textDocumentSync": 1,
                        },
                        "serverInfo": {"name": "roca-lsp", "version": "0.2.0"},
                    },
                }
            )
        elif method == "textDocument/didOpen":
            doc = params.get("textDocument") or {}
            run_check(doc.get("uri", ""), doc.get("text"))
        elif method == "textDocument/didChange":
            doc = params.get("textDocument") or {}
            changes = params.get("contentChanges") or []
            if changes:
                run_check(doc.get("uri", ""), changes[-1].get("text"))
        elif method == "textDocument/didSave":
            doc = params.get("textDocument") or {}
            run_check(doc.get("uri", ""), None)
        elif method == "shutdown":
            send_message({"jsonrpc": "2.0", "id": msg_id, "result": None})
        elif method == "exit":
            break


if __name__ == "__main__":
    main()
