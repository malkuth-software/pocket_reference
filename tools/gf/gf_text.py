# SPDX-License-Identifier: MIT
"""Words, folding and escapes for gf (tools/gf).

The word rules are GUI.Forms HelpIndex's (include/gui_forms/help/help_index/
help_index.hpp): fold by Unicode case folding, compatibility decomposition and
dropped Latin diacritics; a word is a run of word code points; an ASCII run is
cut at its CamelCase joins as [A-Z]+(?![a-z])|[A-Z]?[a-z]+|[0-9]+, each piece a
word, and the run joined is also a word at its first piece; any other run is
folded whole and split where folding made separators; `_` and `::` separate.

A token is (word, position, start, end): position counts words in reading
order (a joined run shares its first piece's position), start and end are
character offsets in the original text.
"""
from __future__ import annotations

import re
import unicodedata

RUN = re.compile(r"[^\W_]+")
CAMEL = re.compile(r"[A-Z]+(?![a-z])|[A-Z]?[a-z]+|[0-9]+")


def fold(text: str) -> str:
    """HelpIndex's fold: case folding, compatibility decomposition, marks dropped."""
    if text.isascii():
        return text.lower()
    decomposed = unicodedata.normalize("NFKD", text.casefold())
    return "".join(ch for ch in decomposed if not unicodedata.combining(ch))


def tokens(text: str) -> list[tuple[str, int, int, int]]:
    out: list[tuple[str, int, int, int]] = []
    position = 0
    for run in RUN.finditer(text):
        word = run.group()
        start = run.start()
        if word.isascii():
            pieces = [(piece.group().lower(), start + piece.start(), start + piece.end())
                      for piece in CAMEL.finditer(word)]
            if len(pieces) > 1:
                out.append((word.lower(), position, start, run.end()))
            for piece, piece_start, piece_end in pieces:
                out.append((piece, position, piece_start, piece_end))
                position += 1
        else:
            for part in RUN.findall(fold(word)):
                out.append((part, position, start, run.end()))
                position += 1
    return out


def words(text: str) -> list[str]:
    return [token[0] for token in tokens(text)]


def query_units(text: str) -> list[list[list[str]]]:
    """A query word's readings, for matching: a plain word is one reading of
    one word; a CamelCase or letter-digit run is read joined or as its pieces
    side by side (HelpIndex yields both from a text, so either finds it)."""
    units: list[list[list[str]]] = []
    for run in RUN.finditer(text):
        word = run.group()
        if word.isascii():
            pieces = [piece.group().lower() for piece in CAMEL.finditer(word)]
            if len(pieces) > 1:
                units.append([[word.lower()], pieces])
            else:
                units.append([pieces])
        else:
            for part in RUN.findall(fold(word)):
                units.append([[part]])
    return units


def slug(text: str) -> str:
    """A heading's anchor: folded words joined by '-'."""
    return "-".join(RUN.findall(fold(text))) or "section"


def edit_distance(left: str, right: str, limit: int) -> int:
    """Damerau-Levenshtein distance (adjacent transpositions), or limit + 1
    as soon as it must exceed limit."""
    if abs(len(left) - len(right)) > limit:
        return limit + 1
    previous_previous: list[int] = []
    previous = list(range(len(right) + 1))
    for i in range(1, len(left) + 1):
        current = [i] + [0] * len(right)
        best = current[0]
        for j in range(1, len(right) + 1):
            cost = 0 if left[i - 1] == right[j - 1] else 1
            value = min(previous[j] + 1, current[j - 1] + 1, previous[j - 1] + cost)
            if i > 1 and j > 1 and left[i - 1] == right[j - 2] and left[i - 2] == right[j - 1]:
                value = min(value, previous_previous[j - 2] + 1)
            current[j] = value
            best = min(best, value)
        if best > limit:
            return limit + 1
        previous_previous, previous = previous, current
    return previous[-1]


# ---- escapes --------------------------------------------------------------------
# Arguments and shown file text use one escape form, so text read from a page
# can be written back into a replace: \\ \n \r \t \" \xHH (one byte) and \uHHHH.

class EscapeError(ValueError):
    pass


def unescape_bytes(text: str) -> bytes:
    out = bytearray()
    index = 0
    while index < len(text):
        ch = text[index]
        if ch != "\\":
            out += ch.encode("utf-8", "surrogateescape")
            index += 1
            continue
        if index + 1 >= len(text):
            raise EscapeError("a lone \\ at the end; write \\\\ for a backslash")
        code = text[index + 1]
        simple = {"\\": b"\\", "n": b"\n", "r": b"\r", "t": b"\t", '"': b'"', "'": b"'"}
        if code in simple:
            out += simple[code]
            index += 2
        elif code == "u" and re.fullmatch(r"[0-9A-Fa-f]{4}", text[index + 2:index + 6] or ""):
            out += chr(int(text[index + 2:index + 6], 16)).encode("utf-8", "surrogatepass")
            index += 6
        elif code == "x" and re.fullmatch(r"[0-9A-Fa-f]{2}", text[index + 2:index + 4] or ""):
            out.append(int(text[index + 2:index + 4], 16))
            index += 4
        else:
            raise EscapeError(f"unknown escape \\{code}; use \\\\ \\n \\r \\t \\\" \\xHH or \\uHHHH")
    return bytes(out)


def escape_shown(data: bytes) -> str:
    """File bytes as shown: valid UTF-8 as itself, newlines and tabs as they
    are, a backslash as \\\\, CR as \\r, every other control byte and every
    malformed byte as \\xHH. File content cannot forge an escape, a control
    sequence or a line that looks like the answer's own."""
    text = data.decode("utf-8", "surrogateescape")
    out: list[str] = []
    for ch in text:
        point = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch in "\n\t":
            out.append(ch)
        elif ch == "\r":
            out.append("\\r")
        elif 0xDC80 <= point <= 0xDCFF:
            out.append(f"\\x{point - 0xDC00:02X}")
        elif point < 0x20 or point == 0x7F:
            out.append(f"\\x{point:02X}")
        elif 0x80 <= point < 0xA0:
            out.append(f"\\u{point:04X}")
        elif unicodedata.category(ch) in ("Cf", "Zl", "Zp") and ch not in "\u200d":
            out.append(f"\\u{point:04X}")
        else:
            out.append(ch)
    return "".join(out)


def plain(text: str) -> str:
    """Indexed text as shown in a result: control characters made spaces, so
    no record can begin a line of the answer's own."""
    return "".join(" " if (ord(ch) < 0x20 and ch != "\n") or ord(ch) == 0x7F else ch for ch in text)
