# SPDX-License-Identifier: MIT
"""gf's index: generated under the cache folder (~/.cache/gf), never in a
repository, refreshed before every command from the sources that changed.

One SQLite file (standard library sqlite3):
    sources   one row per source file: its stamp (mtime, size) and, for a
              transcript, the byte offset read so far
    docs      one row per record, with its four field lengths
    postings  (term, doc, field, tf): fields 0 title, 1 text, 2 tags, 3 names
    terms     term -> document frequency, for idf and near spellings
    symbols   C++ declarations by last name
A transcript that only grew is read from its offset on; any other change
reindexes that one file; so does a report enrolled again. Notes and the archive are replayed whole when
either log changes (they are small).
"""
from __future__ import annotations

import json
import sqlite3
import time
from collections import Counter
from pathlib import Path

import gf_notes
import gf_sources
import gf_text

SCHEMA_VERSION = "gf-index-4"
FIELDS = ("title", "text", "tags", "names")


class Index:
    def __init__(self, config):
        self.config = config
        config.cache.mkdir(parents=True, exist_ok=True)
        self.path = config.cache / "index.sqlite"
        self.db = sqlite3.connect(str(self.path))
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.execute("PRAGMA synchronous=NORMAL")
        self._schema()
        self.state: gf_notes.State | None = None
        self.changed = 0

    # ---- schema -----------------------------------------------------------------
    def _schema(self) -> None:
        row = None
        try:
            row = self.db.execute("SELECT value FROM meta WHERE key='schema'").fetchone()
        except sqlite3.OperationalError:
            pass
        if row is None or row[0] != SCHEMA_VERSION:
            for table in ("meta", "sources", "docs", "postings", "terms", "symbols"):
                self.db.execute(f"DROP TABLE IF EXISTS {table}")
            self.db.executescript("""
                CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT);
                CREATE TABLE sources(n INTEGER PRIMARY KEY, key TEXT UNIQUE, tier TEXT, stamp TEXT,
                                     offset INTEGER DEFAULT 0, sequence INTEGER DEFAULT 0);
                CREATE TABLE docs(n INTEGER PRIMARY KEY, rid TEXT, source INTEGER, tier TEXT, kind TEXT,
                                  title TEXT, text TEXT, path TEXT, line INTEGER, origin TEXT, scope TEXT,
                                  tags TEXT, own_tags TEXT, promoted TEXT DEFAULT '', mark TEXT, by TEXT, day TEXT,
                                  names TEXT,
                                  l0 INTEGER, l1 INTEGER, l2 INTEGER, l3 INTEGER);
                CREATE INDEX docs_rid ON docs(rid);
                CREATE INDEX docs_source ON docs(source);
                CREATE TABLE postings(term TEXT, doc INTEGER, field INTEGER, tf INTEGER,
                                      PRIMARY KEY(term, doc, field)) WITHOUT ROWID;
                CREATE INDEX postings_doc ON postings(doc);
                CREATE TABLE terms(term TEXT PRIMARY KEY, df INTEGER, length INTEGER) WITHOUT ROWID;
                CREATE INDEX terms_length ON terms(length);
                CREATE TABLE symbols(name TEXT, qualified TEXT, path TEXT, line INTEGER, kind TEXT,
                                     source INTEGER);
                CREATE INDEX symbols_name ON symbols(name);
                CREATE INDEX symbols_source ON symbols(source);
            """)
            self.db.execute("INSERT INTO meta VALUES('schema', ?)", (SCHEMA_VERSION,))
            self.db.commit()

    # ---- refresh ----------------------------------------------------------------
    def refresh(self) -> int:
        """Bring the index up to the sources; answers how many files changed."""
        config = self.config
        wanted: dict[str, tuple[str, Path, Path | None]] = {}
        for root, path in gf_sources.docs_files(config.docs):
            wanted[f"docs:{path}"] = ("docs", path, root)
        for root, path in gf_sources.desk_files(config.desk, config.desk_include):
            wanted[f"desk:{path}"] = ("desk", path, root)
        for root, path in gf_sources.memory_files(config.memory):
            wanted[f"memory:{path}"] = ("memory", path, root)
        for path in gf_sources.talk_files(config.talk):
            wanted[f"talk:{path}"] = ("talk", path, None)
        for root, path in gf_sources.code_files(config.code, config.code_include):
            wanted[f"code:{path}"] = ("code", path, root)
        reports = gf_notes.enrolled(config.reports_log)
        report_names = gf_sources.report_names([Path(item) for item in reports])
        for item in reports:
            if not Path(item).is_file():  # gone from disk: its sections leave the index
                continue
            wanted[f"reports:{item}"] = ("reports", Path(item), None)
        names = {}
        for tier, prefix in (("docs", "D"), ("desk", "H")):
            by_root: dict[Path, list[Path]] = {}
            for kind, path, root in wanted.values():
                if kind == tier:
                    by_root.setdefault(root, []).append(path)
            for root, paths in by_root.items():
                names.update(gf_sources.short_names(paths, root))
        known = {key: (n, stamp, offset, sequence) for n, key, stamp, offset, sequence in
                 self.db.execute("SELECT n, key, stamp, offset, sequence FROM sources WHERE tier != 'notes'")}
        changed = 0
        started = time.monotonic()
        with self.db:
            for key in set(known) - set(wanted):
                self._drop_source(known[key][0])
                self.db.execute("DELETE FROM sources WHERE n=?", (known[key][0],))
                changed += 1
            for key, (tier, path, root) in wanted.items():
                try:
                    status = path.stat()
                except OSError:
                    continue
                stamp = f"{status.st_mtime_ns}:{status.st_size}"
                if tier == "reports":  # a new enrolment (tags, source) or a new name reindexes it too
                    entry = reports[str(path)]
                    stamp += ":" + json.dumps([entry["tags"], entry["from"], report_names[path]])
                old = known.get(key)
                if old is not None and old[1] == stamp and (tier != "docs" and tier != "desk" or
                                                            self._name_matches(old[0], names.get(path))):
                    continue
                changed += 1
                if tier == "talk":
                    self._talk(key, path, stamp, old, status.st_size)
                    continue
                if old is not None:
                    self._drop_source(old[0])
                    source = old[0]
                    self.db.execute("UPDATE sources SET stamp=? WHERE n=?", (stamp, source))
                else:
                    source = self.db.execute("INSERT INTO sources(key, tier, stamp) VALUES(?,?,?)",
                                             (key, tier, stamp)).lastrowid
                if tier == "docs":
                    records = gf_sources.page_records(path, names[path], "docs", "D", lambda p: "page",
                                                      path.relative_to(root.parent).as_posix())
                elif tier == "desk":
                    records = gf_sources.page_records(path, names[path], "desk", "H", gf_sources.desk_kind,
                                                      path.relative_to(root).as_posix())
                elif tier == "memory":
                    records = gf_sources.memory_record(path)
                elif tier == "reports":
                    records = gf_sources.report_records(path, report_names[path], reports[str(path)])
                else:
                    records, symbols = gf_sources.code_records(root, path)
                    self.db.executemany("INSERT INTO symbols VALUES(?,?,?,?,?,?)",
                                        [(name, qualified, str(path), line, kind, source)
                                         for name, qualified, line, kind in symbols])
                self._insert(source, records)
            changed += self._notes()
            if changed:
                self._apply_promotions()
                averages = self.db.execute("SELECT AVG(l0), AVG(l1), AVG(l2), AVG(l3), COUNT(*) FROM docs").fetchone()
                self.db.execute("INSERT OR REPLACE INTO meta VALUES('averages', ?)", (json.dumps(averages),))
        self.changed = changed
        self.build_seconds = time.monotonic() - started
        return changed

    def _name_matches(self, source: int, name: str | None) -> bool:
        row = self.db.execute("SELECT names FROM docs WHERE source=? LIMIT 1", (source,)).fetchone()
        return row is None or name is None or row[0] == name.replace("/", " ")

    def _talk(self, key: str, path: Path, stamp: str, old, size: int) -> None:
        if old is not None and size >= old[2]:
            source, offset, sequence = old[0], old[2], old[3]
        else:
            if old is not None:
                self._drop_source(old[0])
                self.db.execute("DELETE FROM sources WHERE n=?", (old[0],))
            source = self.db.execute("INSERT INTO sources(key, tier, stamp) VALUES(?,?,?)",
                                     (key, "talk", stamp)).lastrowid
            offset, sequence = 0, 0
        records, offset, sequence = gf_sources.talk_records(path, offset, sequence)
        self._insert(source, records)
        self.db.execute("UPDATE sources SET stamp=?, offset=?, sequence=? WHERE n=?", (stamp, offset, sequence, source))

    def _notes(self) -> int:
        config = self.config
        stamps = []
        for path in (config.notes_log, config.archive_log):
            try:
                status = path.stat() if path else None
                stamps.append(f"{status.st_mtime_ns}:{status.st_size}" if status else "-")
            except OSError:
                stamps.append("-")
        stamp = "|".join(stamps)
        self.state = gf_notes.replay(config.notes_log, config.archive_log)
        row = self.db.execute("SELECT n, stamp FROM sources WHERE key='notes'").fetchone()
        if row is not None and row[1] == stamp:
            return 0
        if row is not None:
            self._drop_source(row[0])
            source = row[0]
            self.db.execute("UPDATE sources SET stamp=? WHERE n=?", (stamp, source))
        else:
            source = self.db.execute("INSERT INTO sources(key, tier, stamp) VALUES('notes','notes',?)",
                                     (stamp,)).lastrowid
        self._insert(source, gf_sources.note_records(self.state, "notes") +
                     gf_sources.note_records(self.state, "archive"))
        return 1

    def _apply_promotions(self) -> None:
        """A page a note was promoted to holds the note's tags and names, so
        a search for them finds the page."""
        state = self.state or gf_notes.State()
        extra: dict[str, list[str]] = {}
        for note in state.notes.values():
            if note.promoted_to:
                extra.setdefault(note.promoted_to, []).extend([*note.tags])
                extra.setdefault(note.promoted_to + "\0names", []).append(note.id)
        targets = [rid for rid in extra if "\0" not in rid]
        rows = self.db.execute(
            "SELECT n, rid, title, text, own_tags, tags, names, promoted FROM docs WHERE tier='docs' AND "
            f"(promoted != '' OR rid IN ({','.join('?' * len(targets))}))", targets).fetchall()
        for n, rid, title, text, own_tags, tags, names, promoted in rows:
            wanted_tags = " ".join(sorted(set(own_tags.split()) | set(extra.get(rid, []))))
            wanted_promoted = " ".join(extra.get(rid + "\0names", []))
            if wanted_tags == tags and wanted_promoted == promoted:
                continue
            self._reindex_doc(n, title, text, wanted_tags, " ".join([rid, names, wanted_promoted]))
            self.db.execute("UPDATE docs SET tags=?, promoted=? WHERE n=?", (wanted_tags, wanted_promoted, n))

    def _reindex_doc(self, n: int, title: str, text: str, tags: str, names: str) -> None:
        """One record's postings again, from its four fields; document
        frequencies move by the terms it gained and lost."""
        old = {term for (term,) in self.db.execute("SELECT DISTINCT term FROM postings WHERE doc=?", (n,))}
        self.db.execute("DELETE FROM postings WHERE doc=?", (n,))
        counts = [Counter(gf_text.words(value)) for value in (title, text, tags.replace("-", " "), names)]
        self.db.executemany("INSERT INTO postings VALUES(?,?,?,?)",
                            [(term, n, field, tf) for field, count in enumerate(counts) for term, tf in count.items()])
        new = set().union(*counts)
        self.db.executemany("UPDATE terms SET df=df-1 WHERE term=?", [(term,) for term in old - new])
        self.db.executemany("INSERT INTO terms VALUES(?,1,?) ON CONFLICT(term) DO UPDATE SET df=df+1",
                            [(term, len(term)) for term in new - old])
        self.db.execute("UPDATE docs SET l0=?, l1=?, l2=?, l3=? WHERE n=?", (*(sum(c.values()) for c in counts), n))

    def _drop_source(self, source: int) -> None:
        docs = [n for (n,) in self.db.execute("SELECT n FROM docs WHERE source=?", (source,))]
        if docs:
            frequencies: Counter = Counter()
            for start in range(0, len(docs), 500):
                part = docs[start:start + 500]
                marks = ",".join("?" * len(part))
                for term, count in self.db.execute(
                        f"SELECT term, COUNT(DISTINCT doc) FROM postings WHERE doc IN ({marks}) GROUP BY term", part):
                    frequencies[term] += count
                self.db.execute(f"DELETE FROM postings WHERE doc IN ({marks})", part)
            self.db.executemany("UPDATE terms SET df=df-? WHERE term=?", [(c, t) for t, c in frequencies.items()])
            self.db.execute("DELETE FROM docs WHERE source=?", (source,))
        self.db.execute("DELETE FROM symbols WHERE source=?", (source,))

    def _insert(self, source: int, records: list[dict]) -> None:
        frequencies: Counter = Counter()
        postings = []
        for record in records:
            tags = " ".join(record["tags"])
            fields = (record["title"], record["text"], tags.replace("-", " "),
                      " ".join([record["rid"], record.get("names", "")]))
            counts = [Counter(gf_text.words(text)) for text in fields]
            n = self.db.execute(
                "INSERT INTO docs(rid, source, tier, kind, title, text, path, line, origin, scope, tags, own_tags, "
                "mark, by, day, names, l0, l1, l2, l3) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                (record["rid"], source, record["tier"], record["kind"], record["title"], record["text"],
                 record["path"], record["line"], record["source"], record["scope"], tags, tags, record["mark"],
                 record["by"], record["day"], record.get("names", ""),
                 *(sum(c.values()) for c in counts))).lastrowid
            unique = set()
            for field, count in enumerate(counts):
                for term, tf in count.items():
                    postings.append((term, n, field, tf))
                    unique.add(term)
            frequencies.update(unique)
        self.db.executemany("INSERT INTO postings VALUES(?,?,?,?)", postings)
        self.db.executemany("INSERT INTO terms VALUES(?,?,?) ON CONFLICT(term) DO UPDATE SET df=df+excluded.df",
                            [(t, c, len(t)) for t, c in frequencies.items()])

    # ---- reads ------------------------------------------------------------------
    def averages(self) -> tuple[list[float], int]:
        row = self.db.execute("SELECT value FROM meta WHERE key='averages'").fetchone()
        values = json.loads(row[0]) if row else [1, 1, 1, 1, 0]
        return [max(0.1, float(v or 0)) for v in values[:4]], int(values[4] or 0)

    def df(self, term: str) -> int:
        row = self.db.execute("SELECT df FROM terms WHERE term=?", (term,)).fetchone()
        return row[0] if row else 0

    def postings(self, term: str) -> list[tuple[int, int, int]]:
        return self.db.execute("SELECT doc, field, tf FROM postings WHERE term=?", (term,)).fetchall()

    def near(self, term: str) -> list[tuple[str, float]]:
        """Spelling neighbours the text holds: one edit away (HelpIndex's
        near spelling) and, for words of 8 or more, two (MIND's correction);
        weighted 0.72 x similarity, as MIND weighs a corrected term."""
        if len(term) < 4:
            return []
        limit = 1 if len(term) < 8 else 2
        rows = self.db.execute(
            "SELECT term FROM terms WHERE length BETWEEN ? AND ? AND df > 0 AND "
            "(substr(term,1,1)=? OR substr(term,2,1)=?)",
            (len(term) - limit, len(term) + limit, term[0], term[1])).fetchall()
        out = []
        for (other,) in rows:
            distance = gf_text.edit_distance(term, other, limit)
            if 0 < distance <= limit:
                out.append((other, 0.72 * (1 - distance / max(len(term), len(other)))))
        out.sort(key=lambda item: (-item[1], -self.df(item[0]), item[0]))
        return out[:6]

    def prefixed(self, prefix: str, limit: int = 20) -> list[str]:
        return [t for (t,) in self.db.execute("SELECT term FROM terms WHERE term >= ? AND term < ? AND df > 0 LIMIT ?",
                                              (prefix, prefix + "\uffff", limit))]

    def docs(self, numbers) -> dict[int, dict]:
        out = {}
        numbers = list(numbers)
        for start in range(0, len(numbers), 500):
            part = numbers[start:start + 500]
            cursor = self.db.execute(f"SELECT * FROM docs WHERE n IN ({','.join('?' * len(part))})", part)
            columns = [c[0] for c in cursor.description]
            for row in cursor:
                record = dict(zip(columns, row))
                out[record["n"]] = record
        return out

    def by_rid(self, rid: str) -> list[dict]:
        cursor = self.db.execute("SELECT * FROM docs WHERE rid=? ORDER BY n", (rid,))
        columns = [c[0] for c in cursor.description]
        return [dict(zip(columns, row)) for row in cursor]

    def select(self, where: str, arguments: list, order: str = "day, n", limit: int = 1000) -> list[dict]:
        cursor = self.db.execute(f"SELECT * FROM docs WHERE {where} ORDER BY {order} LIMIT ?", [*arguments, limit])
        columns = [c[0] for c in cursor.description]
        return [dict(zip(columns, row)) for row in cursor]
