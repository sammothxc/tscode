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
#include <signal.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "core.h"

#define VERSION  1
#define PORT     8088
#define COLS     80
#define ROWS     25
#define TOP      1              /* first text row */
#define TEXTROWS (ROWS - TOP - 1)
#define GUTTER   6
#define TEXTCOLS (COLS - GUTTER)
#define TABW     4

#define MK_FP(s, o) ((void __far *)((unsigned long)(s) << 16 | (unsigned)(o)))
#define BIOS(o)     (*(volatile unsigned char __far *)MK_FP(0x40, o))

enum { K_UP = 256, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_INS, K_F1, K_F10 };
#define CTRL(c) ((c) & 31)
#define ALT(c)  (512 + (c))
#define ESC     27

/* ---- themes: attributes for the 8 color classes, then the frame ---- */
enum { S_BAR = 8, S_SEL, S_NUM, S_CURNUM, S_STATUS, S_BOX, S_COUNT };
static const unsigned char themes[3][S_COUNT] = {
    /* text key  str  com  num  pre  func type  bar  sel   num  cur  stat box */
    { 0x07,0x09,0x06,0x02,0x0A,0x0D,0x0E,0x0B, 0x70,0x0F,0x08,0x0F,0x1F,0x30 },   /* color */
    { 0x07,0x0F,0x07,0x08,0x07,0x0F,0x07,0x0F, 0x70,0x0F,0x08,0x0F,0x70,0x70 },   /* shades */
    { 0x07,0x0F,0x07,0x07,0x07,0x0F,0x07,0x01, 0x70,0x0F,0x07,0x0F,0x70,0x70 },   /* MDA: 1 is underlined */
};
static const char *const theme_names[3] = { "color", "Shades", "Mono" };
static const unsigned char *th;
static int theme;

static unsigned __far *video;
static struct termios saved_tty;
static int sock = -1, online;
static char name[64], status[80];
static char branch[24], lang[12];       /* for the status bar, from the PC */
static int dirty, tabs, opened, help;

static unsigned cy, cx, want;   /* cursor line, column, column to return to */
static unsigned top, left;      /* first line and screen column shown */
static unsigned char stale[ROWS];
static int curx = -1, cury = -1;
static unsigned char inbuf[1024];
static unsigned inlen;

/* ---- menus: choosing an item is the same as pressing its key ---- */
#define MENUS    5
#define MENUW    20             /* width of an open menu */
#define MENUROWS 2              /* most items in one */
static const struct menu {
    const char *title;
    unsigned char x, n;         /* screen column, items */
    struct { const char *text; int key; } item[MENUROWS];
} menus[MENUS] = {
    { " File ",  0, 2, { { " Save           ^S", CTRL('S') }, { " Quit           ^Q", CTRL('Q') } } },
    { " Edit ",  6, 0 },
    { " View ", 12, 2, { { " Next theme     ^T", CTRL('T') }, { " Help           F1", K_F1 } } },
    { " Git ",  18, 0 },
    { " Run ",  23, 0 },
};
#define MENUEND  28             /* the file name goes right of this */
static int menu = -1, sel;      /* open menu or -1, item in it */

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
static void redraw_all(void) { memset(stale, 1, ROWS); }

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
    unsigned __far *v = video + row * COLS;
    unsigned blank = (unsigned)th[0] << 8 | ' ';
    char num[GUTTER + 1];
    Line *w;

    memset(num, ' ', GUTTER);
    if (l < total) number(num, l + 1, GUTTER - 1);
    num[GUTTER] = 0;
    put_text(row, 0, num, GUTTER, th[l == cy ? S_CURNUM : S_NUM]);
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

/* branch, message, position, language; a long message pushes out the names */
static void draw_status(void)
{
    char right[48];
    int a = th[S_STATUS], x = online ? 1 : 9, n, b = strlen(branch), m = strlen(status);
    n = sprintf(right, "  Ln %u, Col %u ", cy + 1, cx + 1);
    if (x + m + n + 2 + (int)strlen(lang) <= COLS) n += sprintf(right + n, "  %s ", lang);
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
        put_text(0, menus[i].x, menus[i].title, strlen(menus[i].title), th[i == menu ? S_SEL : S_BAR]);
    if (n > room) { s += n - room; n = room; }          /* the end of a path says more */
    put_text(0, COLS - 1 - n, s, n, th[S_BAR]);
    if (dirty) put_text(0, COLS - 3 - n, "\376", 1, th[S_BAR]);
}

static void draw_menu(void)
{
    const struct menu *m = &menus[menu];
    int i;
    if (!m->n) put_text(1, m->x, " Nothing here yet", MENUW, th[S_BAR]);
    for (i = 0; i < m->n; i++)
        put_text(1 + i, m->x, m->item[i].text, MENUW, th[i == sel ? S_SEL : S_BAR]);
}

static void draw_help(void)
{
    static const char *const text[] = {
        "  tscode - Text Studio Code",
        "",
        "  F10      Menus (or Alt and the first letter)",
        "  Ctrl-S   Save on the PC",
        "  Ctrl-T   Change theme",
        "  Ctrl-Q   Quit (the PC keeps unsaved edits)",
        "  Home End PgUp PgDn and arrows move",
        "",
        "  Press any key",
    };
    int i;
    for (i = 0; i < 9; i++) put_text(8 + i, 16, text[i], 48, th[S_BOX]);
}

static void draw(void)
{
    int r, x, y;
    Line *w;
    char out[16];

    if (stale[0]) draw_bar();
    for (r = TOP; r < ROWS - 1; r++) if (stale[r]) draw_line(r);
    if (stale[ROWS - 1]) draw_status();
    memset(stale, 0, ROWS);
    if (help) draw_help();
    if (menu >= 0) draw_menu();

    w = core_line(cy);
    x = GUTTER + (w ? vcol(w, cx) - left : 0);
    y = TOP + cy - top;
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
    core_focus(cy);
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
    if (!dirty) { dirty = 1; stale[0] = 1; }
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

/* open menu m, or close with -1 */
static void show_menu(int m)
{
    menu = m; sel = 0;
    stale[0] = 1;
    memset(stale + 1, 1, MENUROWS);     /* what the last one covered */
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
    case ESC: case K_F10: show_menu(-1); return 0;
    case '\r': case '\n':
        k = m->n ? m->item[sel].key : 0;
        show_menu(-1);
        return k;
    }
    for (i = 0; i < m->n; i++)          /* the shortcuts it shows work too */
        if (k == m->item[i].key) { show_menu(-1); return k; }
    return 0;
}

static int on_key(int k)
{
    char c;
    int i;
    Line *w = core_line(cy);

    if (help) { help = 0; redraw_all(); return 0; }
    for (i = 0; i < MENUS; i++)
        if (k == ALT(menus[i].title[1])) { show_menu(i); return 0; }
    if (menu >= 0 && !(k = menu_key(k))) return 0;
    switch (k) {
    case K_F10: show_menu(0); break;
    case CTRL('Q'): return 1;
    case CTRL('S'): if (online && core_send('S')) say("Saving..."); break;
    case CTRL('T'):
        theme = (theme + 1) % 3; th = themes[theme];
        redraw_all();
        say(theme_names[theme]);
        break;
    case K_F1: help = 1; break;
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
                    k = k == '5' ? K_PGUP : k == '6' ? K_PGDN : k == '3' ? 127 : 0;
                }
            } else k = k == 'a' ? K_F1 : k == 'j' ? K_F10 : k >= 'A' && k <= 'Z' ? ALT(k) : 0;
        }
        if (k && on_key(k)) return 1;
    }
    return 0;
}

/* ---- network ---- */

static void message(int type, uint16_t seq, unsigned char *p, unsigned len)
{
    unsigned n;
    switch (type) {
    case 'o':
        core_open(p[0] | p[1] << 8);
        dirty = p[2]; tabs = p[3];
        len -= 4;
        if (len > sizeof(name) - 1) len = sizeof(name) - 1;
        memcpy(name, p + 4, len);
        name[len] = 0;
        opened = 1;
        say("F1 for help");
        core_focus(0);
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
        say((char *)p + 1);
        if (!p[0] && !oqlen && dirty) { dirty = 0; stale[0] = 1; }
        break;
    case 'i':
        core_msg(type, seq, p, len);
        p[len] = 0;
        strncpy(branch, (char *)p, sizeof(branch) - 1);
        n = strlen((char *)p) + 1;
        strncpy(lang, n < len ? (char *)p + n : "", sizeof(lang) - 1);
        stale[ROWS - 1] = 1;
        break;
    default:
        core_msg(type, seq, p, len);
    }
}

static void lost(void)
{
    close(sock);
    sock = -1; online = 0;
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

    theme = 0;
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
    if (mode == 7) theme = 2;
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
    total = 1;
    say("Opening...");
    redraw_all();
    while (!quit) {
        draw();
        if (sock >= 0 && online && opened && (n = core_batch()))
            if (write(sock, oq, n) != n) lost();
        FD_ZERO(&fds);
        FD_SET(0, &fds);
        if (sock >= 0) FD_SET(sock, &fds);
        if (select((sock > 0 ? sock : 0) + 1, &fds, NULL, NULL, NULL) < 0) continue;
        if (FD_ISSET(0, &fds)) quit = keys();           /* typing always comes first */
        else if (sock >= 0) {
            receive();
            if (opened) core_focus(cy);
            else if (!online) break;            /* turned away */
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
    if (n) strcpy(status, "the PC did not confirm your last edits");
    if (!opened || !online || n) {
        fprintf(stderr, "tscode: %s\n", status);
        return 1;
    }
    return 0;
}
