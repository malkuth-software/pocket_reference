# Record a finding

1. Search first, so the finding is not already a note or a page:
   `search <the finding's words> in:notes,docs`.
2. Add it, one claim, with its source and what it holds for:
   `notes add "<a few sentences>" title <short title> from <job, commit, file:line, page or report <session>> scope <commit, branch or platform> [tag] upgrade`
3. If it contradicts an earlier note, name that note in the text ("N12 said …;
   on this commit it no longer holds").
4. The answer is the note's id; quote it where the finding is used.
