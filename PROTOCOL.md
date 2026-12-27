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
| `G` | line(2) count(1) | send me these lines |
| `S` | | save |

## Server to client

`length(2) type(1) seq(2) payload` where length counts everything after itself. seq is how many frames after `H` the server has handled, modulo 65536.

| Type | Payload | |
|---|---|---|
| `o` | lines(2) unsaved(1) tabs(1) name | the file is open |
| `x` | text | refused |
| `t` | line(2) cut(1) n(1) text(n) colors | a line |
| `c` | line(2) colors | new colors for a line |
| `m` | unsaved(1) text | show this in the status bar |
| `i` | branch 0 language | for the status bar: sent on opening and when the branch changes. The branch ends in `*` with uncommitted changes and is empty without git |
| `a` | | nothing but seq |

colors are one byte per run; class in the top 3 bits, length minus 1 in the rest. Whatever the runs do not cover is plain text. The classes are text, keyword, string, comment, number, preprocessor, function, type.

## Staying in sync

The client applies an edit to its own lines first, then queues the frame, and sends the queue in batches: one batch of at most 512 bytes in flight, the next when the server has confirmed it. Typing during a slow round trip gathers into one `R` frame.

So a message from the server can be about a file that is some edits behind. The client drops confirmed frames from its queue; what is left is exactly what the server hadn't seen. It walks those frames to move the message's line number past their splits and joins. If one of them changed the line itself, it ignores the
message as the server will send that line's colors again once it handles the edit.

The client holds up to 200 lines around the cursor and asks for more as it moves. The server remembers which lines it sent and what colors they had and sends only the differences.
