# SPDX-License-Identifier: MIT
"""Tests of gf (tools/gf): python3 -B tools/gf/test_gf.py

Every source is a fixture made in a temporary folder; no real transcript,
memory or desk is read. Each test has a negative control: the same check on
a case that must come out the other way.
"""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import gf  # noqa: E402
import gf_config  # noqa: E402
import gf_search  # noqa: E402
import gf_text  # noqa: E402

FILLER = " ".join(["filler"] * 60)  # 419 characters of words that match nothing asked


def write(path: Path, text: str | bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(text, bytes):
        path.write_bytes(text)
    else:
        path.write_text(text, encoding="utf-8")
    return path


class Fixture:
    """A complete set of sources: docs, desk, memory, talk, a git checkout,
    notes logs, and the sources file naming them."""

    def __init__(self, root: Path):
        self.root = root
        write(root / "docs/user/the-window-loop.md", textwrap.dedent(f"""\
            # The window loop

            The window manager waits for each frame shown before it paints again.

            ## Presented frames

            When the frame shown signal arrives the compositor releases the paint.

            ## Far apart

            The window manager is named here. {FILLER} Only much later is a frame shown.

            ## Reversed

            A manager window and a shown frame, words present but not as phrases.
            """))
        write(root / "docs/dev/roadmap.md", "# Roadmap\n\nThe next stage is the census.\n\n## Stage one\n\nFold.\n")
        write(root / "desk/queue/claude__paint-test-host.md",
              "# claude/paint-test-host\n\n## Window loop\n\nThe web host paints the compositor twice.\n")
        write(root / "desk/README.md", "# Desk\n\nA project desk.\n")
        write(root / "memory/use-the-m4.md", "---\nname: use-the-m4\ndescription: compile on the M4 workstation\n"
                                             "metadata:\n  type: feedback\n---\nCompile on the M4 workstation, "
                                             "never the laptop. See [[one-build]].\n")
        write(root / "memory/MEMORY.md", "- [Use the M4](use-the-m4.md) — compile there\n- [Other](other.md) — x\n")
        events = [
            {"type": "user", "turnOrigin": "human", "timestamp": "2026-12-01T10:00:00Z",
             "message": {"role": "user", "content": "the owner asks about the zebracrossing"}},
            {"type": "assistant", "timestamp": "2026-12-03T10:00:05Z",
             "message": {"role": "assistant", "content": [
                 {"type": "text", "text": "the agent answers about the zebracrossing"},
                 {"type": "tool_use", "name": "Bash", "input": {"command": "echo toolinputword"}}]}},
            {"type": "user", "timestamp": "2026-12-03T10:00:06Z",
             "message": {"role": "user", "content": [{"type": "tool_result", "content": "tooloutputword"}]}},
            {"type": "user", "isMeta": True, "timestamp": "2026-12-03T10:00:07Z",
             "message": {"role": "user", "content": "metareminderword"}},
        ]
        write(root / "talk/abcdef1234.jsonl", "".join(json.dumps(event) + "\n" for event in events))
        repository = root / "repo"
        write(repository / "include/help_index.hpp", "namespace gui_forms {\nclass HelpIndex final {\npublic:\n"
                                                     "    void search(int limit);\n};\n}\n")
        write(repository / "src/frame.cpp", "// the compositor frame pacing\nint pace() { return 1; }\n")
        run = lambda *a: subprocess.run(["git", "-C", str(repository), *a], check=True, capture_output=True)  # noqa
        run("init", "-q")
        run("add", ".")
        run("-c", "user.email=t@example.invalid", "-c", "user.name=t", "commit", "-qm", "the fixture commit")
        self.commit = subprocess.run(["git", "-C", str(repository), "rev-parse", "HEAD"], capture_output=True,
                                     text=True, check=True).stdout.strip()
        self.config_path = write(root / "sources.toml", textwrap.dedent(f"""\
            [index]
            cache = "{root / 'cache'}"
            [docs]
            paths = ["{root / 'docs'}"]
            [desk]
            paths = ["{root / 'desk'}"]
            include = ["*.md", "queue/*.md"]
            [memory]
            paths = ["{root / 'memory'}"]
            [talk]
            paths = ["{root / 'talk'}/*.jsonl"]
            [code]
            checkouts = ["{repository}"]
            include = ["*.hpp", "*.cpp"]
            [notes]
            log = "{root / 'notes/notes.jsonl'}"
            archive = "{root / 'notes/archive.jsonl'}"
            [roadmap]
            pages = ["D/roadmap"]
            """))

    def program(self) -> gf.Gf:
        return gf.Gf(gf_config.load(self.config_path))


class GfTestCase(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.fixture = Fixture(Path(self.folder.name))
        self.gf = self.fixture.program()

    def tearDown(self):
        self.gf.index.db.close()
        self.folder.cleanup()

    def run_gf(self, line: str) -> str:
        return self.gf.run(line)

    def ids(self, answer: str) -> list[str]:
        return re.findall(r"^([NA]\d+|[DHRMTC]/\S+) ", answer, re.MULTILINE)


class CutoffTests(unittest.TestCase):
    def test_eight_at_the_floor_are_kept_up_to_the_ceiling(self):
        scores = [1.0, 0.95, 0.9, 0.8, 0.7, 0.6, 0.5, 0.45, 0.4, 0.39]
        self.assertEqual(gf_search.cutoff(scores, 8), (8, "floor"))
        self.assertEqual(gf_search.cutoff(scores, 16), (10, "floor"))

    def test_fewer_than_eight_stop_before_the_first_drop_below_one_over_e(self):
        self.assertEqual(gf_search.cutoff([1.0, 0.9, 0.3, 0.29], 8), (2, "drop"))  # 0.3 / 0.9 < 1/e
        # Control: no step falls below 1/e of the one before it, so all stay.
        self.assertEqual(gf_search.cutoff([1.0, 0.9, 0.5, 0.4], 8), (4, "all"))

    def test_seven_at_the_floor_use_the_drop_rule(self):
        scores = [1.0, 0.9, 0.8, 0.7, 0.6, 0.5, 0.4, 0.1]
        self.assertEqual(gf_search.cutoff(scores, 8), (7, "drop"))


class TextTests(unittest.TestCase):
    def test_camel_case_pieces_and_the_joined_word(self):
        self.assertEqual(gf_text.words("HelpIndex::search HTTPServer"),
                         ["helpindex", "help", "index", "search", "httpserver", "http", "server"])
        self.assertEqual(gf_text.words("Größe déjà_vu"), ["grosse", "deja", "vu"])
        # Control: a lower-case run stays one word.
        self.assertEqual(gf_text.words("helpindex"), ["helpindex"])

    def test_escapes_round_trip_and_shown_text_cannot_inject(self):
        data = b"a\\b\r\n\x1b[31m\xff\xe2\x80\xae"
        shown = gf_text.escape_shown(data)
        self.assertNotIn("\x1b", shown)
        self.assertNotIn("\u202e", shown)
        self.assertEqual(gf_text.unescape_bytes(shown.replace("\n", "\\n")), data)
        with self.assertRaises(gf_text.EscapeError):
            gf_text.unescape_bytes("a\\q")


class SearchTests(GfTestCase):
    def test_phrase_list_with_distance(self):
        query = 'search ["window manager";"frame shown"]'
        found = self.ids(self.run_gf(query))
        self.assertIn("D/the-window-loop#the-window-loop", found)
        self.assertIn("D/the-window-loop#far-apart", found)
        self.assertNotIn("D/the-window-loop#reversed", found)  # the words, but not as the phrases
        near = self.ids(self.run_gf(query + " distance 250"))
        self.assertIn("D/the-window-loop#the-window-loop", near)
        self.assertNotIn("D/the-window-loop#far-apart", near)  # 419 characters between the phrases

    def test_every_word_is_required(self):
        self.assertIn("D/the-window-loop#presented-frames", self.ids(self.run_gf("search compositor signal")))
        self.assertNotIn("H/claude__paint-test-host#window-loop", self.ids(self.run_gf("search compositor signal")))

    def test_near_spelling_is_marked(self):
        answer = self.run_gf("search compositr")
        self.assertIn("near spelling: compositr → compositor", answer)
        self.assertIn("no record holds: qqqzzzx", self.run_gf("search qqqzzzx"))

    def test_regex(self):
        found = self.ids(self.run_gf("search /frame\\s+shown/ in:docs"))
        self.assertIn("D/the-window-loop#the-window-loop", found)
        self.assertNotIn("D/the-window-loop#reversed", found)

    def test_each_filter(self):
        cases = [
            ("search compositor in:desk", "H/claude__paint-test-host#window-loop", "D/the-window-loop#presented-frames"),
            ("search compositor in:code", "C/repo/src/frame.cpp:1", "H/claude__paint-test-host#window-loop"),
            ("search zebracrossing by:owner", "T/abcdef12.1", "T/abcdef12.2"),
            ("search zebracrossing by:agent", "T/abcdef12.2", "T/abcdef12.1"),
            ("search zebracrossing from:26-12-02", "T/abcdef12.2", "T/abcdef12.1"),
            ("search zebracrossing to:2026-12-01", "T/abcdef12.1", "T/abcdef12.2"),
            ("search compositor kind:queue", "H/claude__paint-test-host#window-loop", "D/the-window-loop#presented-frames"),
            ("search compositor scope:paint-test", "H/claude__paint-test-host#window-loop",
             "D/the-window-loop#presented-frames"),
        ]
        for line, present, absent in cases:
            with self.subTest(line):
                found = self.ids(self.run_gf(line))
                self.assertIn(present, found)
                self.assertNotIn(absent, found)
        self.run_gf('notes add "the compositor tag test" [pacing]')
        self.run_gf('notes add "the compositor untagged"')
        found = self.ids(self.run_gf("search compositor tag:pacing"))
        self.assertEqual(found, ["N1"])
        self.assertIn("error: in: is one of", self.run_gf("search compositor in:nowhere"))

    def test_talk_holds_words_not_tool_output(self):
        self.assertIn("T/abcdef12.2", self.ids(self.run_gf("search agent answers")))
        for word in ("toolinputword", "tooloutputword", "metareminderword"):
            self.assertIn("no record holds", self.run_gf(f"search {word}"))

    def test_forked_sessions_give_one_result_per_message(self):
        # Two forks carry copies of the parent's history (same role, moment and text) and
        # one message of their own each; one fork says the parent's words again, later.
        parent = (self.fixture.root / "talk/abcdef1234.jsonl").read_text()
        for name, own in (("fork0001aa", "the first fork talks of a quince"),
                          ("fork0002bb", "the second fork talks of a quince")):
            write(self.fixture.root / f"talk/{name}.jsonl", parent + json.dumps(
                {"type": "user", "turnOrigin": "human", "timestamp": "2026-12-05T10:00:00Z",
                 "message": {"role": "user", "content": own}}) + "\n")
        with (self.fixture.root / "talk/fork0002bb.jsonl").open("a") as handle:
            handle.write(json.dumps({"type": "user", "turnOrigin": "human", "timestamp": "2026-12-06T09:00:00Z",
                                     "message": {"role": "user",
                                                 "content": "the owner asks about the zebracrossing"}}) + "\n")
        answer = self.run_gf("search zebracrossing")
        found = self.ids(answer)
        # The owner's question and the agent's answer once each, plus the later repeat: a
        # different moment is a different message (the control).
        self.assertEqual(len(found), 3, answer)
        self.assertEqual(len(set(found)), 3, answer)
        self.assertIn("in abcdef12, fork0001, +1", answer)
        self.assertEqual(answer.count("in abcdef12, fork0001, +1"), 2, answer)
        # Each fork's own message is its own result.
        self.assertEqual(len(self.ids(self.run_gf("search quince fork"))), 2)
        # retrieve lists one record per message too.
        listed = self.run_gf("retrieve talk by:owner")
        heads = [line for line in listed.splitlines() if re.match(r"T/\S+ the owner asks about the zebra", line)]
        self.assertEqual(len(heads), 2, listed)

    def test_the_index_is_rebuilt_when_a_source_changes(self):
        self.assertIn("no record holds", self.run_gf("search marmalade"))
        page = self.fixture.root / "docs/user/the-window-loop.md"
        page.write_text(page.read_text() + "\n## Breakfast\n\nMarmalade on toast.\n")
        self.assertIn("D/the-window-loop#breakfast", self.ids(self.run_gf("search marmalade")))
        talk = self.fixture.root / "talk/abcdef1234.jsonl"
        with talk.open("a") as handle:  # a transcript that grew is read from where it stopped
            handle.write(json.dumps({"type": "user", "turnOrigin": "human", "timestamp": "2026-12-04T00:00:00Z",
                                     "message": {"role": "user", "content": "a quince arrives"}}) + "\n")
        self.assertEqual(self.ids(self.run_gf("search quince")), ["T/abcdef12.3"])

    def test_the_cache_is_never_in_a_repository(self):
        text = self.fixture.config_path.read_text().replace(str(self.fixture.root / "cache"),
                                                            str(self.fixture.root / "repo/cache"))
        inside = write(self.fixture.root / "inside.toml", text)
        with self.assertRaises(gf_config.ConfigError):
            gf_config.load(inside)
        gf_config.load(self.fixture.config_path)  # control: the fixture's own cache is outside

    def test_more_and_full(self):
        answer = self.run_gf("search window full")
        match = re.fullmatch(r"full answer: (\S+) \(\d+ lines, \d+ bytes\)", answer)
        self.assertIsNotNone(match, answer)
        self.assertIn("D/the-window-loop#the-window-loop", Path(match.group(1)).read_text())
        self.assertNotIn("full answer", self.run_gf("search window"))


class ResultShapeTests(GfTestCase):
    def test_the_shape(self):
        self.run_gf('notes add "The web host painted twice per frame shown." title web host painted twice '
                    'from job 1001 scope web host [web-frame-pacing] upgrade')
        answer = self.run_gf("search painted twice")
        lines = answer.splitlines()
        self.assertRegex(lines[0], r"^N1 web host painted twice +note · 100%$")
        self.assertEqual(len(lines[0]), gf.WIDTH)
        self.assertEqual(lines[1], "The web host painted twice per frame shown.")
        self.assertEqual(lines[2], "from job 1001 · scope web host · [web-frame-pacing] · upgrade")
        several = self.run_gf("search window")
        self.assertFalse(re.search(r"^\s*\d+[.)] ", several, re.MULTILINE), "results are not numbered")
        percents = [int(p) for p in re.findall(r"· (\d+)%$", several, re.MULTILINE)]
        self.assertEqual(percents[0], 100)
        self.assertEqual(percents, sorted(percents, reverse=True))
        # Control: a record with no source, scope, tags or mark has no third line.
        self.run_gf('notes add "a bare zanzibar note"')
        self.assertEqual(len(self.run_gf("search zanzibar").splitlines()), 2)


class TierTests(GfTestCase):
    def test_demote_moves_one_tier_only(self):
        self.run_gf('notes add "a note to archive"')
        self.assertEqual(self.run_gf("notes demote N1"), "demoted N1 to the archive as A1")
        self.assertIn("A1", self.ids(self.run_gf("search archive in:archive")))
        self.assertNotIn("N1", self.ids(self.run_gf("search archive")))
        self.assertIn("error: N1 is archived (A1)", self.run_gf("notes demote N1"))
        self.assertIn("error: A1 is in the archive, the last tier", self.run_gf("notes demote A1"))
        self.assertIn("error: D/roadmap is not demoted", self.run_gf("notes demote D/roadmap"))

    def test_demote_memory_into_notes(self):
        answer = self.run_gf("notes demote M/use-the-m4")
        self.assertRegex(answer, r"^demoted M/use-the-m4 to notes as N1")
        memory = self.fixture.root / "memory"
        self.assertFalse((memory / "use-the-m4.md").exists())
        self.assertTrue((self.fixture.root / "notes/demoted-memory/use-the-m4.md").exists())
        self.assertNotIn("use-the-m4.md", (memory / "MEMORY.md").read_text())
        self.assertIn("other.md", (memory / "MEMORY.md").read_text())  # control: the other line stays
        found = self.run_gf("search workstation")
        self.assertEqual(self.ids(found), ["N1"])
        self.assertIn("from memory M/use-the-m4 · [one-build]", found)
        self.assertIn("error: no memory entry M/use-the-m4", self.run_gf("notes demote M/use-the-m4"))

    def test_promote_is_one_way_and_aliases_resolve_to_the_page(self):
        self.run_gf('notes add "paced frames" [frame-pacing]')
        self.run_gf('notes add "an unrelated note" [other-tag]')
        self.assertIn("error: no page D/nowhere", self.run_gf("notes promote N1 D/nowhere"))
        answer = self.run_gf("notes promote N1 D/the-window-loop#presented-frames")
        self.assertTrue(answer.startswith("promoted N1 to D/the-window-loop#presented-frames"), answer)
        resolved = self.run_gf("resolve N1")
        self.assertTrue(resolved.startswith("N1 was promoted to D/the-window-loop#presented-frames"), resolved)
        self.assertIn("D/the-window-loop#presented-frames", self.ids(self.run_gf("resolve [frame-pacing]")))
        self.assertIn("D/the-window-loop#presented-frames", self.ids(self.run_gf("search N1")))
        self.assertIn("D/the-window-loop#presented-frames", self.ids(self.run_gf("search tag:frame-pacing")))
        self.assertNotIn("N1", self.ids(self.run_gf("search paced")))
        self.assertIn("error: N1 was promoted", self.run_gf("notes promote N1 D/roadmap"))
        self.assertIn("error: N1 was promoted", self.run_gf("notes demote N1"))
        # Control: the other note is still a note, under its own tag.
        self.assertEqual(self.ids(self.run_gf("resolve [other-tag]")), ["N2"])

    def test_marks_and_upgrades_in_order(self):
        for text in ("first finding", "second finding", "third finding"):
            self.run_gf(f'notes add "{text}"')
        self.run_gf("notes mark N3 N1 upgrade")
        self.assertEqual(self.ids(self.run_gf("notes upgrades")), ["N1", "N3"])
        self.assertIn("open upgrade notes", self.run_gf("roadmap"))
        self.assertIn("D/roadmap#roadmap", self.ids(self.run_gf("roadmap")))
        self.assertIn("error: notes mark <ids> keep|upgrade", self.run_gf("notes mark N2 maybe"))
        self.assertIn("error: no note N9", self.run_gf("notes mark N9 keep"))


class ResolveTests(GfTestCase):
    def test_each_kind_of_id(self):
        self.run_gf('notes add "a findable note" [some-tag]')
        self.run_gf('notes add "an archived note"')
        self.run_gf("notes demote N2")
        cases = {
            "resolve N1": "N1 a findable note",
            "resolve A2": "A2 an archived note",
            "resolve D/the-window-loop#presented-frames": "D/the-window-loop#presented-frames Presented frames",
            "resolve D/user/the-window-loop": "D/the-window-loop#the-window-loop The window loop",
            "resolve H/claude__paint-test-host#window-loop": "H/claude__paint-test-host#window-loop Window loop",
            "resolve M/use-the-m4": "M/use-the-m4 compile on the M4 workstation",
            "resolve T/abcdef12.1": "T/abcdef12.1 the owner asks about the zebracrossing",
            "resolve C/repo/include/help_index.hpp:1": "C/repo/include/help_index.hpp:1",
            "resolve [some-tag]": "N1 a findable note",
            "resolve include/help_index.hpp:4": ">     void search(int limit);",
            "resolve gui_forms::HelpIndex::search": "gui_forms::HelpIndex::search  function  repo/include/help_index.hpp:4",
            "resolve HelpIndex": "gui_forms::HelpIndex  class",
            f"resolve {self.fixture.commit[:10]}": "the fixture commit",
            'resolve "the compositor releases"': "D/the-window-loop#presented-frames",
        }
        for line, expected in cases.items():
            with self.subTest(line):
                self.assertIn(expected, self.run_gf(line))
        misses = {"resolve N99": "no record N99", "resolve D/nothing": "no record D/nothing",
                  "resolve [no-such-tag]": "no record holds [no-such-tag]",
                  "resolve include/help_index.hpp:99": "has 6 lines",
                  "resolve deadbeef00": "no commit or record deadbeef00",
                  'resolve "releases the compositor"': "no record holds the exact text"}
        for line, expected in misses.items():
            with self.subTest(line):
                self.assertIn(expected, self.run_gf(line))

    def test_retrieve_whole_and_by_filters(self):
        whole = self.run_gf("retrieve D/user/the-window-loop")
        self.assertIn("D/the-window-loop#reversed", whole)
        self.assertIn("Only much later is a frame shown.", whole)
        self.run_gf('notes add "december note"')
        self.assertEqual(self.ids(self.run_gf("retrieve notes from:26-12-01")), ["N1"])
        self.assertIn("no record matches", self.run_gf("retrieve notes to:2020-01-01"))


class ReportTests(GfTestCase):
    """enroll: a Markdown report read in place, by section, in the reports tier."""

    def report(self, name: str, text: str) -> Path:
        return write(self.fixture.root / "studies" / name, text)

    def test_an_enrolled_report_is_searched_by_section_and_outlives_a_rebuild(self):
        path = self.report("STUDY-tides.md", "# Tides\n\nA study.\n\n## Neap\n\nThe neap tide is the weakest.\n")
        control = self.report("STUDY-currents.md", "# Currents\n\nThe neap current is unenrolled.\n")
        self.assertIn("no record holds", self.run_gf("search neap"))  # nothing is a report before it is enrolled
        answer = self.run_gf(f"enroll {path} [tides] from study-agent")
        self.assertTrue(answer.startswith(f"enrolled R/STUDY-tides: 2 sections from {path}"), answer)
        found = self.ids(self.run_gf("search neap"))
        self.assertIn("R/STUDY-tides#neap", found)
        self.assertNotIn("R/STUDY-currents", " ".join(found))  # control: a file beside it, never enrolled
        self.assertEqual(self.ids(self.run_gf("search neap in:reports")), ["R/STUDY-tides#neap"])
        self.assertEqual(self.ids(self.run_gf("search neap in:docs")), [])  # control: another tier
        shown = self.run_gf("search neap tide")
        self.assertIn("from study-agent · STUDY-tides.md:5 · [tides]", shown)
        self.assertIn("R/STUDY-tides#neap", self.ids(self.run_gf("search tag:tides")))
        self.assertIn("The neap tide is the weakest.", self.run_gf("retrieve R/STUDY-tides"))
        self.run_gf("index rebuild")  # the enrolment list lives beside the notes, not in the index
        self.assertIn("R/STUDY-tides#neap", self.ids(self.run_gf("search neap")))
        self.assertTrue((self.fixture.root / "notes/reports.jsonl").is_file())
        self.assertFalse(any((self.fixture.root / "cache").rglob("STUDY-tides.md")))  # read in place, not copied
        del control

    def test_enrolling_again_after_an_edit_finds_the_new_text(self):
        path = self.report("DESIGN-sails.md", "# Sails\n\n## Rig\n\nA gaff rig.\n")
        self.run_gf(f"enroll {path}")
        path.write_text("# Sails\n\n## Rig\n\nA lateen rig.\n\n## Reefing\n\nTwo reef points.\n")
        answer = self.run_gf(f"enroll {path} [sails]")
        self.assertTrue(answer.startswith(f"updated R/DESIGN-sails: 3 sections from {path} · [sails]"), answer)
        self.assertIn("R/DESIGN-sails#rig", self.ids(self.run_gf("search lateen")))
        self.assertIn("R/DESIGN-sails#reefing", self.ids(self.run_gf("search tag:sails")))
        self.assertIn("no record holds", self.run_gf("search gaff"))  # control: the old text is gone
        log = (self.fixture.root / "notes/reports.jsonl").read_text().splitlines()
        self.assertEqual(len(log), 2)  # two enrolments, one report
        self.assertEqual(self.run_gf("index").count("reports: 3 records from 1 files"), 1)

    def test_a_bad_path_fails_with_its_fix(self):
        missing = self.fixture.root / "studies/STUDY-absent.md"
        answer = self.run_gf(f"enroll {missing}")
        self.assertTrue(answer.startswith(f"error: no file at {missing}: give the report's own path"), answer)
        text = self.report("notes.txt", "# Not Markdown\n\nplain text\n")
        answer = self.run_gf(f"enroll {text}")
        self.assertTrue(answer.startswith(f"error: {text} is not Markdown: enroll takes a .md report"), answer)
        self.assertIn("error: enroll <path to a .md report>", self.run_gf("enroll"))
        self.assertFalse((self.fixture.root / "notes/reports.jsonl").exists())  # nothing was enrolled
        good = self.report("STUDY-ok.md", "# Fine\n\nA report.\n")  # control: a good path enrols
        self.assertTrue(self.run_gf(f"enroll {good}").startswith("enrolled R/STUDY-ok: 1 section from"))


class EditTests(GfTestCase):
    def setUp(self):
        super().setUp()
        self.path = write(self.fixture.root / "work/file.txt", b"one two one\r\nthree\n\xff bytes\n")

    def test_replace_unique_is_one_step(self):
        answer = self.run_gf(f'edit replace {self.path} "three" "THREE"')
        self.assertTrue(answer.startswith("replaced at @13 line 2 · rev 2"), answer)
        self.assertEqual(self.path.read_bytes(), b"one two one\r\nthree\n\xff bytes\n")  # not saved yet
        self.assertTrue(self.run_gf("edit save").startswith("saved"))
        self.assertEqual(self.path.read_bytes(), b"one two one\r\nTHREE\n\xff bytes\n")  # CRLF and 0xFF kept

    def test_ambiguous_replace_answers_tokens_and_stale_ones_are_refused(self):
        answer = self.run_gf(f'edit replace {self.path} "one" "1"')
        tokens = re.findall(r"^(\d+\.\d+)  @", answer, re.MULTILINE)
        self.assertEqual(len(tokens), 2, answer)
        self.assertTrue(self.run_gf(f"edit commit {tokens[1]}").startswith("replaced at @8"))
        self.assertIn("error: stale token", self.run_gf(f"edit commit {tokens[0]}"))
        self.assertIn("error: stale revision 1", self.run_gf(f'edit replace {self.path} "two" "2" rev:1'))
        self.assertTrue(self.run_gf(f'edit replace {self.path} "two" "2" rev:2').startswith("replaced"))
        self.run_gf("edit save")
        self.assertEqual(self.path.read_bytes(), b"one 2 1\r\nthree\n\xff bytes\n")

    def test_save_as_never_overwrites_and_save_checks_the_disk(self):
        other = write(self.fixture.root / "work/other.txt", "keep me")
        self.run_gf(f'edit replace {self.path} "three" "3"')
        self.assertIn("error:", self.run_gf(f"edit save {other}"))
        self.assertEqual(other.read_text(), "keep me")
        fresh = self.fixture.root / "work/new.txt"
        self.assertTrue(self.run_gf(f"edit save {fresh}").startswith("saved"))  # control: a new name is written
        self.assertIn(b"\r\n3\n", fresh.read_bytes())
        self.run_gf(f'edit replace {fresh} "3" "4"')
        fresh.write_text("changed behind the session")
        self.assertIn("changed on disk since it was opened", self.run_gf("edit save"))

    def test_csv_cells_and_exact_calc(self):
        sheet = write(self.fixture.root / "work/sheet.csv", b'a,b\r\n1,2.5\r\n"x,y",=A2+B2\r\n')
        self.run_gf(f"edit open {sheet}")
        self.assertEqual(self.run_gf("csv get A3"), "A3 = x,y")
        self.assertEqual(self.run_gf("csv calc SUM(A2:B2)*2"), "= 7\ncells: A2 B2")
        self.assertEqual(self.run_gf("csv calc B3"), "= 3.5\ncells: B3 A2 B2")
        self.assertIn("not an exact decimal", self.run_gf("csv calc 10/3"))
        self.assertEqual(self.run_gf("csv calc ROUND(10/3,2)"), "= 3.33\ncells: (none)")
        self.assertIn("cell A3 holds", self.run_gf("csv calc A3+1"))
        self.run_gf('csv set B2 "a, b"')
        self.run_gf("edit save")
        self.assertEqual(sheet.read_bytes(), b'a,b\r\n1,"a, b"\r\n"x,y",=A2+B2\r\n')


class ServerTests(unittest.TestCase):
    def test_initialize_list_and_call_over_a_pipe(self):
        with tempfile.TemporaryDirectory() as folder:
            fixture = Fixture(Path(folder))
            messages = [
                {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}},
                {"jsonrpc": "2.0", "method": "notifications/initialized"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                 "params": {"name": "cli", "arguments": {"command": "search compositor in:desk"}}},
                {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "other", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 5, "method": "no/such"},
                {"jsonrpc": "2.0", "id": 6, "method": "skills/list"},
                {"jsonrpc": "2.0", "id": 7, "method": "resources/read",
                 "params": {"uri": "skill://gf/gf-knowledge/tasks/promote-notes.md"}},
            ]
            environment = dict(os.environ, GF_CONFIG=str(fixture.config_path))
            result = subprocess.run([sys.executable, "-B", str(HERE / "server.py")], input="".join(
                json.dumps(m) + "\n" for m in messages), capture_output=True, text=True, env=environment, timeout=60)
            replies = {reply["id"]: reply for reply in map(json.loads, result.stdout.splitlines())}
        self.assertEqual(sorted(replies), [1, 2, 3, 4, 5, 6, 7])  # the notification has no reply
        init = replies[1]["result"]
        self.assertEqual(init["serverInfo"]["name"], "gf")
        self.assertLess(len(init["instructions"]), 4096)
        tools = replies[2]["result"]["tools"]
        self.assertEqual([tool["name"] for tool in tools], ["cli"])
        self.assertEqual(tools[0]["inputSchema"]["required"], ["command"])
        self.assertEqual(len(tools[0]["description"].splitlines()), 2)
        self.assertTrue(tools[0]["description"].startswith("Search and look up"))
        call = replies[3]["result"]
        self.assertFalse(call["isError"])
        self.assertTrue(call["content"][0]["text"].startswith("H/claude__paint-test-host#window-loop"))
        self.assertEqual(replies[4]["error"]["code"], -32602)
        self.assertEqual(replies[5]["error"]["code"], -32601)
        entry = replies[6]["result"]["skills"][0]
        self.assertEqual(entry["uri"], "skill://gf/gf-knowledge/SKILL.md")
        self.assertTrue(all(r["digest"].startswith("sha256:") for r in entry["resources"]))
        self.assertIn("notes promote", replies[7]["result"]["contents"][0]["text"])


if __name__ == "__main__":
    unittest.main()
