#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""gf: one line in, plain text out (DESIGN-knowledge-server.md, draft 5).

    python3 tools/gf/gf.py 'search ["window manager";"frame shown"] distance 250'
    python3 tools/gf/gf.py roadmap
    python3 tools/gf/gf.py 'retrieve notes from:26-12-01'

`explain` lists the grammar. The same lines reach it through the MCP server
(tools/gf/server.py) as the one tool `cli`. Python 3.10+, standard library.
"""
from __future__ import annotations

import datetime as _dt
import os
import re
import subprocess
import sys
import textwrap
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import gf_config  # noqa: E402
import gf_edit  # noqa: E402
import gf_index  # noqa: E402
import gf_notes  # noqa: E402
import gf_search  # noqa: E402
import gf_text  # noqa: E402

WIDTH = 80
FILTERS = ("in", "by", "from", "to", "tag", "scope", "kind")
ANSWER_LIMIT = 24_000       # characters of an answer before `more`
MORE_LIMIT = 60_000
NOTE_ID = re.compile(r"[NA]\d+")
RECORD_ID = re.compile(r"(?:[NA]\d+|[DHRMTC]/\S+)")
LINE_LIMIT = 32 * 1024


class CommandError(ValueError):
    pass


ERRORS = (CommandError, gf_config.ConfigError, gf_edit.EditError, gf_notes.NotesError, gf_search.SearchError,
          gf_text.EscapeError)


# ---- the line -------------------------------------------------------------------

@dataclass
class Token:
    kind: str          # word, quoted, list, tag, regex
    value: object      # str, or list[str] for a list
    raw: str           # the token as written
    start: int
    end: int


def lex(line: str, regex: bool = False) -> list[Token]:
    """Words; "quoted" text (escapes kept as written, see gf_text); [tag];
    ["phrase";"list"]; /regex/ or /regex/i where regex is true. A word may
    hold a quoted part (scope:"web host")."""
    out: list[Token] = []
    index = 0
    size = len(line)
    while index < size:
        if line[index].isspace():
            index += 1
            continue
        start = index
        ch = line[index]
        if ch == '"':
            value, index = _quoted(line, index)
            out.append(Token("quoted", value, line[start:index], start, index))
        elif ch == "[":
            depth_end = _list_end(line, index)
            inner = line[index + 1:depth_end]
            index = depth_end + 1
            if re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", inner.strip()):
                out.append(Token("tag", inner.strip(), line[start:index], start, index))
            else:
                out.append(Token("list", _list_items(inner), line[start:index], start, index))
        elif ch == "/" and regex:
            end = index + 1
            while end < size and line[end] != "/":
                end += 2 if line[end] == "\\" else 1
            if end >= size:
                raise CommandError("a /regex/ needs its closing /")
            end += 1
            if end < size and line[end] == "i":
                end += 1
            index = end
            out.append(Token("regex", line[start:index], line[start:index], start, index))
        else:
            word = []
            while index < size and not line[index].isspace():
                if line[index] == '"':
                    value, index = _quoted(line, index)
                    word.append(gf_text.unescape_bytes(value).decode("utf-8", "surrogateescape"))
                else:
                    word.append(line[index])
                    index += 1
            out.append(Token("word", "".join(word), line[start:index], start, index))
    return out


def _quoted(line: str, index: int) -> tuple[str, int]:
    end = index + 1
    while end < len(line) and line[end] != '"':
        end += 2 if line[end] == "\\" else 1
    if end >= len(line):
        raise CommandError('a "quoted" text needs its closing quote; write \\" for a quote inside it')
    return line[index + 1:end], end + 1


def _list_end(line: str, index: int) -> int:
    end = index + 1
    while end < len(line):
        if line[end] == '"':
            _, end = _quoted(line, end)
            continue
        if line[end] == "]":
            return end
        end += 1
    raise CommandError("a [list] needs its closing ]")


def _list_items(inner: str) -> list[str]:
    items, current, index = [], [], 0
    while index < len(inner):
        ch = inner[index]
        if ch == '"':
            value, index = _quoted(inner, index)
            current.append(gf_text.unescape_bytes(value).decode("utf-8", "surrogateescape"))
            continue
        if ch == ";":
            items.append("".join(current).strip())
            current = []
        else:
            current.append(ch)
        index += 1
    items.append("".join(current).strip())
    return [item for item in items if item]


def text_of(token: Token) -> str:
    if token.kind == "quoted":
        return gf_text.unescape_bytes(token.value).decode("utf-8", "surrogateescape")
    if token.kind == "list":
        return " ".join(token.value)
    return str(token.value)


def bytes_of(token: Token) -> bytes:
    if token.kind == "quoted":
        return gf_text.unescape_bytes(token.value)
    return text_of(token).encode("utf-8", "surrogateescape")


# ---- the program --------------------------------------------------------------------

class Gf:
    def __init__(self, config: gf_config.Config):
        self.config = config
        self.index = gf_index.Index(config)
        self.session = gf_edit.Session(config.cache)

    def run(self, line: str) -> str:
        try:
            return self._run(line)
        except ERRORS as error:
            return f"error: {error}"

    def _run(self, line: str) -> str:
        line = line.strip()
        if len(line) > LINE_LIMIT:
            raise CommandError(f"a command is one line of at most {LINE_LIMIT // 1024} KiB")
        if not line:
            return EXPLAIN_SHORT
        verb = line.split(None, 1)[0].lower()
        tokens = lex(line, regex=(verb == "search"))
        words = [t for t in tokens[1:]]
        more = any(t.kind == "word" and t.value == "more" for t in words)
        full = any(t.kind == "word" and t.value == "full" for t in words)
        words = [t for t in words if not (t.kind == "word" and t.value in ("more", "full"))]
        if verb not in ("explain", "help", "edit", "csv"):
            self._refresh()
        handler = {
            "search": self.search, "retrieve": self.retrieve, "resolve": self.resolve, "roadmap": self.roadmap,
            "notes": self.notes, "note": lambda w, m, f: self.notes([Token("word", "add", "add", 0, 0), *w], m, f),
            "mark": lambda w, m, f: self.notes([Token("word", "mark", "mark", 0, 0), *w], m, f),
            "upgrades": lambda w, m, f: self.notes([Token("word", "upgrades", "upgrades", 0, 0), *w], m, f),
            "promote": lambda w, m, f: self.notes([Token("word", "promote", "promote", 0, 0), *w], m, f),
            "demote": lambda w, m, f: self.notes([Token("word", "demote", "demote", 0, 0), *w], m, f),
            "edit": lambda w, m, f: self.edit(w, line), "csv": lambda w, m, f: self.csv(w, line),
            "explain": lambda w, m, f: explain(w), "help": lambda w, m, f: explain(w), "index": self.index_status,
            "enroll": self.enroll, "enrol": self.enroll,
        }.get(verb)
        if handler is None:
            raise CommandError(f"unknown command {verb!r}; {EXPLAIN_SHORT}")
        answer = handler(words, more, full)
        if full:
            return self._to_file(answer)
        limit = MORE_LIMIT if more else ANSWER_LIMIT
        if len(answer) > limit:
            answer = answer[:limit].rsplit("\n", 1)[0] + "\n… cut at " + str(limit) + " characters; " + \
                ("full writes all of it to a file" if more else "more shows more; full writes all of it to a file")
        return answer

    def _refresh(self) -> None:
        self.index.refresh()

    def _to_file(self, answer: str) -> str:
        folder = self.config.cache / "out"
        folder.mkdir(parents=True, exist_ok=True)
        stamp = _dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
        path = folder / f"gf-{stamp}.txt"
        path.write_text(answer + "\n", encoding="utf-8")
        return f"full answer: {path} ({answer.count(chr(10)) + 1} lines, {len(answer.encode('utf-8'))} bytes)"

    # ---- search -------------------------------------------------------------------
    def parse_query(self, words: list[Token]) -> gf_search.Query:
        query = gf_search.Query()
        index = 0
        while index < len(words):
            token = words[index]
            if token.kind == "list":
                query.phrases.extend(token.value)
            elif token.kind == "quoted":
                query.phrases.append(text_of(token))
            elif token.kind == "regex":
                if query.regex is not None:
                    raise CommandError("one /regex/ per search")
                query.regex = token.value
            elif token.kind == "tag":
                query.filters.setdefault("tag", []).append(token.value)
            elif token.value == "distance":
                if index + 1 >= len(words) or not str(words[index + 1].value).isdigit():
                    raise CommandError("distance takes a number of characters: distance 250")
                query.distance = int(words[index + 1].value)
                index += 1
            elif ":" in token.value and token.value.split(":", 1)[0] in FILTERS and token.value.split(":", 1)[1]:
                key, value = token.value.split(":", 1)
                query.filters.setdefault(key, []).extend(v for v in value.split(",") if v)
            else:
                query.words.append(token.value)
            index += 1
        return query

    def search(self, words: list[Token], more: bool, full: bool) -> str:
        query = self.parse_query(words)
        if not query.words and not query.phrases and query.regex is None and query.filters:
            return self.retrieve(words, more, full)
        exact = self._exact_id(query)
        if exact is not None:
            return exact
        ceiling = 16 if more else 8
        answer = gf_search.search(self.index, query, self.config.plurals, ceiling, everything=full)
        lines = []
        if answer.corrections:
            lines.append("near spelling: " + "; ".join(answer.corrections))
        if answer.missing:
            lines.append("no record holds: " + ", ".join(answer.missing) + " (nor a near spelling)")
            return "\n".join(lines)
        if not answer.hits:
            described = " ".join([*query.words, *(f'"{p}"' for p in query.phrases), query.regex or ""]).strip()
            lines.append(f"no record matches {described}" +
                         (f" within {query.distance} characters" if query.distance is not None else "") +
                         (" with " + " ".join(f"{k}:{','.join(v)}" for k, v in query.filters.items())
                          if query.filters else "") + "; try fewer words, or no filter")
            return "\n".join(lines)
        detail = "full" if full else "more" if more else "short"
        blocks = [self.render(hit.doc, hit.percent, detail, query, hit.spans) for hit in answer.hits]
        lines.append("\n\n".join(blocks))
        if len(answer.hits) < answer.total and not full:
            lines.append(f"\n{len(answer.hits)} of {answer.total} by the cut-off · "
                         + ("full: all, to a file" if more else "more: up to 16 · full: all, to a file"))
        return "\n".join(lines)

    def _exact_id(self, query: gf_search.Query) -> str | None:
        if query.regex or query.phrases or len(query.words) != 1 or not RECORD_ID.fullmatch(query.words[0]):
            return None
        found, notice = self.records_for(query.words[0])
        if not found:
            return None
        head = [notice] if notice else []
        return "\n".join(head + [self.render(found[0], 100, "short", None, [])])

    # ---- the shape of a result ----------------------------------------------------
    def render(self, doc: dict, percent: int | None, detail: str, query, spans) -> str:
        title = gf_text.plain((doc["title"] or "").replace("\n", " ").strip())
        right = f"{doc['kind']} · {percent}%" if percent is not None else doc["kind"]
        left = f"{doc['rid']} {title}".rstrip()
        room = WIDTH - len(right) - 2
        if len(left) > room:
            left = left[:max(room - 1, len(doc["rid"]) + 10)].rstrip() + "…"
        head = left + " " * max(2, WIDTH - len(left) - len(right)) + right
        body = self.content(doc, detail, spans)
        return "\n".join(part for part in (head, body, self.meta(doc)) if part)

    def content(self, doc: dict, detail: str, spans) -> str:
        text = doc["text"] or ""
        title_length = len(doc["title"] or "") + 2
        spans = [(s - title_length, e - title_length) for s, e in spans if s >= title_length]
        if detail == "whole":
            return gf_text.plain(text)
        if doc["tier"] == "code":
            return self._code_lines(doc, spans, 4 if detail == "short" else 14 if detail == "more" else 60)
        budget = {"short": 320, "more": 900}.get(detail, 4000)
        if len(text) <= budget:
            piece = text
        else:
            start = 0
            if spans:
                best, best_count = spans[0][0], 0
                for begin, _ in spans:
                    count = len({s for s, _ in spans if begin <= s < begin + budget * 0.8})
                    if count > best_count:
                        best, best_count = begin, count
                start = max(0, best - budget // 5)
                while start > 0 and not text[start - 1].isspace():
                    start -= 1
            piece = text[start:start + budget]
            if start + budget < len(text):
                piece = piece.rsplit(" ", 1)[0] + " …"
            if start > 0:
                piece = "… " + piece
        flat = re.sub(r"\s+", " ", gf_text.plain(piece)).strip()
        return textwrap.fill(flat, WIDTH)

    def _code_lines(self, doc: dict, spans, count: int) -> str:
        text = doc["text"] or ""
        lines = text.split("\n")
        first = doc["line"] or 1
        wanted = sorted({text.count("\n", 0, s) for s, _ in spans})[:count] or list(range(min(count, len(lines))))
        out = []
        for number in wanted:
            if number < len(lines):
                out.append(f"{first + number:>6}  {gf_text.plain(lines[number]).rstrip()[:WIDTH + 20]}")
        return "\n".join(out)

    def meta(self, doc: dict) -> str:
        parts = []
        if doc["origin"]:
            parts.append(f"from {gf_text.plain(doc['origin'])}")
        if doc["scope"] and doc["tier"] not in ("talk",):
            parts.append(f"scope {gf_text.plain(doc['scope'])}")
        if doc["tags"]:
            parts.append(" ".join(f"[{tag}]" for tag in doc["tags"].split()))
        if doc.get("promoted"):
            parts.append("derived from " + doc["promoted"])
        if doc["mark"]:
            parts.append(doc["mark"])
        sessions = [session for session in doc.get("sessions") or [] if session]
        if len(sessions) > 1:
            shown = sorted(sessions)
            parts.append("in " + ", ".join(shown[:2]) + (f", +{len(shown) - 2}" if len(shown) > 2 else ""))
        return " · ".join(parts)

    # ---- ids ----------------------------------------------------------------------
    def records_for(self, rid: str) -> tuple[list[dict], str]:
        """The records an id names, and a notice when it is an alias (a note
        promoted to a page)."""
        state = self.index.state or gf_notes.State()
        notice = ""
        if rid in state.aliases:
            target = state.aliases[rid]
            notice = f"{rid} was promoted to {target}"
            rid = target
        found = self.index.by_rid(rid)
        if found:
            return found, notice
        archived = re.fullmatch(r"N(\d+)", rid)
        if archived and (state.notes.get(int(archived.group(1))) or gf_notes.Note(0, "")).archived:
            return self.index.by_rid(f"A{archived.group(1)}"), f"{rid} was demoted to the archive as A{archived.group(1)}"
        match = re.fullmatch(r"([DHR])/([^#]+)(?:#(.+))?", rid)
        if match:
            prefix, page, anchor = match.groups()
            patterns = [f"{prefix}/{page}#{anchor}", f"{prefix}/%/{page}#{anchor}"] if anchor else \
                [f"{prefix}/{page}#%", f"{prefix}/{page}", f"{prefix}/%/{page}#%", f"{prefix}/%/{page}"]
            for pattern in patterns:
                rows = self.index.select("rid LIKE ? ESCAPE '\\'", [pattern.replace("_", "\\_")], order="source, line")
                pages = {row["source"] for row in rows}
                if rows and len(pages) == 1:
                    return rows, notice
                if len(pages) > 1:
                    names = sorted({row["rid"].split("#")[0] for row in rows})
                    raise CommandError(f"{rid} names several pages: {', '.join(names[:8])}")
        if match and "/" in match.group(2):
            prefix, page, anchor = match.groups()
            rows = self.index.select("tier = ? AND (path LIKE ? OR path LIKE ?)",
                                     [{"D": "docs", "H": "desk", "R": "reports"}[prefix], f"%/{page}.md", f"%/{page}.rst"],
                                     order="source, line")
            if anchor:
                rows = [row for row in rows if row["rid"].endswith("#" + anchor)]
            if rows and len({row["source"] for row in rows}) == 1:
                return rows, notice
        match = re.fullmatch(r"T/([0-9a-f]{8})", rid)
        if match:
            return self.index.select("rid LIKE ?", [f"T/{match.group(1)}.%"], order="n", limit=2000), notice
        return [], notice

    def page_rid(self, page: str) -> str:
        found, _ = self.records_for(page)
        if not found or found[0]["tier"] != "docs":
            raise CommandError(f"no page {page}: write the page first (promotion records it), then promote")
        return found[0]["rid"]

    # ---- retrieve -----------------------------------------------------------------
    def retrieve(self, words: list[Token], more: bool, full: bool) -> str:
        if not words:
            raise CommandError("retrieve <ids>, or retrieve <tier> <filters> (retrieve notes from:26-12-01)")
        ids = [t.value for t in words if t.kind == "word" and RECORD_ID.fullmatch(t.value)]
        if ids and len(ids) == len(words):
            blocks = []
            for rid in ids:
                found, notice = self.records_for(rid)
                if not found:
                    blocks.append(f"{rid}: no such record")
                    continue
                parts = [notice] if notice else []
                parts += [self.render(doc, None, "whole", None, []) for doc in found]
                blocks.append("\n\n".join(parts))
            return "\n\n".join(blocks)
        tiers = [t.value for t in words if t.kind == "word" and t.value in gf_search.TIERS]
        rest = [t for t in words if not (t.kind == "word" and t.value in gf_search.TIERS)]
        query = self.parse_query(rest)
        if query.words or query.phrases or query.regex:
            raise CommandError("retrieve takes ids, or a tier and filters; search takes words")
        if tiers:
            query.filters.setdefault("in", []).extend(tiers)
        where, arguments = gf_search.filter_sql(query.filters)
        limit = 2000 if full else 60 if more else 20
        # Forked sessions repeat their parent's messages: fetched generously, then one per message.
        rows = gf_search.collapse(self.index.select(where, arguments, order="day, n", limit=4 * limit + 1))
        if not rows:
            return "no record matches " + " ".join(t.raw for t in words)
        shown = rows[:limit]
        detail = "whole" if full else "more"
        text = "\n\n".join(self.render(doc, None, detail, None, []) for doc in shown)
        if len(rows) > limit:
            text += f"\n\nthe first {limit}, oldest first · " + ("full: all, to a file" if more else
                                                                  "more: up to 60 · full: all, to a file")
        return text

    # ---- resolve ------------------------------------------------------------------
    def resolve(self, words: list[Token], more: bool, full: bool) -> str:
        if not words:
            raise CommandError("resolve <id | path:line | symbol | [tag] | git hash | \"exact text\">")
        token = words[0]
        if token.kind == "tag" or (token.kind == "list" and len(token.value) == 1):
            return self._resolve_tag(text_of(token).strip("[]"))
        if token.kind == "quoted" or len(words) > 1:
            return self._resolve_text(" ".join(text_of(t) if t.kind != "word" else t.raw for t in words), more)
        value = token.value
        if RECORD_ID.fullmatch(value):
            found, notice = self.records_for(value)
            if not found:
                return f"no record {value}"
            head = [notice] if notice else []
            shown = found[:1] if not more else found[:20]
            return "\n".join(head + ["\n\n".join(self.render(doc, None, "short", None, []) for doc in shown)])
        match = re.fullmatch(r"(.+?):(\d+)", value)
        if match and ("/" in match.group(1) or "." in match.group(1)):
            return self._resolve_place(match.group(1), int(match.group(2)))
        if re.fullmatch(r"[0-9a-f]{7,40}", value) and not value.isdigit():
            return self._resolve_commit(value)
        if re.fullmatch(r"[A-Za-z_][\w]*(?:::~?[A-Za-z_]\w*)*", value):
            symbols = self._resolve_symbol(value, more)
            if symbols:
                return symbols
        return self._resolve_text(value, more)

    def _resolve_tag(self, tag: str) -> str:
        state = self.index.state or gf_notes.State()
        lines = []
        alias = state.aliases.get(f"[{tag}]")
        rows = self.index.select("(' ' || tags || ' ') LIKE ?", [f"% {tag} %"], order="day, n", limit=50)
        if alias and not any(row["rid"] == alias for row in rows):
            lines.append(f"[{tag}] was promoted to {alias}")
            rows = self.index.by_rid(alias)[:1] + rows
        if not rows:
            return f"no record holds [{tag}]"
        lines.append("\n\n".join(self.render(doc, None, "short", None, []) for doc in rows))
        return "\n".join(lines)

    def _resolve_place(self, place: str, line: int) -> str:
        path = Path(place).expanduser()
        candidates = [path] if path.is_absolute() else \
            [root / place for root in [*self.config.code, *self.config.docs, *(d.parent for d in self.config.docs)]]
        for candidate in candidates:
            if candidate.is_file():
                break
        else:
            return f"no file {place} under the configured checkouts and docs"
        try:
            lines = candidate.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError as error:
            return f"cannot read {candidate}: {error}"
        if not 1 <= line <= max(1, len(lines)):
            return f"{candidate} has {len(lines)} lines"
        rows = self.index.select("path = ? AND line <= ?", [str(candidate), line], order="line DESC", limit=1)
        head = f"{candidate}:{line}" + (f" is in {rows[0]['rid']} {rows[0]['title']}" if rows else "")
        shown = [f"{number:>6}{'>' if number == line else ' '} {gf_text.plain(lines[number - 1])}"
                 for number in range(max(1, line - 3), min(len(lines), line + 3) + 1)]
        return "\n".join([head, *shown])

    def _resolve_commit(self, value: str) -> str:
        lines = []
        repositories = {root for root in self.config.code}
        for root in self.config.docs:
            top = subprocess.run(["git", "-C", str(root), "rev-parse", "--show-toplevel"], capture_output=True,
                                 text=True, check=False).stdout.strip()
            if top:
                repositories.add(Path(top))
        for repository in sorted(repositories):
            result = subprocess.run(["git", "-C", str(repository), "log", "-1", "--date=short",
                                     "--format=%H %ad %an%n%s", f"{value}^{{commit}}", "--"],
                                    capture_output=True, text=True, check=False)
            if result.returncode == 0 and result.stdout.strip():
                head, _, subject = result.stdout.strip().partition("\n")
                lines.append(f"{repository.name} {head}\n  {gf_text.plain(subject)}")
        terms = self.index.prefixed(value.lower(), 20)
        docs = set()
        for term in terms:
            docs |= {doc for doc, _, _ in self.index.postings(term)}
        found = sorted(self.index.docs(list(docs)[:200]).values(), key=lambda d: (d["day"] or "", d["n"]))[:12]
        if found:
            lines.append("records that name it:")
            lines += [self.render(doc, None, "short", None, []) for doc in found]
        return "\n\n".join(lines) if lines else f"no commit or record {value}"

    def _resolve_symbol(self, value: str, more: bool) -> str:
        pieces = value.split("::")
        rows = self.index.db.execute("SELECT name, qualified, path, line, kind FROM symbols WHERE name=? "
                                     "ORDER BY kind != 'class', kind != 'struct', path, line LIMIT 400",
                                     (pieces[-1].lstrip("~") if not pieces[-1].startswith("~") else pieces[-1],)
                                     ).fetchall()
        if len(pieces) > 1:
            suffix = "::".join(pieces)
            rows = [row for row in rows if row[1] == suffix or row[1].endswith("::" + suffix) or
                    row[1].endswith(suffix)]
        if not rows:
            return ""
        out = []
        for name, qualified, path, line, kind in rows[:(40 if more else 10)]:
            text = ""
            try:
                with open(path, encoding="utf-8", errors="replace") as handle:
                    for number, content in enumerate(handle, 1):
                        if number == line:
                            text = content.strip()
                            break
            except OSError:
                pass
            out.append(f"{qualified}  {kind}  {self._short_path(path)}:{line}\n    {gf_text.plain(text)[:150]}")
        if len(rows) > len(out):
            out.append(f"{len(rows) - len(out)} more declarations · more shows up to 40")
        return "\n".join(out)

    def _short_path(self, path: str) -> str:
        for root in self.config.code:
            if path.startswith(str(root) + os.sep):
                return f"{root.name}/{path[len(str(root)) + 1:]}"
        return path

    def _resolve_text(self, text: str, more: bool) -> str:
        words = gf_text.words(text)
        if not words:
            raise CommandError("resolve needs an id, a path:line, a symbol, a [tag], a commit or some text")
        docs: set[int] | None = None
        for word in set(words):
            holders = {doc for doc, _, _ in self.index.postings(word)}
            docs = holders if docs is None else docs & holders
            if not docs:
                break
        found = []
        for doc in sorted((self.index.docs(list(docs or [])[:5000])).values(), key=lambda d: (d["day"] or "", d["n"])):
            body = (doc["title"] or "") + "\n" + (doc["text"] or "")
            at = body.find(text)
            if at >= 0:
                found.append((doc, at - len(doc["title"] or "") - 1))
        if not found:
            return f"no record holds the exact text {text!r}"
        limit = 30 if more else 8
        out = [self.render(doc, None, "short", None, [(at + len(doc["title"] or "") + 2,
                                                       at + len(doc["title"] or "") + 2 + len(text))])
               for doc, at in found[:limit]]
        if len(found) > limit:
            out.append(f"{len(found) - limit} more hold it · more shows up to 30")
        return "\n\n".join(out)

    # ---- roadmap --------------------------------------------------------------------
    def roadmap(self, words: list[Token], more: bool, full: bool) -> str:
        blocks = []
        for page in self.config.roadmap:
            found, _ = self.records_for(page)
            if not found:
                blocks.append(f"{page}: not found (the sources file's [roadmap] pages)")
                continue
            lines = [self.render(found[0], None, "more" if more else "short", None, [])]
            for doc in found[1:]:
                lines.append(f"  {doc['rid']}  {gf_text.plain(doc['title'] or '')}")
            blocks.append("\n".join(lines))
        upgrades = self._upgrades()
        if upgrades:
            blocks.append("open upgrade notes, oldest first:\n\n" +
                          "\n\n".join(self.render(doc, None, "short", None, []) for doc in upgrades))
        else:
            blocks.append("no open upgrade notes")
        return "\n\n".join(blocks)

    def _upgrades(self, by: list[str] | None = None) -> list[dict]:
        where, arguments = "tier='notes' AND mark='upgrade'", []
        if by:
            where += f" AND by IN ({','.join('?' * len(by))})"
            arguments = by
        rows = self.index.select(where, arguments, order="n", limit=500)
        state = self.index.state or gf_notes.State()
        return sorted(rows, key=lambda doc: (state.notes[int(doc["rid"][1:])].when if doc["rid"][1:].isdigit() and
                                             int(doc["rid"][1:]) in state.notes else "", doc["n"]))

    # ---- notes --------------------------------------------------------------------
    def notes(self, words: list[Token], more: bool, full: bool) -> str:
        if not words:
            return self.retrieve([Token("word", "notes", "notes", 0, 0)], more, full)
        action = str(words[0].value)
        rest = words[1:]
        store = gf_notes.Store(self.config.notes_log, self.config.archive_log, self.config.by)
        if action == "add":
            text, title, source, scope, tags, mark = self._note_parts(rest)
            note = store.add(text, title=title, source=source, scope=scope, tags=tags, mark=mark)
            self._reload()
            return f"added {note.id}\n" + self.render(self.index.by_rid(note.id)[0], None, "whole", None, [])
        if action == "mark":
            if len(rest) < 2 or rest[-1].value not in gf_notes.MARKS:
                raise CommandError("notes mark <ids> keep|upgrade")
            notes = store.mark([t.value for t in rest[:-1]], rest[-1].value)
            self._reload()
            return "marked " + " ".join(n.id for n in notes) + f" {rest[-1].value}"
        if action == "upgrades":
            by = [t.value.split(":", 1)[1] for t in rest if str(t.value).startswith("by:")]
            rows = self._upgrades(by)
            if not rows:
                return "no notes marked upgrade"
            return "\n\n".join(self.render(doc, None, "short", None, []) for doc in rows)
        if action == "promote":
            if len(rest) < 2:
                raise CommandError("notes promote <note ids> <page id> (D/<page>#<section>)")
            page = self.page_rid(rest[-1].value)
            notes = store.promote([t.value for t in rest[:-1]], page)
            self._reload()
            return (f"promoted {' '.join(n.id for n in notes)} to {page}; they are no longer notes, and their ids and "
                    f"tags ({' '.join('[' + t + ']' for n in notes for t in n.tags) or 'none'}) resolve to the page")
        if action == "demote":
            if not rest:
                raise CommandError("notes demote <note ids | memory slugs (M/<slug>)>")
            lines = []
            for token in rest:
                lines.append(self._demote(store, str(token.value)))
            self._reload()
            return "\n".join(lines)
        if action in ("list", "recent"):
            return self.retrieve([Token("word", "notes", "notes", 0, 0), *rest], more, full)
        raise CommandError(f"notes {action}? notes add | mark | upgrades | promote | demote")

    # ---- reports ------------------------------------------------------------------
    def enroll(self, words: list[Token], more: bool, full: bool) -> str:
        """enroll <path> [tags] [from <session or role>]: a Markdown report
        becomes a source, read in place and indexed by section (R/<stem>#<section>)."""
        usage = "enroll <path to a .md report> [tags] [from <session or role>]"
        if not words or words[0].kind not in ("word", "quoted"):
            raise CommandError(usage)
        tags, source, current = [], [], None
        for token in words[1:]:
            if token.kind == "tag":
                tags.append(token.value)
            elif token.kind == "list":
                tags.extend(item.strip("[]") for item in token.value)
            elif token.kind == "word" and token.value == "from" and current is None:
                current = source
            elif current is not None:
                current.append(text_of(token) if token.kind != "word" else token.value)
            else:
                raise CommandError(f"{token.raw}? {usage}")
        if current is not None and not source:
            raise CommandError(f"from names who wrote it (a session id or a role); {usage}")
        given = text_of(words[0]) if words[0].kind == "quoted" else words[0].value
        path = Path(os.path.expandvars(os.path.expanduser(given))).absolute()
        if not path.is_file():
            raise CommandError(f"no file at {path}: give the report's own path, as written (enroll "
                               f"~/<folder>/STUDY-<topic>.md); it is read where it is, never copied")
        if path.suffix.lower() not in (".md", ".markdown"):
            raise CommandError(f"{path} is not Markdown: enroll takes a .md report; write the report as Markdown "
                               f"and enroll that file")
        if self.config.reports_log is None:
            raise CommandError("the enrolment list lives beside the notes: set [notes] log (or reports) in "
                               f"{self.config.path}")
        before = gf_notes.enroll(self.config.reports_log, path, tags, " ".join(source), self.config.by)
        self.index.refresh()
        rows = self.index.select("tier='reports' AND path=?", [str(path)], order="line", limit=5000)
        if not rows:
            return f"enrolled {path}, but it holds no section gf can index (empty, or over the size limit)"
        name = rows[0]["rid"].split("#", 1)[0]
        detail = " · ".join(part for part in (" ".join(f"[{t}]" for t in sorted(set(tags))),
                                               "from " + " ".join(source) if source else "") if part)
        return (f"{'updated' if before else 'enrolled'} {name}: {len(rows)} section{'s' if len(rows) != 1 else ''} "
                f"from {path}" + (f" · {detail}" if detail else ""))

    def _demote(self, store: gf_notes.Store, item: str) -> str:
        if re.fullmatch(r"N\d+", item):
            note = store.demote_note(item)
            return f"demoted N{note.number} to the archive as A{note.number}"
        if re.fullmatch(r"A\d+", item):
            raise CommandError(f"{item} is in the archive, the last tier; demote moves memory → notes → archive")
        if item.startswith(("D/", "H/", "R/", "T/", "C/")):
            raise CommandError(f"{item} is not demoted; demote moves memory → notes → archive, one tier at a time")
        slug = item[2:] if item.startswith("M/") else item
        for folder in self.config.memory:
            entry = folder / f"{slug}.md"
            if entry.is_file():
                import gf_sources
                record = gf_sources.memory_record(entry)[0]
                note = store.demote_memory(folder, slug, record["title"], record["text"], record["tags"])
                return f"demoted M/{slug} to notes as {note.id}; its file moved to {store.notes_log.parent / 'demoted-memory'}"
        raise CommandError(f"no memory entry M/{slug}")

    def _note_parts(self, tokens: list[Token]):
        text_parts, title, source, scope, tags, mark = [], "", [], [], [], ""
        if tokens and tokens[-1].kind == "word" and tokens[-1].value in gf_notes.MARKS:
            mark = tokens[-1].value
            tokens = tokens[:-1]
        current = text_parts
        title_parts: list[str] = []
        for token in tokens:
            if token.kind == "tag":
                tags.append(token.value)
                continue
            if token.kind == "word" and token.value in ("from", "scope", "title"):
                current = {"from": source, "scope": scope, "title": title_parts}[token.value]
                continue
            current.append(text_of(token) if token.kind != "word" else token.value)
        title = " ".join(title_parts)
        return " ".join(text_parts), title, " ".join(source), " ".join(scope), tags, mark

    def _reload(self) -> None:
        self.index.refresh()

    # ---- edit and csv -----------------------------------------------------------------
    def edit(self, words: list[Token], line: str) -> str:
        if not words:
            raise CommandError("edit open | page | find | replace | commit | undo | redo | save | discard | info")
        action = words[0].value
        rest = words[1:]
        session = self.session
        if action == "open":
            return session.open(Path(self._rest(line, rest)))
        if action == "page":
            numbers = [t.value for t in rest]
            if not numbers or not all(str(n).isdigit() for n in numbers):
                raise CommandError("edit page <offset> [budget]")
            return session.page(int(numbers[0]), int(numbers[1]) if len(numbers) > 1 else gf_edit.PAGE_DEFAULT)
        if action == "find":
            if len(rest) == 1 and rest[0].kind == "quoted":
                return session.find(bytes_of(rest[0]))
            return session.find(self._rest(line, rest).encode("utf-8"))
        if action == "replace":
            revision = None
            if rest and rest[-1].kind == "word" and re.fullmatch(r"rev:\d+", rest[-1].value):
                revision = int(rest[-1].value[4:])
                rest = rest[:-1]
            if len(rest) != 3 or rest[1].kind != "quoted" or rest[2].kind != "quoted":
                raise CommandError('edit replace <path> "<old>" "<new>" [rev:<n>]')
            return session.replace(Path(text_of(rest[0])), bytes_of(rest[1]), bytes_of(rest[2]), revision)
        if action == "commit":
            if len(rest) != 1:
                raise CommandError("edit commit <token>")
            return session.commit(rest[0].value)
        if action == "save":
            return session.save(Path(self._rest(line, rest)) if rest else None)
        simple = {"undo": session.undo, "redo": session.redo, "discard": session.discard, "info": session.info}
        if action in simple and not rest:
            return simple[action]()
        raise CommandError(f"edit {action}? edit open | page | find | replace | commit | undo | redo | save | discard "
                           "| info")

    def csv(self, words: list[Token], line: str) -> str:
        if not words:
            raise CommandError("csv get <A1> | csv set <A1> <text> | csv calc <expression>")
        action = words[0].value
        rest = words[1:]
        if action == "get" and len(rest) == 1:
            return self.session.csv_get(rest[0].value)
        if action == "set" and len(rest) >= 2:
            value = bytes_of(rest[1]) if len(rest) == 2 and rest[1].kind == "quoted" else \
                self._rest(line, rest[1:]).encode("utf-8")
            return self.session.csv_set(rest[0].value, value)
        if action == "calc" and rest:
            return self.session.csv_calc(self._rest(line, rest))
        raise CommandError("csv get <A1> | csv set <A1> <text> | csv calc <expression>")

    @staticmethod
    def _rest(line: str, tokens: list[Token]) -> str:
        if not tokens:
            raise CommandError("missing argument")
        if len(tokens) == 1 and tokens[0].kind == "quoted":
            return text_of(tokens[0])
        return line[tokens[0].start:tokens[-1].end]

    # ---- index --------------------------------------------------------------------
    def index_status(self, words: list[Token], more: bool, full: bool) -> str:
        if words and words[0].value == "rebuild":
            self.index.db.close()
            for suffix in ("", "-wal", "-shm"):
                path = Path(str(self.index.path) + suffix)
                if path.exists():
                    path.unlink()
            self.index = gf_index.Index(self.config)
            self.index.refresh()
        rows = self.index.db.execute("SELECT tier, COUNT(*) FROM docs GROUP BY tier ORDER BY tier").fetchall()
        files = self.index.db.execute("SELECT tier, COUNT(*) FROM sources GROUP BY tier ORDER BY tier").fetchall()
        counted = dict(files)
        return (f"index {self.index.path}\n" + "\n".join(f"  {tier}: {count} records from {counted.get(tier, 0)} files"
                                                         for tier, count in rows) +
                f"\nlast refresh: {self.index.changed} files changed in {self.index.build_seconds:.1f} s")


# ---- explain ----------------------------------------------------------------------

EXPLAIN_SHORT = ("commands: search, retrieve, resolve, roadmap, notes (add, mark, upgrades, promote, demote), "
                 "enroll, edit, csv, index, explain; explain <command> for its forms")

EXPLAIN = {
    "search": """search <words> | "a phrase" | ["phrase";"phrase"] [distance <n>] | /regex/[i]  [filters]
  Every word and phrase must match (plurals and near spellings count); up to 8 results by the 1/e cut-off.
filters: in:docs,reports,notes,talk,code,desk,archive,memory  by:owner|agent  from:YY-MM-DD  to:…  tag:<slug> or [slug]
  scope:<text>  kind:<kind>; dates also YYYY-MM-DD, YYYY-MM, today, <n>d.  more: up to 16; full: all, to a file.""",
    "retrieve": """retrieve <ids>                    the records whole (D/<page> is the whole page; T/<session> the talk)
retrieve <tier> <filters>         records with no words, oldest first (retrieve notes from:26-12-01)""",
    "resolve": """resolve <id> | <path>:<line> | <C++ symbol> | [tag] | <git hash> | "exact text"
  Exact lookup, no ranking: an id (an alias of a promoted note names its page), a file place, a declaration, …""",
    "roadmap": """roadmap
  The roadmap pages the sources file lists, with their sections, then the open upgrade notes, oldest first.""",
    "notes": """notes add "<text>" [title <words>] [from <source>] [scope <what it holds for>] [tags] [keep|upgrade]
notes mark <ids> keep|upgrade     notes upgrades [by:owner|agent]
notes promote <note ids> <page>   the notes became that page; their ids and tags now resolve to it (one way)
notes demote <ids | M/<slug>>     one tier down: memory → notes, note → archive (N12 → A12)""",
    "enroll": """enroll <path> [tags] [from <session or role>]
  A Markdown report becomes a source, read where it is and never copied, by section like docs (R/<stem>#<section>),
  reindexed when it changes; enrolling the path again updates its tags and source. A research or study agent
  enrols its report with this one call when it finishes (enroll ~/<folder>/STUDY-<topic>.md [study] from <session>).""",
    "edit": """edit open <path>                  answers the revision and the first page
edit page <offset> [budget]       a bounded read, 1–65536 bytes
edit find "<text>"                up to 100 matches with context
edit replace <path> "<old>" "<new>" [rev:<n>]   one step when the old text matches once; else tokens
edit commit <token>               applies one candidate; a stale token or revision is refused
edit undo | redo | info | discard   edit save [<new path>] (a new path is created, never replaced)
  Shown text and quoted arguments escape alike: \\\\ \\n \\r \\t \\" \\xHH \\uHHHH.""",
    "csv": """csv get <A1>                      the field, decoded
csv set <A1> <text>               rewrites only that field's bytes, quoted as needed
csv calc <expression>             exact: + - * / ( ), A1, A1:B3, SUM MIN MAX COUNT AVERAGE ABS ROUND(x,n)""",
    "index": """index [rebuild]
  The index's records per tier and its last refresh (it refreshes before every command); rebuild starts over.""",
}


def explain(words) -> str:
    if words:
        name = str(words[0].value)
        if name in ("note", "mark", "upgrades", "promote", "demote"):
            name = "notes"
        if name in EXPLAIN:
            return EXPLAIN[name]
        return f"no command {name}; {EXPLAIN_SHORT}"
    return "\n".join(EXPLAIN.values()) + "\nEvery command takes more (more results, more detail) and full (all, to a " \
                                          "file whose path is the answer)."


def main(argv: list[str]) -> int:
    line = " ".join(argv) if argv else sys.stdin.readline()
    try:
        program = Gf(gf_config.load())
    except gf_config.ConfigError as error:
        print(f"error: {error}")
        return 2
    answer = program.run(line)
    print(answer)
    return 1 if answer.startswith("error:") else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
