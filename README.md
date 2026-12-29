# tscode - Text Studio Code

A code editor for [ELKS](https://github.com/ghaerr/elks) acting as a companion to a modern PC doing the heavy lifting.

`tscode` runs on the 8088. It draws the screen and applies every edit itself, at once. `tscode-server` runs on the PC, holds the files and works out the syntax colors, which arrive a moment later. That way, typing doesn't wait on the network.

This is an early version. Be aware that things may crash or not work as expected.

> [!WARNING]
> The server gives whoever connects a shell on your PC. Anyone who has the pairing code can run any command as you, and read, change or delete any of your files, not just the project's. The code and everything else is sent unencrypted, so anyone who can watch your network can pick it up. Use it only on a network you trust, never over the internet. If you do not want the terminal, start the server with `--no-terminal`: then it runs no commands for the client, only shows what git says, and opens only files inside the project folder.

## Roadmap

- Local file editing (`-l` <file>)
- Code split view
- Compile-on-PC then run-on-local functionality
- Custom themes
- Man page (lightweight usage only) and F1 Help Guide (in depth)

## Installing

On the PC, download `tscode-server` from the [releases](https://github.com/sammothxc/tscode/releases):

- `tscode-server-linux-x86_64` or `tscode-server-linux-arm64`: needs nothing else. For 64-bit Linux with glibc 2.31 or later (Debian 11, Ubuntu 20.04)
- `tscode-server.pyz`: the same, much smaller, but needs Python 3

Rename it to `tscode-server` if you like, and make it executable with `chmod +x`. Or run `tscode-server` from a copy of this repository. The git panel needs git 2.33 or later.

On the ELKS machine, with networking started:

    ept install tscode


## Use

On the PC, in the project folder:

    /path/to/tscode-server

On the ELKS machine, with networking started:

    tscode <pc> src/main.c

and type the pairing code the PC printed. `tscode -m` starts with shades instead of colors, for one-color screens; on an MDA screen it picks its mono theme itself.

| Key | |
|---|---|
| F1 | Help |
| F2 | Settings |
| F3, F4 | Previous, next tab |
| Alt-F, E, V, R | Menus: arrows move, Enter chooses, Esc closes; or press an item's highlighted letter |
| Alt-B | Go to the file list, showing it if hidden; from the list, hide it |
| Alt-C | Go to the terminal, showing it if hidden; from the terminal, hide it |
| Alt-G | Git panel, in the file list's place; from the panel, close it |
| Alt-T | Back to the text, leaving the panels open |
| Alt-S | Select: then move with any key, Esc stops |
| Ctrl-F | Search panel, in the file list's place; from the panel, close it |
| Ctrl-A | Select everything |
| Ctrl-C, Ctrl-X, Ctrl-V | Copy, cut, paste |
| Ctrl-Z, Ctrl-Y | Undo, redo |
| Ctrl-/ | Turn the line or the selected lines into comments, or back |
| Ctrl-G | Go to a line |
| Ctrl-S | Save on the PC, without waiting for auto save |
| Ctrl-T | New tab, choose a file for it in the list |
| Ctrl-W | Close the tab |
| Ctrl-Q | Quit |

The bottom line shows the project's git branch (`*`: uncommitted changes), messages, the cursor position and the language.

Auto save writes the file about a second after you stop typing. If the open file changes on the PC, by a command in the terminal for example, you are asked whether to discard your version or overwrite the PC's; until you choose, nothing is saved. If it was deleted there, auto save leaves it at that and says so; Ctrl-S restores it. Turn it off in the settings (F2), where you can also choose the theme and hide the line numbers. Settings are kept in `~/.tscode` on the ELKS machine, so they are the same whichever PC you connect to.

In the file list, Enter opens a file, or opens and closes a folder; Left and Right do that for folders too, and Esc goes back to the text. The letter after a name is git's (`M` changed, `A` added, `?` not tracked) and a square means unsaved edits. A file opens in a new tab, or in the current one if that is empty; if it already has a tab, that one is shown. Each tab, up to 10, remembers where you were. You can switch or close tabs without saving first.

The search panel looks in the open file or, with "All files" on, in the whole project: with unsaved edits, and without what git ignores. Capitals make no difference. Type, press Enter, and the arrows go through the matches; Enter goes to one, Esc goes back to the text and leaves the panel open. With "Replace" on, R replaces the match you are on and goes to the next, and "Replace all" does the lot. In files you have not opened, the change is saved at once, but opening one and pressing Ctrl-Z still takes it back.

Typing over a selection replaces it. What you copy or cut is kept by the server, so it can go into another file, but it is not the PC's own clipboard. Undo goes back up to 1000 steps in each file, for as long as the server runs, and starts afresh if you load the PC's version of a file. ELKS sends the same codes for Ctrl with an arrow or movement key as for some letters: Ctrl-Right pastes, Ctrl-Left is Ctrl-T, Ctrl-Home is Ctrl-W and Ctrl-End is Ctrl-Q.

The git panel shows what changed since the last commit. Space on a file stages it or takes it back, or all of them on a heading; Enter shows its changes in a tab; Backspace discards them, or deletes a new file, after asking; do not count on undoing that. With unsaved edits, staging, committing, pulling and switching ask whether to save them first or go to the file. Files with a merge conflict have to be settled and staged one by one before you can commit. Type a message and press the button to commit: what is staged, or everything if nothing is. When all is committed the button pushes, and when all is pushed it pulls. "More..." has push, pull and switching to another branch. For the rest, such as merging, use the terminal. If the PC does not know your login, git's question comes up on the bottom line. **What you type there, passwords too, crosses your network unencrypted**: better to log in once on the PC with a credential helper or an ssh agent, so it need not ask.

The terminal is a shell on the PC, in the project folder. While you are in it every key without Alt goes to the program, so Ctrl-C, Ctrl-W, Esc and the function keys do what they do there. It goes on running while the panel is hidden or the connection is down; `exit` ends it. There is no scrolling back: use `less` for long output.

Edits not yet saved stay in the server so you can quit, reboot, or lose the connection and carry on. If the server is stopped it puts them beside the file, as `<file>.unsaved`.

## Security

The code keeps other people on your network out but nothing is encrypted, the code included. See the warning at the top about the terminal. The editor itself opens only files inside the project folder. After ten wrong codes in a row the server refuses everyone until it is restarted.

## Limits

- 80x25 text screens, on the machine's own console (tty1 to tty3)
- lines over 250 characters are shown cut short and cannot be edited
- 32000 lines max

## Build

    make            # needs ia16-elf-gcc with the ELKS libc
    make test       # server rules, then random editing sessions
    make dist/tscode-server.pyz     # the server as one file, for Python
    make dist/tscode-server         # the same as a program; needs pyinstaller
    ./run-demo.sh   # try it in QEMU; needs TOPDIR, see the script

[PROTOCOL.md](PROTOCOL.md) explains how the two halves stay in sync.

## License

MIT, see [LICENSE](LICENSE).
