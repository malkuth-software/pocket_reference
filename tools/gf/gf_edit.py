# SPDX-License-Identifier: MIT
"""gf's editing session: SwiftEdit's command protocol rules (swiftedit
docs/COMMAND_PROTOCOL.md, protocol 1), reimplemented under MIT. No SwiftEdit
code is used.

The rules kept:
- one document at a time; edits are addressed by exact text, never by line
  number; a replace with one match applies in one step, with several it
  answers the candidates, each with a token, and `edit commit <token>` applies
  one; any mutation, open, discard or save expires every token, and a token
  or revision from before is refused;
- bounded reads: a page is 1 to 65,536 bytes, find answers at most 100
  matches with 80 bytes of context; a file of 16 MiB or more opens read-only
  and is read a page at a time from disk;
- the document's bytes are the file's: malformed UTF-8 and every line ending
  are kept as they are; shown text escapes control and malformed bytes, so
  file content cannot forge a line of the answer;
- save checks the file on disk is still the one opened; save-as creates a
  new file and never replaces one; undo goes back only to the last save;
- CSV: comma fields, doubled quotes, CRLF/LF/CR rows; a set rewrites only that
  field's bytes; calc is exact decimal arithmetic, and a result that is not
  an exact decimal (10/3) is refused unless ROUND says how to round.

The session lives in the cache folder (edit/), so each one-line command
picks it up where the last left it.
"""
from __future__ import annotations

import base64
import hashlib
import json
import os
import re
from decimal import Decimal
from fractions import Fraction
from pathlib import Path

import gf_text

PAGE_DEFAULT = 4096
PAGE_LIMIT = 65536
CONTEXT = 80
FIND_LIMIT = 100
READ_ONLY_SIZE = 16 * 1024 * 1024
CALC_DEPTH = 64
CALC_LENGTH = 4096
CALC_CELLS = 100_000


class EditError(ValueError):
    pass


def _b64(data: bytes) -> str:
    return base64.b64encode(data).decode("ascii")


def _unb64(text: str) -> bytes:
    return base64.b64decode(text.encode("ascii"))


class Session:
    def __init__(self, folder: Path):
        self.folder = folder / "edit"
        self.folder.mkdir(parents=True, exist_ok=True)
        self.state_path = self.folder / "session.json"
        self.working_path = self.folder / "working.bin"
        self.state = json.loads(self.state_path.read_text()) if self.state_path.is_file() else {}

    # ---- persistence ------------------------------------------------------------
    def _save_state(self) -> None:
        temporary = self.state_path.with_suffix(".tmp")
        temporary.write_text(json.dumps(self.state))
        os.replace(temporary, self.state_path)

    def _working(self) -> bytes:
        self._require_open()
        if self.state["read_only"]:
            raise EditError("the document is read-only (16 MiB or more): page and find read it; it cannot be edited")
        return self.working_path.read_bytes()

    def _set_working(self, data: bytes) -> None:
        temporary = self.working_path.with_suffix(".tmp")
        temporary.write_bytes(data)
        os.replace(temporary, self.working_path)

    def _require_open(self) -> None:
        if not self.state.get("path"):
            raise EditError("no document is open: edit open <path>")

    @staticmethod
    def _stamp(path: Path) -> str:
        status = path.stat()
        return f"{status.st_mtime_ns}:{status.st_size}"

    # ---- reading ----------------------------------------------------------------
    def open(self, path: Path) -> str:
        path = path.expanduser().absolute()
        if self.state.get("path") and self.state.get("dirty") and self.state["path"] != str(path):
            raise EditError(f"{self.state['path']} has unsaved edits: edit save, or edit discard, first")
        if not path.is_file():
            raise EditError(f"no file {path}")
        size = path.stat().st_size
        read_only = size >= READ_ONLY_SIZE
        digest = ""
        if not read_only:
            data = path.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            self._set_working(data)
        self.state = {"path": str(path), "read_only": read_only, "base_digest": digest, "base_stamp": self._stamp(path),
                      "revision": 1, "dirty": False, "candidates": [], "undo": [], "redo": [], "tokens": 0}
        self._save_state()
        head = f"opened {path} · rev 1 · {size} bytes" + (" · read-only (16 MiB or more)" if read_only else "")
        return head + "\n" + self.page(0, PAGE_DEFAULT)

    def _read(self, offset: int, budget: int) -> tuple[bytes, int]:
        self._require_open()
        if self.state["read_only"]:
            path = Path(self.state["path"])
            if self._stamp(path) != self.state["base_stamp"]:
                raise EditError("the read-only file changed on disk since it was opened: edit open it again")
            with path.open("rb") as handle:
                handle.seek(offset)
                return handle.read(budget), path.stat().st_size
        data = self.working_path.read_bytes()
        return data[offset:offset + budget], len(data)

    def page(self, offset: int, budget: int = PAGE_DEFAULT) -> str:
        if not 1 <= budget <= PAGE_LIMIT:
            raise EditError(f"a page is 1 to {PAGE_LIMIT} bytes")
        if offset < 0:
            raise EditError("an offset is 0 or more")
        chunk, total = self._read(offset, budget)
        following = offset + len(chunk)
        return f"page {offset}-{following} of {total}" + (" · end" if following >= total else
                                                          f" · next: edit page {following}") + "\n" + \
            gf_text.escape_shown(chunk)

    def info(self) -> str:
        self._require_open()
        size = Path(self.state["path"]).stat().st_size if self.state["read_only"] else self.working_path.stat().st_size
        return (f"{self.state['path']} · rev {self.state['revision']} · {size} bytes · "
                f"{'unsaved edits' if self.state['dirty'] else 'saved'}" + (" · read-only" if self.state["read_only"] else ""))

    def _context(self, data: bytes, start: int, end: int) -> str:
        before = gf_text.escape_shown(data[max(0, start - CONTEXT):start])
        match = gf_text.escape_shown(data[start:end])
        after = gf_text.escape_shown(data[end:end + CONTEXT])
        line = data.count(b"\n", 0, start) + 1
        flat = lambda text: text.replace("\n", "\\n").replace("\t", "\\t")  # noqa: E731
        return f"@{start} line {line}: …{flat(before)}[[{flat(match)}]]{flat(after)}…"

    def find(self, needle: bytes) -> str:
        if not needle:
            raise EditError("find needs text")
        self._require_open()
        if self.state["read_only"]:
            data, _ = self._read(0, READ_ONLY_SIZE * 64)
        else:
            data = self.working_path.read_bytes()
        rows, start = [], 0
        while len(rows) < FIND_LIMIT:
            at = data.find(needle, start)
            if at < 0:
                break
            rows.append(self._context(data, at, at + len(needle)))
            start = at + 1
        if not rows:
            return "no match"
        more = " (the first 100; narrow the text)" if len(rows) == FIND_LIMIT else ""
        return f"{len(rows)} match{'es' if len(rows) != 1 else ''}{more}\n" + "\n".join(rows)

    # ---- editing ----------------------------------------------------------------
    def replace(self, path: Path, old: bytes, new: bytes, revision: int | None = None) -> str:
        path = path.expanduser().absolute()
        if self.state.get("path") != str(path):
            self.open(path)
        if revision is not None and revision != self.state["revision"]:
            raise EditError(f"stale revision {revision}: the document is at rev {self.state['revision']}; "
                            "read it again (edit find) and replace from what it holds now")
        if not old:
            raise EditError("replace needs the old text: edit replace <path> \"<old>\" \"<new>\"")
        data = self._working()
        places, start = [], 0
        while True:
            at = data.find(old, start)
            if at < 0:
                break
            places.append(at)
            if len(places) > FIND_LIMIT:
                raise EditError(f"over {FIND_LIMIT} matches: give more of the surrounding text")
            start = at + 1
        if not places:
            raise EditError("no match for the old text in the document as it is now; edit find shows what it holds")
        if len(places) == 1:
            return self._apply(places[0], old, new)
        self.state["candidates"] = []
        rows = []
        for place in places:
            self.state["tokens"] += 1
            token = f"{self.state['revision']}.{self.state['tokens']}"
            self.state["candidates"].append({"token": token, "offset": place, "old": _b64(old), "new": _b64(new)})
            rows.append(f"{token}  " + self._context(data, place, place + len(old)))
        self._save_state()
        return (f"{len(places)} matches at rev {self.state['revision']}; apply one with edit commit <token>, "
                "or replace with more of the surrounding text\n" + "\n".join(rows))

    def commit(self, token: str) -> str:
        self._require_open()
        for candidate in self.state.get("candidates", []):
            if candidate["token"] == token:
                return self._apply(candidate["offset"], _unb64(candidate["old"]), _unb64(candidate["new"]))
        revision = token.split(".")[0]
        if revision.isdigit() and int(revision) != self.state["revision"]:
            raise EditError(f"stale token {token}: the document is at rev {self.state['revision']}; replace again")
        raise EditError(f"no candidate {token}: tokens expire at every edit, open, discard and save; replace again")

    def _apply(self, offset: int, old: bytes, new: bytes) -> str:
        data = self._working()
        if data[offset:offset + len(old)] != old:
            raise EditError("the text at that place changed; replace again")
        if b"\r\r" in new:
            raise EditError("CR CR is reserved (SwiftEdit's line marker) and cannot be written")
        data = data[:offset] + new + data[offset + len(old):]
        self._set_working(data)
        self.state["undo"].append({"offset": offset, "old": _b64(old), "new": _b64(new)})
        self.state["redo"] = []
        return self._mutated(data, offset, offset + len(new), "replaced")

    def _mutated(self, data: bytes, start: int, end: int, verb: str) -> str:
        self.state["revision"] += 1
        self.state["dirty"] = True
        self.state["candidates"] = []
        self._save_state()
        line = data.count(b"\n", 0, start) + 1
        return (f"{verb} at @{start} line {line} · rev {self.state['revision']} · "
                f"unsaved (edit save writes it)\n" + self._context(data, start, end))

    def undo(self) -> str:
        data = self._working()
        if not self.state["undo"]:
            raise EditError("nothing to undo since the last save")
        step = self.state["undo"].pop()
        offset, old, new = step["offset"], _unb64(step["old"]), _unb64(step["new"])
        data = data[:offset] + old + data[offset + len(new):]
        self._set_working(data)
        self.state["redo"].append(step)
        return self._mutated(data, offset, offset + len(old), "undone")

    def redo(self) -> str:
        data = self._working()
        if not self.state["redo"]:
            raise EditError("nothing to redo")
        step = self.state["redo"].pop()
        offset, old, new = step["offset"], _unb64(step["old"]), _unb64(step["new"])
        data = data[:offset] + new + data[offset + len(old):]
        self._set_working(data)
        self.state["undo"].append(step)
        return self._mutated(data, offset, offset + len(new), "redone")

    def save(self, new_path: Path | None = None) -> str:
        data = self._working()
        if new_path is not None:
            new_path = new_path.expanduser().absolute()
            try:
                with open(new_path, "xb") as handle:
                    handle.write(data)
            except FileExistsError:
                raise EditError(f"{new_path} exists; save-as never replaces a file")
            self.state["path"] = str(new_path)
            target = new_path
        else:
            target = Path(self.state["path"])
            on_disk = target.read_bytes() if target.is_file() else b""
            if hashlib.sha256(on_disk).hexdigest() != self.state["base_digest"]:
                raise EditError(f"{target} changed on disk since it was opened; edit save <new path> keeps these edits "
                                "in a new file")
            temporary = target.with_name(f".{target.name}.gf-save")
            with open(temporary, "xb") as handle:
                handle.write(data)
            os.replace(temporary, target)
        self.state.update(base_digest=hashlib.sha256(data).hexdigest(), base_stamp=self._stamp(target), dirty=False,
                          candidates=[], undo=[], redo=[])
        self.state["revision"] += 1
        self._save_state()
        return f"saved {target} · {len(data)} bytes · rev {self.state['revision']}"

    def discard(self) -> str:
        path = self.state.get("path", "")
        self.state = {}
        self._save_state()
        if self.working_path.exists():
            self.working_path.unlink()
        return f"discarded {path}" if path else "no document was open"

    # ---- CSV ----------------------------------------------------------------------
    def _csv(self) -> tuple[bytes, list[list[tuple[int, int]]]]:
        if not self.state.get("path", "").lower().endswith(".csv"):
            raise EditError("csv works on an open .csv document: edit open <file.csv>")
        data = self._working()
        return data, parse_csv(data)

    def csv_get(self, cell: str) -> str:
        data, rows = self._csv()
        start, end = locate(rows, cell)
        return f"{cell.upper()} = " + gf_text.escape_shown(field_value(data[start:end]))

    def csv_set(self, cell: str, text: bytes) -> str:
        data, rows = self._csv()
        start, end = locate(rows, cell)
        encoded = quote_field(text)
        old = data[start:end]
        new_data = data[:start] + encoded + data[end:]
        self._set_working(new_data)
        self.state["undo"].append({"offset": start, "old": _b64(old), "new": _b64(encoded)})
        self.state["redo"] = []
        return self._mutated(new_data, start, start + len(encoded), f"set {cell.upper()}")

    def csv_calc(self, expression: str) -> str:
        data, rows = self._csv()
        value, cells = Calculator(data, rows).evaluate(expression)
        return f"= {exact_decimal(value, expression)}\ncells: {' '.join(cells) or '(none)'}"


# ---- CSV fields -----------------------------------------------------------------

def parse_csv(data: bytes) -> list[list[tuple[int, int]]]:
    rows: list[list[tuple[int, int]]] = []
    row: list[tuple[int, int]] = []
    index, size = 0, len(data)
    if size == 0:
        return []
    while True:
        start = index
        if index < size and data[index] == 0x22:
            index += 1
            while True:
                if index >= size:
                    raise EditError(f"row {len(rows) + 1}: a quoted field never closes")
                if data[index] == 0x22:
                    if index + 1 < size and data[index + 1] == 0x22:
                        index += 2
                        continue
                    index += 1
                    break
                index += 1
            if index < size and data[index] not in b",\r\n":
                raise EditError(f"row {len(rows) + 1}: text after a closing quote")
        else:
            while index < size and data[index] not in b",\r\n":
                index += 1
        row.append((start, index))
        if index >= size:
            rows.append(row)
            break
        if data[index] == 0x2C:
            index += 1
            continue
        index += 2 if data[index] == 0x0D and index + 1 < size and data[index + 1] == 0x0A else 1
        rows.append(row)
        row = []
        if index >= size:
            break
    return rows


def cell_address(cell: str) -> tuple[int, int]:
    match = re.fullmatch(r"([A-Za-z]{1,3})([1-9]\d{0,6})", cell)
    if not match:
        raise EditError(f"{cell!r} is not a cell (A1)")
    column = 0
    for ch in match.group(1).upper():
        column = column * 26 + (ord(ch) - 64)
    return int(match.group(2)) - 1, column - 1


def locate(rows, cell: str) -> tuple[int, int]:
    row, column = cell_address(cell)
    if row >= len(rows) or column >= len(rows[row]):
        raise EditError(f"no cell {cell.upper()}: the file has {len(rows)} rows" +
                        (f" and row {row + 1} has {len(rows[row])} fields" if row < len(rows) else ""))
    return rows[row][column]


def field_value(raw: bytes) -> bytes:
    if raw.startswith(b'"') and raw.endswith(b'"') and len(raw) >= 2:
        return raw[1:-1].replace(b'""', b'"')
    return raw


def quote_field(text: bytes) -> bytes:
    if any(ch in text for ch in b',"\r\n') or text != text.strip(b" "):
        return b'"' + text.replace(b'"', b'""') + b'"'
    return text


# ---- exact arithmetic -----------------------------------------------------------

CALC_TOKEN = re.compile(r"\s*(?:(\d+(?:\.\d+)?)|([A-Za-z]{1,3}[1-9]\d{0,6}(?::[A-Za-z]{1,3}[1-9]\d{0,6})?)(?![\w(])|"
                        r"([A-Za-z]+)\s*\(|([-+*/(),]))")
FUNCTIONS = ("SUM", "MIN", "MAX", "COUNT", "AVERAGE", "ABS", "ROUND")


def exact_decimal(value: Fraction, expression: str) -> str:
    denominator = value.denominator
    twos = fives = 0
    while denominator % 2 == 0:
        denominator //= 2
        twos += 1
    while denominator % 5 == 0:
        denominator //= 5
        fives += 1
    if denominator != 1:
        raise EditError(f"{expression} is not an exact decimal; say how to round it: ROUND({expression}, <places>)")
    places = max(twos, fives)
    scaled = value * 10 ** places
    sign = "-" if scaled < 0 else ""
    digits = str(abs(scaled.numerator)).rjust(places + 1, "0")
    return sign + (digits[:-places] + "." + digits[-places:] if places else digits)


class Calculator:
    def __init__(self, data: bytes, rows):
        self.data = data
        self.rows = rows
        self.referenced: list[str] = []
        self.visiting: list[str] = []
        self.work = 0

    def evaluate(self, expression: str) -> tuple[Fraction, list[str]]:
        value = self._expression_text(expression, 0)
        if isinstance(value, list):
            raise EditError("a range is not a value; wrap it in SUM, MIN, MAX, COUNT or AVERAGE")
        return value, self.referenced

    def _expression_text(self, expression: str, depth: int):
        if len(expression) > CALC_LENGTH:
            raise EditError(f"an expression is at most {CALC_LENGTH} characters")
        tokens = []
        index = 0
        while index < len(expression):
            if expression[index].isspace():
                index += 1
                continue
            match = CALC_TOKEN.match(expression, index)
            if not match or match.end() == index:
                raise EditError(f"cannot read {expression[index:index + 12]!r} in {expression!r}")
            number, cell, function, operator = match.groups()
            tokens.append(("number", number) if number else ("cell", cell.upper()) if cell else
                          ("function", function.upper()) if function else ("op", operator))
            index = match.end()
        self.tokens, self.position, self.depth = tokens, 0, depth
        value = self._sum()
        if self.position != len(self.tokens):
            raise EditError(f"unexpected {self.tokens[self.position][1]!r} in {expression!r}")
        return value

    def _peek(self):
        return self.tokens[self.position] if self.position < len(self.tokens) else ("end", "")

    def _take(self, kind, value=None):
        token = self._peek()
        if token[0] != kind or (value is not None and token[1] != value):
            raise EditError(f"expected {value or kind}, found {token[1] or 'the end'}")
        self.position += 1
        return token

    def _nest(self):
        self.depth += 1
        if self.depth > CALC_DEPTH:
            raise EditError(f"formulas nest over {CALC_DEPTH} deep")

    def _sum(self):
        self._nest()
        value = self._product()
        while self._peek() in (("op", "+"), ("op", "-")):
            operator = self._take("op")[1]
            right = self._product()
            value = self._number(value) + self._number(right) if operator == "+" else \
                self._number(value) - self._number(right)
        self.depth -= 1
        return value

    def _product(self):
        value = self._unary()
        while self._peek() in (("op", "*"), ("op", "/")):
            operator = self._take("op")[1]
            right = self._number(self._unary())
            if operator == "*":
                value = self._number(value) * right
            else:
                if right == 0:
                    raise EditError("division by zero")
                value = self._number(value) / right
        return value

    def _unary(self):
        if self._peek() == ("op", "-"):
            self._take("op")
            return -self._number(self._unary())
        if self._peek() == ("op", "+"):
            self._take("op")
            return self._number(self._unary())
        return self._atom()

    def _atom(self):
        kind, value = self._peek()
        if kind == "number":
            self._take("number")
            return Fraction(Decimal(value))
        if kind == "cell":
            self._take("cell")
            if ":" in value:
                return self._range(value)
            return self._cell(value)
        if kind == "function":
            self._take("function")
            if value not in FUNCTIONS:
                raise EditError(f"unknown function {value}; known: {', '.join(FUNCTIONS)}")
            arguments = []
            if self._peek() != ("op", ")"):
                arguments.append(self._sum())
                while self._peek() == ("op", ","):
                    self._take("op")
                    arguments.append(self._sum())
            self._take("op", ")")
            return self._call(value, arguments)
        if (kind, value) == ("op", "("):
            self._take("op")
            inner = self._sum()
            self._take("op", ")")
            return inner
        raise EditError(f"expected a number, cell or function, found {value or 'the end'}")

    @staticmethod
    def _number(value) -> Fraction:
        if isinstance(value, list):
            raise EditError("a range is not a value; wrap it in SUM, MIN, MAX, COUNT or AVERAGE")
        return value

    def _call(self, name: str, arguments: list):
        values: list[Fraction] = []
        for argument in arguments:
            values.extend(argument if isinstance(argument, list) else [argument])
        if name == "ROUND":
            if len(arguments) != 2 or isinstance(arguments[0], list):
                raise EditError("ROUND(value, places)")
            places = self._number(arguments[1])
            if places.denominator != 1 or not 0 <= places <= 30:
                raise EditError("ROUND's places is a whole number from 0 to 30")
            scale = 10 ** int(places)
            scaled = abs(arguments[0]) * scale
            rounded = Fraction(int(scaled + Fraction(1, 2)), scale)
            return rounded if arguments[0] >= 0 else -rounded
        if name == "ABS":
            if len(values) != 1:
                raise EditError("ABS takes one value")
            return abs(values[0])
        if name == "COUNT":
            return Fraction(len(values))
        if not values:
            raise EditError(f"{name} of nothing")
        if name == "SUM":
            return sum(values, Fraction(0))
        if name == "MIN":
            return min(values)
        if name == "MAX":
            return max(values)
        return sum(values, Fraction(0)) / len(values)  # AVERAGE

    def _range(self, text: str) -> list[Fraction]:
        first, last = text.split(":")
        row_a, column_a = cell_address(first)
        row_b, column_b = cell_address(last)
        top, bottom = sorted((row_a, row_b))
        left, right = sorted((column_a, column_b))
        if (bottom - top + 1) * (right - left + 1) > CALC_CELLS:
            raise EditError(f"a range is at most {CALC_CELLS} cells")
        return [self._cell(name_of(row, column)) for row in range(top, bottom + 1) for column in range(left, right + 1)]

    def _cell(self, name: str) -> Fraction:
        self.work += 1
        if self.work > CALC_CELLS:
            raise EditError(f"a calculation reads at most {CALC_CELLS} cells")
        if name not in self.referenced:
            self.referenced.append(name)
        start, end = locate(self.rows, name)
        text = field_value(self.data[start:end]).decode("utf-8", "replace").strip()
        if not text:
            raise EditError(f"cell {name} is empty")
        if text.startswith("="):
            if name in self.visiting:
                raise EditError(f"cell {name}'s formula refers back to itself ({' → '.join(self.visiting + [name])})")
            if len(self.visiting) >= CALC_DEPTH:
                raise EditError(f"formulas refer over {CALC_DEPTH} deep")
            saved = (self.tokens, self.position, self.depth)
            self.visiting.append(name)
            value = self._expression_text(text[1:], self.depth)
            self.visiting.pop()
            self.tokens, self.position, self.depth = saved
            return self._number(value)
        if not re.fullmatch(r"[+-]?\d+(?:\.\d+)?", text):
            raise EditError(f"cell {name} holds {text[:40]!r}, not a number")
        return Fraction(Decimal(text))


def name_of(row: int, column: int) -> str:
    letters = ""
    column += 1
    while column:
        column, remainder = divmod(column - 1, 26)
        letters = chr(65 + remainder) + letters
    return f"{letters}{row + 1}"
