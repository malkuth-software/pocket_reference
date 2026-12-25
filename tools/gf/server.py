#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""gf's MCP server: JSON-RPC 2.0 over stdio, one message per line.

One tool, `cli`, whose one string argument `command` is a gf line
(tools/gf/gf.py); it answers the command's text. The skill in tools/gf/skill/
is served under the MCP skills extension (io.modelcontextprotocol/skills,
SEP-2640), as GUI.Forms' MCP system serves a program's skills: skills/list,
skills/get, resources/list, resources/read and resources/directory/read.

Register it for the dogfood:
    claude mcp add --transport stdio --scope user gf -- python3 <checkout>/tools/gf/server.py
"""
from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import gf  # noqa: E402
import gf_config  # noqa: E402

PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
SKILLS_EXTENSION = "io.modelcontextprotocol/skills"
SKILL_NAME = "gf-knowledge"
SKILL_ROOT = f"skill://gf/{SKILL_NAME}"
MESSAGE_LIMIT = 4 * 1024 * 1024

TOOL_DESCRIPTION = (
    "Search and look up project knowledge: docs pages, enrolled reports, notes, memory, desk hand-ins, past conversations and code, "
    "by words, phrases, ids, symbols, commits or dates; record and promote notes; edit files by exact text.\n"
    "One line of nested verbs: search [\"window manager\";\"frame shown\"] distance 250 · resolve N12 · roadmap · "
    "retrieve notes from:26-12-01 · notes add \"…\" from … · enroll <report.md> [tag] from <session> · "
    "edit replace <path> \"old\" \"new\" · explain.")

INSTRUCTIONS = """gf holds what this project knows, in three tiers, the pages and the reports:
- docs: the documentation pages, by section (D/<page>#<section>);
- reports: enrolled reports (research, studies, designs), read in place, by section (R/<stem>#<section>);
- desk: a project desk: README, decisions, hand-ins, handoffs (H/<file>#<section>);
- memory: Claude's memory entries (M/<slug>);
- notes: short findings with their source, scope and tags (N<number>), and the archive (A<number>);
- talk: the user's and the assistant's own words in past sessions (T/<session>.<n>), no tool output;
- code: the configured checkouts, with C++ declarations for resolve.

gf augments Claude's memory; rulings and working facts stay in memory. Its main use is the docs and the reports.
Search gf before reading files when the question is what was decided, found, measured or written down: a
ruling, a past result, why something is the way it is, where a page covers a topic, what a peer reported.
One gf search costs one call and answers a few ranked paragraphs with ids; open a record whole with
retrieve <id>, and look things up exactly with resolve (an id, path:line, a C++ symbol, a [tag], a commit,
"exact text").

Results show who and how well it matched, then the content, then where it came from:
  N12 <title>                                                        note · 83%
  <the content>
  from job <id> · scope <scope> · [<tag>] · upgrade
The % is how well the text matches the query against the best hit, nothing more: not whether it is true.
A note from a peer's report says so (from report <session>); it is what they said, not what was checked.

A research or study agent enrols its report with one call when it finishes: enroll <path.md> [tags] from <session>.

Writes: enroll, notes add, mark, promote (notes became a page; one way), demote (memory → notes → archive, one tier),
and edit/csv (exact-text edits with tokens and revisions, saved only on edit save). The skill gf-knowledge
explains the tiers, the moves and the writing conventions; `explain` lists the grammar."""


def skill_files() -> list[tuple[str, bytes]]:
    folder = HERE / "skill"
    files = [("SKILL.md", (folder / "SKILL.md").read_bytes())]
    for path in sorted(folder.rglob("*.md")):
        relative = path.relative_to(folder).as_posix()
        if relative != "SKILL.md":
            files.append((relative, path.read_bytes()))
    return files


def skill_entry() -> dict:
    files = skill_files()
    description = ""
    text = files[0][1].decode("utf-8")
    if text.startswith("---\n"):
        for line in text[4:text.find("\n---", 4)].splitlines():
            if line.startswith("description:"):
                description = line.split(":", 1)[1].strip()
    return {"uri": f"{SKILL_ROOT}/SKILL.md",
            "frontmatter": {"name": SKILL_NAME, "description": description},
            "resources": [{"uri": f"{SKILL_ROOT}/{name}", "digest": "sha256:" + hashlib.sha256(data).hexdigest(),
                           "size": len(data)} for name, data in files]}


class Server:
    def __init__(self, program_factory):
        self.program_factory = program_factory
        self.program = None

    def handle(self, message: dict) -> dict | None:
        method = message.get("method")
        identity = message.get("id")
        params = message.get("params") or {}
        if identity is None:  # a notification: initialized, cancelled; nothing to answer
            return None
        try:
            result = self.dispatch(method, params)
        except RpcError as error:
            return {"jsonrpc": "2.0", "id": identity, "error": {"code": error.code, "message": str(error)}}
        return {"jsonrpc": "2.0", "id": identity, "result": result}

    def dispatch(self, method: str, params: dict) -> dict:
        if method == "initialize":
            asked = params.get("protocolVersion")
            version = asked if asked in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0]
            return {"protocolVersion": version,
                    "capabilities": {"tools": {"listChanged": False}, "resources": {"listChanged": False},
                                     "extensions": {SKILLS_EXTENSION: {"directoryRead": True}}},
                    "serverInfo": {"name": "gf", "version": "0.1.0"},
                    "instructions": INSTRUCTIONS}
        if method == "ping":
            return {}
        if method == "tools/list":
            return {"tools": [{
                "name": "cli",
                "title": "gf knowledge and edits",
                "description": TOOL_DESCRIPTION,
                "inputSchema": {"type": "object", "additionalProperties": False, "required": ["command"],
                                "properties": {"command": {"type": "string", "description":
                                               "One gf line, e.g. search window manager frame shown; explain lists "
                                               "the grammar"}}},
                "annotations": {"readOnlyHint": False, "destructiveHint": False, "openWorldHint": False},
            }]}
        if method == "tools/call":
            if params.get("name") != "cli":
                raise RpcError(-32602, f"unknown tool {params.get('name')!r}; the one tool is cli")
            command = (params.get("arguments") or {}).get("command")
            if not isinstance(command, str):
                raise RpcError(-32602, "cli takes one string argument, command")
            if self.program is None:
                try:
                    self.program = self.program_factory()
                except gf_config.ConfigError as error:
                    return {"content": [{"type": "text", "text": f"error: {error}"}], "isError": True}
            text = self.program.run(command)
            return {"content": [{"type": "text", "text": text}], "isError": text.startswith("error:")}
        if method == "skills/list":
            return {"skills": [skill_entry()]}
        if method == "skills/get":
            if params.get("uri") != f"{SKILL_ROOT}/SKILL.md":
                raise RpcError(-32602, "unknown skill")
            return {"skill": skill_entry()}
        if method == "resources/list":
            entry = skill_entry()
            return {"resources": [{"uri": entry["uri"], "name": SKILL_NAME,
                                   "description": entry["frontmatter"]["description"], "mimeType": "text/markdown",
                                   "size": entry["resources"][0]["size"]}]}
        if method == "resources/read":
            uri = params.get("uri", "")
            for name, data in skill_files():
                if uri == f"{SKILL_ROOT}/{name}":
                    return {"contents": [{"uri": uri, "mimeType": "text/markdown", "text": data.decode("utf-8")}]}
            raise RpcError(-32602, f"unknown resource {uri}")
        if method == "resources/directory/read":
            uri = params.get("uri", "").rstrip("/")
            prefix = uri[len(SKILL_ROOT):].strip("/") if uri.startswith(SKILL_ROOT) else None
            if prefix is None:
                raise RpcError(-32602, "not a directory")
            children = {}
            for name, data in skill_files():
                if prefix and not name.startswith(prefix + "/"):
                    continue
                rest = name[len(prefix) + 1:] if prefix else name
                head, _, tail = rest.partition("/")
                children[head] = (tail != "", len(data))
            if not children:
                raise RpcError(-32602, "not a directory")
            return {"resources": [{"uri": f"{uri}/{name}", "name": name,
                                   "mimeType": "inode/directory" if directory else "text/markdown",
                                   **({} if directory else {"size": size})}
                                  for name, (directory, size) in sorted(children.items())]}
        raise RpcError(-32601, f"method not found: {method}")


class RpcError(Exception):
    def __init__(self, code: int, message: str):
        super().__init__(message)
        self.code = code


def serve(stdin, stdout, program_factory) -> None:
    server = Server(program_factory)
    for line in stdin:
        if not line.strip():
            continue
        if len(line) > MESSAGE_LIMIT:
            reply = {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "message over 4 MiB"}}
        else:
            try:
                message = json.loads(line)
            except ValueError:
                reply = {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "not JSON"}}
            else:
                reply = server.handle(message) if isinstance(message, dict) else \
                    {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "not a request"}}
        if reply is not None:
            stdout.write(json.dumps(reply, ensure_ascii=False) + "\n")
            stdout.flush()


def main() -> int:
    serve(sys.stdin, sys.stdout, lambda: gf.Gf(gf_config.load()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
