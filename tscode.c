/*
 * tscode - Text Studio Code: a code editor for ELKS with heavy lifting done
 *          on a PC.
 *
 * This half draws the screen and applies every edit itself, at once. The PC
 * (tscode-server) holds the files and sends back colors when it has them.
 *
 *   tscode [-m] <pc>[:port] <file> [<code>]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <signal.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "core.h"

#define VERSION  6
#define PORT     8088
#define COLS     80
#define ROWS     25
#define TOP      2              /* first text row, under the tabs */
#define TERMROWS 8              /* of the terminal, without its heading */
#define BOTTOM   (ROWS - 1 - termh)     /* the terminal's heading, or the status bar */
#define TEXTROWS (BOTTOM - TOP)
#define GUTTER   6
#define TEXTCOLS (COLS - GUTTER - panel)
#define PANEL    22             /* width of the file list with its border */
#define FTOP     2              /* its first row, under the heading */
#define FROWS    (BOTTOM - FTOP)
#define FMAX     (ROWS - 1 - FTOP)
#define TABW     4

#define MK_FP(s, o) ((void __far *)((unsigned long)(s) << 16 | (unsigned)(o)))
#define BIOS(o)     (*(volatile unsigned char __far *)MK_FP(0x40, o))

enum { K_UP = 256, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_INS,
       K_F1, K_F2, K_F3, K_F4, K_F12 = K_F1 + 11 };
#define CTRL(c) ((c) & 31)
#define ALT(c)  (512 + (c))
#define ESC     27

/* ---- themes: attributes for the 8 color classes, then the frame ---- */
enum { S_BAR = 8, S_SEL, S_NUM, S_CURNUM, S_STATUS, S_BOX, S_HOT, S_COUNT };
static const unsigned char themes[3][S_COUNT] = {
    /* text key  str  com  num  pre  func type  bar  sel   num  cur  stat box  hot */
    { 0x07,0x09,0x06,0x02,0x0A,0x0D,0x0E,0x0B, 0x70,0x0F,0x08,0x0F,0x1F,0x30, 0x74 },   /* color */
    { 0x07,0x0F,0x07,0x08,0x07,0x0F,0x07,0x0F, 0x70,0x0F,0x08,0x0F,0x70,0x70, 0x7F },   /* shades */
    { 0x07,0x0F,0x07,0x07,0x07,0x0F,0x07,0x01, 0x70,0x0F,0x07,0x0F,0x70,0x70, 0x78 },   /* MDA: 1 is underlined */
};
static const char *const theme_names[3] = { "Color", "Shades", "Mono" };
static const unsigned char *th;
static int theme;

static unsigned __far *video;
static struct termios saved_tty;
static int sock = -1, online;
static char name[64], status[80];
static char branch[24], lang[12];       /* for the status bar, from the PC */
static int tabs, opened, help;
static int waiting;             /* asked for another file: nothing may be queued until it is here */
static int held[32], nheld;     /* keys typed meanwhile */

static unsigned cy, cx, want;   /* cursor line, column, column to return to */
static unsigned top, left;      /* first line and screen column shown */
static unsigned char stale[ROWS], fstale[ROWS];  /* rows to redraw: text, file list */
static int curx = -1, cury = -1;

/* ---- tabs: only the one on screen has its lines here, the rest are a name and a place ---- */
#define TABS 10
static struct tab {
    unsigned id;                /* the PC's number for the file, 0 in an empty tab */
    unsigned cy, cx, want, top, left;
    unsigned char dirty;
    char name[21];
} tab[TABS];
static int ntabs = 1, cur;
static int reloading;           /* waiting for the same file again */
static int prev = -1;           /* while waiting: the tab still on screen, -1 if it was closed */
static int blank = 1;           /* no file on screen */
static unsigned loaded;         /* the file the queued edits are for */
static unsigned char inbuf[1024];
static unsigned inlen;

/* ---- file list: the PC keeps the tree, this is the part on screen ---- */
#define FD_DEPTH 7
#define FD_DIR   8
#define FD_OPEN  16             /* a folder showing its files */
static struct { unsigned id; unsigned char flags, mark; char name[21]; } files[FMAX];
static unsigned ftop, fsel, ftotal;
static int panel = PANEL;       /* its width, 0 when hidden */
static int infiles, fask;       /* keys go to the list; it needs asking for */

/* ---- terminal: the PC runs it and sends finished rows ---- */
static unsigned tscreen[TERMROWS][COLS];        /* attribute << 8 | character */
static unsigned char tstale[TERMROWS + 1];      /* the heading, then the rows */
static int termh;               /* the panel's height, 0 when hidden */
static int interm, tack;        /* keys go to it; the PC waits to hear that we have drawn it */
static int trow, tcol;          /* its cursor */

/* ---- menus: choosing an item is the same as pressing its key ---- */
#define MENUS    5
#define MENUW    20             /* width of an open menu */
#define MENUROWS 6              /* most items in one */
static const struct menu {
    const char *title;
    unsigned char x, n;         /* screen column, items */
    struct { const char *text; int key; char hot; } item[MENUROWS];  /* hot: the letter that picks it */
} menus[MENUS] = {
    { " File ",  0, 5, { { " New tab        ^T", CTRL('T'), 'N' }, { " Close tab      ^W", CTRL('W'), 'C' },
                      { " Save           ^S", CTRL('S'), 'S' }, { " Settings       F2", K_F2, 'e' },
                      { " Quit           ^Q", CTRL('Q'), 'Q' } } },
    { " Edit ",  6, 0 },
    { " View ", 12, 6, { { " File list   Alt-B", ALT('B'), 'F' }, { " Terminal    Alt-C", ALT('C'), 'T' },
                      { " Text        Alt-T", ALT('T'), 'x' }, { " Next tab       F4", K_F4, 'N' },
                      { " Previous tab   F3", K_F3, 'P' }, { " Help           F1", K_F1, 'H' } } },
    { " Git ",  18, 0 },
    { " Run ",  23, 0 },
};
#define MENUEND  28             /* the file name goes right of this */
static int menu = -1, sel;      /* open menu or -1, item in it */

/* ---- the file changed on the PC: which version stays? ---- */
static int asking;
static int choice;              /* 0 discard, 1 overwrite; -1 at first, so a stray Enter does nothing */
#define ASKROW   9
#define ASKCOL   14
#define ASKW     52

/* ---- settings: kept in ~/.tscode on this machine ---- */
static int autosave = 1;        /* the PC does it, and is told when we connect */
static int unkept;              /* changed since they were written */
static const char *const off_on[2] = { "off", "on" };
static const struct {
    const char *name, *key;
    const char *const *values;
    int count, *value;
} settings[] = {
    { "Auto save", "autosave", off_on, 2, &autosave },
    { "Theme", "theme", theme_names, 3, &theme },
};
enum { SET_AUTOSAVE, SET_THEME, SETTINGS };
static int setting = -1;        /* row chosen in the settings box, -1 when closed */
#define SETROW   9              /* screen row of the first one */
#define SETCOL   19
#define SETW     42

/* ---- screen ---- */

static void put_text(int row, int col, const char *s, int width, int attr)
{
    unsigned __far *v = video + row * COLS + col;
    unsigned a = (unsigned)attr << 8;
    while (width-- > 0) *v++ = a | (*s ? (unsigned char)*s++ : ' ');
}

void ui_lines(unsigned from, unsigned to)
{
    unsigned r;
    for (r = 0; r < TEXTROWS; r++)
        if (top + r >= from && top + r <= to) stale[TOP + r] = 1;
}

static void redraw_text(void) { memset(stale + TOP, 1, TEXTROWS); }
static void redraw_tabs(void) { stale[0] = stale[1] = 1; }
static void redraw_all(void) { memset(stale, 1, ROWS); memset(fstale, 1, ROWS); memset(tstale, 1, sizeof(tstale)); }

static void say(const char *s)
{
    strncpy(status, s, sizeof(status) - 1);
    stale[ROWS - 1] = 1;
}

static void number(char *out, unsigned n, int width)
{
    do { out[--width] = '0' + n % 10; n /= 10; } while (n && width);
    while (width) out[--width] = ' ';
}

/* screen column of character col */
static unsigned vcol(Line *w, unsigned col)
{
    unsigned i, x = 0;
    for (i = 0; i < col && i < w->n; i++)
        x += w->p[i] == '\t' ? TABW - x % TABW : 1;
    return x;
}

static unsigned col_at(Line *w, unsigned x)
{
    unsigned i, at = 0;
    for (i = 0; i < w->n; i++) {
        at += w->p[i] == '\t' ? TABW - at % TABW : 1;
        if (at > x) break;
    }
    return i;
}

static void draw_line(int row)
{
    unsigned l = top + row - TOP, x = 0, i, end = left + TEXTCOLS;
    unsigned __far *v = video + row * COLS + panel;
    unsigned blank = (unsigned)th[0] << 8 | ' ';
    char num[GUTTER + 1];
    Line *w;

    memset(num, ' ', GUTTER);
    if (l < total) number(num, l + 1, GUTTER - 1);
    num[GUTTER] = 0;
    put_text(row, panel, num, GUTTER, th[l == cy ? S_CURNUM : S_NUM]);
    v += GUTTER;
    w = core_line(l);
    if (w) {
        unsigned char *t = w->p, *c = w->p + w->cap;
        for (i = 0; i < w->n && x < end; i++) {
            unsigned a = (unsigned)th[c[i]] << 8;
            if (t[i] == '\t') {
                do { if (x >= left) *v++ = blank; x++; } while (x % TABW && x < end);
            } else {
                if (x >= left) *v++ = a | t[i];
                x++;
            }
        }
    }
    if (x < left) x = left;
    while (x++ < end) *v++ = blank;
}

static void draw_file(int row)
{
    char s[PANEL];
    int i = row - FTOP, a = th[0], d, n;
    memset(s, ' ', PANEL - 1);
    s[PANEL - 1] = 0;
    if (i < 0) { memcpy(s + 1, "FILES", 5); a = th[S_CURNUM]; }
    else if (files[i].id) {
        int f = files[i].flags;
        d = (f & FD_DEPTH) * 2;
        if (d > 8) d = 8;
        s[1 + d] = f & FD_DIR ? (f & FD_OPEN ? 0x1F : '+') : files[i].id == tab[cur].id ? 0x10 : ' ';
        n = strlen(files[i].name);
        if (n > PANEL - 7 - d) { n = PANEL - 7 - d; s[3 + d + n] = '~'; }
        memcpy(s + 3 + d, files[i].name, n);
        s[PANEL - 3] = files[i].mark;
        if (files[i].id == tab[cur].id) a = th[S_CURNUM];
        if (infiles && ftop + i == fsel) a = th[S_BAR];
    }
    put_text(row, 0, s, PANEL - 1, a);
    put_text(row, PANEL - 1, "\263", 1, th[S_NUM]);
}

/* branch, message, position, language; a long message pushes out the names */
static void draw_status(void)
{
    char right[48];
    int a = th[S_STATUS], x = online ? 1 : 9, n, b = strlen(branch), m = strlen(status);
    n = blank ? 0 : sprintf(right, "  Ln %u, Col %u ", cy + 1, cx + 1);
    if (!blank && x + m + n + 2 + (int)strlen(lang) <= COLS) n += sprintf(right + n, "  %s ", lang);
    put_text(ROWS - 1, 0, online ? "" : " OFFLINE ", COLS, a);
    if (b && x + b + 2 + m + n <= COLS) {
        put_text(ROWS - 1, x, branch, b, a);
        x += b + 2;
    }
    put_text(ROWS - 1, x, status, COLS - n - x, a);
    put_text(ROWS - 1, COLS - n, right, n, a);
}

static void draw_bar(void)
{
    int i, n = strlen(name), room = COLS - MENUEND - 4;
    const char *s = name;
    put_text(0, 0, "", COLS, th[S_BAR]);
    for (i = 0; i < MENUS; i++)
    {
        put_text(0, menus[i].x, menus[i].title, strlen(menus[i].title), th[i == menu ? S_SEL : S_BAR]);
        if (i != menu) put_text(0, menus[i].x + 1, menus[i].title + 1, 1, th[S_HOT]);
    }
    if (n > room) { s += n - room; n = room; }          /* the end of a path says more */
    put_text(0, COLS - 1 - n, s, n, th[S_BAR]);
    if (n && tab[cur].dirty) put_text(0, COLS - 3 - n, "\376", 1, th[S_BAR]);
}

static int tab_text(int i, char *s)
{
    return sprintf(s, " %s%c\263", tab[i].id ? tab[i].name : "(new)", tab[i].dirty ? '\376' : ' ');
}

static void draw_tabs(void)
{
    char s[28];
    int i, x, first = 0;
    for (;; first++) {                  /* scroll until the current one fits */
        for (x = panel, i = first; i <= cur; i++) x += tab_text(i, s);
        if (x <= COLS || first == cur) break;
    }
    for (x = panel, i = first; i < ntabs && x < COLS; i++) {
        int n = tab_text(i, s);
        put_text(1, x, s, x + n > COLS ? COLS - x : n, th[i == cur ? S_SEL : S_BAR]);
        x += n;
    }
    put_text(1, x, "", COLS - x, th[S_BAR]);
}

static void draw_menu(void)
{
    const struct menu *m = &menus[menu];
    int i;
    if (!m->n) put_text(1, m->x, " Nothing here yet", MENUW, th[S_BAR]);
    for (i = 0; i < m->n; i++) {
        const char *s = m->item[i].text;
        int at = strchr(s, m->item[i].hot) - s;
        put_text(1 + i, m->x, s, MENUW, th[i == sel ? S_SEL : S_BAR]);
        if (i != sel) put_text(1 + i, m->x + at, s + at, 1, th[S_HOT]);
    }
}

static void draw_term(int i)
{
    int row = BOTTOM + i, x, a;
    unsigned __far *v = video + row * COLS;
    if (!i) {
        a = th[interm ? S_CURNUM : S_NUM];
        put_text(row, 0, " TERMINAL ", 10, a);
        for (v += 10, x = 10; x < COLS; x++) *v++ = (unsigned)th[S_NUM] << 8 | 0xC4;
        return;
    }
    for (x = 0; x < COLS; x++) {
        unsigned c = tscreen[i - 1][x];
        if (theme) {                    /* no colors: keep only bright and reverse */
            a = c >> 8;
            c = (c & 0xFF) | (a & 0x70 ? 0x7000 : a & 8 ? 0x0F00 : 0x0700);
        }
        *v++ = c;
    }
}

static void draw_help(void)
{
    static const char *const text[] = {
        "  tscode - Text Studio Code",
        "",
        "  Alt      and a red or bright letter: menus",
        "  Alt-B    File list: go to it, or hide it",
        "  Alt-C    Terminal: go to it, or hide it",
        "  Alt-T    Back to the text",
        "  Ctrl-T   New tab",
        "  Ctrl-W   Close the tab",
        "  F3 F4    Previous and next tab",
        "  Ctrl-S   Save on the PC",
        "  F2       Settings",
        "  Ctrl-Q   Quit (the PC keeps unsaved edits)",
        "  Home End PgUp PgDn and arrows move",
        "",
        "  Press any key",
    };
    int i;
    for (i = 0; i < 15; i++) put_text(5 + i, 16, text[i], 48, th[S_BOX]);
}

static void draw_settings(void)
{
    int i, a = th[S_BOX];
    put_text(SETROW - 2, SETCOL, "  Settings", SETW, a);
    put_text(SETROW - 1, SETCOL, "", SETW, a);
    for (i = 0; i < SETTINGS; i++) {
        int b = i == setting ? th[S_SEL] : a;
        put_text(SETROW + i, SETCOL, "", SETW, b);
        put_text(SETROW + i, SETCOL + 2, settings[i].name, 24, b);
        put_text(SETROW + i, SETCOL + 28, settings[i].values[*settings[i].value], 10, b);
    }
    put_text(SETROW + i, SETCOL, "", SETW, a);
    put_text(SETROW + i + 1, SETCOL, "  Enter changes it, Esc closes", SETW, a);
}

/* not while the keys go to the terminal, or are for something else on top */
static int ask_shown(void)
{
    return asking && !interm && !help && setting < 0 && menu < 0;
}

static void draw_ask(void)
{
    static const char *const text[2] = { "  Discard mine: load the PC's version", "  Overwrite the PC's version with mine" };
    char s[ASKW + 1];
    int i, a = th[S_BOX];
    sprintf(s, "  %s changed on the PC", tab[cur].name);
    put_text(ASKROW - 3, ASKCOL, s, ASKW, a);
    put_text(ASKROW - 2, ASKCOL, tab[cur].dirty ? "  You have edits here that are not saved" : "", ASKW, a);
    put_text(ASKROW - 1, ASKCOL, "", ASKW, a);
    for (i = 0; i < 2; i++) put_text(ASKROW + i, ASKCOL, text[i], ASKW, i == choice ? th[S_SEL] : a);
    put_text(ASKROW + 2, ASKCOL, "", ASKW, a);
    put_text(ASKROW + 3, ASKCOL, "  Arrows and Enter choose, Esc decides later", ASKW, a);
}

static void draw(void)
{
    int r, x, y;
    Line *w;
    char out[16];

    if (stale[0]) draw_bar();
    if (stale[1]) draw_tabs();
    for (r = 1; r < BOTTOM; r++) {
        if (panel && fstale[r]) draw_file(r);
        if (r >= TOP && stale[r]) draw_line(r);
    }
    if (termh) for (r = 0; r <= TERMROWS; r++) if (tstale[r]) draw_term(r);
    if (stale[ROWS - 1]) draw_status();
    memset(tstale, 0, sizeof(tstale));
    memset(stale, 0, ROWS);
    memset(fstale, 0, ROWS);
    if (help) draw_help();
    if (setting >= 0) draw_settings();
    if (ask_shown()) draw_ask();
    if (menu >= 0) draw_menu();

    w = core_line(cy);
    x = panel + GUTTER + (w ? vcol(w, cx) - left : 0);
    y = TOP + cy - top;
    if (infiles) { x = 1; y = FTOP + fsel - ftop; }
    if (interm) { x = tcol; y = BOTTOM + 1 + trow; }
    if (ask_shown()) { x = ASKCOL + 1; y = choice < 0 ? ASKROW - 3 : ASKROW + choice; }
    if (setting >= 0) { x = SETCOL + 1; y = SETROW + setting; }
    if (menu >= 0) { x = menus[menu].x; y = 1 + sel; }
    if (x != curx || y != cury) {
        sprintf(out, "\033[%d;%dH", y + 1, x + 1);
        write(1, out, strlen(out));
        curx = x; cury = y;
    }
}

/* ---- cursor ---- */

static void moved(unsigned oldy)
{
    Line *w = core_line(cy);
    unsigned x;
    if (w && cx > w->n) cx = w->n;
    if (!blank && !waiting) core_focus(cy);
    if (cy < top || cy >= top + TEXTROWS) {
        if (cy < top) top = cy; else top = cy - TEXTROWS + 1;
        redraw_text();
    } else if (cy != oldy) {
        ui_lines(oldy, oldy);
        ui_lines(cy, cy);
    }
    x = w ? vcol(w, cx) : 0;
    if (x < left || x >= left + TEXTCOLS) {
        left = x < TEXTCOLS ? 0 : x - TEXTCOLS / 2;
        redraw_text();
    }
    stale[ROWS - 1] = 1;
}

static void go(unsigned l)
{
    unsigned old = cy;
    Line *w;
    if (l >= total) l = total - 1;
    cy = l;
    w = core_line(cy);
    cx = w ? col_at(w, want) : 0;
    moved(old);
}

static void hmove(void)
{
    Line *w = core_line(cy);
    moved(cy);
    want = w ? vcol(w, cx) : 0;
}

/* ---- editing ---- */

static void edited(int ok, unsigned oldy)
{
    if (!ok) {
        Line *w = core_line(cy);
        say(!online ? "The connection is gone: read only" : !w ? "Still loading this line"
            : w->flags & F_LONG ? "This line is too long to edit here" : "Cannot do that right now");
        return;
    }
    if (!tab[cur].dirty) { tab[cur].dirty = 1; redraw_tabs(); }
    if (status[0]) say("");
    moved(oldy);
    hmove();
}

static int insert(const char *s, unsigned n)
{
    if (!online || !core_splice(cy, cx, 0, s, n)) return 0;
    cx += n;
    return 1;
}

static void enter(void)
{
    char ind[LMAX];
    unsigned n = 0, y = cy;
    Line *w = core_line(cy);
    if (!w || !online) { edited(0, y); return; }
    while (n < w->n && n < cx && (w->p[n] == ' ' || w->p[n] == '\t')) { ind[n] = w->p[n]; n++; }
    if (!core_split(cy, cx)) { edited(0, y); return; }
    cy++; cx = 0;
    core_focus(cy);
    if (n) insert(ind, n);
    edited(1, y);
}

static void backspace(void)
{
    unsigned y = cy, n;
    Line *w;
    if (cx) {
        n = online && core_splice(cy, cx - 1, 1, "", 0);
        cx -= n;
        edited(n, y);
    } else if (cy) {
        w = core_line(cy - 1);
        n = w ? w->n : 0;
        if (online && core_join(cy - 1)) { cy--; cx = n; edited(1, y); }
        else edited(0, y);
    }
}

static void delete(void)
{
    Line *w = core_line(cy);
    if (w && cx < w->n) edited(online && core_splice(cy, cx, 1, "", 0), cy);
    else if (cy + 1 < total) edited(online && core_join(cy), cy);
}

/* ---- file list ---- */

static void file_go(int to)
{
    int i, d;
    if (to >= (int)ftotal) to = ftotal - 1;
    if (to < 0) to = 0;
    fsel = to;
    memset(fstale + FTOP, 1, FROWS);
    if (fsel >= ftop && fsel < ftop + FROWS) return;
    /* jump half a page, keeping the rows that stay in view */
    i = fsel - FROWS / 2;
    if (i > (int)ftotal - FROWS) i = ftotal - FROWS;
    if (i < 0) i = 0;
    d = i - (int)ftop;
    ftop = i;
    if (d > 0 && d < FMAX) {
        memmove(files, files + d, (FMAX - d) * sizeof(files[0]));
        memset(files + FMAX - d, 0, d * sizeof(files[0]));
    } else if (d < 0 && -d < FMAX) {
        memmove(files - d, files, (FMAX + d) * sizeof(files[0]));
        memset(files, 0, -d * sizeof(files[0]));
    } else memset(files, 0, sizeof(files));
    fask = 1;
}

/* leave the selection on the file on screen, if it is in view */
static void find_file(void)
{
    int i;
    if (!infiles && !blank)
        for (i = 0; i < FROWS; i++) if (files[i].id == tab[cur].id) fsel = ftop + i;
}

/* rows from the PC: id(2) flags mark n name(n) */
static void file_rows(unsigned char *p, unsigned len)
{
    unsigned char *end = p + len;
    unsigned i, n;
    if (len < 4) return;
    ftotal = p[0] | p[1] << 8;
    if ((p[2] | p[3] << 8) != ftop) return;     /* scrolled since; more is coming */
    p += 4;
    memset(files, 0, sizeof(files));
    for (i = 0; i < FMAX && p + 5 <= end; i++) {
        n = p[4];
        if (n > sizeof(files[0].name) - 1 || p + 5 + n > end) break;
        files[i].id = p[0] | p[1] << 8;
        files[i].flags = p[2]; files[i].mark = p[3];
        memcpy(files[i].name, p + 5, n);
        p += 5 + n;
    }
    find_file();
    file_go(fsel);
}

static void focus_files(int on)
{
    infiles = on;
    interm = 0;
    tstale[0] = 1;
    memset(fstale + FTOP, 1, FROWS);
}

/* ---- tabs ---- */

/* type: E to open it fresh, B for a tab that has it */
static int ask_file(int type, unsigned id)
{
    if (!online || !core_ask(type, id)) {
        say(online ? "Cannot do that right now" : "The connection is gone");
        return 0;
    }
    waiting = 1;
    say("Opening...");
    return 1;
}

static void insert_tab(int at)
{
    memmove(tab + at + 1, tab + at, (ntabs - at) * sizeof(tab[0]));
    memset(tab + at, 0, sizeof(tab[0]));
    ntabs++;
}

static void remove_tab(int at)
{
    ntabs--;
    memmove(tab + at, tab + at + 1, (ntabs - at) * sizeof(tab[0]));
}

/* remember the place in the tab on screen */
static void leave_tab(void)
{
    struct tab *t = &tab[cur];
    if (blank) return;
    t->cy = cy; t->cx = cx; t->want = want; t->top = top; t->left = left;
}

/* the current tab has no file: show nothing, and go choose one */
static void go_blank(void)
{
    core_open(0);
    cy = cx = want = top = left = 0;
    name[0] = 0;
    blank = 1;
    asking = 0;
    panel = PANEL;
    focus_files(1);
    redraw_all();
}

/* the file asked for did not come: back to what is still on screen */
static void tab_failed(void)
{
    if (reloading) { reloading = 0; return; }
    if (prev == cur) memset(&tab[cur], 0, sizeof(tab[0]));      /* it was for an empty tab */
    else {
        remove_tab(cur);
        if (prev > cur) prev--;
        if (prev >= 0) cur = prev;
        else {
            if (cur > ntabs) cur = ntabs;
            insert_tab(cur);
            go_blank();
        }
    }
    prev = -1;
    redraw_all();
}

static void go_tab(int n)
{
    if (n == cur) return;
    if (tab[n].id && !ask_file('B', tab[n].id)) return;
    asking = 0;
    leave_tab();
    prev = cur;
    cur = n;
    if (tab[n].id) redraw_all(); else go_blank();
}

static void new_tab(void)
{
    int i;
    for (i = 0; i < ntabs; i++) if (!tab[i].id) break;          /* one empty tab is enough */
    if (i == TABS) { say("Too many tabs. Ctrl-W closes one"); return; }
    leave_tab();
    if (i < ntabs) cur = i; else insert_tab(++cur);
    go_blank();
}

static void close_tab(void)
{
    int n = cur + 1 < ntabs ? cur + 1 : cur - 1, unsaved = tab[cur].dirty && !autosave;
    if (n < 0) { memset(tab, 0, sizeof(tab[0])); go_blank(); }
    else {
        if (tab[n].id && !ask_file('B', tab[n].id)) return;
        asking = 0;
        remove_tab(cur);
        if (n > cur) n--;
        cur = n;
        prev = -1;
        if (tab[cur].id) redraw_all(); else go_blank();
    }
    if (unsaved) say("Closed. The PC keeps its unsaved edits");
}

/* a file was chosen in the list */
static void choose(unsigned id, const char *s)
{
    int i;
    for (i = 0; i < ntabs; i++) if (tab[i].id == id) break;
    if (i < ntabs) { if (i == cur) focus_files(0); else go_tab(i); return; }
    if (!blank && ntabs == TABS) { say("Too many tabs. Ctrl-W closes one"); return; }
    if (!ask_file('E', id)) return;
    asking = 0;
    leave_tab();
    prev = cur;
    if (!blank) insert_tab(++cur);
    tab[cur].id = id;
    strcpy(tab[cur].name, s);
    redraw_tabs();
}

/* does the key mean the same in the list and in an empty tab? */
static int everywhere(int k)
{
    return k >= K_F1 ? 1 : k < 32 && k != 8 && k != '\t' && k != '\r' && k != '\n' && k != ESC;
}

/* a key while in the list; returns it if it means the same everywhere, else 0 */
static int file_key(int k)
{
    unsigned i = fsel - ftop, id = files[i].id, f = files[i].flags;
    switch (k) {
    case K_UP: file_go(fsel - 1); return 0;
    case K_DOWN: file_go(fsel + 1); return 0;
    case K_PGUP: file_go((int)fsel - (FROWS - 1)); return 0;
    case K_PGDN: file_go(fsel + FROWS - 1); return 0;
    case K_HOME: file_go(0); return 0;
    case K_END: file_go(ftotal - 1); return 0;
    case ESC: focus_files(0); return 0;
    case K_LEFT: case K_RIGHT:
        if (!(f & FD_DIR) || (k == K_RIGHT) == !!(f & FD_OPEN)) return 0;
        /* fall through */
    case '\r': case '\n':
        if (!id) return 0;
        if (!(f & FD_DIR)) choose(id, files[i].name);
        else if (!online || !core_ask('E', id)) say(online ? "Cannot do that right now" : "The connection is gone");
        return 0;
    }
    return everywhere(k) ? k : 0;
}

/* to the list, showing it if needed; from the list, hide it */
static void toggle_files(void)
{
    panel = infiles ? 0 : PANEL;
    focus_files(!infiles);
    moved(cy);
    redraw_all();
}

/* ---- terminal ---- */

static void size_term(int h)
{
    termh = h;
    interm = h != 0;
    infiles = blank && !h;
    moved(cy);
    file_go(fsel);
    redraw_all();
}

/* to the terminal, showing it if needed; from the terminal, hide it */
static void toggle_term(void)
{
    if (termh && !interm) {
        focus_files(0);
        interm = 1;
        return;
    }
    if (!online || !core_ask('T', termh ? 0 : TERMROWS)) {
        say(online ? "Cannot do that right now" : "The connection is gone");
        return;
    }
    if (!termh) {
        int i;
        for (i = 0; i < TERMROWS * COLS; i++) tscreen[i / COLS][i % COLS] = 0x0720;
        trow = tcol = 0;
    }
    size_term(termh ? 0 : TERMROWS + 1);
}

/* special keys go by number, counting from the up arrow as 1 */
static void term_key(int k)
{
    if (!online || !core_ask('K', k >= K_UP ? k - K_UP + 1 : k << 8))
        say(online ? "Cannot do that right now" : "The connection is gone");
}

/* a row from the PC: runs of attribute, length, characters; the rest is blank */
static void term_row(unsigned char *p, unsigned len)
{
    unsigned char *end = p + len;
    unsigned *c, *stop, a, n;
    if (!len || *p >= TERMROWS) return;
    c = tscreen[*p]; stop = c + COLS;
    tstale[*p++ + 1] = 1;
    while (p + 2 < end) {
        a = (unsigned)*p++ << 8;
        for (n = *p++; n && p < end && c < stop; n--) *c++ = a | *p++;
    }
    while (c < stop) *c++ = 0x0720;
}

/* ---- the file changed on the PC ---- */

static void ask_key(int k)
{
    if (k == K_UP || k == K_DOWN) { choice = choice < 0 ? k == K_UP : !choice; return; }
    if (k == ESC) say("Not saved until you choose. Ctrl-S asks again");
    else if ((k != '\r' && k != '\n') || choice < 0) return;
    else if (!online || !core_ask('A', choice)) say(online ? "Cannot do that right now" : "The connection is gone");
    else if (!choice) { leave_tab(); waiting = reloading = 1; say("Opening..."); }
    asking = 0;
    redraw_all();
}

/* ---- settings ---- */

static void change(int i, int step)
{
    int to = (*settings[i].value + settings[i].count + step) % settings[i].count;
    if (i == SET_AUTOSAVE && online && !core_ask('P', i | to << 8)) {
        say("Cannot do that right now");
        return;
    }
    *settings[i].value = to;
    unkept = 1;
    if (i == SET_THEME) { th = themes[theme]; redraw_all(); }
}

static const char *settings_path(void)
{
    static char path[80];
    const char *home = getenv("HOME");
    if (!home || strlen(home) > sizeof(path) - 10) home = "";
    strcpy(path, home);
    return strcat(path, "/.tscode");
}

/* lines of key=number; whatever is missing or makes no sense keeps its default */
static void load_settings(void)
{
    char s[128], *p;
    int i, v, n, fd = open(settings_path(), O_RDONLY);
    if (fd < 0) return;
    n = read(fd, s, sizeof(s) - 1);
    close(fd);
    s[n > 0 ? n : 0] = 0;
    for (i = 0; i < SETTINGS; i++) {
        if (!(p = strstr(s, settings[i].key))) continue;
        p += strlen(settings[i].key);
        v = *p == '=' ? p[1] - '0' : -1;
        if (v >= 0 && v < settings[i].count) *settings[i].value = v;
    }
}

/* only when something changed: it may be a floppy */
static int keep_settings(void)
{
    char s[128];
    int i, n = 0, fd, ok;
    if (!unkept) return 1;
    unkept = 0;
    for (i = 0; i < SETTINGS; i++) n += sprintf(s + n, "%s=%d\n", settings[i].key, *settings[i].value);
    if ((fd = open(settings_path(), O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) return 0;
    ok = write(fd, s, n) == n;
    return close(fd) == 0 && ok;
}

static void settings_key(int k)
{
    switch (k) {
    case K_UP: setting = (setting + SETTINGS - 1) % SETTINGS; break;
    case K_DOWN: setting = (setting + 1) % SETTINGS; break;
    case K_LEFT: change(setting, -1); break;
    case K_RIGHT: case '\r': case '\n': case ' ': change(setting, 1); break;
    case ESC: case K_F2:
        setting = -1;
        redraw_all();
        if (!keep_settings()) say("Settings not kept: cannot write ~/.tscode");
        break;
    }
}

/* open menu m, or close with -1 */
static void show_menu(int m)
{
    menu = m; sel = 0;
    stale[0] = 1;
    memset(stale + 1, 1, MENUROWS);     /* what the last one covered */
    memset(fstale + 1, 1, MENUROWS);
}

/* a key while a menu is open; returns the key of the item chosen, or 0 */
static int menu_key(int k)
{
    const struct menu *m = &menus[menu];
    int i;
    switch (k) {
    case K_LEFT: show_menu((menu + MENUS - 1) % MENUS); return 0;
    case K_RIGHT: show_menu((menu + 1) % MENUS); return 0;
    case K_UP: if (m->n) sel = (sel + m->n - 1) % m->n; return 0;
    case K_DOWN: if (m->n) sel = (sel + 1) % m->n; return 0;
    case ESC: show_menu(-1); return 0;
    case '\r': case '\n':
        k = m->n ? m->item[sel].key : 0;
        show_menu(-1);
        return k;
    }
    for (i = 0; i < m->n; i++)          /* its letter, or the shortcut it shows */
        if (k == m->item[i].key || (k < 128 && toupper(k) == toupper(m->item[i].hot))) {
            k = m->item[i].key;
            show_menu(-1);
            return k;
        }
    return 0;
}

static int do_key(int k)
{
    char c;
    int i;
    Line *w = core_line(cy);

    if (help) { help = 0; redraw_all(); return 0; }
    if (setting >= 0) { settings_key(k); return 0; }
    if (ask_shown()) { ask_key(k); return 0; }
    for (i = 0; i < MENUS; i++)
        if (k == ALT(menus[i].title[1])) { show_menu(i); return 0; }
    if (menu >= 0) { if (!(k = menu_key(k))) return 0; }
    else if (interm && k < ALT('A')) { term_key(k); return 0; }     /* all but Alt is for the program */
    if (infiles && !(k = file_key(k))) return 0;
    if (blank && !everywhere(k)) { say("This tab is empty. Alt-B, then choose a file"); return 0; }
    switch (k) {
    case CTRL('Q'): return 1;
    case CTRL('S'): if (online && !blank && core_send('S')) say("Saving..."); break;
    case CTRL('T'): new_tab(); break;
    case CTRL('W'): close_tab(); break;
    case K_F3: go_tab((cur + ntabs - 1) % ntabs); break;
    case K_F4: go_tab((cur + 1) % ntabs); break;
    case ALT('B'): toggle_files(); break;
    case ALT('C'): toggle_term(); break;
    case ALT('T'): focus_files(0); break;
    case K_F1: help = 1; break;
    case K_F2: setting = 0; break;
    case K_UP: if (cy) go(cy - 1); break;
    case K_DOWN: go(cy + 1); break;
    case K_PGUP:
        top = top > TEXTROWS - 1 ? top - (TEXTROWS - 1) : 0;
        redraw_text();
        go(cy > TEXTROWS - 1 ? cy - (TEXTROWS - 1) : 0);
        break;
    case K_PGDN:
        if (top + TEXTROWS < total) { top += TEXTROWS - 1; redraw_text(); }
        go(cy + TEXTROWS - 1);
        break;
    case K_LEFT:
        if (cx) { cx--; hmove(); }
        else if (cy) { cy--; w = core_line(cy); cx = w ? w->n : 0; moved(cy + 1); hmove(); }
        break;
    case K_RIGHT:
        if (w && cx < w->n) { cx++; hmove(); }
        else if (cy + 1 < total) { cy++; cx = 0; moved(cy - 1); hmove(); }
        break;
    case K_HOME: cx = 0; hmove(); break;
    case K_END: if (w) cx = w->n; hmove(); break;
    case 8: backspace(); break;
    case 127: delete(); break;
    case '\r': case '\n': enter(); break;
    case '\t':
        if (tabs) edited(insert("\t", 1), cy);
        else edited(insert("    ", TABW - cx % TABW), cy);
        break;
    default:
        if (k >= 32 && k < 256) { c = k; edited(insert(&c, 1), cy); }
    }
    return 0;
}

/* keys that come while a file is on its way are for that file: keep them */
static int on_key(int k)
{
    if (!online || (opened && !waiting && !nheld)) return do_key(k);
    if (k == CTRL('Q') && nheld && held[nheld - 1] == k) return 1;      /* insisting */
    if (nheld < (int)(sizeof(held) / sizeof(held[0]))) held[nheld++] = k;
    return 0;
}

static int release_keys(void)
{
    while (nheld && (!online || (opened && !waiting && (blank || core_line(cy))))) {
        int k = held[0];
        memmove(held, held + 1, --nheld * sizeof(held[0]));
        if (do_key(k)) return 1;
    }
    return 0;
}

/* the console sends ESC [ x for movement keys, ESC a.. for F1.. and ESC A.. for Alt-A.. */
static int keys(void)
{
    static const char final[] = "ABDCHF";
    static const int fkey[] = { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END };
    unsigned char b[32];
    int n = read(0, b, sizeof(b)), i = 0;
    while (i < n) {
        int k = b[i++];
        const char *p;
        if (k == ESC) {
            if (i >= n) {                       /* the rest may be just behind */
                usleep(20000);
                n = read(0, b, sizeof(b)); i = 0;
                if (n <= 0) return on_key(ESC); /* no, it was the Esc key */
            }
            k = b[i++];
            if (k == '[') {
                if (i >= n) { usleep(20000); n = read(0, b, sizeof(b)); i = 0; if (n <= 0) return 0; }
                k = b[i++];
                if ((p = strchr(final, k)) && k) k = fkey[p - final];
                else {
                    if (i >= n) { usleep(20000); n = read(0, b, sizeof(b)); i = 0; }
                    if (i < n && b[i] == '~') i++;
                    k = k == '5' ? K_PGUP : k == '6' ? K_PGDN : k == '2' ? K_INS : k == '3' ? 127 : 0;
                }
            } else k = k >= 'a' && k <= 'l' ? K_F1 + k - 'a' : k >= 'A' && k <= 'Z' ? ALT(k) : 0;
        }
        if (k && on_key(k)) return 1;
    }
    return 0;
}

/* ---- network ---- */

static void message(int type, uint16_t seq, unsigned char *p, unsigned len)
{
    unsigned n;
    struct tab *t = &tab[cur];
    switch (type) {
    case 'o':
        if (len < 6) break;
        core_msg(type, seq, p, len);
        core_open(p[0] | p[1] << 8);
        cy = t->cy < total ? t->cy : total - 1;
        cx = t->cx; want = t->want; top = t->top; left = t->left;
        if (cy < top || cy >= top + TEXTROWS) top = cy > TEXTROWS / 2 ? cy - TEXTROWS / 2 : 0;
        waiting = blank = reloading = asking = 0;
        prev = -1;
        t->dirty = p[2]; tabs = p[3];
        t->id = loaded = p[4] | p[5] << 8;
        len -= 6;
        if (len > sizeof(name) - 1) len = sizeof(name) - 1;
        memcpy(name, p + 6, len);
        name[len] = 0;
        strncpy(t->name, strrchr(name, '/') ? strrchr(name, '/') + 1 : name, sizeof(t->name) - 1);
        focus_files(0);
        find_file();
        if (!opened) say("F1 for help");
        else if (!strcmp(status, "Opening...")) say("");
        if (!opened) { fask = 1; core_ask('P', SET_AUTOSAVE | autosave << 8); }
        opened = 1;
        core_focus(cy);
        redraw_all();
        break;
    case 'x':
        p[len] = 0;                     /* inbuf has a spare byte */
        say((char *)p);
        online = 0;
        break;
    case 'm':
        core_msg(type, seq, p, len);
        p[len] = 0;
        say((char *)p);
        break;
    case 'd':                           /* saved, unless there are newer edits on their way */
        core_msg(type, seq, p, len);
        n = p[0] | p[1] << 8;
        if (n == loaded && core_unsent()) break;
        for (t = tab; t < tab + ntabs; t++) if (t->id == n) t->dirty = 0;
        redraw_tabs();
        break;
    case 'i':
        core_msg(type, seq, p, len);
        p[len] = 0;
        strncpy(branch, (char *)p, sizeof(branch) - 1);
        n = strlen((char *)p) + 1;
        strncpy(lang, n < len ? (char *)p + n : "", sizeof(lang) - 1);
        stale[ROWS - 1] = 1;
        break;
    case 'q':
        core_msg(type, seq, p, len);
        if (blank || waiting || (unsigned)(p[0] | p[1] << 8) != loaded) break;      /* it asks again when we are back */
        asking = 1;
        choice = -1;
        if (interm) say("The open file changed on the PC. Alt-T to choose what to do");
        break;
    case 's':
        core_msg(type, seq, p, len);
        term_row(p, len);
        break;
    case 'u':
        core_msg(type, seq, p, len);
        if (!termh) break;
        if (!p[0]) { size_term(0); break; }     /* the shell is gone */
        trow = p[1] < TERMROWS ? p[1] : 0;
        tcol = p[2] < COLS ? p[2] : 0;
        tack = 1;
        break;
    case 'l':
        core_msg(type, seq, p, len);
        file_rows(p, len);
        break;
    default:
        core_msg(type, seq, p, len);
    }
    if (waiting && (!oqlen || !online)) {       /* answered without a file: it could not be opened */
        waiting = 0;
        tab_failed();
    }
}

static void lost(void)
{
    close(sock);
    sock = -1; online = 0;
    if (waiting) { waiting = 0; tab_failed(); }
    if (termh) size_term(0);
    say("Lost the PC. Your last few edits may not have arrived");
}

static void receive(void)
{
    unsigned at = 0;
    int n = read(sock, inbuf + inlen, sizeof(inbuf) - 1 - inlen);
    if (n <= 0) {
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (online) lost(); else { close(sock); sock = -1; }
        return;
    }
    inlen += n;
    while (inlen - at >= 2) {
        unsigned len = inbuf[at] | inbuf[at + 1] << 8;
        unsigned char *b = inbuf + at + 2, keep;
        if (len < 3 || len > sizeof(inbuf) - 3) { lost(); return; }
        if (inlen - at < len + 2) break;
        keep = b[len];                  /* message() may end its text with a 0 */
        message(b[0], b[1] | b[2] << 8, b + 3, len - 3);
        b[len] = keep;
        at += len + 2;
    }
    inlen -= at;
    memmove(inbuf, inbuf + at, inlen);
}

static int dial(char *host, const char *file, const char *code)
{
    struct sockaddr_in a;
    char hello[200], *colon = strchr(host, ':');
    int port = PORT, n;

    if (colon) { *colon = 0; port = atoi(colon + 1); }
    a.sin_family = AF_INET;
    a.sin_port = PORT_ANY;
    a.sin_addr.s_addr = INADDR_ANY;
    if ((sock = socket(AF_INET, SOCK_STREAM, 0)) < 0
        || bind(sock, (struct sockaddr *)&a, sizeof(a)) < 0) {
        fprintf(stderr, "tscode: no network (run: net start)\n");
        return 0;
    }
    a.sin_addr.s_addr = in_gethostbyname(host);
    a.sin_port = htons(port);
    if (!a.sin_addr.s_addr || in_connect(sock, (struct sockaddr *)&a, sizeof(a), 10) < 0) {
        fprintf(stderr, "tscode: cannot reach %s port %d. Is tscode-server running?\n", host, port);
        return 0;
    }
    n = 3;
    hello[1] = 'H'; hello[2] = VERSION;
    strcpy(hello + n, code); n += strlen(code) + 1;
    strcpy(hello + n, file); n += strlen(file);
    hello[0] = n;
    return write(sock, hello, n) == n;
}

/* ---- setup ---- */

static void restore(void)
{
    int off = 0;
    ioctl(0, FIONBIO, &off);
    tcsetattr(0, TCSANOW, &saved_tty);
    write(1, "\033[0m\033[H\033[2J", 11);
}

static void stop(int sig) { restore(); _exit(1); }

int main(int argc, char **argv)
{
    static char code[16];
    struct termios t;
    char *tty = ttyname(0);
    int on = 1, mode, quit = 0, n;
    fd_set fds;

    if (BIOS(0x49) == 7) theme = 2;
    load_settings();
    if (argc > 1 && !strcmp(argv[1], "-m")) { theme = 1; argv++; argc--; }
    if (argc < 3 || argc > 4 || strlen(argv[2]) > 120) {
        fprintf(stderr, "usage: tscode [-m] <pc>[:port] <file> [<code>]\n"
                        "Run tscode-server on the PC first. -m: shades, for one-color screens\n");
        return 1;
    }
    if (!tty || strncmp(tty, "/dev/tty", 8) || tty[8] < '1' || tty[8] > '3') {
        fprintf(stderr, "tscode: run this on the ELKS machine's own screen\n");
        return 1;
    }
    if (argc == 4) strncpy(code, argv[3], sizeof(code) - 1);
    else {
        printf("Pairing code: "); fflush(stdout);
        n = read(0, code, sizeof(code) - 1);
        code[n > 0 ? n : 0] = 0;
        code[strcspn(code, "\r\n")] = 0;
    }
    if (!dial(argv[1], argv[2], code)) return 1;

    mode = BIOS(0x49);
    th = themes[theme];
    video = (unsigned __far *)MK_FP(mode == 7 ? 0xB000 : 0xB800, 0) + (tty[8] - '1') * (COLS * ROWS);

    tcgetattr(0, &saved_tty);
    t = saved_tty;
    t.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    t.c_iflag &= ~(IXON | ICRNL | INLCR);
    t.c_cc[VMIN] = 1; t.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &t);
    ioctl(0, FIONBIO, &on);
    signal(SIGTERM, stop);
    signal(SIGHUP, stop);

    online = 1;
    say("Opening...");
    redraw_all();
    while (!quit) {
        if ((quit = release_keys())) break;
        draw();
        if (tack && online && core_send('U')) tack = 0;
        if (fask && opened && online && !waiting && core_ask('L', ftop)) fask = 0;
        if (sock >= 0 && online && opened && (n = core_batch()))
            if (write(sock, oq, n) != n) lost();
        FD_ZERO(&fds);
        FD_SET(0, &fds);
        if (sock >= 0) FD_SET(sock, &fds);
        if (select((sock > 0 ? sock : 0) + 1, &fds, NULL, NULL, NULL) < 0) continue;
        if (FD_ISSET(0, &fds)) quit = keys();           /* typing always comes first */
        else if (sock >= 0) {
            receive();
            if (opened) {
                Line *w = core_line(cy);
                if (w && cx > w->n) cx = w->n;  /* the file changed since we were here */
                if (!waiting && !blank) core_focus(cy);
            } else if (!online) break;            /* turned away */
        }
    }
    draw();
    /* hand over what is still queued, but not for long */
    for (n = 0; n < 50 && online && oqlen; n++) {
        struct timeval tv;
        unsigned k = core_batch();
        if (k && write(sock, oq, k) != (int)k) break;
        FD_ZERO(&fds); FD_SET(sock, &fds);
        tv.tv_sec = 0; tv.tv_usec = 100000;
        if (select(sock + 1, &fds, NULL, NULL, &tv) > 0) receive();
    }
    n = online && oqlen;
    if (sock >= 0) close(sock);
    restore();
    if (!keep_settings()) fprintf(stderr, "tscode: settings not kept: cannot write ~/.tscode\n");
    if (n) strcpy(status, "the PC did not confirm your last edits");
    if (!opened || !online || n) {
        fprintf(stderr, "tscode: %s\n", status);
        return 1;
    }
    return 0;
}
