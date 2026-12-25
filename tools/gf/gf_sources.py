# SPDX-License-Identifier: MIT
"""What gf reads, and how each source becomes records (tools/gf).

Tiers (the `in:` filter): docs, desk, memory, talk, code, notes, archive.
Pages, desk files, memory and code are read in place; nothing is copied
into a repository. A record is a dict:

    rid, tier, kind, title, text, path, line, source (its `from`), scope,
    tags (list), mark, by, day (YYYY-MM-DD), names (extra id words)

Ids (DESIGN-knowledge-server.md, "One ID for everything enrolled"):
    page section  D/<page>#<anchor>   (anchor from the heading)
    desk section  H/<file>#<anchor>
    memory entry  M/<slug>
    note          N<number>;  archive  A<number>
    talk          T/<session>.<n>
    code chunk    C/<repo>/<path>:<line>
<page> and <file> are the file's stem when no other file of that source has
it, else its path without the extension.
"""
from __future__ import annotations

import datetime as _dt
import fnmatch
import glob
import json
import os
import re
import subprocess
from pathlib import Path

import gf_text

TALK_CHUNK = 2000          # characters of one talk record
CODE_CHUNK = 60            # lines of one code record
FILE_LIMIT = 4 * 1024 * 1024  # a page, desk file or source file read whole
TALK_TAGS = re.compile(
    r"<(system-reminder|local-command-stdout|local-command-stderr|local-command-caveat|task-notification|"
    r"command-name|command-message|command-args|bash-input|bash-stdout|bash-stderr)\b[^>]*>.*?</\1>", re.S)


def day_of(seconds: float) -> str:
    return _dt.datetime.fromtimestamp(seconds, _dt.timezone.utc).strftime("%Y-%m-%d")


def short_names(paths: list[Path], root: Path) -> dict[Path, str]:
    """A file's id name: its stem when unique among paths, else its path
    under root without the extension."""
    stems: dict[str, int] = {}
    for path in paths:
        stems[path.stem] = stems.get(path.stem, 0) + 1
    out = {}
    for path in paths:
        relative = path.relative_to(root).with_suffix("").as_posix()
        out[path] = path.stem if stems[path.stem] == 1 else relative
    return out


# ---- sections of Markdown and reStructuredText ----------------------------------

ATX = re.compile(r"^(#{1,6})\s+(.+?)\s*#*\s*$")
FENCE = re.compile(r"^\s*(```|~~~)")
RST_UNDERLINE = re.compile(r"^([=\-~^\"'`#*+:.])\1{2,}\s*$")


def sections(text: str, rst: bool) -> list[tuple[str, int, str]]:
    """(heading, line, body) for each section; the text before the first
    heading is a section headed by nothing."""
    lines = text.splitlines()
    heads: list[tuple[int, str, int]] = []  # (line index of heading, heading, lines it spans)
    fenced = False
    index = 0
    while index < len(lines):
        line = lines[index]
        if not rst and FENCE.match(line):
            fenced = not fenced
        elif not fenced:
            if not rst:
                match = ATX.match(line)
                if match:
                    heads.append((index, match.group(2).strip(), 1))
            elif (index + 1 < len(lines) and line.strip() and not RST_UNDERLINE.match(line)
                  and RST_UNDERLINE.match(lines[index + 1]) and len(lines[index + 1].rstrip()) >= len(line.rstrip())
                  and not line.startswith((" ", "\t", ".."))):
                overline = index > 0 and RST_UNDERLINE.match(lines[index - 1]) is not None
                start = index - 1 if overline else index
                heads.append((start, line.strip(), (3 if overline else 2)))
                index += 2
                continue
        index += 1
    out = []
    first = heads[0][0] if heads else len(lines)
    preamble = "\n".join(lines[:first]).strip()
    if preamble:
        out.append(("", 1, preamble))
    for number, (start, heading, span) in enumerate(heads):
        end = heads[number + 1][0] if number + 1 < len(heads) else len(lines)
        body = "\n".join(lines[start + span:end]).strip()
        out.append((heading, start + 1, body))
    return out


def page_records(path: Path, name: str, tier: str, prefix: str, kind_of, shown: str = "") -> list[dict]:
    try:
        if path.stat().st_size > FILE_LIMIT:
            return []
        text = path.read_text(encoding="utf-8", errors="replace")
        stamp = path.stat().st_mtime
    except OSError:
        return []
    rst = path.suffix == ".rst"
    records = []
    anchors: dict[str, int] = {}
    page_title = ""
    for heading, line, body in sections(text, rst):
        anchor = gf_text.slug(heading) if heading else ""
        if anchor:
            anchors[anchor] = anchors.get(anchor, 0) + 1
            if anchors[anchor] > 1:
                anchor = f"{anchor}-{anchors[anchor]}"
        if heading and not page_title:
            page_title = heading
        title = heading or page_title or name
        rid = f"{prefix}/{name}" + (f"#{anchor}" if anchor else "")
        records.append({"rid": rid, "tier": tier, "kind": kind_of(path), "title": title, "text": body,
                        "path": str(path), "line": line, "source": f"{shown or path.name}:{line}", "scope": name,
                        "tags": [], "mark": "", "by": "", "day": day_of(stamp), "names": name.replace("/", " ")})
    return records


# ---- the tiers ------------------------------------------------------------------

def report_names(paths: list[Path]) -> dict[Path, str]:
    """An enrolled report's name is its file stem (R/<stem>); stems two
    reports share take their folder too (R/<folder>/<stem>)."""
    stems: dict[str, int] = {}
    for path in paths:
        stems[path.stem] = stems.get(path.stem, 0) + 1
    return {path: path.stem if stems[path.stem] == 1 else f"{path.parent.name}/{path.stem}" for path in paths}


def report_records(path: Path, name: str, entry: dict) -> list[dict]:
    """A report by section, like a docs page; its tags and source come from
    its enrolment."""
    records = page_records(path, name, "reports", "R", lambda p: "report", path.name)
    who = entry.get("from", "")
    for record in records:
        record["tags"] = list(entry.get("tags", []))
        record["scope"] = ""  # the id already names the report
        if who:
            record["source"] = f"{who} · {record['source']}"
        record["by"] = "owner" if who == "owner" else "agent"
    return records


def docs_files(roots: list[Path]) -> list[tuple[Path, Path]]:
    out = []
    for root in roots:
        if not root.is_dir():
            continue
        for directory, subdirectories, files in os.walk(root):
            subdirectories[:] = sorted(d for d in subdirectories if not d.startswith((".", "_build")))
            for name in sorted(files):
                if name.endswith((".md", ".rst")):
                    out.append((root, Path(directory) / name))
    return out


def desk_files(roots: list[Path], include: list[str]) -> list[tuple[Path, Path]]:
    out = []
    for root in roots:
        seen = set()
        for pattern in include:
            for path in sorted(root.glob(pattern)):
                if path.is_file() and path not in seen:
                    seen.add(path)
                    out.append((root, path))
    return out


def desk_kind(path: Path) -> str:
    folder = path.parent.name
    if folder == "queue":
        return "queue"
    if folder == "handoffs":
        return "handoff"
    if path.name.startswith("DECISIONS"):
        return "decision"
    return "desk"


def memory_files(roots: list[Path]) -> list[tuple[Path, Path]]:
    out = []
    for root in roots:
        for path in sorted(root.glob("*.md")):
            if path.name != "MEMORY.md":
                out.append((root, path))
    return out


def frontmatter(text: str) -> tuple[dict, str]:
    if not text.startswith("---\n"):
        return {}, text
    end = text.find("\n---", 4)
    if end < 0:
        return {}, text
    fields: dict = {}
    for line in text[4:end].splitlines():
        match = re.match(r"\s*([A-Za-z_]+):\s*(.*)$", line)
        if match and match.group(2):
            fields[match.group(1)] = match.group(2).strip().strip('"')
    return fields, text[end + 4:].lstrip("\n")


def memory_record(path: Path) -> list[dict]:
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
        stamp = path.stat().st_mtime
    except OSError:
        return []
    fields, body = frontmatter(text)
    slug = path.stem
    tags = sorted(set(re.findall(r"\[\[([a-z0-9-]+)\]\]", body)))
    return [{"rid": f"M/{slug}", "tier": "memory", "kind": fields.get("type", "memory"),
             "title": fields.get("description", fields.get("name", slug)), "text": body.strip(), "path": str(path),
             "line": 1, "source": f"memory {path.name}", "scope": "", "tags": tags, "mark": "", "by": "agent",
             "day": day_of(stamp), "names": slug}]


def talk_files(patterns: list[str]) -> list[Path]:
    out = []
    for pattern in patterns:
        out.extend(Path(p) for p in sorted(glob.glob(pattern)) if p.endswith(".jsonl"))
    return out


def talk_records(path: Path, offset: int, sequence: int) -> tuple[list[dict], int, int]:
    """The user's and the assistant's own words from a transcript, from byte
    offset on, never tool input or output, never injected reminders or
    compaction summaries. Answers (records, new offset, new sequence); only
    whole lines are consumed."""
    session = path.stem[:8]
    records = []
    with path.open("rb") as handle:
        handle.seek(offset)
        while True:
            line = handle.readline()
            if not line or not line.endswith(b"\n"):
                break
            offset += len(line)
            # A cheap look before parsing: most lines are tool traffic or bookkeeping.
            if b'"user"' not in line and b'"assistant"' not in line:
                continue
            if b'"text"' not in line and not re.search(rb'"content":\s*"', line):
                continue
            try:
                event = json.loads(line)
            except ValueError:
                continue
            role = event.get("type")
            if role not in ("user", "assistant") or event.get("isMeta") or event.get("isCompactSummary"):
                continue
            if role == "user" and event.get("turnOrigin") != "human":
                continue
            content = (event.get("message") or {}).get("content")
            if isinstance(content, str):
                text = content
            elif isinstance(content, list):
                text = "\n".join(part.get("text", "") for part in content
                                 if isinstance(part, dict) and part.get("type") == "text")
            else:
                continue
            text = TALK_TAGS.sub("", text).strip()
            if not text:
                continue
            stamp = str(event.get("timestamp", ""))
            by = "owner" if role == "user" else "agent"
            for piece in chunks(text, TALK_CHUNK):
                sequence += 1
                first = piece.strip().splitlines()[0] if piece.strip() else ""
                records.append({"rid": f"T/{session}.{sequence}", "tier": "talk", "kind": "message",
                                "title": first[:90], "text": piece, "path": str(path), "line": 0,
                                "source": f"talk {session} {stamp[:16].replace('T', ' ')} {by}", "scope": session,
                                "tags": [], "mark": "", "by": by, "day": stamp[:10], "names": ""})
    return records, offset, sequence


def chunks(text: str, limit: int) -> list[str]:
    if len(text) <= limit:
        return [text]
    out, current = [], ""
    for paragraph in re.split(r"(\n\s*\n)", text):
        if len(current) + len(paragraph) > limit and current.strip():
            out.append(current)
            current = ""
        while len(paragraph) > limit:
            out.append(paragraph[:limit])
            paragraph = paragraph[limit:]
        current += paragraph
    if current.strip():
        out.append(current)
    return out


def code_files(checkouts: list[Path], include: list[str]) -> list[tuple[Path, Path]]:
    out = []
    for root in checkouts:
        if not (root / ".git").exists():
            continue
        listed = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], capture_output=True, check=False)
        for name in sorted(listed.stdout.decode("utf-8", "replace").split("\0")):
            if name and any(fnmatch.fnmatch(os.path.basename(name), pattern) or fnmatch.fnmatch(name, pattern)
                            for pattern in include):
                path = root / name
                if path.is_file():
                    out.append((root, path))
    return out


SYMBOL_TYPE = re.compile(r"^\s*(?:template\s*<[^>]*>\s*)?(?:typedef\s+)?(class|struct|union|enum(?:\s+class)?|namespace)"
                         r"\s+(?:\[\[[^\]]*\]\]\s*)?(?:[A-Z_]+_API\s+)?([A-Za-z_]\w*)\b(?!\s*;)")
SYMBOL_USING = re.compile(r"^\s*using\s+([A-Za-z_]\w*)\s*=")
SYMBOL_DEFINE = re.compile(r"^\s*#\s*define\s+([A-Za-z_]\w*)")
SYMBOL_FUNCTION = re.compile(r"^\s*(?:template\s*<[^>]*>\s*)?(?:\[\[[^\]]*\]\]\s*)*(?:[A-Z_]+_API\s+)?"
                             r"(?:(?:inline|static|constexpr|consteval|virtual|explicit|extern|friend)\s+)*"
                             r"[A-Za-z_][\w:<>,\s\*&]*?[\s\*&]+(~?[A-Za-z_]\w*)\s*\(|"
                             r"^\s*(?:[A-Za-z_][\w:<>,\s\*&]*?[\s\*&]+)?([A-Za-z_]\w*::~?[A-Za-z_]\w*)\s*\(")
NOT_A_FUNCTION = {"if", "for", "while", "switch", "return", "sizeof", "else", "case", "do", "catch", "delete", "new",
                  "throw", "static_assert", "decltype", "alignof", "co_return", "co_await"}


def code_records(root: Path, path: Path) -> tuple[list[dict], list[tuple]]:
    """Records of FILE_LIMIT-bounded chunks of a source file, and its symbols
    (name, qualified name, line, kind)."""
    try:
        if path.stat().st_size > FILE_LIMIT:
            return [], []
        text = path.read_text(encoding="utf-8", errors="replace")
        stamp = path.stat().st_mtime
    except OSError:
        return [], []
    repo = root.name
    relative = path.relative_to(root).as_posix()
    lines = text.splitlines()
    kind = "header" if path.suffix in (".h", ".hpp", ".hh", ".hxx") else "source"
    records = []
    for start in range(0, max(1, len(lines)), CODE_CHUNK):
        body = "\n".join(lines[start:start + CODE_CHUNK])
        if not body.strip():
            continue
        records.append({"rid": f"C/{repo}/{relative}:{start + 1}", "tier": "code", "kind": kind,
                        "title": f"{relative}:{start + 1}", "text": body, "path": str(path), "line": start + 1,
                        "source": f"{repo} {relative}:{start + 1}", "scope": f"{repo}/{relative}", "tags": [],
                        "mark": "", "by": "", "day": day_of(stamp), "names": relative})
    symbols = []
    if path.suffix in (".h", ".hpp", ".hh", ".hxx", ".cpp", ".cc", ".cxx", ".c", ".mm"):
        symbols = cpp_symbols(lines)
    return records, symbols


def cpp_symbols(lines: list[str]) -> list[tuple[str, str, int, str]]:
    """Declarations by a line reading, with the enclosing namespaces and
    classes tracked by brace depth (comments and strings roughly skipped)."""
    out = []
    stack: list[tuple[str, int]] = []
    depth = 0
    pending: str | None = None
    in_comment = False
    for number, raw in enumerate(lines, 1):
        line = raw
        if in_comment:
            end = line.find("*/")
            if end < 0:
                continue
            line = line[end + 2:]
            in_comment = False
        line = re.sub(r"/\*.*?\*/", " ", line)
        if "/*" in line:
            line = line[:line.find("/*")]
            in_comment = True
        line = re.sub(r'"(?:[^"\\]|\\.)*"', '""', line.split("//")[0])
        qualifier = "::".join(name for name, _ in stack)
        found = None
        match = SYMBOL_TYPE.match(line)
        if match:
            kind = match.group(1).split()[0]
            found = (match.group(2), kind)
            if kind in ("namespace", "class", "struct", "union") and ";" not in line.split("{")[0]:
                pending = match.group(2)
        elif SYMBOL_USING.match(line):
            found = (SYMBOL_USING.match(line).group(1), "using")
        elif SYMBOL_DEFINE.match(line):
            found = (SYMBOL_DEFINE.match(line).group(1), "macro")
        else:
            match = SYMBOL_FUNCTION.match(line)
            if match:
                name = match.group(1) or match.group(2)
                if name and name.split("::")[-1] not in NOT_A_FUNCTION and not line.lstrip().startswith(("return", "#")):
                    found = (name, "function")
        if found:
            name, kind = found
            qualified = name if (kind == "macro" or not qualifier) else f"{qualifier}::{name}"
            out.append((name.split("::")[-1], qualified, number, kind))
        for ch in line:
            if ch == "{":
                depth += 1
                if pending is not None:
                    stack.append((pending, depth))
                    pending = None
            elif ch == "}":
                while stack and stack[-1][1] >= depth:
                    stack.pop()
                depth = max(0, depth - 1)
        if pending is not None and line.rstrip().endswith(";"):
            pending = None
    return out


def note_records(state, tier: str) -> list[dict]:
    notes = state.current() if tier == "notes" else state.archived()
    records = []
    for note in sorted(notes, key=lambda n: n.number):
        title = note.title or first_clause(note.text)
        records.append({"rid": note.id, "tier": tier, "kind": "note" if tier == "notes" else "archive",
                        "title": title, "text": note.text, "path": "", "line": 0, "source": note.source,
                        "scope": note.scope, "tags": list(note.tags), "mark": note.mark, "by": note.by,
                        "day": (note.archived_when if tier == "archive" else note.when)[:10] or note.when[:10],
                        "names": note.id})
    return records


def first_clause(text: str) -> str:
    first = re.split(r"(?<=[.;:!?])\s", text.strip(), maxsplit=1)[0].rstrip(".;:")
    return first if len(first) <= 70 else first[:67].rsplit(" ", 1)[0] + "…"
