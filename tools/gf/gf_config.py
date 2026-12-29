# SPDX-License-Identifier: MIT
"""gf's sources file (tools/gf/sources.example.toml; the user's copy at
~/.config/gf/sources.toml, or $GF_CONFIG).

Python 3.11's tomllib reads it when present; otherwise a reader of the
subset the file uses: [tables], key = "string" | 'string' | integer | true |
false | [array of those], and # comments.
"""
from __future__ import annotations

import os
import re
from dataclasses import dataclass, field
from pathlib import Path

try:
    import tomllib  # type: ignore[import-not-found]
except ModuleNotFoundError:  # Python 3.10
    tomllib = None


class ConfigError(ValueError):
    pass


def _value(text: str, where: str):
    text = text.strip()
    if text.startswith("["):
        if not text.endswith("]"):
            raise ConfigError(f"{where}: an array must close on its line")
        inner = text[1:-1].strip()
        items = []
        for match in re.finditer(r'"((?:[^"\\]|\\.)*)"|\'([^\']*)\'|([^,\s]+)', inner):
            if match.group(1) is not None:
                items.append(bytes(match.group(1), "utf-8").decode("unicode_escape"))
            elif match.group(2) is not None:
                items.append(match.group(2))
            else:
                items.append(_value(match.group(3), where))
        return items
    if text.startswith('"') and text.endswith('"') and len(text) >= 2:
        return bytes(text[1:-1], "utf-8").decode("unicode_escape")
    if text.startswith("'") and text.endswith("'") and len(text) >= 2:
        return text[1:-1]
    if text in ("true", "false"):
        return text == "true"
    if re.fullmatch(r"[+-]?\d+", text):
        return int(text)
    raise ConfigError(f"{where}: unsupported value {text!r}")


def parse_toml_subset(text: str) -> dict:
    data: dict = {}
    table = data
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        header = re.fullmatch(r"\[([A-Za-z0-9_.-]+)\]\s*(#.*)?", line)
        if header:
            table = data
            for part in header.group(1).split("."):
                table = table.setdefault(part, {})
            continue
        pair = re.fullmatch(r"([A-Za-z0-9_-]+)\s*=\s*(.+?)\s*(#[^\"']*)?", line)
        if not pair:
            raise ConfigError(f"line {number}: expected key = value")
        table[pair.group(1)] = _value(pair.group(2), f"line {number}")
    return data


def expand(path: str) -> Path:
    return Path(os.path.expandvars(os.path.expanduser(path)))


@dataclass
class Config:
    path: Path
    cache: Path
    by: str = "agent"
    plurals: list[str] = field(default_factory=lambda: ["s", "es"])
    docs: list[Path] = field(default_factory=list)
    desk: list[Path] = field(default_factory=list)
    desk_include: list[str] = field(default_factory=lambda: ["*.md", "queue/*.md", "handoffs/*.md"])
    memory: list[Path] = field(default_factory=list)
    code: list[Path] = field(default_factory=list)
    code_include: list[str] = field(default_factory=lambda: ["*.hpp", "*.h", "*.cpp", "*.py"])
    notes_log: Path | None = None
    archive_log: Path | None = None
    reports_log: Path | None = None
    roadmap: list[str] = field(default_factory=list)


def load(path: Path | None = None) -> Config:
    if path is None:
        path = expand(os.environ.get("GF_CONFIG", "~/.config/gf/sources.toml"))
    if not path.is_file():
        raise ConfigError(f"no sources file at {path}: copy tools/gf/sources.example.toml there and fill it in")
    text = path.read_text(encoding="utf-8")
    data = tomllib.loads(text) if tomllib is not None else parse_toml_subset(text)

    def table(name: str) -> dict:
        value = data.get(name, {})
        if not isinstance(value, dict):
            raise ConfigError(f"{path}: [{name}] must be a table")
        return value

    def paths(name: str, key: str = "paths") -> list[Path]:
        return [expand(item) for item in table(name).get(key, [])]

    index = table("index")
    config = Config(path=path, cache=expand(index.get("cache", "~/.cache/gf")))
    config.by = os.environ.get("GF_BY", index.get("by", "agent"))
    config.plurals = list(index.get("plurals", config.plurals))
    config.docs = paths("docs")
    config.desk = paths("desk")
    config.desk_include = list(table("desk").get("include", config.desk_include))
    config.memory = paths("memory")
    if "talk" in data:  # owner, 2026-12-29: gf never indexes conversations
        raise ConfigError(f"{path}: [talk] is not a gf source: gf indexes project knowledge, never past conversations")
    config.code = paths("code", "checkouts")
    config.code_include = list(table("code").get("include", config.code_include))
    notes = table("notes")
    if "log" in notes:
        config.notes_log = expand(notes["log"])
    if "archive" in notes:
        config.archive_log = expand(notes["archive"])
    if "reports" in notes:
        config.reports_log = expand(notes["reports"])
    elif config.notes_log is not None:
        config.reports_log = config.notes_log.parent / "reports.jsonl"
    config.roadmap = list(table("roadmap").get("pages", []))
    if config.by not in ("owner", "agent"):
        raise ConfigError(f"by is owner or agent, not {config.by!r}")
    for folder in [config.cache, *(p.parent for p in (config.notes_log, config.archive_log, config.reports_log) if p)]:
        _refuse_inside_a_repository(folder, folder == config.cache)
    return config


def _refuse_inside_a_repository(folder: Path, is_cache: bool) -> None:
    """The index is generated and private: never inside a git work tree."""
    if not is_cache:
        return
    probe = folder.resolve() if folder.exists() else folder.absolute()
    for parent in [probe, *probe.parents]:
        if (parent / ".git").exists():
            raise ConfigError(f"the index cache {folder} is inside the repository {parent}; put it outside (~/.cache/gf)")
