---
name: gf-knowledge
description: Search and record project knowledge with gf (docs, reports, desk, memory, notes, past talk, code); the tiers, the two moves, enrolling a report and how to write a note.
---
# gf: the project's knowledge, one line at a time

gf is one MCP tool, `cli` (`mcp__gf__cli`), under the server name `gf`. Here it
is served by `server.py`, a Python stdio prototype of the tools a GUI.Forms
program will serve. It takes one line of nested verbs and answers plain text.
`explain` lists the grammar; [tools.md](tools.md) holds it here.

gf augments Claude's memory; rulings and working facts stay in memory. Its
main use is looking up the documentation and the reports agents wrote.

## What it holds

| Tier | Ids | What |
|---|---|---|
| docs | `D/<page>#<section>` | the documentation pages, by section; a section's id comes from its heading |
| reports | `R/<stem>#<section>` | enrolled reports (research, studies, designs), read in place, by section |
| desk | `H/<file>#<section>` | a project desk: README, decisions, hand-ins, handoffs |
| memory | `M/<slug>` | Claude's memory entries |
| notes | `N<number>` | short findings, each with its source, scope and tags |
| archive | `A<number>` | demoted notes; a demoted note keeps its number |
| talk | `T/<session>.<n>` | the user's and the assistant's own words in past sessions; no tool output |
| code | `C/<repo>/<path>:<line>` | the configured checkouts, and their C++ declarations |

## When to search it first

Search gf before reading files when the question is what was decided, found,
measured or written down: a ruling, a past result, why something is the way it
is, which page covers a topic, what a peer reported. One search is one call and
answers a few ranked paragraphs with ids:

    mcp__gf__cli("search [\"window manager\";\"frame shown\"] distance 250")
    mcp__gf__cli("search tag:<tag> in:notes,docs")
    mcp__gf__cli("retrieve D/<page>")
    mcp__gf__cli("resolve <namespace>::<Class>")

Read files directly when you already know the file and need its current text.

## The shape of a result

    N12 <title>                                                        note · 83%
    <the note's first lines> …
    from job <id> · scope <scope> · [<tag>] · upgrade

Line one is the id, the title, the kind and the match. The match % is how well
the text matches the query against the best hit; it says nothing of whether the
record is true or current. Then the content, then where it came from, what it
holds for, its tags and its mark. A message that forked sessions carry in
copies is one result; its last line names the sessions (`in <session>, <session>, +5`).

## Three tiers and the only two moves

    claude memory  --demote-->  notes  --demote-->  archive
                                  |
                                  +--promote-->  pages (docs)

- **demote** moves one tier down: a memory entry into notes, a note into the
  archive. Nothing else demotes.
- **promote** is one way: it records that the named notes became a page. The
  page is written by hand first; promote only records it. Afterwards the notes'
  ids and tags resolve to the page.

## Enrolling a report

A research or study agent enrols its report with one call when it finishes:

    mcp__gf__cli("enroll ~/<folder>/STUDY-<topic>.md [<tag>] from <session>")

The answer is the report's id and its section count. The file stays where it
is and is reindexed when it changes; enrolling the same path again updates its
tags and source. `in:reports` searches only reports; every search includes them.

## Writing a note

- One claim per note: a few sentences.
- Name the source with `from`: a job, a commit, a file and line, a page, a
  memory entry, the owner's words, a peer's report. A peer session's report says
  so (`from report <session>`): it is what they said, not what was checked.
- Say what it applies to with `scope`: a result on one commit, branch or
  platform says which.
- If it contradicts an earlier note, say so in the later note, naming the
  earlier one's id.
- Mark it `keep` (stays a note) or `upgrade` (should become a page later).

Tasks: [record a finding](tasks/record-a-finding.md),
[promote notes into a page](tasks/promote-notes.md),
[demote a memory entry](tasks/demote-memory.md).
