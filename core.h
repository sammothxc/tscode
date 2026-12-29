/*
 * core.h - the part of the document the 8088 holds and the edits it still
 * owes the PC. No screen or network code in here; see PROTOCOL.md.
 */
#ifndef CORE_H
#define CORE_H
#include <stdint.h>

#define WMAX    200             /* lines held around the cursor */
#define LMAX    250             /* longest line that can be edited */
#define OQMAX   1536            /* unacknowledged edits, in bytes */
#define BATCH   512             /* most bytes in flight at once */

#define F_LOADED 1
#define F_ASKED  2              /* requested from the PC */
#define F_LONG   4              /* cut short by the PC. read only */

typedef struct {
    unsigned char *p;           /* text[cap] then class[cap] */
    unsigned char n, cap, flags;
} Line;

extern unsigned total;          /* lines in the file */
extern unsigned wbase;          /* file line held in win[0] */
extern Line win[WMAX];
extern unsigned char oq[OQMAX];
extern unsigned oqlen, inflight;

extern void ui_lines(unsigned from, unsigned to);  /* these need redrawing */

void     core_open(unsigned lines);
Line    *core_line(unsigned l);                 /* 0 unless loaded */
void     core_focus(unsigned l);                /* keep lines around l loaded */
int      core_splice(unsigned l, unsigned col, unsigned del, const char *s, unsigned n);
int      core_split(unsigned l, unsigned col);
int      core_join(unsigned l);                 /* append line l+1 to line l */
int      core_send(int type);                   /* an operation without arguments */
int      core_ask(int type, unsigned arg);      /* one with a number */
int      core_put(int type, const unsigned char *a, unsigned n);
void     core_replace(unsigned first, unsigned gone, unsigned new);     /* the PC changed these lines */
int      core_unsent(void);                     /* edits the PC has not confirmed */
unsigned core_batch(void);                      /* bytes of oq to send now */
void     core_msg(int type, uint16_t seq, const unsigned char *p, unsigned len);
#endif
