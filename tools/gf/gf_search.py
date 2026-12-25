# SPDX-License-Identifier: MIT
"""Ranked search over gf's index (tools/gf).

Matching is HelpIndex's: every query word is required (AND), a CamelCase or
letter-digit run matches joined or as its pieces side by side, a word and
its plural are one word (the sources file's plural suffixes), and a word the
text never holds is read as its spelling neighbours, marked as corrected.
Phrases ("a b", or a list ["a b";"c d"]) must appear word after word;
`distance <n>` keeps a record only where one match of every phrase and word
falls within n characters of the others.

Ranking is MIND's (Zeta mindlib search_index.py): BM25F over four fields
(title 3.5, text 1.0, tags 2.4, names 1.8; b 0.25/0.72/0.35/0.25; k1 1.2),
a corrected term weighted 0.72 x its similarity, +1.6 when the query's words
stand together in the record. The cut-off is MIND's: if eight or more score
at least 1/e of the best, they are the answer (up to the ceiling); otherwise
the answer stops before the first score below 1/e of the one before it.

A result's match % is its score over the best score: how well the text
matches the query against the other hits, nothing more. It says nothing of
whether a record is true or current.
"""
from __future__ import annotations

import datetime as _dt
import heapq
import math
import re
from dataclasses import dataclass, field

import gf_text

FIELD_WEIGHTS = (3.5, 1.0, 2.4, 1.8)
FIELD_B = (0.25, 0.72, 0.35, 0.25)
K1 = 1.2
PHRASE_BONUS = 1.6
ONE_OVER_E = math.exp(-1)
SECRETARY = 8
TIERS = ("docs", "reports", "notes", "talk", "code", "desk", "archive", "memory")
REGEX_LIMIT = 512


class SearchError(ValueError):
    pass


@dataclass
class Requirement:
    label: str
    readings: list[list[dict[str, float]]]   # alternatives; each a run of slots, each slot word -> weight
    phrase: bool


@dataclass
class Query:
    words: list[str] = field(default_factory=list)
    phrases: list[str] = field(default_factory=list)
    regex: str | None = None
    distance: int | None = None
    filters: dict[str, list[str]] = field(default_factory=dict)


@dataclass
class Hit:
    doc: dict
    score: float
    percent: int = 0
    spans: list[tuple[int, int]] = field(default_factory=list)


@dataclass
class Answer:
    hits: list[Hit]
    total: int
    corrections: list[str]
    missing: list[str]
    cut: str = ""


# ---- filters --------------------------------------------------------------------

def parse_day(value: str, today: _dt.date | None = None) -> str:
    today = today or _dt.date.today()
    if re.fullmatch(r"\d+d", value):
        return (today - _dt.timedelta(days=int(value[:-1]))).isoformat()
    if value == "today":
        return today.isoformat()
    match = re.fullmatch(r"(\d{2}|\d{4})-(\d{2})(?:-(\d{2}))?", value)
    if not match:
        raise SearchError(f"a date is YY-MM-DD, YYYY-MM-DD, YYYY-MM, today or <n>d, not {value!r}")
    year = match.group(1) if len(match.group(1)) == 4 else "20" + match.group(1)
    return f"{year}-{match.group(2)}" + (f"-{match.group(3)}" if match.group(3) else "")


def filter_sql(filters: dict[str, list[str]]) -> tuple[str, list]:
    clauses, arguments = [], []
    for key, values in filters.items():
        if key == "in":
            for value in values:
                if value not in TIERS:
                    raise SearchError(f"in: is one of {', '.join(TIERS)}, not {value!r}")
            clauses.append(f"tier IN ({','.join('?' * len(values))})")
            arguments += values
        elif key == "kind":
            clauses.append(f"kind IN ({','.join('?' * len(values))})")
            arguments += values
        elif key == "by":
            for value in values:
                if value not in ("owner", "agent"):
                    raise SearchError(f"by: is owner or agent, not {value!r}")
            clauses.append(f"by IN ({','.join('?' * len(values))})")
            arguments += values
        elif key == "from":
            clauses.append("day >= ?")
            arguments.append(parse_day(values[-1]))
        elif key == "to":
            day = parse_day(values[-1])
            clauses.append("day <= ?")
            arguments.append(day if len(day) == 10 else day + "-31")
        elif key == "tag":
            for value in values:
                clauses.append("(' ' || tags || ' ') LIKE ?")
                arguments.append(f"% {value.strip('[]')} %")
        elif key == "scope":
            for value in values:
                clauses.append("scope LIKE ?")
                arguments.append(f"%{value}%")
        else:
            raise SearchError(f"unknown filter {key}:; filters are in: by: from: to: tag: scope: kind:")
    return (" AND ".join(clauses) or "1"), arguments


# ---- the query ------------------------------------------------------------------

def requirements(index, query: Query, plurals: list[str]) -> tuple[list[Requirement], list[str], list[str]]:
    corrections: list[str] = []
    missing: list[str] = []
    out: list[Requirement] = []

    def slot(word: str) -> dict[str, float]:
        found: dict[str, float] = {}
        if index.df(word):
            found[word] = 1.0
        if len(word) >= 4:
            for suffix in plurals:
                if index.df(word + suffix):
                    found.setdefault(word + suffix, 1.0)
                if word.endswith(suffix) and len(word) - len(suffix) >= 3 and index.df(word[:-len(suffix)]):
                    found.setdefault(word[:-len(suffix)], 1.0)
        if not found:
            for other, weight in index.near(word):
                found[other] = weight
            if found:
                corrections.append(f"{word} → {', '.join(found)}")
            else:
                missing.append(word)
        return found

    def readings_of(text: str) -> list[list[dict[str, float]]]:
        units = gf_text.query_units(text)
        joined = [word for unit in units for word in unit[0]]
        pieces = [word for unit in units for word in unit[-1]]
        alternatives = [joined] if joined == pieces else [joined, pieces]
        return [[slot(word) for word in alternative] for alternative in alternatives]

    for word in query.words:
        units = gf_text.query_units(word)
        for unit in units:
            alternatives = [[slot(w) for w in reading] for reading in unit]
            out.append(Requirement(label=" ".join(unit[-1]), readings=alternatives, phrase=len(unit[-1]) > 1))
    for phrase in query.phrases:
        if gf_text.words(phrase):
            out.append(Requirement(label=phrase, readings=readings_of(phrase), phrase=True))
    for requirement in out:
        requirement.readings = [r for r in requirement.readings if all(r)]
    return out, corrections, missing


def _candidates(index, requirement: Requirement) -> set[int]:
    found: set[int] = set()
    for reading in requirement.readings:
        docs: set[int] | None = None
        for slot in reading:
            holders = {doc for word in slot for doc, _, _ in index.postings(word)}
            docs = holders if docs is None else docs & holders
            if not docs:
                break
        found |= docs or set()
    return found


def _occurrences(text_tokens: dict[str, list[tuple[int, int, int]]], requirement: Requirement) -> list[tuple[int, int]]:
    """Character spans where the requirement is met: a slot word, or a run
    of slots at consecutive word positions."""
    spans = []
    for reading in requirement.readings:
        first = [hit for word in reading[0] for hit in text_tokens.get(word, [])]
        for position, start, end in first:
            last_end = end
            ok = True
            for offset, slot in enumerate(reading[1:], 1):
                matches = [hit for word in slot for hit in text_tokens.get(word, []) if hit[0] == position + offset]
                if not matches:
                    ok = False
                    break
                last_end = max(last_end, matches[0][2])
            if ok:
                spans.append((start, last_end))
    return sorted(set(spans))


def _window(lists: list[list[tuple[int, int]]]) -> int:
    """The smallest gap that holds one span from each list: max start minus
    min end over the chosen spans (0 or less when they touch or overlap)."""
    if not lists or any(not spans for spans in lists):
        return 1 << 60
    heap = [(spans[0][0], index, 0) for index, spans in enumerate(lists)]
    heapq.heapify(heap)
    best = 1 << 60
    while True:
        chosen = [lists[index][position] for _, index, position in heap]
        best = min(best, max(s for s, _ in chosen) - min(e for _, e in chosen))
        _, index, position = heapq.heappop(heap)
        if position + 1 >= len(lists[index]):
            return best
        heapq.heappush(heap, (lists[index][position + 1][0], index, position + 1))


def tokens_by_word(text: str) -> dict[str, list[tuple[int, int, int]]]:
    out: dict[str, list[tuple[int, int, int]]] = {}
    for word, position, start, end in gf_text.tokens(text):
        out.setdefault(word, []).append((position, start, end))
    return out


def verify_text(doc: dict) -> str:
    return (doc.get("title") or "") + "\n\n" + (doc.get("text") or "")


def search(index, query: Query, plurals: list[str], ceiling: int = 8, everything: bool = False) -> Answer:
    if query.regex is not None:
        return regex_search(index, query, ceiling, everything)
    if not query.words and not query.phrases:
        raise SearchError("search needs words, a \"phrase\", a [\"phrase\";\"list\"] or a /regex/; "
                          "retrieve <tier> <filters> lists records without words")
    wanted, corrections, missing = requirements(index, query, plurals)
    if missing or any(not r.readings for r in wanted):
        return Answer([], 0, corrections, missing or [r.label for r in wanted if not r.readings])
    candidates: set[int] | None = None
    for requirement in sorted(wanted, key=lambda r: sum(index.df(w) for reading in r.readings for s in reading
                                                       for w in s)):
        found = _candidates(index, requirement)
        candidates = found if candidates is None else candidates & found
        if not candidates:
            return Answer([], 0, corrections, [])
    where, arguments = filter_sql(query.filters)
    meta = _meta(index, candidates or set(), where, arguments)
    averages, total_docs = index.averages()
    scores: dict[int, float] = {n: 0.0 for n in meta}
    for requirement in wanted:
        for reading in requirement.readings:
            for slot in reading:
                for word, weight in slot.items():
                    postings = index.postings(word)
                    df = len({doc for doc, _, _ in postings})
                    idf = math.log(1 + (total_docs - df + 0.5) / (df + 0.5))
                    per_doc: dict[int, float] = {}
                    for doc, field_number, tf in postings:
                        if doc not in scores:
                            continue
                        length = meta[doc][f"l{field_number}"] or 0
                        norm = 1 - FIELD_B[field_number] + FIELD_B[field_number] * length / averages[field_number]
                        per_doc[doc] = per_doc.get(doc, 0.0) + FIELD_WEIGHTS[field_number] * tf / norm
                    for doc, weighted in per_doc.items():
                        scores[doc] += weight * idf * (K1 + 1) * weighted / (K1 + weighted)
    must_verify = query.distance is not None or any(r.phrase for r in wanted)
    ranked = sorted(scores.items(), key=lambda item: -item[1])
    if not must_verify:
        ranked = ranked[:max(64, ceiling * 4)] if not everything else ranked
    texts = index.docs([n for n, _ in ranked])
    hits = []
    plain_words = [r for r in wanted if not r.phrase]
    for n, score in ranked:
        doc = texts[n]
        text_tokens = tokens_by_word(verify_text(doc))
        lists = [_occurrences(text_tokens, r) for r in wanted]
        if must_verify:
            if any(not spans for r, spans in zip(wanted, lists) if r.phrase):
                continue
            if query.distance is not None and _window(lists) > query.distance:
                continue
            if any(r.phrase for r in wanted):
                score += PHRASE_BONUS
        if len(plain_words) > 1:
            together = Requirement(label="", readings=[[s for r in plain_words for s in r.readings[0]]], phrase=True)
            if _occurrences(text_tokens, together):
                score += PHRASE_BONUS
        hits.append(Hit(doc=doc, score=score, spans=[span for spans in lists for span in spans]))
    hits.sort(key=lambda hit: (-hit.score, hit.doc["day"] or "", hit.doc["rid"]))
    return _cut(collapse_hits(hits), ceiling, everything, corrections)


def talk_key(doc: dict):
    """What makes two talk records one message: a forked session carries a copy of its
    parent's history, so the same role, moment and text appear once per fork. The
    moment is the origin without its session ("talk <session> <time> <by>")."""
    if doc.get("tier") != "talk":
        return None
    origin = (doc.get("origin") or "").split()
    return doc.get("by"), " ".join(origin[2:]) if len(origin) > 2 else doc.get("origin"), doc.get("text")


def collapse(docs: list[dict]) -> list[dict]:
    """One record per distinct message, in the order given (the first copy stands for
    the rest); a talk record seen in several sessions lists them in doc["sessions"]."""
    kept: list[dict] = []
    first: dict = {}
    for doc in docs:
        key = talk_key(doc)
        if key is None:
            kept.append(doc)
            continue
        if key in first:
            sessions = first[key]["sessions"]
            if doc.get("scope") not in sessions:
                sessions.append(doc.get("scope"))
            continue
        doc["sessions"] = [doc.get("scope")]
        first[key] = doc
        kept.append(doc)
    return kept


def collapse_hits(hits: list[Hit]) -> list[Hit]:
    kept = {id(doc) for doc in collapse([hit.doc for hit in hits])}
    return [hit for hit in hits if id(hit.doc) in kept]


def _meta(index, candidates: set[int], where: str, arguments: list) -> dict[int, dict]:
    db = index.db
    db.execute("CREATE TEMP TABLE IF NOT EXISTS candidate(n INTEGER PRIMARY KEY)")
    db.execute("DELETE FROM candidate")
    db.executemany("INSERT INTO candidate VALUES(?)", [(n,) for n in candidates])
    cursor = db.execute(f"SELECT docs.n, l0, l1, l2, l3 FROM docs JOIN candidate ON docs.n = candidate.n WHERE {where}",
                        arguments)
    return {row[0]: {"l0": row[1], "l1": row[2], "l2": row[3], "l3": row[4]} for row in cursor}


def _cut(hits: list[Hit], ceiling: int, everything: bool, corrections: list[str]) -> Answer:
    total = len(hits)
    if not hits:
        return Answer([], 0, corrections, [])
    best = hits[0].score or 1.0
    for hit in hits:
        hit.percent = max(1, round(100 * hit.score / best))
    if everything:
        return Answer(hits[:500], total, corrections, [], "full")
    kept, cut = cutoff([hit.score / best for hit in hits], ceiling)
    return Answer(hits[:kept], total, corrections, [], cut)


def cutoff(normalized: list[float], ceiling: int) -> tuple[int, str]:
    """MIND's hybrid secretary cut-off on scores over the best: if
    SECRETARY or more reach 1/e, keep those (up to the ceiling); otherwise stop
    before the first score under 1/e of the one before it."""
    qualifying = sum(1 for value in normalized if value >= ONE_OVER_E)
    if qualifying >= SECRETARY:
        return min(qualifying, ceiling), "floor"
    keep = min(len(normalized), ceiling)
    for position in range(keep - 1):
        current, following = normalized[position], normalized[position + 1]
        if current <= 0 or following / current < ONE_OVER_E:
            return position + 1, "drop"
    return keep, "ceiling" if keep < len(normalized) else "all"


def regex_search(index, query: Query, ceiling: int, everything: bool) -> Answer:
    if len(query.regex) > REGEX_LIMIT:
        raise SearchError(f"a /regex/ is at most {REGEX_LIMIT} characters")
    flags = 0
    pattern = query.regex
    if pattern.endswith("/i"):
        flags = re.IGNORECASE
        pattern = pattern[:-2]
    else:
        pattern = pattern[:-1]
    try:
        compiled = re.compile(pattern[1:], flags | re.MULTILINE)
    except re.error as error:
        raise SearchError(f"the /regex/ does not compile: {error}")
    where, arguments = filter_sql(query.filters)
    hits = []
    cursor = index.db.execute(f"SELECT * FROM docs WHERE {where}", arguments)
    columns = [c[0] for c in cursor.description]
    for row in cursor:
        doc = dict(zip(columns, row))
        text = verify_text(doc)
        spans = [(m.start(), m.end()) for m, _ in zip(compiled.finditer(text), range(200))]
        if spans:
            count = len(spans)
            score = (K1 + 1) * count / (K1 + count) * (FIELD_WEIGHTS[0] if spans[0][0] < len(doc["title"] or "") else 1)
            hits.append(Hit(doc=doc, score=score, spans=spans))
    hits.sort(key=lambda hit: (-hit.score, hit.doc["day"] or "", hit.doc["rid"]))
    return _cut(collapse_hits(hits), ceiling, everything, [])
