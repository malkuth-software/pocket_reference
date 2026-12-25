# gf's grammar

One tool, `cli`, with one string argument, `command`. Every command takes `more`
(more results, more detail) and `full` (everything, written to a file whose path
is the answer).

## Reading

| Command | Does |
|---|---|
| `search <words>` | Every word must match (a plural and a near spelling count); up to 8 results, by the 1/e cut-off |
| `search "a phrase"` / `search ["a";"b"] distance <n>` | Each phrase word after word; with distance, all within n characters of each other |
| `search /regex/` or `/regex/i` | A regular expression over the records' text |
| filters | `in:docs,reports,notes,talk,code,desk,archive,memory` `by:owner\|agent` `from:` `to:` (YY-MM-DD, YYYY-MM-DD, YYYY-MM, today, `<n>d`) `tag:<slug>` or `[slug]` `scope:<text>` `kind:<kind>` |
| `retrieve <ids>` | The records whole; `D/<page>` is the whole page |
| `retrieve <tier> <filters>` | Records without words, oldest first: `retrieve notes from:26-12-01` |
| `resolve <id \| path:line \| symbol \| [tag] \| git hash \| "exact text">` | Exact lookup, no ranking |
| `roadmap` | The roadmap pages, then the open upgrade notes, oldest first |
| `notes upgrades [by:owner\|agent]` | Notes marked upgrade, oldest first |
| `index [rebuild]` | What the index holds; rebuild starts it over |
| `explain [command]` | The grammar, two lines per form |

## Writing notes

| Command | Does |
|---|---|
| `notes add "<text>" [title <words>] [from <source>] [scope <what>] [tags] [keep\|upgrade]` | Adds a note; answers its id |
| `notes mark <ids> keep\|upgrade` | Marks notes |
| `notes promote <note ids> <page id>` | The notes became that page; they are gone as notes |
| `notes demote <note ids \| M/<slug>>` | One tier down |

`note`, `mark`, `upgrades`, `promote` and `demote` also work without `notes`.

## Enrolling a report

| Command | Does |
|---|---|
| `enroll <path> [tags] [from <session or role>]` | A Markdown report becomes a source (`R/<stem>#<section>`), read in place and reindexed when it changes; answers its id and section count. The same path again updates it |

## Editing (exact text)

| Command | Does |
|---|---|
| `edit open <path>` | Opens a document; answers its revision and the first page |
| `edit page <offset> [budget]` | A bounded read, 1 to 65,536 bytes |
| `edit find "<text>"` | Up to 100 matches with context |
| `edit replace <path> "<old>" "<new>" [rev:<n>]` | One step when the old text matches once; otherwise the candidates, each with a token |
| `edit commit <token>` | Applies one candidate; a stale token or revision is refused |
| `edit undo` / `edit redo` / `edit info` / `edit discard` | As named; undo goes back to the last save |
| `edit save [<new path>]` | Saves, checking the file on disk is the one opened; a new path is created, never replaced |
| `csv get <A1>` / `csv set <A1> <text>` / `csv calc <expr>` | Fields of an open .csv; calc is exact, ROUND says how to round |

Quoted arguments and shown file text escape alike: `\\` `\n` `\r` `\t` `\"`
`\xHH` (one byte) `\uHHHH`. Files of 16 MiB or more open read-only.
