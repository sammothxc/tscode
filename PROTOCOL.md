# PROTOCOL

One TCP connection on port 8088. Numbers are little-endian. Lines and columns count from 0; text is bytes in whatever encoding the file has.

## Client to server

`length(1) type(1) arguments` where length counts the whole frame.

| Type | Arguments | |
|---|---|---|
| `H` | version(1) code 0 path | first frame; answered by `o` or `x` |
| `R` | line(2) column(1) deleted(1) text | replace text within a line |
| `N` | line(2) column(1) | split a line |
| `J` | line(2) | join the next line to this one |
| `Y` | what(1) span | 0 copies, 1 cuts, 2 deletes. A span is line(2) column(1) line(2) column(1), up to but not including the second place; column 255 is the end of the line |
| `V` | span | paste in place of it |
| `Z` | redo(1) | undo, or redo with 1 |
| `C` | first(2) last(2) line(2) column(1) | turn these lines into comments or back; then the cursor |
| `F` | all(1) line(2) column(1) rows(1) text | search this file, or all with 1, starting from the cursor; there is room for so many rows |
| `M` | row(2) | send me the matches from this row on, and again when they change |
| `W` | all(1) row(2) text | replace the match in this row, or all with 1, by the text |
| `I` | row(2) | send me the git panel from this row on, and again when it changes; 65535: no more |
| `X` | what(1) and maybe id(2) or text | git: 1 stage this row or take it back, 2 discard it, 3 commit with this message, 4 push, 5 pull, 6 list the branches in the panel, 7 switch to this one, 8 back from the branches, 9 followed by a whole 1, 3, 5 or 7: do that, but save unsaved edits first |
| `Q` | answered(1) text | the answer to `w`; 0 to cancel |
| `G` | line(2) count(1) | send me these lines |
| `S` | | save |
| `P` | 0 on(1) | auto save, 0 or 1; off until the client says. The first byte is for settings to come |
| `B` | id(2) | like `E`, to come back to a file that has a tab: if the PC has another version by now, that is asked, not loaded |
| `A` | overwrite(1) | the answer to `q`: 1 to save over the PC's version, 0 to load it, answered by `o` |
| `T` | rows(1) | show the terminal, this many rows of 80 columns, starting a shell if there is none; 0 hides it |
| `K` | special(1) character(1) | a key for the terminal: a character (code page 437) with special 0, or special 1 to 21 for up, down, left, right, home, end, page up, page down, insert, F1 to F12 |
| `U` | | the terminal's last `u` is on screen; ready for more |
| `L` | row(2) | send me the file list from this row on, and again when it changes |
| `E` | id(2) | enter this row of the list: open the file, answered by `o` or `m`, or open or close the folder |

## Server to client

`length(2) type(1) seq(2) payload` where length counts everything after itself. seq is how many frames after `H` the server has handled, modulo 65536.

| Type | Payload | |
|---|---|---|
| `o` | lines(2) state(1) tabs(1) id(2) name | the file is open; state is 1 for unsaved edits, 2 for a file's changes, which are read only and have classes of their own: added, removed, where; tabs is 1 if it is indented with them |
| `x` | text | refused |
| `t` | line(2) cut(1) n(1) text(n) colors | a line |
| `e` | first(2) gone(2) new(2) line(2) column(1) unsaved(1) | so many lines from first on were replaced by so many new ones; the cursor goes to line and column |
| `f` | rows(2) first(2) matches(2) go(2), then for up to 22 rows: id(2) line(2) column(1) n(1) text(n) | the matches; go is the row to go to, or 65535. Line 65535 is the name of the file that the next rows are in |
| `g` | flags(1) button(1) count(2) rows(2) first(2), then for up to 22 rows: id(2) kind(1) mark(1) n(1) text(n) | the git panel. The button is for: 0 nothing, 1 commit, 2 commit all, 3 push, 4 pull, 5 wait. Kinds: 0 heading, 1 staged, 2 changed, 3 branch. Flags are sent once: 1 if the commit message has been used, 2 for another list, to be shown from its top. `E` with the id of a staged or changed file opens its changes |
| `v` | what(1) row(2) id(2) text 0 text | this `X` (1, 3, 5 or 7, with its row or 0) was not done, as the file with this id has unsaved edits. The texts say so and why it matters. `X` 9 saves and does it, `E` or `B` goes there |
| `w` | kind(1) question | git asks for something: 1, or 2 if it is not to be shown. 0: never mind |
| `c` | line(2) colors | new colors for a line |
| `m` | text | show this in the status bar |
| `d` | id(2) | this file has been saved, also when it is not the one open now |
| `i` | branch 0 language | for the status bar: sent on opening and when the branch changes. The branch ends in `*` with uncommitted changes and is empty without git |
| `q` | id(2) | the PC has another version of this file, the open one: which is to stay? Asked once for each version, and again on `S` |
| `s` | row(1), then runs of attribute(1) n(1) characters(n) | a row of the terminal, in the PC screen's own attributes and code page; what the runs do not cover is blank |
| `u` | running(1) row(1) column(1) | the terminal's rows are all sent and its cursor is here; running is 0 when there is no shell (any more) |
| `l` | rows(2) first(2), then for up to 22 rows: id(2) flags(1) mark(1) n(1) name(n) | the file list; rows counts all of it |
| `a` | | nothing but seq |

In the file list, flags are the depth in the low 3 bits, then 8 for a folder and 16 for one showing its files. mark is git's letter for the change, 254 for unsaved edits, or a space. An id means the same path for the whole connection, so a row chosen while the list is changing is still the right one.

colors are one byte per run; class in the top 3 bits, length minus 1 in the rest. Whatever the runs do not cover is plain text. The classes are text, keyword, string, comment, number, preprocessor, function, type.

## Staying in sync

The client applies an edit to its own lines first, then queues the frame, and sends the queue in batches: one batch of at most 512 bytes in flight, the next when the server has confirmed it. Typing during a slow round trip gathers into one `R` frame.

So a message from the server can be about a file that is some edits behind. The client drops confirmed frames from its queue; what is left is exactly what the server hadn't seen. It walks those frames to move the message's line number past their splits and joins. If one of them changed the line itself, it ignores the
message as the server will send that line's colors again once it handles the edit.

Opening another file goes through the same queue, after any edits to the old one. The client then queues nothing, and holds back what is typed, until the server has confirmed the `E`. By then either `o` has come or the file could not be opened, so no line number can be taken for one in the wrong file.

Edits that need more of the file than the client has (`Y`, `V`, `Z`, `C`, `F` and `W`) and `X` 2 wait in the same way: the server answers with `e`, `f` or `m` before it confirms anything later, so the line numbers in them need no moving.

Tabs are the client's own business: it keeps an id and a cursor position for each, and sends `B` to come back to one. The server keeps every file opened, with its unsaved edits, closed or not.

The server works out the terminal's screen and sends the rows that changed, then nothing more about it until the client answers with `U`. However much a program prints, the client only gets as many screens as it can draw.

The client holds up to 200 lines around the cursor and asks for more as it moves. The server remembers which lines it sent and what colors they had and sends only the differences.
