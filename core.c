/*
 * core.c - document window and edit queue for tscode.
 *
 * Every edit changes the lines here at once and is queued for the PC. The PC
 * says how many operations it has seen in every message, so its line numbers
 * can be brought up to date with the operations it has not seen; exactly the
 * ones still in the queue. Nothing here waits.
 */
#include <stdlib.h>
#include <string.h>
#include "core.h"

#define NEAR  60                /* load this far around the cursor */
#define EDGE  70                /* move the window when this close to its end */
#define CHUNK 40
#define GONE  0xFFFFu

unsigned total, wbase;
Line win[WMAX];
unsigned char oq[OQMAX];        /* frames: length, type, arguments */
unsigned oqlen, inflight;
static unsigned lastoff;        /* newest frame, if it may still be merged */
static int canmerge;
static uint16_t acked;          /* operations the PC has confirmed */
static unsigned focus;

/* ---- the lines ---- */

static void drop(Line *w)
{
    free(w->p);
    w->p = 0; w->n = w->cap = w->flags = 0;
}

/* free the loaded line farthest from the cursor; 0 if only near ones are left */
static int evict(void)
{
    unsigned i, best = WMAX, far = 30;
    for (i = 0; i < WMAX; i++) {
        unsigned l = wbase + i, d = l > focus ? l - focus : focus - l;
        if (win[i].p && d > far) { far = d; best = i; }
    }
    if (best == WMAX) return 0;
    drop(&win[best]);
    return 1;
}

static int room(Line *w, unsigned need)
{
    unsigned cap = (need + 15) & ~15;
    unsigned char *p;
    if (cap > 255) cap = 255;
    if (w->p && need <= w->cap) return 1;
    while (!(p = malloc(cap * 2)))
        if (!evict()) return 0;
    if (w->p) {
        memcpy(p, w->p, w->n);
        memcpy(p + cap, w->p + w->cap, w->n);
        free(w->p);
    }
    w->p = p; w->cap = cap;
    return 1;
}

static Line *slot(unsigned l)
{
    return l >= wbase && l - wbase < WMAX && l < total ? &win[l - wbase] : 0;
}

Line *core_line(unsigned l)
{
    Line *w = slot(l);
    return w && (w->flags & F_LOADED) ? w : 0;
}

void core_open(unsigned lines)
{
    unsigned i;
    for (i = 0; i < WMAX; i++) drop(&win[i]);
    total = lines; wbase = focus = 0;
}

/* ---- the queue ---- */

static unsigned char *put(int type, unsigned args)
{
    unsigned char *f = oq + oqlen;
    if (oqlen + args + 2 > OQMAX) return 0;
    f[0] = args + 2; f[1] = type;
    lastoff = oqlen;
    canmerge = 1;
    oqlen += args + 2;
    return f + 2;
}

static void put16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static unsigned get16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }

int core_send(int type) { return put(type, 0) != 0; }

int core_ask(int type, unsigned arg)
{
    unsigned char *f = put(type, 2);
    if (f) put16(f, arg);
    return f != 0;
}

int core_put(int type, const unsigned char *a, unsigned n)
{
    unsigned char *f = put(type, n);
    if (f) memcpy(f, a, n);
    return f != 0;
}

int core_unsent(void)
{
    unsigned i;
    for (i = 0; i < oqlen; i += oq[i])
        if (oq[i + 1] == 'R' || oq[i + 1] == 'N' || oq[i + 1] == 'J') return 1;
    return 0;
}

unsigned core_batch(void)
{
    unsigned n = 0;
    if (inflight) return 0;
    while (n < oqlen && n + oq[n] <= BATCH) n += oq[n];
    inflight = n;
    return n;
}

static void confirm(uint16_t seq)
{
    unsigned n = 0;
    while (acked != seq && n < inflight) { n += oq[n]; acked++; }
    if (!n) return;
    oqlen -= n; inflight -= n;
    memmove(oq, oq + n, oqlen);
    memset(oq + oqlen, 0, n);                   /* there may have been a password in it */
    if (lastoff < n) canmerge = 0; else lastoff -= n;
}

/* where a line the PC talks about is now; GONE if it was edited since */
static unsigned locate(unsigned l)
{
    unsigned i;
    for (i = 0; i < oqlen; i += oq[i]) {
        unsigned at;
        if (oq[i] < 4) continue;                /* no line number in it */
        at = get16(oq + i + 2);
        switch (oq[i + 1]) {
        case 'R': if (l == at) return GONE; break;
        case 'N': if (l == at) return GONE; if (l > at) l++; break;
        case 'J': if (l == at || l == at + 1) return GONE; if (l > at) l--; break;
        }
    }
    return l;
}

/* ---- keeping lines loaded ---- */

void core_focus(unsigned l)
{
    unsigned i, from, to;
    focus = l;
    if ((l < wbase + EDGE && wbase) || (l >= wbase + WMAX - EDGE && wbase + WMAX < total)) {
        unsigned nb = l > WMAX / 2 ? l - WMAX / 2 : 0;
        if (nb >= wbase + WMAX || nb + WMAX <= wbase) {
            for (i = 0; i < WMAX; i++) drop(&win[i]);
        } else if (nb > wbase) {
            unsigned d = nb - wbase;
            for (i = 0; i < d; i++) drop(&win[i]);
            memmove(win, win + d, (WMAX - d) * sizeof(Line));
            memset(win + WMAX - d, 0, d * sizeof(Line));
        } else if (nb < wbase) {
            unsigned d = wbase - nb;
            for (i = WMAX - d; i < WMAX; i++) drop(&win[i]);
            memmove(win + d, win, (WMAX - d) * sizeof(Line));
            memset(win, 0, d * sizeof(Line));
        }
        wbase = nb;
    }
    from = l > NEAR ? l - NEAR : 0;
    if (from < wbase) from = wbase;
    to = l + NEAR;
    if (to > total) to = total;
    if (to > wbase + WMAX) to = wbase + WMAX;
    while (from < to) {
        unsigned n = 0;
        unsigned char *f;
        while (from < to && win[from - wbase].flags) from++;
        while (from + n < to && n < CHUNK && !win[from + n - wbase].flags) n++;
        if (!n) break;
        if (oqlen > OQMAX / 2 || !(f = put('G', 3))) return;    /* edits first */
        put16(f, from); f[2] = n;
        while (n--) win[from++ - wbase].flags = F_ASKED;
    }
}

/* lines first to first + gone became new others, not known here yet. Only while nothing
 * is queued that has a line number */
void core_replace(unsigned first, unsigned gone, unsigned new)
{
    unsigned i, from, n;
    total = total - gone + new;
    if (first < wbase) {                        /* the window's own lines move: start afresh */
        for (i = 0; i < WMAX; i++) drop(&win[i]);
        if (wbase >= total) wbase = 0;
    } else if ((i = first - wbase) < WMAX) {
        if (gone > WMAX - i) gone = WMAX - i;
        if (new > WMAX - i) new = WMAX - i;
        for (n = 0; n < gone; n++) drop(&win[i + n]);
        from = i + gone;
        n = WMAX - (gone > new ? from : i + new);       /* so many below it stay in the window */
        if (gone < new) {
            unsigned k;
            for (k = from + n; k < WMAX; k++) drop(&win[k]);
        }
        memmove(&win[i + new], &win[from], n * sizeof(Line));
        memset(&win[i], 0, new * sizeof(Line));
        memset(&win[i + new + n], 0, (WMAX - i - new - n) * sizeof(Line));
    }
    ui_lines(first, GONE);
}

/* ---- editing: 0 if it cannot be done now ---- */

int core_splice(unsigned l, unsigned col, unsigned del, const char *s, unsigned n)
{
    Line *w = core_line(l);
    unsigned char *f, *t, *c, k;
    unsigned tail, last;

    if (!w || (w->flags & F_LONG) || col + del > w->n || w->n - del + n > LMAX) return 0;
    if (!room(w, w->n - del + n)) return 0;

    /* fold typing and backspacing into the newest unsent operation */
    f = oq + lastoff;
    last = canmerge && lastoff >= inflight && lastoff < oqlen && f[1] == 'R'
           && get16(f + 2) == l;
    if (last && !del && col == f[4] + (f[0] - 6u) && f[0] + n <= 250 && oqlen + n <= OQMAX) {
        memcpy(oq + oqlen, s, n);
        f[0] += n; oqlen += n;
    } else if (last && !n && f[0] == 6 && col + del == f[4] && f[5] + del <= 250) {
        f[4] = col; f[5] += del;
    } else {
        if (!(f = put('R', 4 + n))) return 0;
        put16(f, l); f[2] = col; f[3] = del;
        memcpy(f + 4, s, n);
    }

    t = w->p; c = w->p + w->cap;
    k = col ? c[col - 1] : w->n > del ? c[del] : 0;     /* a guess until the PC answers */
    tail = w->n - col - del;
    memmove(t + col + n, t + col + del, tail);
    memmove(c + col + n, c + col + del, tail);
    memcpy(t + col, s, n);
    memset(c + col, k, n);
    w->n = w->n - del + n;
    ui_lines(l, l);
    return 1;
}

int core_split(unsigned l, unsigned col)
{
    Line *w = core_line(l), new;
    unsigned char *f;
    unsigned i, n;

    if (!w || (w->flags & F_LONG) || col > w->n || total >= 32000) return 0;
    i = l - wbase;
    if (i + 1 >= WMAX) return 0;
    n = w->n - col;
    memset(&new, 0, sizeof(new));
    if (!room(&new, n ? n : 1)) return 0;
    if (!core_line(l) || !(f = put('N', 3))) { free(new.p); return 0; }
    put16(f, l); f[2] = col;
    memcpy(new.p, w->p + col, n);
    memcpy(new.p + new.cap, w->p + w->cap + col, n);
    new.n = n; new.flags = F_LOADED;
    w->n = col;
    drop(&win[WMAX - 1]);
    memmove(&win[i + 2], &win[i + 1], (WMAX - i - 2) * sizeof(Line));
    win[i + 1] = new;
    total++;
    ui_lines(l, GONE);
    return 1;
}

int core_join(unsigned l)
{
    Line *w = core_line(l), *x = core_line(l + 1);
    unsigned char *f;
    unsigned i;

    if (!w || !x || ((w->flags | x->flags) & F_LONG) || w->n + x->n > LMAX) return 0;
    if (!room(w, w->n + x->n)) return 0;
    if (!(f = put('J', 2))) return 0;
    put16(f, l);
    memcpy(w->p + w->n, x->p, x->n);
    memcpy(w->p + w->cap + w->n, x->p + x->cap, x->n);
    w->n += x->n;
    drop(x);
    i = l + 1 - wbase;
    memmove(&win[i], &win[i + 1], (WMAX - i - 1) * sizeof(Line));
    memset(&win[WMAX - 1], 0, sizeof(Line));
    total--;
    ui_lines(l, GONE);
    return 1;
}

/* ---- messages about lines from the PC ---- */

static void color(Line *w, const unsigned char *p, unsigned len)
{
    unsigned i = 0, n;
    while (len--) {
        for (n = (*p & 31) + 1; n && i < w->n; n--) w->p[w->cap + i++] = *p >> 5;
        p++;
    }
    while (i < w->n) w->p[w->cap + i++] = 0;
}

void core_msg(int type, uint16_t seq, const unsigned char *p, unsigned len)
{
    unsigned l;
    Line *w;

    confirm(seq);
    if ((type != 't' && type != 'c') || len < 2) return;
    if ((l = locate(get16(p))) == GONE || !(w = slot(l))) return;
    if (type == 'c') {
        if (!(w->flags & F_LOADED)) return;
        color(w, p + 2, len - 2);
    } else {
        unsigned n = p[3];
        if (len < 4 + n) return;
        if (!room(w, n ? n : 1)) { w->flags = 0; return; }
        memcpy(w->p, p + 4, n);
        w->n = n;
        w->flags = F_LOADED | (p[2] ? F_LONG : 0);
        color(w, p + 4 + n, len - 4 - n);
    }
    ui_lines(l, l);
}
