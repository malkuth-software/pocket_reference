# Demote a memory entry

A memory entry that no longer needs to be in front of every session becomes a
note: it is still found by search, but no longer loaded.

1. `retrieve M/<slug>` to read it.
2. `notes demote M/<slug>`: the entry becomes a note (its text, title and links
   as tags), its file moves beside the notes log (demoted-memory/), and its line
   leaves MEMORY.md.
3. A note that is no longer needed at all goes one tier further:
   `notes demote N<number>` puts it in the archive as A<number>.
