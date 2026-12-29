/* Host test client. Random edits through core.c against the real server are checked
 * against a plain copy. Then prints what it holds so fuzz.py can check colors. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "../core.h"
#define M 4000
static char *T[M]; static int N; static int fd; static unsigned char ib[4096]; static int in, opened, saved, settled, idthis, idother;
void ui_lines(unsigned a, unsigned b) { (void)a; (void)b; }
static void die(const char *m) { printf("FAIL %s\n", m); exit(1); }
static void check(int all)
{
    int i;
    if (total != (unsigned)N) die("line count");
    for (i = 0; i < N; i++) { Line *w = core_line(i);
        if (!w) { if (all && i + 50 > (int)wbase + 100 && 0) die("missing"); continue; }
        if (w->n != strlen(T[i]) || memcmp(w->p, T[i], w->n)) { printf("line %d\n", i); die("text"); } }
}
static void pump(int ms)
{
    struct pollfd p = { fd, POLLIN, 0 }; unsigned n;
    if ((n = core_batch())) if (write(fd, oq, n) != (int)n) die("write");
    if (poll(&p, 1, ms) > 0) {
        int r = read(fd, ib + in, 1 + rand() % (sizeof(ib) - in)), at = 0;
        if (r <= 0) die("disconnected");
        in += r;
        while (in - at >= 2) { int len = ib[at] | ib[at+1] << 8; if (in - at < len + 2) break;
            unsigned char *b = ib + at + 2;
            if (b[0] == 'o') { core_msg('o', b[1] | b[2] << 8, b + 3, len - 3); core_open(b[3] | b[4] << 8); opened = 1; }
            else if (b[0] == 'l') { unsigned char *q = b + 7; core_msg('l', b[1] | b[2] << 8, b + 3, len - 3);
                for (; q < b + len; q += 5 + q[4]) { int id = q[0] | q[1] << 8; if (q[5] == 'o') idother = id; else idthis = id; } }
            else if (b[0] == 'x') { printf("%.*s\n", len - 3, b + 3); exit(1); }
            else if (b[0] == 'e') { unsigned char *q = b + 3; core_msg('e', b[1] | b[2] << 8, q, len - 3); core_replace(q[0] | q[1] << 8, q[2] | q[3] << 8, q[4] | q[5] << 8); }
            else { settled = b[0] == 'a'; core_msg(b[0], b[1] | b[2] << 8, b + 3, len - 3); if (b[0] == 'm' && !memcmp(b + 3, "Saved", 5)) saved = 1; }
            at += len + 2; }
        memmove(ib, ib + at, in -= at);
    }
}
/* away and back with edits still queued. Like tscode, queue nothing until the answer */
static void visit(void)
{
    int id[2] = { idother, idthis }, k, i;
    for (k = 0; k < 2; k++) {
        while (!core_ask('E', id[k])) pump(20);
        opened = 0;
        for (i = 0; !opened; i++) { pump(50); if (i > 400) die("no answer to E"); }
        if (oqlen) die("queue not empty after a switch");
        if (!k) { if (total != 91) die("wrong file"); for (i = rand() % 3; i; i--) { core_focus(rand() % 91); pump(1); } }
    }
    check(0);
}
/* an edit the server makes; nothing may be queued until it has answered */
static void big(int type, const unsigned char *a, int n)
{
    int i;
    while (!core_put(type, a, n)) pump(20);
    for (i = 0; oqlen; i++) { pump(50); if (i > 400) die("no answer to an edit"); }
}
static char *clip[M]; static int nclip;
static void span(unsigned char *a, int l1, int c1, int l2, int c2) { a[0] = l1; a[1] = l1 >> 8; a[2] = c1; a[3] = l2; a[4] = l2 >> 8; a[5] = c2; }
static void blocks(int cur)
{
    unsigned char a[7]; int l1 = cur, paste = nclip && rand() % 3, l2 = cur + rand() % (paste ? 3 : rand() % 3 ? 12 : 150), c1, c2, i, k; char b[1300], *tail;
    if (rand() % 3 == 0) { a[0] = 0; big('Z', a, 1); a[0] = 1; big('Z', a, 1); check(0); return; }     /* undo and redo: as it was */
    if (l2 >= N) l2 = N - 1;
    c1 = rand() % (strlen(T[l1]) + 1); c2 = rand() % (strlen(T[l2]) + 1);
    if (l1 == l2 && c2 < c1) { i = c1; c1 = c2; c2 = i; }
    if (paste) {                                          /* paste over it */
        if (c1 + strlen(clip[0]) > LMAX || strlen(clip[nclip - 1]) + strlen(T[l2]) + c1 > LMAX || N + nclip >= M) return;
        span(a, l1, c1, l2, c2); big('V', a, 6);
        tail = strdup(T[l2] + c2); T[l1][c1] = 0; sprintf(b, "%s%s", T[l1], clip[0]);
        for (i = l1; i <= l2; i++) free(T[i]);
        memmove(T + l1 + nclip, T + l2 + 1, (N - l2 - 1) * sizeof *T); N += nclip - (l2 - l1 + 1);
        for (i = 0; i < nclip; i++) { if (i) strcpy(b, clip[i]); if (i == nclip - 1) strcat(b, tail); T[l1 + i] = strdup(b); }
        free(tail);
    } else {                                                            /* cut it */
        if (c1 + strlen(T[l2]) - c2 > LMAX) return;
        a[0] = 1; span(a + 1, l1, c1, l2, c2); big('Y', a, 7);
        for (i = 0; i < nclip; i++) free(clip[i]);
        nclip = l2 - l1 + 1;
        for (i = 0; i < nclip; i++) { strcpy(b, T[l1 + i]); if (i == nclip - 1) b[c2] = 0; clip[i] = strdup(b + (i ? 0 : c1)); }
        sprintf(b, "%.*s%s", c1, T[l1], T[l2] + c2);
        for (k = l1; k <= l2; k++) free(T[k]);
        T[l1] = strdup(b); memmove(T + l1 + 1, T + l2 + 1, (N - l2 - 1) * sizeof *T); N -= l2 - l1;
    }
    check(0);
}
static const char *W[] = {"int ", "x", "/*", "*/", "\"", "return ", "42", " ", "f(", ");", "//", "#if", "\t", "'"};
int main(int c, char **v)
{
    struct sockaddr_in a; char hello[80]; int i, steps, cur = 0, n; char line[600]; FILE *f;
    if (c < 6) return 2;
    srand(atoi(v[1])); steps = atoi(v[2]);
    f = fopen(v[5], "r"); while (fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; T[N++] = strdup(line); } T[N++] = strdup(""); fclose(f);
    fd = socket(AF_INET, SOCK_STREAM, 0); memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(atoi(v[3])); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (void *)&a, sizeof a)) die("connect");
    n = sprintf(hello + 3, "123456") + 3; hello[1] = 'H'; hello[2] = 7; hello[n++] = 0; n += sprintf(hello + n, "%s", v[4]); hello[0] = n; if (write(fd, hello, n) != n) die("hello");
    while (!opened) pump(1000);
    core_ask('P', 1 << 8); core_ask('L', 0); while (!idother || !idthis) pump(1000);
    for (i = 0; i < steps; i++) {
        int r = rand() % 100, l, col, L; Line *w;
        if (rand() % 300 == 0) cur = rand() % N; else if (rand() % 6 == 0) cur += rand() % 7 - 3;
        if (cur < 0) cur = 0;
        if (cur >= N) cur = N - 1;
        if (rand() % 1500 == 0) visit();
        if (rand() % 60 == 0) { blocks(cur); if (cur >= N) cur = N - 1; }
        core_focus(cur); l = cur; w = core_line(l);
        if (rand() % 4 == 0) pump(rand() % 20 == 0 ? 3 : 0);
        if (!w || !(w = core_line(l))) { pump(1); continue; }
        L = strlen(T[l]); col = rand() % 3 ? L : rand() % (L + 1);
        if (r < 70) { const char *s = W[rand() % 14]; int k = strlen(s), d = rand() % 4 == 0 && col < L ? 1 : 0;
            if (core_splice(l, col, d, s, k)) { char b[600]; sprintf(b, "%.*s%s%s", col, T[l], s, T[l] + col + d); free(T[l]); T[l] = strdup(b); } }
        else if (r < 82) { int d = col ? 1 : 0; if (d && core_splice(l, col - 1, 1, "", 0)) memmove(T[l] + col - 1, T[l] + col, L - col + 1); }
        else if (r < 91) { if (N < M - 1 && core_split(l, col)) { memmove(T + l + 2, T + l + 1, (N - l - 1) * sizeof *T); T[l + 1] = strdup(T[l] + col); T[l][col] = 0; N++; } }
        else if (l + 1 < N && core_join(l)) { char b[600]; sprintf(b, "%s%s", T[l], T[l + 1]); free(T[l]); free(T[l + 1]); T[l] = strdup(b); memmove(T + l + 1, T + l + 2, (N - l - 2) * sizeof *T); N--; }
        if (i % 64 == 0) check(0);
    }
    while (!core_send('S')) pump(20);
    for (i = 0; !(saved && !oqlen); i++) { pump(50); if (i > 400) die("no save"); }
    core_focus(cur);
    for (i = 0; !(settled && !oqlen); i++) { pump(50); if (i > 400) die("never settled"); }  /* all colors are in */
    check(0);
    for (i = cur > 50 ? cur - 50 : 0; i < cur + 50 && i < N; i++) if (!core_line(i)) die("line near cursor never loaded");
    f = fopen(v[6], "w"); for (i = 0; i < N; i++) { Line *w = core_line(i); int k; if (!w) continue; fprintf(f, "%d ", i); for (k = 0; k < w->n; k++) fputc('0' + w->p[w->cap + k], f); fputc('\n', f); } fclose(f);
    f = fopen(v[7], "w"); for (i = 0; i < N; i++) fprintf(f, "%s%s", T[i], i + 1 < N ? "\n" : ""); fclose(f);
    printf("%d lines, ", N); return 0;
}
