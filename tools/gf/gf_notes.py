# SPDX-License-Identifier: MIT
"""Notes and the archive: two append-only JSON-lines logs (tools/gf).

The three tiers and the only two moves (DESIGN-knowledge-server.md):

    claude memory --demote--> notes --demote--> archive
                                 \\--promote--> pages (docs)

- demote moves one tier down: a memory entry becomes a note, a note becomes
  an archive record that keeps its number (N12 -> A12). Nothing else demotes.
- promote is one way: the named notes became a page; they stop being notes,
  and their ids and tags resolve to the page.

Every change is one line appended to a log; the state is the replay of both
logs. A line is written whole (one write, flushed and synced) under a lock,
so a reader sees an old state or the new one.
"""
from __future__ import annotations

import datetime as _dt
import json
import os
import re
import shutil
from contextlib import contextmanager
from dataclasses import dataclass, field
from pathlib import Path

try:
    import fcntl
except ModuleNotFoundError:  # Windows: no advisory lock in the prototype
    fcntl = None

NOTE_ID = re.compile(r"[NA](\d+)")
MARKS = ("keep", "upgrade")
LINE_LIMIT = 64 * 1024  # one log line; a note is a few sentences


class NotesError(ValueError):
    pass


@dataclass
class Note:
    number: int
    text: str
    title: str = ""
    source: str = ""
    scope: str = ""
    tags: list[str] = field(default_factory=list)
    mark: str = ""
    when: str = ""
    by: str = ""
    promoted_to: str = ""
    archived: bool = False
    archived_when: str = ""

    @property
    def id(self) -> str:
        return ("A" if self.archived else "N") + str(self.number)


@dataclass
class State:
    notes: dict[int, Note] = field(default_factory=dict)     # every note ever added, by number
    aliases: dict[str, str] = field(default_factory=dict)    # "N12" or "[tag]" -> page id

    def current(self) -> list[Note]:
        return [n for n in self.notes.values() if not n.archived and not n.promoted_to]

    def archived(self) -> list[Note]:
        return [n for n in self.notes.values() if n.archived]

    def next_number(self) -> int:
        return max(self.notes, default=0) + 1


def now() -> str:
    return _dt.datetime.now(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _read(path: Path | None) -> list[dict]:
    if path is None or not path.is_file():
        return []
    events = []
    with path.open("r", encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            if not line.strip():
                continue
            try:
                events.append(json.loads(line))
            except json.JSONDecodeError as error:
                raise NotesError(f"{path}:{number}: not a JSON line ({error.msg}); the log is append-only, mend it by hand")
    return events


def replay(notes_log: Path | None, archive_log: Path | None) -> State:
    state = State()
    for event in _read(notes_log):
        op = event.get("op")
        if op == "add":
            number = int(event["number"])
            state.notes[number] = Note(number=number, text=event.get("text", ""), title=event.get("title", ""),
                                       source=event.get("from", ""), scope=event.get("scope", ""),
                                       tags=list(event.get("tags", [])), mark=event.get("mark", ""),
                                       when=event.get("when", ""), by=event.get("by", ""))
        elif op == "mark":
            for number in event.get("numbers", []):
                if number in state.notes:
                    state.notes[number].mark = event.get("mark", "")
        elif op == "promote":
            for number in event.get("numbers", []):
                note = state.notes.get(number)
                if note is not None and not note.promoted_to:
                    note.promoted_to = event["page"]
                    state.aliases[f"N{number}"] = event["page"]
                    for tag in note.tags:
                        state.aliases.setdefault(f"[{tag}]", event["page"])
    for event in _read(archive_log):
        if event.get("op") == "archive":
            number = int(event["number"])
            note = state.notes.get(number)
            if note is None:  # added in a log that is no longer here: keep what the archive holds
                body = event.get("note", {})
                note = Note(number=number, text=body.get("text", ""), title=body.get("title", ""),
                            source=body.get("from", ""), scope=body.get("scope", ""), tags=list(body.get("tags", [])),
                            mark=body.get("mark", ""), when=body.get("when", ""), by=body.get("by", ""))
                state.notes[number] = note
            note.archived = True
            note.archived_when = event.get("when", "")
    return state


@contextmanager
def _locked(log: Path):
    log.parent.mkdir(parents=True, exist_ok=True)
    lock_path = log.parent / ".gf-notes.lock"
    with lock_path.open("a") as lock:
        if fcntl is not None:
            fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        try:
            yield
        finally:
            if fcntl is not None:
                fcntl.flock(lock.fileno(), fcntl.LOCK_UN)


def _append(path: Path, event: dict) -> None:
    line = json.dumps(event, ensure_ascii=False, sort_keys=True) + "\n"
    if len(line.encode("utf-8")) > LINE_LIMIT:
        raise NotesError(f"a note is a few sentences; this one is over {LINE_LIMIT // 1024} KiB")
    with path.open("a", encoding="utf-8") as handle:
        handle.write(line)
        handle.flush()
        os.fsync(handle.fileno())


class Store:
    def __init__(self, notes_log: Path | None, archive_log: Path | None, by: str):
        if notes_log is None or archive_log is None:
            raise NotesError("the sources file names no [notes] log and archive")
        self.notes_log = notes_log
        self.archive_log = archive_log
        self.by = by

    def state(self) -> State:
        return replay(self.notes_log, self.archive_log)

    def numbers(self, ids: list[str]) -> list[int]:
        out = []
        for item in ids:
            match = re.fullmatch(r"N(\d+)", item)
            if not match:
                raise NotesError(f"{item} is not a note id (N<number>)")
            out.append(int(match.group(1)))
        return out

    def add(self, text: str, title: str = "", source: str = "", scope: str = "", tags: list[str] | None = None,
            mark: str = "", demoted_from: str = "") -> Note:
        text = text.strip()
        if not text:
            raise NotesError("a note needs its text: notes add \"<text>\" [from …] [scope …] [tags]")
        if mark and mark not in MARKS:
            raise NotesError(f"mark is keep or upgrade, not {mark}")
        with _locked(self.notes_log):
            number = self.state().next_number()
            event = {"op": "add", "number": number, "text": text, "title": title, "from": source, "scope": scope,
                     "tags": list(tags or []), "mark": mark, "when": now(), "by": self.by}
            if demoted_from:
                event["demoted_from"] = demoted_from
            _append(self.notes_log, event)
        return self.state().notes[number]

    def mark(self, ids: list[str], mark: str) -> list[Note]:
        if mark not in MARKS:
            raise NotesError(f"mark is keep or upgrade, not {mark!r}")
        numbers = self.numbers(ids)
        with _locked(self.notes_log):
            state = self.state()
            for number in numbers:
                self._require_current(state, number)
            _append(self.notes_log, {"op": "mark", "numbers": numbers, "mark": mark, "when": now(), "by": self.by})
        state = self.state()
        return [state.notes[n] for n in numbers]

    def promote(self, ids: list[str], page: str) -> list[Note]:
        numbers = self.numbers(ids)
        with _locked(self.notes_log):
            state = self.state()
            for number in numbers:
                self._require_current(state, number)
            _append(self.notes_log, {"op": "promote", "numbers": numbers, "page": page, "when": now(), "by": self.by})
        state = self.state()
        return [state.notes[n] for n in numbers]

    def demote_note(self, note_id: str) -> Note:
        number = self.numbers([note_id])[0]
        with _locked(self.notes_log):
            state = self.state()
            note = self._require_current(state, number)
            body = {"text": note.text, "title": note.title, "from": note.source, "scope": note.scope,
                    "tags": note.tags, "mark": note.mark, "when": note.when, "by": note.by}
            _append(self.archive_log, {"op": "archive", "number": number, "note": body, "when": now(), "by": self.by})
        return self.state().notes[number]

    def demote_memory(self, memory_dir: Path, slug: str, title: str, text: str, tags: list[str]) -> Note:
        """A memory entry becomes a note; its file moves beside the logs
        (demoted-memory/<slug>.md, never deleted) and its index line leaves
        MEMORY.md."""
        entry = memory_dir / f"{slug}.md"
        if not entry.is_file():
            raise NotesError(f"no memory entry M/{slug} ({entry})")
        note = self.add(text, title=title, source=f"memory M/{slug}", tags=tags, demoted_from=f"M/{slug}")
        kept = self.notes_log.parent / "demoted-memory"
        kept.mkdir(parents=True, exist_ok=True)
        target = kept / f"{slug}.md"
        serial = 2
        while target.exists():
            target = kept / f"{slug}-{serial}.md"
            serial += 1
        shutil.move(str(entry), str(target))
        index = memory_dir / "MEMORY.md"
        if index.is_file():
            lines = index.read_text(encoding="utf-8").splitlines(keepends=True)
            kept_lines = [line for line in lines if f"({slug}.md)" not in line]
            if len(kept_lines) != len(lines):
                temporary = index.with_name(".MEMORY.md.gf")
                temporary.write_text("".join(kept_lines), encoding="utf-8")
                os.replace(temporary, index)
        return note

    @staticmethod
    def _require_current(state: State, number: int) -> Note:
        note = state.notes.get(number)
        if note is None:
            raise NotesError(f"no note N{number}")
        if note.archived:
            raise NotesError(f"N{number} is archived (A{number}); the archive is the last tier")
        if note.promoted_to:
            raise NotesError(f"N{number} was promoted to {note.promoted_to}; promotion is one way")
        return note


# ---- enrolled reports -------------------------------------------------------------
# A report (a research or study agent's Markdown file) is read in place and
# indexed by section, never copied. Which files are enrolled is a third
# append-only log beside the notes (reports.jsonl), so it outlives the index;
# enrolling a path again replaces its tags and source.

def enrolled(reports_log: Path | None) -> dict[str, dict]:
    """path -> {"tags", "from", "by", "when"} of every enrolled report, the
    last enrolment of a path winning."""
    out: dict[str, dict] = {}
    for event in _read(reports_log):
        if event.get("op") == "enroll" and event.get("path"):
            out[event["path"]] = {"tags": list(event.get("tags", [])), "from": event.get("from", ""),
                                  "by": event.get("by", ""), "when": event.get("when", "")}
    return out


def enroll(reports_log: Path, path: Path, tags: list[str], source: str, by: str) -> bool:
    """Appends one enrolment; answers whether the path was enrolled before."""
    with _locked(reports_log):
        before = str(path) in enrolled(reports_log)
        _append(reports_log, {"op": "enroll", "path": str(path), "tags": sorted(set(tags)), "from": source,
                              "by": by, "when": now()})
    return before
