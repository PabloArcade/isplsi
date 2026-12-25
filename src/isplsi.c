/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) DARKSOFT */
/*
 * Decompiler for Lattice ispLSI 1000-family fuse files (dies 1016, 1024, 1032, 1048, 1048C, 1016E, 1032E, 1048E)
 * and ispLSI 2000-family fuse files (2032, 2064, 2096, 2128, 2192 and their A, E, VE and VL forms).
 *
 *   isplsidump <file.jed> <out dir> [--part <part>] [--name <module>]
 *   isplsidump --selftest | --version
 *
 * Written into <out dir>:
 *   <name>.abl      ABEL-HDL source for the design flow
 *   <name>.locks    lock list (signal, pin)
 *   <name>.clocks   clock list (node, clock line): outputs of the clock GLB that feed a clock line
 *   <name>.protect  protect list: nodes of latches built from gates (their equations must stay unreduced)
 *   <name>.v        delay-free Verilog model (a check only)
 *   REPORT.txt      what was read and the warnings; or the refusal, by name, and nothing else
 * Exit code: 0 = decoded, 2 = refused, 1 = error.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.  It is distributed WITHOUT ANY WARRANTY; see the file LICENSE.
 */
#define TOOL "isplsidump"
#define VERSION "0.97"

#define __USE_MINGW_ANSI_STDIO 1
#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

/* ---- tables -------------------------------------------------------------------------------------------- */
struct t_part { const char *part, *die, *dev; };
struct t_cdfuse { const char *name; int rr, cc, dv, fl; };
struct t_inst { const char *name; int flags, row, col, first, count, ded; };
struct t_abs { const char *name; int row, col, dv, orp; };
struct t_pat { int block, wire, group, input, sub; };
struct t_zero { int row, col; };
struct t_const { const char *name; char value; };
struct t_poolblock { int block, io, group; };
struct t_ded { const char *glb; int input; const char *code, *source; };
struct t_clock { const char *line, *prefix, *code, *source; };
struct t_oe { const char *code, *beh, *inv, *kind, *source, *half, *own; };
struct t_in { const char *code, *beh, *inv, *line; };
struct t_out { const char *code, *pol; };
struct t_pin { const char *dev, *cell, *pin; };
struct t_clk2 { const char *code, *source, *inv; };
struct t_sel { const char *cls, *code, *glb, *out; };
struct t_sem { const char *rule, *value; };
struct t_open { const char *dev, *name; int row, col; char value; };     /* name: fuse, "" = position row/col, "@<pin>" = programming pin */
struct t_die {
    const char *name; int rows, cols, e;
    const struct t_cdfuse *cdf; const struct t_inst *inst; int ninst;
    const struct t_abs *abs; int nabs; const struct t_pat *pat; int npat;
    const struct t_zero *zero; const struct t_const *cst; int ncst;
    const struct t_poolblock *pb; int npb; const struct t_ded *ded; int nded;
    const struct t_clock *clk; int nclk; const struct t_oe *oe; int noe;
    const struct t_in *in; int nin; const struct t_out *out; int nout;
    const struct t_pin *pin; int npin; int x10[4]; const char *sup[3];
    /* 2000 family only */
    int k2, extra, per_mb;
    const struct t_clk2 *clk2; const struct t_sel *sel; const struct t_sem *sem;
    const char *const *iocls; const char *const *sup2;
};
struct t_ues { const char *die; int len; };      /* digits of the field U of a die (user electronic signature) */
struct t_uck { const char *die; int len; int sum; };  /* field U without the note: digits; sum = 1: the value is the fuse checksum */
#include "tables_1000.h"
#include "tables_2000.h"
#define NOPEN ((int)(sizeof T_OPEN / sizeof T_OPEN[0]) - 1)
#define NOPEN_2000 ((int)(sizeof T_OPEN_2000 / sizeof T_OPEN_2000[0]) - 1)
#define NPARTS ((int)(sizeof T_PARTS / sizeof T_PARTS[0]) - 1)
#define NDIES ((int)(sizeof T_DIES / sizeof T_DIES[0]))
#define NDIES_2000 ((int)(sizeof T_DIES_2000 / sizeof T_DIES_2000[0]))
#define EXTRA_FUSES 32      /* fuses after the array in the fuse files of some dies; read only when all are 0 */
#define PER_MB (DIE->k2 ? DIE->per_mb : 16)            /* I/O cells per megablock */

/* ---- small tools ----------------------------------------------------------------------------------------- */
static jmp_buf refuse_jmp;
static const char *refuse_name, *refuse_detail;

static void die_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: ", TOOL);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) die_msg("out of memory");
    return p;
}

static void *xrealloc(void *q, size_t n)
{
    void *p = realloc(q, n ? n : 1);
    if (!p) die_msg("out of memory");
    return p;
}

static char *xstrdup(const char *s)
{
    char *p = xmalloc(strlen(s) + 1);
    strcpy(p, s);
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static char *sfmt(const char *fmt, ...)
{
    va_list ap;
    size_t cap = 256;
    char *p = xmalloc(cap);
    for (;;) {
        int n;
        va_start(ap, fmt);
        n = vsnprintf(p, cap, fmt, ap);
        va_end(ap);
        if (n >= 0 && (size_t)n < cap) return p;
        cap = n >= 0 ? (size_t)n + 1 : cap * 2;
        p = xrealloc(p, cap);
    }
}

static void refuse(const char *name, const char *detail)
{
    refuse_name = name;
    refuse_detail = detail ? detail : "";
    longjmp(refuse_jmp, 1);
}

struct sb { char *p; size_t n, cap; };

static void sb_add(struct sb *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2 + 64;
        b->p = xrealloc(b->p, b->cap);
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void sb_str(struct sb *b, const char *s) { sb_add(b, s, strlen(s)); }

static char *sb_done(struct sb *b)
{
    if (!b->p) return xstrdup("");
    return b->p;
}

/* list of strings */
struct sl { char **v; int n, cap; };

static void sl_add(struct sl *l, char *s)
{
    if (l->n == l->cap) {
        l->cap = l->cap * 2 + 16;
        l->v = xrealloc(l->v, (size_t)l->cap * sizeof *l->v);
    }
    l->v[l->n++] = s;
}

static int sl_has(const struct sl *l, const char *s)
{
    int i;
    for (i = 0; i < l->n; i++)
        if (!strcmp(l->v[i], s)) return 1;
    return 0;
}

static void sl_set(struct sl *l, const char *s)       /* add once */
{
    if (!sl_has(l, s)) sl_add(l, xstrdup(s));
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int cmp_len_str(const void *a, const void *b)
{
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    size_t lx = strlen(x), ly = strlen(y);
    if (lx != ly) return lx < ly ? -1 : 1;
    return strcmp(x, y);
}

static void sl_sort(struct sl *l) { if (l->n > 1) qsort(l->v, (size_t)l->n, sizeof *l->v, cmp_str); }

static char *sl_join(const struct sl *l, const char *sep)
{
    struct sb b = {0, 0, 0};
    int i;
    for (i = 0; i < l->n; i++) {
        if (i) sb_str(&b, sep);
        sb_str(&b, l->v[i]);
    }
    return sb_done(&b);
}

static int isword(int c) { return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int isdig(int c) { return c >= '0' && c <= '9'; }
static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

static char *vid(const char *s)                        /* every character that is not a letter, digit or '_' -> '_' */
{
    char *p = xstrdup(s), *q;
    for (q = p; *q; q++)
        if (!isword((unsigned char)*q)) *q = '_';
    return p;
}

/* ---- the device structure -------------------------------------------------------------------------------- */
#define R_ORP 1
#define R_AND 2
struct cell { const char *owner, *name; int dv, role, used; int e_io, e_out; const char *e_glb; };

struct cfgent { const char *name; char v; };
struct owner { const char *name; struct cfgent *e; int n, cap; };
struct lit { int in, inv; };
struct glbdata {
    const char *name;
    struct lit *pt[20]; int npt[20];
    int pool_set[16], pool_block[16], pool_wire[16];
};
struct orp { int io; const char *glb; int out; };
struct elec { const char *owner, *name; char v; int k, r, c; };

static const struct t_die *DIE;
static const char *PART, *DEVFILE;
static char *F;                                        /* fuse values '0' / '1' */
static struct cell *CELL;                              /* rows * cols */
static const char **GLB_UP, **GLB_LO;                  /* column block -> GLB name */
static int *POOLROW, POOLROW0, NPOOLROWS, SUBROWS;
static int *POOLMAP, PM_B, PM_S;                       /* (block, sub-row, input) -> wire * 16 + group, or -1 */
static struct owner *OWN; static int NOWN, CAPOWN;
static struct glbdata *GLBS; static int NGLB;
static const char **IOS; static int NIO;
static struct orp *ORPS; static int NORP, CAPORP;
static struct elec *ELEC; static int NELEC, CAPELEC;
static int GOE0_PROGRAMMED;
static char *UES;                                      /* the digits of the field U, or NULL */
static int UES_SUM;                                    /* field U without the note: 1 = equal to the fuse checksum, 2 = not, 0 = not said */
static int RESET_OFF;                                  /* the pin RESET/Y1 is a clock input, no device reset */
static struct sl OD_CELLS, BY_CELLS;                   /* I/O cells: open-drain output; output routing bypass */
static struct sl OD_PINS, BY_PINS, PROPS; static const char *OD_IDLE;

static struct owner *owner_of(const char *name, int make)
{
    int i;
    for (i = NOWN - 1; i >= 0; i--)
        if (OWN[i].name == name || !strcmp(OWN[i].name, name)) return &OWN[i];
    if (!make) return NULL;
    if (NOWN == CAPOWN) {
        CAPOWN = CAPOWN * 2 + 64;
        OWN = xrealloc(OWN, (size_t)CAPOWN * sizeof *OWN);
    }
    memset(&OWN[NOWN], 0, sizeof *OWN);
    OWN[NOWN].name = name;
    return &OWN[NOWN++];
}

static void cfg_set(struct owner *o, const char *name, char v)
{
    int i;
    for (i = 0; i < o->n; i++)
        if (o->e[i].name == name || !strcmp(o->e[i].name, name)) { o->e[i].v = v; return; }
    if (o->n == o->cap) {
        o->cap = o->cap * 2 + 32;
        o->e = xrealloc(o->e, (size_t)o->cap * sizeof *o->e);
    }
    o->e[o->n].name = name;
    o->e[o->n++].v = v;
}

static char cfg_get(const char *owner, const char *name)      /* 0 = no such fuse */
{
    struct owner *o = owner_of(owner, 0);
    int i;
    if (!o) return 0;
    for (i = 0; i < o->n; i++)
        if (!strcmp(o->e[i].name, name)) return o->e[i].v;
    return 0;
}

static char cfg_need(const char *owner, const char *name)
{
    char v = cfg_get(owner, name);
    if (!v) die_msg("internal: %s has no fuse %s", owner, name);
    return v;
}

static int cmp_cfg(const void *a, const void *b)
{
    return strcmp(((const struct cfgent *)a)->name, ((const struct cfgent *)b)->name);
}

static void cfg_sort(void)
{
    int i;
    for (i = 0; i < NOWN; i++)
        if (OWN[i].n > 1) qsort(OWN[i].e, (size_t)OWN[i].n, sizeof *OWN[i].e, cmp_cfg);
}

static struct glbdata *glb_of(const char *name)
{
    int i;
    for (i = 0; i < NGLB; i++)
        if (!strcmp(GLBS[i].name, name)) return &GLBS[i];
    die_msg("internal: %s is not a GLB", name);
    return NULL;
}

static int is_glb_name(const char *s)                  /* [A-H]\d+ */
{
    const char *p = s + 1;
    if (s[0] < 'A' || s[0] > 'H' || !isdig((unsigned char)*p)) return 0;
    while (isdig((unsigned char)*p)) p++;
    return !*p;
}

static int is_io_name(const char *s)                   /* IO\d+ */
{
    const char *p = s + 2;
    if (s[0] != 'I' || s[1] != 'O' || !isdig((unsigned char)*p)) return 0;
    while (isdig((unsigned char)*p)) p++;
    return !*p;
}

static int glb_index(const char *g) { return (g[0] - 65) * 8 + atoi(g + 1); }

static int cmp_glb(const void *a, const void *b)
{
    return glb_index(((const struct glbdata *)a)->name) - glb_index(((const struct glbdata *)b)->name);
}

static int cmp_io(const void *a, const void *b)
{
    return atoi(*(const char *const *)a + 2) - atoi(*(const char *const *)b + 2);
}

/* fuse map of the die: which named fuse sits on which (row, column) */
static void build_map(void)
{
    const struct t_die *d = DIE;
    int rows = d->rows, cols = d->cols, i, j, nblk = cols / 20;
    int *used, up = -1, lo = -1, *orows, norows = 0, r, c;
    CELL = xmalloc((size_t)rows * cols * sizeof *CELL);
    memset(CELL, 0, (size_t)rows * cols * sizeof *CELL);
    GLB_UP = xmalloc((size_t)(nblk + 1) * sizeof *GLB_UP);
    GLB_LO = xmalloc((size_t)(nblk + 1) * sizeof *GLB_LO);
    for (i = 0; i <= nblk; i++) GLB_UP[i] = GLB_LO[i] = NULL;
    for (i = 0; i < d->ninst; i++) {
        const struct t_inst *in = &d->inst[i];
        if (in->first < 0) continue;
        if (is_glb_name(in->name)) {
            int cb = in->col / 20;
            if (cb >= 0 && cb <= nblk) {
                if (in->flags & 0x20) GLB_UP[cb] = in->name;
                else GLB_LO[cb] = in->name;
            }
        }
        for (j = 0; j < in->count; j++) {
            const struct t_cdfuse *f = &d->cdf[in->first + j];
            struct cell *ce;
            if (in->ded) { r = in->row; c = in->col; }
            else {
                r = (in->flags & 0x20) ? in->row - f->rr : in->row + f->rr;
                c = in->col + f->cc;
            }
            if (r < 0 || r >= rows || c < 0 || c >= cols || CELL[r * cols + c].used) continue;
            ce = &CELL[r * cols + c];
            ce->used = 1; ce->owner = in->name; ce->name = f->name; ce->dv = f->dv;
            ce->role = in->ded ? 0 : f->fl;
        }
    }
    /* fuses listed with their own position; the output-routing list gives one 20-column block and is repeated */
    for (i = 0; i < d->nabs; i++) {
        const struct t_abs *a = &d->abs[i];
        if (a->orp) continue;
        if (a->row < 0 || a->row >= rows || a->col < 0 || a->col >= cols || CELL[a->row * cols + a->col].used) continue;
        CELL[a->row * cols + a->col].used = 1;
        CELL[a->row * cols + a->col].owner = "die";
        CELL[a->row * cols + a->col].name = a->name;
        CELL[a->row * cols + a->col].dv = a->dv;
        CELL[a->row * cols + a->col].role = 0;
    }
    for (i = 0; i < d->nabs; i++) {
        const struct t_abs *a = &d->abs[i];
        struct sl names = {0, 0, 0};
        char *joined;
        int cb, first = 1;
        if (!a->orp) continue;
        for (j = 0; j < i; j++)
            if (d->abs[j].orp && d->abs[j].row == a->row && d->abs[j].col == a->col) first = 0;
        if (!first) continue;
        for (j = i; j < d->nabs; j++)
            if (d->abs[j].orp && d->abs[j].row == a->row && d->abs[j].col == a->col) sl_add(&names, (char *)d->abs[j].name);
        joined = sl_join(&names, " or ");
        for (cb = 0; cb < nblk; cb++) {
            struct cell *ce;
            const char *g;
            r = a->row; c = 20 * cb + a->col;
            if (r < 0 || r >= rows || c < 0 || c >= cols) die_msg("internal: output-routing list outside the die");
            ce = &CELL[r * cols + c];
            if (ce->used) continue;
            g = r < rows / 2 ? GLB_UP[cb] : GLB_LO[cb];
            ce->used = 1; ce->owner = g ? g : sfmt("column block %d", cb); ce->name = joined; ce->dv = a->dv; ce->role = R_ORP;
        }
    }
    used = xmalloc((size_t)rows * sizeof *used);
    memset(used, 0, (size_t)rows * sizeof *used);
    for (r = 0; r < rows; r++)
        for (c = 0; c < cols; c++)
            if (CELL[r * cols + c].used) {
                used[r] = 1;
                if (CELL[r * cols + c].role & R_AND) {
                    if (r < rows / 2) { if (r > up) up = r; }
                    else if (lo < 0 || r < lo) lo = r;
                }
            }
    if (up < 0 || lo < 0) die_msg("internal: no AND array rows");
    POOLROW = xmalloc((size_t)rows * sizeof *POOLROW);
    memset(POOLROW, 0, (size_t)rows * sizeof *POOLROW);
    POOLROW0 = -1; NPOOLROWS = 0;
    for (r = up + 1; r < lo; r++)
        if (!used[r]) {
            POOLROW[r] = 1 + NPOOLROWS++;          /* 1 + index in the list of pool rows */
            if (POOLROW0 < 0) POOLROW0 = r;
        }
    /* E dies: the output-routing row of a band holds, for every I/O cell, eight positions */
    orows = xmalloc((size_t)rows * sizeof *orows);
    for (r = 0; r < rows; r++)
        for (c = 0; c < cols; c++)
            if (CELL[r * cols + c].used && (CELL[r * cols + c].role & R_ORP) && strstr(CELL[r * cols + c].name, "IOCW")) {
                orows[norows++] = r;
                break;
            }
    for (i = 0; i < d->ninst && norows; i++) {
        const struct t_inst *in = &d->inst[i];
        int n, gi, best = orows[0];
        if (!is_io_name(in->name)) continue;
        n = atoi(in->name + 2);
        for (j = 1; j < norows; j++)
            if (abs(orows[j] - in->row) < abs(best - in->row)) best = orows[j];
        for (gi = 0; gi < 8; gi++) {
            struct cell *ce;
            c = in->col + 10 * ((in->flags & 0xf) - 1) + 1 + gi;
            if (c < 0 || c >= cols) continue;
            ce = &CELL[best * cols + c];
            if (ce->used && (ce->role & R_ORP) && strstr(ce->name, "IOCW") && !strstr(ce->name, "<-")) {
                ce->e_glb = sfmt("%c%d", 65 + n / 16, gi);
                ce->name = sfmt("ORP IO%d <- %c%d.O%d [%s]", n, 65 + n / 16, gi, n % 4, ce->name);
                ce->owner = in->name; ce->e_io = n; ce->e_out = n % 4;
            }
        }
    }
    /* routing pool pattern: (block, sub-row, GLB input) -> (wire, group); the last line of the table wins */
    {
        int seen[64], ns = 0, maxb = 0, maxs = 0;
        for (i = 0; i < d->npat; i++) {
            int k, f = 0;
            for (k = 0; k < ns; k++) if (seen[k] == d->pat[i].sub) f = 1;
            if (!f) { if (ns == 64) die_msg("internal: pool pattern"); seen[ns++] = d->pat[i].sub; }
            if (d->pat[i].block > maxb) maxb = d->pat[i].block;
            if (d->pat[i].sub > maxs) maxs = d->pat[i].sub;
        }
        SUBROWS = ns ? ns : 1;
        PM_B = maxb + 1; PM_S = maxs + 1;
        POOLMAP = xmalloc((size_t)PM_B * PM_S * 16 * sizeof *POOLMAP);
        for (i = 0; i < PM_B * PM_S * 16; i++) POOLMAP[i] = -1;
        for (i = 0; i < d->npat; i++)
            POOLMAP[(d->pat[i].block * PM_S + d->pat[i].sub) * 16 + d->pat[i].input] = d->pat[i].wire * 16 + d->pat[i].group;
    }
    free(used); free(orows);
}

static int jed_col(int k)
{
    int cols = DIE->cols;
    return k < cols / 2 ? cols - 2 - 2 * k : 2 * cols - 1 - 2 * k;
}

/* ---- reading the JEDEC file ------------------------------------------------------------------------------ */
static int space_u(int c)          /* white space of a text pattern */
{
    return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f) || c == 0x85 || c == 0xa0;
}

static int space_b(int c) { return c == ' ' || (c >= 9 && c <= 13); }

static const unsigned char *find_star(const unsigned char *t, size_t n, const char *lit, size_t *after)
{
    /* first match of: '*' white space* <lit>; -> the '*', *after = offset behind the literal */
    size_t i, j, l = strlen(lit);
    for (i = 0; i < n; i++) {
        if (t[i] != '*') continue;
        j = i + 1;
        while (j < n && space_u(t[j])) j++;
        if (j + l <= n && !memcmp(t + j, lit, l)) { *after = j + l; return t + i; }
    }
    return NULL;
}

static int is_hex(int c) { return isdig(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

static void fuse_string(const unsigned char *t, size_t n, char **out, size_t *outn)
{
    size_t i, j, qf = 0, len, cap;
    char fill = '0', *f;
    int found = 0;
    for (i = 0; i + 2 < n + 0 && !found; i++)
        if (t[i] == 'Q' && t[i + 1] == 'F' && isdig(t[i + 2])) {
            int digits = 0;
            for (j = i + 2; j < n && isdig(t[j]); j++) {
                if (qf < 100000000) qf = qf * 10 + (size_t)(t[j] - '0');
                digits++;
            }
            if (digits > 9 || qf > 50000000) refuse("NOT_A_JEDEC_FILE", "");
            found = 1;
        }
    if (!found) refuse("NOT_A_JEDEC_FILE", "'NoneType' object has no attribute 'group'");
    for (i = 0; i < n; i++) {
        if (t[i] != '*') continue;
        j = i + 1;
        while (j < n && space_u(t[j])) j++;
        if (j + 1 < n && t[j] == 'F' && (t[j + 1] == '0' || t[j + 1] == '1')) { fill = (char)t[j + 1]; break; }
    }
    len = qf; cap = qf + 1024;
    f = xmalloc(cap + 1);
    memset(f, fill, len);
    i = 0;
    while (i < n) {
        size_t a = 0, ws, e, nb = 0, k;
        int sat = 0;
        if (t[i] != 'L' || i + 1 >= n || !isdig(t[i + 1])) { i++; continue; }
        j = i + 1;
        while (j < n && isdig(t[j])) {
            if (a > 400000000) sat = 1; else a = a * 10 + (size_t)(t[j] - '0');
            j++;
        }
        ws = j;
        if (ws >= n || !space_u(t[ws])) { i++; continue; }
        e = ws;
        while (e < n && (space_u(t[e]) || t[e] == '0' || t[e] == '1')) e++;
        if (e - ws < 2 || e >= n || t[e] != '*') { i++; continue; }
        for (k = ws; k < e; k++) if (t[k] == '0' || t[k] == '1') nb++;
        if (sat || a > len) a = len;
        if (a + nb > cap) { cap = (a + nb) * 2; f = xrealloc(f, cap + 1); }
        for (k = ws; k < e; k++) if (t[k] == '0' || t[k] == '1') f[a++] = (char)t[k];
        if (a > len) len = a;
        i = e + 1;
    }
    f[len] = 0;
    *out = f; *outn = len;
}

/* a fuse that has one value in most packages and is read at its other value in this one */
static int is_open(const char *name, int r, int c, char v)
{
    const struct t_open *t = DIE->k2 ? T_OPEN_2000 : T_OPEN;
    int i, n = DIE->k2 ? NOPEN_2000 : NOPEN;
    for (i = 0; i < n; i++)
        if (!strcmp(t[i].dev, DEVFILE) && (!v || t[i].value == v) && (name ? !strcmp(t[i].name, name) : !t[i].name[0] && t[i].row == r && t[i].col == c))
            return 1;
    return 0;
}

/* does a named fuse of the file stand at such a value?  The reset fuse without a name is read only beside one */
static int open_item(const struct t_die *d, const char *f, size_t n, int cols)
{
    size_t k;
    int i;
    for (k = 0; k < n; k++) {
        const struct cell *ce = &CELL[(k / (size_t)cols) * (size_t)cols + (size_t)jed_col((int)(k % (size_t)cols))];
        if (!ce->used || !ce->name) continue;
        for (i = 0; i < d->ncst; i++)
            if (!strcmp(d->cst[i].name, ce->name) && f[k] != d->cst[i].value && is_open(ce->name, 0, 0, f[k])) return 1;
    }
    return 0;
}

static const unsigned char *ues_form(const unsigned char *t, size_t n, size_t *nbits)
{
    /* the end of the body, read backwards: '*' C and four hexadecimal digits '*' the note '*' U binary digits '*',
       white space allowed before each '*', after it and at the end; -> the first digit, or NULL */
    static const char note[] = "N User Electronic Signature Data";
    size_t e = n, l = sizeof note - 1, b;
#define WS_BACK while (e > 0 && space_u(t[e - 1])) e--
#define STAR_BACK if (e == 0 || t[e - 1] != '*') return NULL; e--
    WS_BACK; STAR_BACK; WS_BACK;
    b = e;                                          /* the digits; a long field is written over several lines */
    while (b > 0 && (t[b - 1] == '0' || t[b - 1] == '1' || space_u(t[b - 1]))) b--;
    if (b == e || b == 0 || t[b - 1] != 'U' || space_u(t[b])) return NULL;
    *nbits = e - b;                                 /* with the white space between the digits */
    e = b - 1;
    WS_BACK; STAR_BACK; WS_BACK;
    if (e < l || memcmp(t + e - l, note, l)) return NULL;
    e -= l;
    WS_BACK; STAR_BACK; WS_BACK;
    if (e < 5 || t[e - 5] != 'C' || !is_hex(t[e - 4]) || !is_hex(t[e - 3]) || !is_hex(t[e - 2]) || !is_hex(t[e - 1])) return NULL;
    e -= 5;
    WS_BACK; STAR_BACK;
    return t + b;
}

static const unsigned char *uck_form(const unsigned char *t, size_t n, size_t *nbits)
{
    /* the end of the body, read backwards: '*' C and four hexadecimal digits '*' U binary digits '*' (no note), white
       space allowed before each '*', after it and at the end; -> the first digit, or NULL */
    size_t e = n, b;
    WS_BACK; STAR_BACK; WS_BACK;
    b = e;
    while (b > 0 && (t[b - 1] == '0' || t[b - 1] == '1' || space_u(t[b - 1]))) b--;
    if (b == e || b == 0 || t[b - 1] != 'U' || space_u(t[b])) return NULL;
    *nbits = e - b;                                 /* with the white space between the digits */
    e = b - 1;
    WS_BACK; STAR_BACK; WS_BACK;
    if (e < 5 || t[e - 5] != 'C' || !is_hex(t[e - 4]) || !is_hex(t[e - 3]) || !is_hex(t[e - 2]) || !is_hex(t[e - 1])) return NULL;
    e -= 5;
    WS_BACK; STAR_BACK;
#undef WS_BACK
#undef STAR_BACK
    return t + b;
}

static void read_device(const unsigned char *raw, size_t rawn, const char *part_arg)
{
    const unsigned char *p2 = memchr(raw, 2, rawn), *p3 = memchr(raw, 3, rawn), *body, *m;
    size_t bodyn, flen, after, k, extra = 0;
    const struct t_part *pr = NULL;
    const struct t_die *d = NULL;
    int i, j, rows, cols;
    if (!p2 || !p3) refuse("NOT_A_JEDEC_FILE", "");
    if (part_arg) PART = part_arg;
    else {
        static const char key[] = "PART NAME";
        size_t x, y = 0;
        int ok = 0;
        for (x = 0; x + 9 <= rawn && !ok; x++) {
            if (memcmp(raw + x, key, 9)) continue;
            y = x + 9;
            while (y < rawn && space_b(raw[y])) y++;
            if (y >= rawn || raw[y] != ':') continue;
            y++;
            while (y < rawn && space_b(raw[y])) y++;
            if (y < rawn) ok = 1;
        }
        if (!ok) refuse("PART_NOT_NAMED", "the file header names no part; give one with --part");
        for (x = y; x < rawn && !space_b(raw[x]); x++) ;
        PART = xstrndup((const char *)raw + y, x - y);
    }
    for (i = 0; i < NPARTS; i++)
        if (!strcmp(T_PARTS[i].part, PART)) { pr = &T_PARTS[i]; break; }
    if (!pr || !pr->die[0]) refuse("PART_UNKNOWN", PART);
    for (i = 0; i < NDIES; i++)
        if (!strcmp(T_DIES[i].name, pr->die)) d = &T_DIES[i];
    for (i = 0; i < NDIES_2000; i++)
        if (!strcmp(T_DIES_2000[i].name, pr->die)) d = &T_DIES_2000[i];
    if (!d) refuse("DIE_NOT_IN_SCOPE", sfmt("%s (die %s)", PART, pr->die));
    j = 0;
    if (d->k2) {
        for (i = 0; d->sup2[i]; i++)
            if (pr->dev[0] && !strcmp(d->sup2[i], pr->dev)) j = 1;
    } else
        for (i = 0; i < 3; i++)
            if (d->sup[i][0] && !strcmp(d->sup[i], pr->dev)) j = 1;
    if (!j) refuse("PACKAGE_NOT_SUPPORTED", sfmt("%s (die %s, package pin file %s)", PART, d->name, pr->dev[0] ? pr->dev : "none"));
    DIE = d; DEVFILE = pr->dev;
    body = p2 + 1;
    bodyn = p3 > p2 ? (size_t)(p3 - p2 - 1) : 0;
    if (find_star(body, bodyn, "G1", &after)) refuse("SECURITY_FIELD_SET", "field G1");
    fuse_string(body, bodyn, &F, &flen);
    rows = d->rows; cols = d->cols;
    if (d->k2 && flen == (size_t)rows * cols + EXTRA_FUSES)
        extra = EXTRA_FUSES;
    else if (flen != (size_t)rows * cols)
        refuse("FUSE_COUNT", sfmt("file has %lu fuses, die %s has %d", (unsigned long)flen, d->name, rows * cols));
    /* stated checksum: '*' white space* 'C' and four hexadecimal digits */
    m = NULL;
    for (k = 0; k < bodyn && !m; k++) {
        size_t q;
        if (body[k] != '*') continue;
        q = k + 1;
        while (q < bodyn && space_u(body[q])) q++;
        if (q + 5 <= bodyn && body[q] == 'C' && is_hex(body[q + 1]) && is_hex(body[q + 2]) && is_hex(body[q + 3]) && is_hex(body[q + 4]))
            m = body + q + 1;
    }
    if (m) {
        unsigned long s = 0, stated;
        char hex[5];
        for (k = 0; k < flen; k += 8) {
            unsigned b = 0;
            size_t q;
            for (q = 0; q < 8 && k + q < flen; q++)
                if (F[k + q] == '1') b |= 1u << q;       /* fuse k = bit k mod 8 of byte k div 8 */
            s += b;
        }
        memcpy(hex, m, 4); hex[4] = 0;
        stated = strtoul(hex, NULL, 16);
        if ((s & 0xffff) != stated) refuse("FUSE_CHECKSUM", sfmt("stated %s, computed %04lX", hex, s & 0xffff));
    }
    {
        /* user electronic signature: read only on a die whose field U is known, and only written as: after the field C
           the note "N User Electronic Signature Data" and one field U of binary digits, then the end of the file */
        int nu = 0, nn = 0, want = 0;
        size_t q, nb = 0;
        const unsigned char *bits;
        for (k = 0; k < bodyn; k++) {
            if (body[k] != '*') continue;
            q = k + 1;
            while (q < bodyn && space_u(body[q])) q++;
            if (q < bodyn && body[q] == 'U') nu++;
            if (q + 17 <= bodyn && !memcmp(body + q, "N User Electronic", 17)) nn++;
        }
        {
            /* the field U without the note (the fitter's checksum option): one field of the recorded length directly
               after the field C at the end of the file, on a die whose layout is recorded */
            int wantf = 0, sumf = 0;
            size_t nd = 0;
            for (i = 0; T_UCK[i].die; i++)
                if (!strcmp(T_UCK[i].die, d->name)) { wantf = T_UCK[i].len; sumf = T_UCK[i].sum; }
            bits = nu == 1 && nn == 0 && wantf ? uck_form(body, bodyn, &nb) : NULL;
            for (k = 0; bits && k < nb; k++)
                if (bits[k] == '0' || bits[k] == '1') nd++;
            if (bits && nd == (size_t)wantf) {
                unsigned long s = 0, v = 0;
                UES = xmalloc(nb + 1);
                for (k = 0, q = 0; k < nb; k++)
                    if (bits[k] == '0' || bits[k] == '1') UES[q++] = (char)bits[k];
                UES[q] = 0;
                for (k = 0; k < flen; k += 8) {
                    unsigned b = 0;
                    for (q = 0; q < 8 && k + q < flen; q++)
                        if (F[k + q] == '1') b |= 1u << q;
                    s += b;
                }
                for (k = 0, q = 1; UES[k]; k++) {            /* q = 0: the value does not fit into 32 bits */
                    if (v >> 31) q = 0;
                    v = (v << 1 | (unsigned long)(UES[k] - '0')) & 0xfffffffful;
                }
                if (sumf) UES_SUM = q && v == (s & 0xffff) ? 1 : 2;
                nu = nn = 0;
            }
        }
        if (nu || nn) {
            for (i = 0; T_UES[i].die; i++)
                if (!strcmp(T_UES[i].die, d->name)) want = T_UES[i].len;
            if (!want) refuse("UES_FIELD_UNSUPPORTED", "the file carries a U field");
            bits = ues_form(body, bodyn, &nb);
            if (!bits || nu != 1 || nn != 1)
                refuse("UES_FIELD_UNSUPPORTED", "the U field is not written as the note \"N User Electronic Signature Data\" and "
                                                "one field U of binary digits after the field C at the end of the file");
            UES = xmalloc(nb + 1);
            for (k = 0, q = 0; k < nb; k++)
                if (bits[k] == '0' || bits[k] == '1') UES[q++] = (char)bits[k];
            UES[q] = 0;
            if (q != (size_t)want)
                refuse("UES_FIELD_UNSUPPORTED", sfmt("the U field has %lu digits; the UES of die %s has %d", (unsigned long)q, d->name, want));
        }
    }
    if (d->k2) {
        /* a die whose fuse files carry the 32 fuses after the array is read only with them, and with all of them 0 */
        if ((extra != 0) != (d->extra != 0))
            refuse("FUSE_COUNT", sfmt("file has %lu fuses; the compiles of die %s have %d", (unsigned long)flen, d->name,
                                      rows * cols + (d->extra ? EXTRA_FUSES : 0)));
        for (k = 0; k < extra; k++)
            if (F[(size_t)rows * cols + k] != '0')
                refuse(sfmt("CONSTANT_FUSE_EXTRA%d", (int)k), sfmt("value %c; every compile of this die shows 0", F[(size_t)rows * cols + k]));
        flen -= extra;
        F[flen] = 0;
    }
    build_map();
    for (i = 0; i < d->ninst; i++) {
        if (is_glb_name(d->inst[i].name)) NGLB++;
        if (is_io_name(d->inst[i].name)) NIO++;
    }
    GLBS = xmalloc((size_t)(NGLB + 1) * sizeof *GLBS);
    memset(GLBS, 0, (size_t)(NGLB + 1) * sizeof *GLBS);
    IOS = xmalloc((size_t)(NIO + 1) * sizeof *IOS);
    for (i = 0, NGLB = 0, NIO = 0; i < d->ninst; i++) {
        if (is_glb_name(d->inst[i].name)) GLBS[NGLB++].name = d->inst[i].name;
        if (is_io_name(d->inst[i].name)) IOS[NIO++] = d->inst[i].name;
    }
    qsort(GLBS, (size_t)NGLB, sizeof *GLBS, cmp_glb);
    qsort(IOS, (size_t)NIO, sizeof *IOS, cmp_io);
    for (k = 0; k < flen; k++) {
        int r = (int)(k / (size_t)cols), c = jed_col((int)(k % (size_t)cols));
        char ch = F[k];
        struct cell *ce = &CELL[r * cols + c];
        if (!ce->used) {
            int ent = -1, a = -1;
            if (POOLROW[r]) {
                int kk = r - POOLROW0, cc = c % 20, b, s;
                if (cc >= 2 && cc <= 17) a = cc - 2;
                b = kk / SUBROWS; s = kk % SUBROWS;
                if (a >= 0 && b < PM_B && s < PM_S) ent = POOLMAP[(b * PM_S + s) * 16 + a];
                if (ent >= 0 && ch == '0') {
                    const char *g = (ent % 16) == 0 ? GLB_UP[c / 20] : GLB_LO[c / 20];
                    struct glbdata *gd;
                    if (!g) die_msg("internal: no GLB in column block %d", c / 20);
                    gd = glb_of(g);
                    if (gd->pool_set[a]) refuse("POOL_INPUT_DRIVEN_TWICE", sfmt("%s input %d", g, a));
                    gd->pool_set[a] = 1; gd->pool_block[a] = b; gd->pool_wire[a] = ent / 16;
                }
            }
            if (ent < 0) {
                int zero = 0;
                for (i = 0; d->zero[i].row >= 0; i++)
                    if (d->zero[i].row == r && d->zero[i].col == c) zero = 1;
                if (is_open(NULL, r, c, ch) && open_item(d, F, flen, cols)) RESET_OFF = 1;
                else if ((ch == '0') != zero) refuse(sfmt("CONSTANT_FUSE_UNNAMED_R%d_C%d", r, c), sfmt("value %c", ch));
            }
            continue;
        }
        if (ce->role & R_ORP) {
            if (ch != '0') continue;
            if (NORP == CAPORP) { CAPORP = CAPORP * 2 + 64; ORPS = xrealloc(ORPS, (size_t)CAPORP * sizeof *ORPS); }
            if (ce->e_glb) {
                ORPS[NORP].io = ce->e_io; ORPS[NORP].glb = ce->e_glb; ORPS[NORP++].out = ce->e_out;
            } else {
                const char *nm = ce->name, *o = ce->owner, *w;
                int ok = (nm[0] == 'B' || nm[0] == 'T') && !strncmp(nm + 1, "LCO", 3) && isdig((unsigned char)nm[4]) && nm[5] == 'W' && isdig((unsigned char)nm[6]);
                for (w = nm + 6; ok && isdig((unsigned char)*w); w++) ;
                if (ok && *w) ok = 0;
                if (ok && !(o[0] >= 'A' && o[0] <= 'H' && isdig((unsigned char)o[1]) && !o[2])) ok = 0;
                if (!ok) refuse("OUTPUT_ROUTING_FUSE_UNSUPPORTED", sfmt("%s at row %d column %d", nm, r, c));
                ORPS[NORP].io = (o[0] - 65) * 16 + atoi(nm + 6); ORPS[NORP].glb = o; ORPS[NORP++].out = nm[4] - '0';
            }
            continue;
        }
        {   /* P<n>_I<k>[B]: AND-array fuse; anything else: configuration fuse */
            const char *nm = ce->name, *q = nm;
            int n = 0, in = 0, inv = 0, ispt = 0;
            if (*q == 'P' && isdig((unsigned char)q[1])) {
                for (q++; isdig((unsigned char)*q); q++) n = n * 10 + (*q - '0');
                if (q[0] == '_' && q[1] == 'I' && isdig((unsigned char)q[2])) {
                    for (q += 2; isdig((unsigned char)*q); q++) in = in * 10 + (*q - '0');
                    if (*q == 'B') { inv = 1; q++; }
                    if (!*q) ispt = 1;
                }
            }
            if (ispt) {
                if (ch == '0') {
                    struct glbdata *gd = glb_of(ce->owner);
                    if (n < 0 || n > 19) die_msg("internal: product term %d", n);
                    gd->pt[n] = xrealloc(gd->pt[n], (size_t)(gd->npt[n] + 1) * sizeof(struct lit));
                    gd->pt[n][gd->npt[n]].in = in; gd->pt[n][gd->npt[n]++].inv = inv;
                }
                continue;
            }
            for (i = 0, j = -1; i < d->ncst; i++)
                if (!strcmp(d->cst[i].name, nm)) j = i;
            if (j >= 0 && ch != d->cst[j].value) {
                if (is_open(nm, 0, 0, ch)) {
                    if (!strcmp(nm, "OPENDRAIN")) sl_add(&OD_CELLS, (char *)ce->owner);
                    else if (starts(nm, "IOOFUSE")) sl_add(&BY_CELLS, (char *)ce->owner);
                    else if (!strcmp(nm, "RESETFUSE")) RESET_OFF = 1;
                } else if (!strcmp(nm, "PULLUP") || !strcmp(nm, "SLEWFUSE")) {
                    /* an electrical option (pull-up, slew) away from its usual value: listed, never decoded */
                    if (NELEC == CAPELEC) { CAPELEC = CAPELEC * 2 + 64; ELEC = xrealloc(ELEC, (size_t)CAPELEC * sizeof *ELEC); }
                    ELEC[NELEC].owner = ce->owner; ELEC[NELEC].name = nm; ELEC[NELEC].v = ch;
                    ELEC[NELEC].k = (int)k; ELEC[NELEC].r = r; ELEC[NELEC++].c = c;
                } else
                    refuse(sfmt("CONSTANT_FUSE_%s", nm), sfmt("%s has value %c; every compile of this die shows %c", ce->owner, ch, d->cst[j].value));
            }
            cfg_set(owner_of(ce->owner, 1), nm, ch);
            if (!strcmp(d->name, "p1048e") && !strcmp(ce->owner, "IO42") && !strcmp(nm, "IODIFUSE0") && ch != '0' + ce->dv)
                GOE0_PROGRAMMED = 1;
        }
    }
    cfg_sort();
}

/* ---- gate model ------------------------------------------------------------------------------------------ */
enum { OP_NONE, OP_BUF, OP_NOT, OP_AND, OP_OR, OP_XOR };
struct net {
    char *name; int op; int *ins; int nins;
    int input;                 /* a device input (pin or reset) */
    int qnet;                  /* output of a storage element */
    int stor;                  /* 1 + index of the storage element whose output this net is */
    const char *fb;            /* key of the GLB output this feedback net carries */
    const char *cut;           /* loop-cut key (Verilog form) */
    char *done;                /* Verilog form: the wire of this net */
    int idx, low, onst, mask, comp;
};
struct stor { const char *key; int latch; int d, ck, clr, q; };
struct pind { char *pin; int v, oe; };
struct used { char *rule, *value; int n; };

static struct net *NET; static int NNET, CAPNET;
static int *HASH; static int HCAP;
static struct stor *STOR; static int NSTOR, CAPSTOR;
static struct pind *PINS; static int NPINS, CAPPINS;
static struct used *USED; static int NUSED, CAPUSED;
static int N0, N1, NPEND;

static unsigned hash_str(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static int sym(const char *s)
{
    unsigned h;
    int i;
    if (NNET * 2 >= HCAP) {
        int old = HCAP, *oh = HASH;
        HCAP = HCAP ? HCAP * 2 : 4096;
        HASH = xmalloc((size_t)HCAP * sizeof *HASH);
        for (i = 0; i < HCAP; i++) HASH[i] = -1;
        for (i = 0; i < NNET; i++) {
            h = hash_str(NET[i].name) & (unsigned)(HCAP - 1);
            while (HASH[h] >= 0) h = (h + 1) & (unsigned)(HCAP - 1);
            HASH[h] = i;
        }
        if (old) free(oh);
    }
    h = hash_str(s) & (unsigned)(HCAP - 1);
    while (HASH[h] >= 0) {
        if (!strcmp(NET[HASH[h]].name, s)) return HASH[h];
        h = (h + 1) & (unsigned)(HCAP - 1);
    }
    if (NNET == CAPNET) {
        CAPNET = CAPNET * 2 + 1024;
        NET = xrealloc(NET, (size_t)CAPNET * sizeof *NET);
    }
    memset(&NET[NNET], 0, sizeof *NET);
    NET[NNET].name = xstrdup(s);
    HASH[h] = NNET;
    return NNET++;
}

static int symf(const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    return sym(tmp);
}

static int has(int n) { return NET[n].op != OP_NONE; }

static void gset(int n, int op, int nins, const int *ins)
{
    NET[n].op = op;
    NET[n].ins = xmalloc((size_t)(nins ? nins : 1) * sizeof(int));
    memcpy(NET[n].ins, ins, (size_t)nins * sizeof(int));
    NET[n].nins = nins;
}

static void gnew(int n, int op, int nins, const int *ins)
{
    if (has(n)) die_msg("unreadable: net %s driven twice", NET[n].name);
    gset(n, op, nins, ins);
}

static void gnew1(int n, int op, int a) { gnew(n, op, 1, &a); }
static void gset1(int n, int op, int a) { gset(n, op, 1, &a); }
static void gpend(int n, int op) { gnew(n, op, 1, &NPEND); }

static void use(char *rule, char *value)
{
    int i;
    if (DIE->k2) {
        /* 2000 family: a rule is applied on a die only when the table of that die lists it */
        int ok = 0;
        for (i = 0; DIE->sem[i].rule && !ok; i++)
            if (!strcmp(DIE->sem[i].rule, rule) && !strcmp(DIE->sem[i].value, value)) ok = 1;
        if (!ok) {
            struct sb b = {0, 0, 0};
            const char *q = rule;
            char *nm, *e;
            sb_str(&b, "RULE_UNSUPPORTED_");
            while (*q) {                               /* digits -> N, then runs of other signs -> _ */
                if (isdig((unsigned char)*q)) { sb_str(&b, "N"); while (isdig((unsigned char)*q)) q++; }
                else if (isword((unsigned char)*q)) { char c = (char)toupper((unsigned char)*q); sb_add(&b, &c, 1); q++; }
                else { sb_str(&b, "_"); while (*q && !isword((unsigned char)*q)) q++; }
            }
            nm = sb_done(&b);
            for (e = nm + strlen(nm); e > nm + 17 && e[-1] == '_'; e--) e[-1] = 0;
            q = nm + 17;
            while (*q == '_') q++;
            refuse(sfmt("RULE_UNSUPPORTED_%s", q), sfmt("die %s: %s = %s is not supported on this die", DIE->name, rule, value));
        }
    }
    for (i = 0; i < NUSED; i++)
        if (!strcmp(USED[i].rule, rule) && !strcmp(USED[i].value, value)) { USED[i].n++; return; }
    if (NUSED == CAPUSED) { CAPUSED = CAPUSED * 2 + 64; USED = xrealloc(USED, (size_t)CAPUSED * sizeof *USED); }
    USED[NUSED].rule = rule; USED[NUSED].value = value; USED[NUSED++].n = 1;
}

static int stor_add(const char *key, int latch, int d, int ck, int clr, int q)
{
    int i;
    for (i = 0; i < NSTOR; i++)
        if (!strcmp(STOR[i].key, key)) break;
    if (i == NSTOR) {
        if (NSTOR == CAPSTOR) { CAPSTOR = CAPSTOR * 2 + 64; STOR = xrealloc(STOR, (size_t)CAPSTOR * sizeof *STOR); }
        NSTOR++;
    }
    STOR[i].key = key; STOR[i].latch = latch; STOR[i].d = d; STOR[i].ck = ck; STOR[i].clr = clr; STOR[i].q = q;
    NET[q].stor = i + 1;
    return i;
}

static const int XPT[4] = {13, 8, 4, 0};
static const int BYPASS[4][4] = {{13, 14, 15, 16}, {8, 9, 10, 11}, {4, 5, 6, 7}, {0, 1, 2, 3}};
static const int FGROUP_N[6] = {4, 4, 0, 0, 5, 7};
static const int FGROUP[6][7] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0}, {0}, {8, 9, 10, 11, 12}, {13, 14, 15, 16, 17, 18, 19}};

static const char *steer_name(int n)
{
    switch (n) {
    case 0: return "DMXP0";
    case 4: return "DMXP4";
    case 8: return "DMXP8";
    case 12: return "DMXP12";
    case 13: return "DMXP13";
    case 19: return "DMXP19";
    }
    return NULL;
}

static int m_glb_fb(const char *g, int o);
static int m_io_in(int n);
static int m_clock_line(const char *line, int io);

static int m_pin_in(const char *cell)
{
    const char *p = NULL;
    int i, n;
    for (i = 0; i < DIE->npin; i++)
        if (!strcmp(DIE->pin[i].dev, DEVFILE) && !strcmp(DIE->pin[i].cell, cell)) p = DIE->pin[i].pin;
    if (!p) refuse("PIN_OF_CELL_UNSUPPORTED", sfmt("%s in package %s", cell, DEVFILE));
    n = symf("pin_%s", vid(p));
    NET[n].input = 1;
    return n;
}

static int m_xreset(void)
{
    char v = cfg_get("die", "RESETFUSE");
    int n;
    if (RESET_OFF) {
        use("device reset", "switched off: the pin RESET/Y1 is a clock input");
        return N1;
    }
    if (v && v != '1') refuse("CONSTANT_FUSE_RESETFUSE", "");
    n = sym("xreset");
    NET[n].input = 1;
    return n;
}

static char *replace_cell(const char *s)       /* "cell I<digits>" -> "dedicated input of the megablock" */
{
    struct sb b = {0, 0, 0};
    while (*s) {
        if (starts(s, "cell I") && isdig((unsigned char)s[6])) {
            sb_str(&b, "dedicated input of the megablock");
            for (s += 6; isdig((unsigned char)*s); s++) ;
        } else
            sb_add(&b, s++, 1);
    }
    return sb_done(&b);
}

static int m_glb_in(const char *g, int k)
{
    int n = symf("%s_IN%d", g, k), src, i, j;
    if (has(n)) return n;
    if (k < 16) {
        struct glbdata *gd = glb_of(g);
        int block, wire, io = -1, group = 0;
        if (!gd->pool_set[k])
            refuse("PRODUCT_TERM_INPUT_NOT_ROUTED", sfmt("%s input %d is used by a product term and has no pool fuse", g, k));
        block = gd->pool_block[k]; wire = gd->pool_wire[k];
        for (i = 0; i < DIE->npb; i++)
            if (DIE->pb[i].block == block) { io = DIE->pb[i].io; group = DIE->pb[i].group; }
        if (io < 0) refuse("POOL_BLOCK_UNSUPPORTED", sfmt("die %s pattern block %d", DIE->name, block));
        use(sfmt("pool block %d", block), sfmt("%s group %d", io ? "IO" : "GLB", group));
        gpend(n, OP_BUF);
        if (io)
            src = m_io_in(group * 16 + 15 - wire);
        else {
            int gi = group * 4 + (15 - wire) / 4;
            if (gi >= NGLB) die_msg("internal: GLB index %d", gi);
            src = m_glb_fb(GLBS[gi].name, (15 - wire) % 4);
        }
    } else {
        char code[4], *s;
        struct sl srcs = {0, 0, 0};
        int cn = 0, b;
        for (b = 0; b < 3; b++) {
            char v = cfg_get(g, sfmt("I%d_FUSE%d", k, b));
            if (v) code[cn++] = v;
        }
        code[cn] = 0;
        for (i = 0; i < DIE->nded; i++) {
            const struct t_ded *r = &DIE->ded[i];
            int ok;
            if (r->input != k || strcmp(r->code, code)) continue;
            ok = r->glb[0] == g[0];
            if (!ok) {
                /* a GLB's own outputs: the code means the same in every GLB; a dedicated input: per megablock */
                ok = 1;
                for (j = 0; j < DIE->nded; j++)
                    if (!strcmp(DIE->ded[j].glb, r->glb) && DIE->ded[j].input == k && !strcmp(DIE->ded[j].code, code)
                        && !starts(DIE->ded[j].source, "own ")) ok = 0;
            }
            if (ok) sl_set(&srcs, r->source);
        }
        if (srcs.n != 1) {
            sl_sort(&srcs);
            refuse("DEDICATED_INPUT_CODE_UNSUPPORTED", sfmt("%s input %d code %s (%s)", g, k, code, srcs.n ? sl_join(&srcs, " / ") : "never seen"));
        }
        s = srcs.v[0];
        use(sfmt("input %d select", k), sfmt("%s -> %s", code, replace_cell(s)));
        gpend(n, OP_BUF);
        if (starts(s, "own O"))
            src = m_glb_fb(g, atoi(s + 5));
        else if (starts(s, "cell "))
            src = m_pin_in(s + 5);
        else {
            refuse("DEDICATED_INPUT_CODE_UNSUPPORTED", sfmt("%s input %d code %s", g, k, code));
            return 0;
        }
    }
    gset1(n, OP_BUF, src);
    return n;
}

static int cmp_lit(const void *a, const void *b)
{
    const struct lit *x = a, *y = b;
    if (x->in != y->in) return x->in - y->in;
    return x->inv - y->inv;
}

static int m_pt(const char *g, int n)          /* product term n of GLB g; a term with no fuse is constant 1 */
{
    int nm = symf("%s_P%d", g, n), i, nops = 0, *ops;
    struct glbdata *gd;
    struct lit *l;
    int nl;
    if (has(nm)) return nm;
    gd = glb_of(g);
    nl = gd->npt[n];
    l = xmalloc((size_t)(nl + 1) * sizeof *l);
    memcpy(l, gd->pt[n], (size_t)nl * sizeof *l);
    if (nl > 1) qsort(l, (size_t)nl, sizeof *l, cmp_lit);
    gpend(nm, OP_AND);
    ops = xmalloc((size_t)(nl + 1) * sizeof *ops);
    for (i = 0; i < nl; i++) {
        int in = m_glb_in(g, l[i].in);
        if (l[i].inv) {
            int b = symf("%s_IN%dB", g, l[i].in);
            if (!has(b)) gnew1(b, OP_NOT, in);
            in = b;
        }
        ops[nops++] = in;
    }
    if (nops) gset(nm, OP_AND, nops, ops);
    else gset1(nm, OP_BUF, N1);
    return nm;
}

static int m_active(const char *g, int n) { return cfg_need(g, sfmt("P%d_SA", n)) == '0'; }
static int m_steered(const char *g, int n) { return steer_name(n) && cfg_need(g, steer_name(n)) == '1'; }

static int m_or_of(int name, int nops, const int *ops0)
{
    int ops[32], n = 0, i;
    if (has(name)) return name;
    for (i = 0; i < nops; i++)
        if (ops0[i] != N0) ops[n++] = ops0[i];
    if (!n) return N0;
    gnew(name, n > 1 ? OP_OR : OP_BUF, n, ops);
    return name;
}

static int m_fsum(const char *g, int k)
{
    int nm = symf("%s_F%d", g, k), ts[8], nt = 0, ops[8], i;
    if (has(nm)) return nm;
    for (i = 0; i < FGROUP_N[k]; i++)
        if (m_active(g, FGROUP[k][i]) && !m_steered(g, FGROUP[k][i])) ts[nt++] = FGROUP[k][i];
    for (i = 0; i < nt; i++) ops[i] = m_pt(g, ts[i]);
    return m_or_of(nm, nt, ops);
}

static int m_gsum(const char *g, int j)
{
    static const int ks[4] = {0, 1, 4, 5};
    int nm = symf("%s_G%d", g, j), fs[4], nf = 0, i;
    if (has(nm)) return nm;
    for (i = 0; i < 4; i++) {
        int k = ks[i];
        char v = cfg_need(g, sfmt("G%dF%d", j, k));
        /* first generation: groups 0 and 4 are taken with the fuse at 1, groups 1 and 5 with the fuse at 0;
           E dies: every group with the fuse at 1 */
        if (v == ((k == 0 || k == 4 || DIE->e) ? '1' : '0')) {
            int f = m_fsum(g, k);
            if (f != N0) {
                fs[nf++] = f;
                use(sfmt("G<j>F%d", k), sfmt("%c: sum j takes group %d", v, k));
            }
        }
    }
    return m_or_of(nm, nf, fs);
}

static int m_comb(const char *g, int o, int fast)      /* fast: 1 / 0; -1 = by the fuse D<o>FUSE */
{
    int nm = symf("%s_D%d", g, o), j, gs, ops[4], n = 0, i, a[2];
    char x0, x1;
    if (has(nm)) return nm;
    gpend(nm, OP_BUF);
    if (fast < 0) {
        char v = cfg_need(g, sfmt("D%dFUSE", o));
        fast = v == '0';
        use("D<o>FUSE", sfmt("%c: register data from the %s", v, fast ? "4-term fast path" : "XOR"));
    }
    if (fast) {
        int ts[4], nt = 0;
        for (i = 0; i < 4; i++)
            if (m_active(g, BYPASS[o][i])) ts[nt++] = BYPASS[o][i];
        for (i = 0; i < nt; i++) ops[n++] = m_pt(g, ts[i]);
        if (n > 1) gset(nm, OP_OR, n, ops);
        else gset1(nm, OP_BUF, n ? ops[0] : N0);
        return nm;
    }
    j = 3 - o;
    gs = m_gsum(g, j);
    x0 = cfg_need(g, sfmt("X%dMFUSE0", o)); x1 = cfg_need(g, sfmt("X%dMFUSE1", o));
    if (x0 == '1' && x1 == '1') {
        use("X<o>MFUSE0,1", "11: no XOR term");
        gset1(nm, OP_BUF, gs);
    } else if (x0 == '0' && x1 == '1') {
        if (!m_steered(g, XPT[o])) {           /* no term steered to the XOR: its input is 1, the sum is inverted */
            use("X<o>MFUSE0,1", "01 without a steered term: sum inverted");
            if (gs != N0) gset1(nm, OP_NOT, gs);
            else gset1(nm, OP_BUF, N1);
            return nm;
        }
        use("X<o>MFUSE0,1", "01: XOR with the steered product term");
        if (!m_active(g, XPT[o])) refuse("XOR_TERM_NOT_ACTIVE", sfmt("%s output %d", g, o));
        a[0] = m_pt(g, XPT[o]); a[1] = gs;
        gset(nm, OP_XOR, 2, a);
    } else if (x0 == '1' && x1 == '0' && DIE->x10[o]) {
        /* E dies: the XOR takes a second sum, the one of the next output (sum 2 - o for output o) */
        use("X<o>MFUSE0,1", sfmt("10: XOR of two sums, output %d", o));
        a[0] = m_gsum(g, (j + 3) % 4); a[1] = gs;
        gset(nm, OP_XOR, 2, a);
    } else
        refuse("XOR_MODE_UNSUPPORTED", sfmt("%s output %d code %c%c", g, o, x0, x1));
    return nm;
}

static const char *clock_what(const char *code)
{
    static const char *const g1[4][2] = {{"0011", "CLK0"}, {"0101", "CLK2"}, {"1111", "CLK1"}, {"0110", "PT"}};
    static const char *const e[4][2] = {{"1101", "CLK0"}, {"0111", "CLK2"}, {"1011", "CLK1"}, {"1110", "PT"}};
    int i;
    for (i = 0; i < 4; i++)
        if (!strcmp(code, DIE->e ? e[i][0] : g1[i][0])) return DIE->e ? e[i][1] : g1[i][1];
    return NULL;
}

static char *io_code(const char *io, const char *const *prefix);

static int m_glb_clock_2000(const char *g, int nm)
{
    static const char *const pre[] = {"LC_CLK", NULL};
    char *code = io_code(g, pre);
    const struct t_clk2 *got = NULL;
    int i, n = 0, x, inv;
    for (i = 0; DIE->clk2[i].code; i++) {
        const struct t_clk2 *r = &DIE->clk2[i];
        if (strcmp(r->code, code)) continue;
        if (!got) { got = r; n = 1; }
        else if (strcmp(got->source, r->source) || strcmp(got->inv, r->inv)) n = 2;
    }
    if (n != 1) refuse("GLB_CLOCK_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", g, code, n ? "seen with different meanings" : "never seen"));
    inv = !strcmp(got->inv, "1");
    use("GLB clock code", sfmt("%s: %s%s", code, inv ? "inverted " : "", !strcmp(got->source, "PT12") ? "product term 12" : got->source));
    gpend(nm, OP_BUF);
    if (!strcmp(got->source, "PT12")) {
        if (!m_steered(g, 12) || !m_active(g, 12)) refuse("CLOCK_TERM_NOT_STEERED", g);
        x = m_pt(g, 12);
    } else if (starts(got->source, "pin "))
        x = m_pin_in(got->source + 4);
    else {
        refuse("GLB_CLOCK_CODE_UNSUPPORTED", sfmt("%s code %s", g, code));
        return 0;
    }
    gset1(nm, inv ? OP_NOT : OP_BUF, x);
    return nm;
}

static int m_glb_clock(const char *g)
{
    int nm = symf("%s_CLK", g), src, inv;
    char code[5], ci, want;
    const char *what, *shown;
    if (has(nm)) return nm;
    if (DIE->k2) return m_glb_clock_2000(g, nm);
    code[0] = cfg_need(g, "LC_CLK_FUSE0"); code[1] = cfg_need(g, "LC_CLK_FUSE1");
    code[2] = cfg_need(g, "LC_CLK_FUSE2"); code[3] = cfg_need(g, "LC_CLK_FUSE3"); code[4] = 0;
    what = clock_what(code);
    if (!what) refuse("GLB_CLOCK_CODE_UNSUPPORTED", sfmt("%s code %s", g, code));
    shown = !strcmp(what, "PT") ? "product term 12" : what;
    use("GLB clock select", sfmt("%s: %s", code, shown));
    gpend(nm, OP_BUF);
    if (!strcmp(what, "CLK0"))
        src = m_pin_in("Y0");
    else if (!strcmp(what, "PT")) {
        if (!m_steered(g, 12) || !m_active(g, 12)) refuse("CLOCK_TERM_NOT_STEERED", g);
        src = m_pt(g, 12);
    } else
        src = m_clock_line(what, -1);
    ci = cfg_need(g, "LC_CLKINV");
    want = (DIE->e && strcmp(what, "CLK0")) ? '1' : '0';
    inv = ci == want;
    use("LC_CLKINV", sfmt("%c with %s: clock %s", ci, shown, inv ? "inverted" : "true"));
    gset1(nm, inv ? OP_NOT : OP_BUF, src);
    return nm;
}

static int strip_fuse_eq(const char *k, const char *prefix)   /* k without a trailing FUSE<digits> == prefix */
{
    size_t n = strlen(k), e = n;
    while (e > 0 && isdig((unsigned char)k[e - 1])) e--;
    if (e < n && e >= 4 && !strncmp(k + e - 4, "FUSE", 4)) n = e - 4;
    return strlen(prefix) == n && !strncmp(k, prefix, n);
}

static char *replace_glb(const char *s)        /* "GLB <w>.O<d>" -> "output <d> of the clock GLB <w>" */
{
    struct sb b = {0, 0, 0};
    while (*s) {
        if (starts(s, "GLB ") && isword((unsigned char)s[4])) {
            const char *w = s + 4, *e = w;
            while (isword((unsigned char)*e)) e++;
            if (e[0] == '.' && e[1] == 'O' && isdig((unsigned char)e[2])) {
                char *t = sfmt("output %c of the clock GLB %.*s", e[2], (int)(e - w), w);
                sb_str(&b, t);
                s = e + 3;
                continue;
            }
        }
        sb_add(&b, s++, 1);
    }
    return sb_done(&b);
}

static int m_clock_line(const char *line, int io)
{
    const char *half = "";
    char *pre, *cur = NULL, *s, *code1 = NULL;
    struct sl srcs = {0, 0, 0};
    struct owner *dc = owner_of("die", 0);
    int nm, i, j;
    if (io >= 0) {
        char *b = sfmt("%sB", line), *t = sfmt("%sT", line);
        for (i = 0; i < DIE->nclk; i++)
            if (!strcmp(DIE->clk[i].prefix, b) || !strcmp(DIE->clk[i].prefix, t)) { half = io / 16 < NIO / 32 ? "B" : "T"; break; }
    }
    pre = sfmt("%s%s", line, half);
    nm = symf("NET_%s", pre);
    if (has(nm)) return nm;
    for (i = 0; i < DIE->nclk; i++) {
        const struct t_clock *r = &DIE->clk[i];
        struct sb b = {0, 0, 0};
        if (strcmp(r->line, line) || strcmp(r->prefix, pre)) continue;
        for (j = 0; dc && j < dc->n; j++)
            if (strip_fuse_eq(dc->e[j].name, r->prefix)) sb_add(&b, &dc->e[j].v, 1);
        cur = sb_done(&b);
        if (!strcmp(cur, r->code)) {
            sl_set(&srcs, r->source);
            if (!code1) code1 = sfmt("%s %s", r->prefix, cur);
        }
    }
    if (srcs.n != 1 || strchr(srcs.v[0], '?')) {
        struct sb b = {0, 0, 0};
        int first = 1;
        for (j = 0; dc && j < dc->n; j++)
            if (strip_fuse_eq(dc->e[j].name, pre)) {
                if (!first) sb_str(&b, " ");
                first = 0;
                sb_str(&b, sfmt("%s=%c", dc->e[j].name, dc->e[j].v));
            }
        sl_sort(&srcs);
        refuse("CLOCK_LINE_CODE_UNSUPPORTED", sfmt("%s (%s): %s", line, sb_done(&b), srcs.n ? sl_join(&srcs, " / ") : "never seen"));
    }
    s = srcs.v[0];
    use(sfmt("%s source", line), sfmt("%s: %s", code1, replace_glb(s)));
    gpend(nm, OP_BUF);
    if (starts(s, "pin "))
        gset1(nm, OP_BUF, m_pin_in(s + 4));
    else {
        const char *dot = strstr(s + 4, ".O");
        if (!dot) die_msg("internal: clock source %s", s);
        gset1(nm, OP_BUF, m_glb_fb(xstrndup(s + 4, (size_t)(dot - (s + 4))), atoi(dot + 2)));
    }
    return nm;
}

static int m_glb_reset(const char *g)          /* asynchronous clear of the registers of g, without the device reset */
{
    char c0 = cfg_need(g, "RST0"), c1 = cfg_need(g, "RST1");
    if (c0 == '1' && c1 == '1') { use("GLB reset", "11: device reset only"); return N0; }
    if (c0 == '1' && c1 == '0') {
        if (!m_steered(g, 12) || !m_active(g, 12)) refuse("RESET_TERM_NOT_STEERED", g);
        use("GLB reset", "10: product term 12 or device reset");
        return m_pt(g, 12);
    }
    if (c0 == '0' && c1 == '1') {
        if (!m_steered(g, 19) || !m_active(g, 19) || cfg_need(g, "LCOEFUSE") != '1') refuse("RESET_TERM_NOT_STEERED", g);
        use("GLB reset", "01: product term 19 or device reset");
        return m_pt(g, 19);
    }
    refuse("GLB_RESET_CODE_UNSUPPORTED", sfmt("%s code %c%c", g, c0, c1));
    return 0;
}

static int m_glb_out(const char *g, int o)
{
    int nm = symf("%s_O%d", g, o), fast = -1;
    char reg;
    if (has(nm) || NET[nm].qnet) return nm;
    reg = cfg_get(g, sfmt("O%dFUSE", o));
    if (DIE->e) {
        char a = cfg_need(g, sfmt("O%dFUSE0", o)), b = cfg_need(g, sfmt("O%dFUSE1", o));
        const char *t;
        if (a == '0' && b == '0') refuse("GLB_OUTPUT_CODE_UNSUPPORTED", sfmt("%s output %d code %c%c", g, o, a, b));
        reg = (a == '1' && b == '1') ? '1' : '0';
        if (a == '1' && b == '1') { fast = -1; t = "registered output"; }
        else if (a == '0') { fast = 1; t = "combinational output, 4-term fast path"; }
        else { fast = 0; t = "combinational output, XOR"; }
        use("O<o>FUSE0,1", sfmt("%c%c: %s", a, b, t));
    } else {
        if (!reg) die_msg("internal: %s has no fuse O%dFUSE", g, o);
        use("O<o>FUSE", sfmt("%c: %s output", reg, reg == '1' ? "registered" : "combinational"));
    }
    if (reg == '0') {
        gpend(nm, OP_BUF);
        gset1(nm, OP_BUF, m_comb(g, o, fast));
    } else {
        char *key = sfmt("%s_O%d", g, o);
        int d, ck, r, clr, clrn, a[2];
        NET[nm].qnet = 1;
        d = m_comb(g, o, -1); ck = m_glb_clock(g); r = m_glb_reset(g);
        clr = symf("__clr_%s", key); clrn = symf("__clr_%s_n", key);
        gnew1(clrn, OP_NOT, m_xreset());
        if (r != N0) { a[0] = clrn; a[1] = r; gnew(clr, OP_OR, 2, a); }
        else gnew1(clr, OP_BUF, clrn);
        stor_add(key, 0, d, ck, clr, nm);
    }
    return nm;
}

static int m_glb_fb(const char *g, int o)
{
    int nm = symf("%s_O%d_FB", g, o);
    if (has(nm)) return nm;
    gpend(nm, OP_BUF);
    NET[nm].fb = sfmt("%s_O%d", g, o);
    gset1(nm, OP_BUF, m_glb_out(g, o));
    return nm;
}

/* code of an I/O cell: the values of its fuses whose name begins with one of the prefixes, in the order of the names */
static char *io_code(const char *io, const char *const *prefix)
{
    struct owner *o = owner_of(io, 0);
    struct sb b = {0, 0, 0};
    int i, j;
    if (!o) die_msg("internal: no fuses of %s", io);
    for (i = 0; i < o->n; i++)
        for (j = 0; prefix[j]; j++)
            if (starts(o->e[i].name, prefix[j])) { sb_add(&b, &o->e[i].v, 1); break; }
    return sb_done(&b);
}

static int m_io_in(int n)
{
    static const char *const pre[] = {"IOIFUSE", "IODIFUSE", "IOCLKPFUSE", "IOCLKINVFUSE", NULL};
    char *io = sfmt("IO%d", n), *code;
    int nm = symf("%s_IN", io), i, nk = 0, ck, clr, clrn, pin;
    const struct t_in *k = NULL;
    if (has(nm) || NET[nm].qnet) return nm;
    code = io_code(io, pre);
    for (i = 0; i < DIE->nin; i++) {
        const struct t_in *r = &DIE->in[i];
        if (strcmp(r->code, code)) continue;
        if (!k) { k = r; nk = 1; }
        else if (strcmp(k->beh, r->beh) || strcmp(k->inv, r->inv) || strcmp(k->line, r->line)) nk = 2;
    }
    if (nk != 1)
        refuse("IO_INPUT_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", io, code, nk ? "seen with different meanings" : "never seen"));
    if (!strcmp(k->beh, "comb")) {
        use("I/O input code", sfmt("%s: pin, combinational", code));
        pin = m_pin_in(io);
        gnew1(nm, OP_BUF, pin);
        return nm;
    }
    if (strcmp(k->line, "IOCLK0") && strcmp(k->line, "IOCLK1")) refuse("IO_CLOCK_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
    if (strcmp(k->beh, "reg") && strcmp(k->beh, "latch")) die_msg("internal: input behaviour %s", k->beh);
    use("I/O input code", sfmt("%s: input %s on %s%s", code, !strcmp(k->beh, "reg") ? "register" : "latch, open while its gate is 1; gate =",
                              k->line, !strcmp(k->inv, "1") ? " inverted" : ""));
    ck = m_clock_line(k->line, n);
    if (!strcmp(k->inv, "1")) {
        int ckn = symf("%s_CKN", io);
        if (!has(ckn)) gnew1(ckn, OP_NOT, ck);
        ck = ckn;
    }
    NET[nm].qnet = 1;
    clr = symf("__clr_%s", io); clrn = symf("__clr_%s_n", io);
    gnew1(clrn, OP_NOT, m_xreset());
    gnew1(clr, OP_BUF, clrn);
    pin = m_pin_in(io);
    stor_add(io, strcmp(k->beh, "reg") != 0, pin, ck, clr, nm);
    return nm;
}

static int m_megablock_oe(int mb, int half)    /* half -1: the whole megablock (E dies) */
{
    int nm = half < 0 ? symf("OE_%c", mb) : symf("OE_%c%d", mb, half), i, cnt = 0;
    const char *g = NULL;
    if (has(nm)) return nm;
    for (i = 0; i < NGLB; i++) {
        const char *x = GLBS[i].name;
        if (x[0] == mb && (half < 0 || atoi(x + 1) / 4 == half) && cfg_need(x, "LCOEFUSE") == '0') { cnt++; if (!g) g = x; }
    }
    if (cnt != 1)
        refuse("OUTPUT_ENABLE_TERM_COUNT", sfmt("megablock %c%s has %d GLBs with the enable term switched on", mb,
                                                 half < 0 ? "" : sfmt(" half %d", half), cnt));
    if (!m_steered(g, 19) || !m_active(g, 19)) refuse("OUTPUT_ENABLE_TERM_NOT_STEERED", g);
    use("LCOEFUSE", "0: product term 19 of this GLB is an output-enable line");
    gnew1(nm, OP_BUF, m_pt(g, 19));
    return nm;
}

static void pin_set(const char *io, int v, int oe)
{
    int pin = m_pin_in(io), i;
    char *p = vid(NET[pin].name + 4);
    for (i = 0; i < NPINS; i++)
        if (!strcmp(PINS[i].pin, p)) break;
    if (i == NPINS) {
        if (NPINS == CAPPINS) { CAPPINS = CAPPINS * 2 + 64; PINS = xrealloc(PINS, (size_t)CAPPINS * sizeof *PINS); }
        NPINS++;
    }
    PINS[i].pin = p; PINS[i].v = v; PINS[i].oe = oe;
}

/* 2000 family: the selector of an I/O cell names the GLB of the megablock (alike for every cell of one band and
   megablock half); the output number belongs to the class of the cell */
static void m_io_out_2000(int n, const char *io)
{
    static const char *const pre_oe[] = {"IOOE", NULL};
    static const char *const pre_o[] = {"IOOFUSE", "IOOINVFUSE", NULL};
    static const char *const pre_s[] = {"IOSID", NULL};
    char *code = io_code(io, pre_oe), *ocode, *scode;
    const struct t_oe *first = NULL;
    const char *pol = NULL, *cl, *gi = NULL, *o = NULL;
    int i, nb = 0, npol = 0, ng = 0, no = 0, v, oe;
    for (i = 0; i < DIE->noe; i++) {
        const struct t_oe *r = &DIE->oe[i];
        if (strcmp(r->code, code)) continue;
        if (!first) { first = r; nb = 1; }
        else if (strcmp(first->beh, r->beh)) nb = 2;
    }
    if (nb != 1)
        refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", io, code, nb ? "seen with different meanings" : "never seen"));
    if (!strcmp(first->beh, "never")) {
        use("I/O enable code", sfmt("%s: never (input pin)", code));
        return;
    }
    ocode = io_code(io, pre_o);
    for (i = 0; i < DIE->nout; i++)
        if (!strcmp(DIE->out[i].code, ocode)) {
            if (!pol) { pol = DIE->out[i].pol; npol = 1; }
            else if (strcmp(pol, DIE->out[i].pol)) npol = 2;
        }
    if (npol != 1) refuse("IO_OUTPUT_CODE_UNSUPPORTED", sfmt("%s code %s", io, ocode));
    scode = io_code(io, pre_s);
    if ((!strcmp(scode, "11111111") || !strcmp(scode, "10101111") || !strcmp(scode, "10011111")) && is_open("IOSIDFUSE2", 0, 0, 0)) {
        /* direct path of the 8-fuse selector: cell n takes output n mod 4 of GLB n div 4 */
        use("output selector", sfmt("code %s: direct path, output n mod 4 of GLB n div 4", scode));
        sl_set(&BY_PINS, vid(NET[m_pin_in(io)].name + 4));
        gi = sfmt("%d", n % PER_MB / 4); o = sfmt("%d", n % 4);
        goto selected;
    }
    cl = DIE->iocls[n];
    for (i = 0; DIE->sel[i].cls; i++) {
        const struct t_sel *r = &DIE->sel[i];
        if (r->cls[0] == cl[0] && r->cls[1] == cl[1] && !strcmp(r->code, scode)) {
            if (!gi) { gi = r->glb; ng = 1; }
            else if (strcmp(gi, r->glb)) ng = 2;
        }
        if (!strcmp(r->cls, cl)) {
            if (!o) { o = r->out; no = 1; }
            else if (strcmp(o, r->out)) no = 2;
        }
    }
    if (ng != 1)
        refuse("OUTPUT_SELECTOR_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", io, scode, ng ? "seen with different meanings" : "never seen"));
    if (no != 1)
        refuse("OUTPUT_SELECTOR_CODE_UNSUPPORTED", sfmt("%s cell class %s (%s)", io, cl, no ? "seen with different output numbers" : "never seen"));
    for (i = 0; gi[i]; i++)
        if (!isdig((unsigned char)gi[i])) break;
    if (!gi[0] || gi[i]) refuse("OUTPUT_SELECTOR_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", io, scode, gi));
    use("output selector", sfmt("band and half %c%c code %s: GLB %s of the megablock", cl[0], cl[1], scode, gi));
    use("output selector", sfmt("cell class %s: output %s", cl, o));
selected:
    v = m_glb_fb(sfmt("%c%s", 65 + n / PER_MB, gi), atoi(o));
    use("I/O output code", sfmt("%s: pin = %s GLB output", ocode, !strcmp(pol, "inv") ? "inverted" : "the"));
    if (!strcmp(pol, "inv")) {
        int x = symf("%s_OUTN", io);
        gnew1(x, OP_NOT, v);
        v = x;
    }
    if (!strcmp(first->beh, "always")) {
        use("I/O enable code", sfmt("%s: always", code));
        oe = N1;
    } else {
        int line, inv1;
        const char *what;
        for (i = 0; i < DIE->noe; i++) {
            const struct t_oe *r = &DIE->oe[i];
            if (strcmp(r->code, code)) continue;
            if (strcmp(r->inv, first->inv) || strcmp(r->kind, first->kind) || strcmp(r->source, first->source))
                refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
        }
        if (!strcmp(first->kind, "pin")) {
            line = m_pin_in(first->source);
            what = sfmt("pin %s", first->source);
        } else if (!strcmp(first->kind, "PT19") && first->source[0] >= 'A' && first->source[0] <= 'H' && !first->source[1]) {
            line = m_megablock_oe(first->source[0], -1);
            what = sfmt("enable line of megablock %s", first->source);
        } else {
            refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
            return;
        }
        inv1 = !strcmp(first->inv, "1");
        use("I/O enable code", sfmt("%s: %s%s", code, inv1 ? "inverted " : "", what));
        oe = line;
        if (inv1) {
            oe = symf("%s_OEN", io);
            gnew1(oe, OP_NOT, line);
        }
    }
    pin_set(io, v, oe);
}

static void m_io_out(int n)                    /* build the pin driver of I/O cell n, if it drives */
{
    static const char *const pre_oe[] = {"IOOE", NULL};
    static const char *const pre_o[] = {"IOOFUSE", "IOOINVFUSE", NULL};
    char *io = sfmt("IO%d", n), *code, *ocode;
    int mb = 65 + n / 16, i, nb = 0, nsrc = 0, v, oe, npol = 0;
    const struct t_oe *first = NULL;
    const struct orp *src = NULL;
    const char *pol = NULL;
    if (DIE->k2) { m_io_out_2000(n, io); return; }
    code = io_code(io, pre_oe);
    for (i = 0; i < DIE->noe; i++) {
        const struct t_oe *r = &DIE->oe[i];
        if (strcmp(r->code, code)) continue;
        if (!first) { first = r; nb = 1; }
        else if (strcmp(first->beh, r->beh)) nb = 2;
    }
    if (nb != 1)
        refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s (%s)", io, code, nb ? "seen with different meanings" : "never seen"));
    for (i = 0; i < NORP; i++)
        if (ORPS[i].io == n) { if (!src) src = &ORPS[i]; nsrc++; }
    if (!strcmp(first->beh, "never")) {
        use("I/O enable code", sfmt("%s: never (input pin)", code));
        if (nsrc) refuse("OUTPUT_ROUTED_TO_INPUT_CELL", io);
        if (sl_has(&BY_CELLS, io)) refuse(is_open("IOOFUSE", 0, 0, 0) ? "CONSTANT_FUSE_IOOFUSE" : "CONSTANT_FUSE_IOOFUSE0", sfmt("%s does not drive its pin", io));
        return;
    }
    ocode = io_code(io, pre_o);
    for (i = 0; i < DIE->nout; i++)
        if (!strcmp(DIE->out[i].code, ocode)) {
            if (!pol) { pol = DIE->out[i].pol; npol = 1; }
            else if (strcmp(pol, DIE->out[i].pol)) npol = 2;
        }
    if (npol != 1) refuse("IO_OUTPUT_CODE_UNSUPPORTED", sfmt("%s code %s", io, ocode));
    if (sl_has(&BY_CELLS, io)) {
        /* bypass of the output routing: cells 2j and 2j+1 of a megablock take outputs 2, 3 (j even) or 0, 1 (j odd) of GLB j */
        int k = n % 16, o = k % 2 + (k / 2 % 2 ? 0 : 2);
        if (nsrc) refuse("OUTPUT_ROUTING_COUNT", sfmt("%s has %d routing fuses beside the bypass", io, nsrc));
        use("output bypass", sfmt("I/O cell %d of a megablock: output %d of GLB %d", k, o, k / 2));
        sl_set(&BY_PINS, vid(NET[m_pin_in(io)].name + 4));
        v = m_glb_fb(sfmt("%c%d", mb, k / 2), o);
    } else {
        if (nsrc != 1) refuse("OUTPUT_ROUTING_COUNT", sfmt("%s has %d routing fuses", io, nsrc));
        use("output routing", "one fuse: GLB output to the I/O cell");
        v = m_glb_fb(src->glb, src->out);
    }
    use("I/O output code", sfmt("%s: pin = %s GLB output", ocode, !strcmp(pol, "inv") ? "inverted" : "the"));
    if (!strcmp(pol, "inv")) {
        int x = symf("%s_OUTN", io);
        gnew1(x, OP_NOT, v);
        v = x;
    }
    if (!strcmp(first->beh, "always")) {
        use("I/O enable code", sfmt("%s: always", code));
        oe = N1;
    } else {
        int ninv = 1, nkind = 1, line, inv1;
        const char *what;
        for (i = 0; i < DIE->noe; i++) {
            const struct t_oe *r = &DIE->oe[i];
            if (strcmp(r->code, code)) continue;
            if (strcmp(r->inv, first->inv)) ninv = 2;
            if (strcmp(r->kind, first->kind)) nkind = 2;
        }
        if (ninv != 1 || nkind != 1) refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
        if (!strcmp(first->kind, "pin")) {
            for (i = 0; i < DIE->noe; i++)
                if (!strcmp(DIE->oe[i].code, code) && strcmp(DIE->oe[i].source, first->source))
                    refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
            if (!strcmp(first->source, "GOE0") && GOE0_PROGRAMMED)
                use("GOE0 position", "programmed with the pin GOE0 in use: read as the I/O-cell fuse");
            line = m_pin_in(first->source);
            what = sfmt("pin %s", first->source);
        } else if (!strcmp(first->kind, "PT19") && !DIE->e) {
            int h;
            for (i = 0; i < DIE->noe; i++)
                if (!strcmp(DIE->oe[i].code, code) && (strcmp(DIE->oe[i].half, first->half) || strcmp(DIE->oe[i].own, "1")))
                    refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
            h = atoi(first->half);
            line = m_megablock_oe(mb, h);
            what = sfmt("enable line of GLBs %s of the own megablock", h ? "4-7" : "0-3");
        } else if (!strcmp(first->kind, "PT19")) {
            for (i = 0; i < DIE->noe; i++)
                if (!strcmp(DIE->oe[i].code, code) && strcmp(DIE->oe[i].source, first->source))
                    refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
            line = m_megablock_oe(first->source[0], -1);
            what = sfmt("enable line of megablock %s", first->source);
        } else {
            refuse("IO_ENABLE_CODE_UNSUPPORTED", sfmt("%s code %s", io, code));
            return;
        }
        inv1 = !strcmp(first->inv, "1");
        use("I/O enable code", sfmt("%s: %s%s", code, inv1 ? "inverted " : "", what));
        oe = line;
        if (inv1) {
            oe = symf("%s_OEN", io);
            gnew1(oe, OP_NOT, line);
        }
    }
    pin_set(io, v, oe);
}

static void build_model(void)
{
    int n;
    N0 = sym("0"); N1 = sym("1"); NPEND = sym("__pending");
    for (n = 0; n < NIO; n++) {
        int before = NPINS;
        m_io_out(n);
        if (!sl_has(&OD_CELLS, IOS[n])) continue;
        if (NPINS == before) {
            if (!OD_IDLE || strcmp(IOS[n], OD_IDLE) < 0) OD_IDLE = IOS[n];
            continue;
        }
        use("OPENDRAIN", "0: open-drain output");
        sl_set(&OD_PINS, PINS[NPINS - 1].pin);
    }
    if (!NPINS) refuse("NO_OUTPUT", "no I/O cell drives its pin");
    if (OD_IDLE) {                             /* the option of the whole design sets the fuse of every used pin, inputs too */
        if (OD_PINS.n != NPINS)
            refuse("CONSTANT_FUSE_OPENDRAIN", sfmt("%s has value 0 and does not drive its pin, and not every output is open drain", OD_IDLE));
        use("OPENDRAIN", "0 on every output and on inputs: option of the whole design");
    }
}

/* ---- ABEL source, lists ---------------------------------------------------------------------------------- */
struct node { char *name; int kind; const char *key; int done; };   /* kind: 0 com, 1 reg, 2 latch */
struct eqn { char *lhs, *suffix, *rhs; int reg; char *text; };
struct clk { char *node; const char *line; };

static struct node *NODES; static int NNODES, CAPNODES;
static struct sl READ_PINS, PROTECT;
static struct clk *CLOCKS; static int NCLOCKS, CAPCLOCKS;
static struct eqn *EQ; static int NEQ, CAPEQ;
struct warn { char *r, *t; int mr, mt, n; };
static struct warn *WARN; static int NWARN;

static int node_find(const char *n)
{
    int i;
    for (i = 0; i < NNODES; i++)
        if (!strcmp(NODES[i].name, n)) return i;
    return -1;
}

static void node_setdefault(char *n, int kind, const char *key)
{
    if (node_find(n) >= 0) return;
    if (NNODES == CAPNODES) { CAPNODES = CAPNODES * 2 + 64; NODES = xrealloc(NODES, (size_t)CAPNODES * sizeof *NODES); }
    NODES[NNODES].name = n; NODES[NNODES].kind = kind; NODES[NNODES].key = key; NODES[NNODES++].done = 0;
}

static int pin_driven(const char *p)
{
    int i;
    for (i = 0; i < NPINS; i++)
        if (!strcmp(PINS[i].pin, p)) return 1;
    return 0;
}

static int stor_by_key(const char *k)
{
    int i;
    for (i = 0; i < NSTOR; i++)
        if (!strcmp(STOR[i].key, k)) return i;
    return -1;
}

static int all_word_dot(const char *s)         /* [\w.]+ */
{
    if (!*s) return 0;
    for (; *s; s++)
        if (!isword((unsigned char)*s) && *s != '.') return 0;
    return 1;
}

static int and_operand_plain(const char *s)    /* (!?[\w.]+ | !\(.*\)) and at most one '(' */
{
    size_t n = strlen(s);
    int par = 0, ok;
    const char *q;
    for (q = s; *q; q++) if (*q == '(') par++;
    ok = all_word_dot(s[0] == '!' ? s + 1 : s) || (n >= 3 && s[0] == '!' && s[1] == '(' && s[n - 1] == ')');
    return ok && par <= 1;
}

static char *e_expr(int x)
{
    const struct net *t = &NET[x];
    char **a, *r;
    int i;
    struct sb b = {0, 0, 0};
    if (x == N0) return xstrdup("0");
    if (x == N1) return xstrdup("1");
    if (starts(t->name, "pin_")) {
        const char *p = t->name + 4;
        sl_set(&READ_PINS, p);
        return pin_driven(p) ? sfmt("P%s.pin", p) : sfmt("P%s", p);
    }
    if (t->fb) {
        char *n = sfmt("N_%s", t->fb);
        node_setdefault(n, stor_by_key(t->fb) >= 0 ? 1 : 0, t->fb);
        return n;
    }
    if (t->stor) {
        const struct stor *s = &STOR[t->stor - 1];
        char *n = sfmt("N_%s", s->key);
        node_setdefault(n, s->latch ? 2 : 1, s->key);
        return n;
    }
    if (t->op == OP_NONE) die_msg("internal: net %s has no driver", t->name);
    a = xmalloc((size_t)t->nins * sizeof *a);
    for (i = 0; i < t->nins; i++) a[i] = e_expr(NET[x].ins[i]);
    t = &NET[x];
    if (t->op == OP_BUF && starts(t->name, "NET_") && starts(a[0], "N_") && a[0][2]) {
        /* a clock line fed by an output of the clock GLB: named for the fitter (clock list) */
        const char *l = t->name + 4, *line = NULL;
        static const char *const lines[4] = {"CLK1", "CLK2", "IOCLK0", "IOCLK1"};
        const char *w;
        int wordy = 1;
        for (i = 0; i < 4; i++) {
            size_t n = strlen(lines[i]);
            if (!strncmp(l, lines[i], n) && (!l[n] || ((l[n] == 'B' || l[n] == 'T') && !l[n + 1]))) line = lines[i];
        }
        for (w = a[0]; *w; w++) if (!isword((unsigned char)*w)) wordy = 0;
        if (line && wordy) {
            for (i = 0; i < NCLOCKS; i++)
                if (!strcmp(CLOCKS[i].node, a[0])) break;
            if (i == NCLOCKS) {
                if (NCLOCKS == CAPCLOCKS) { CAPCLOCKS = CAPCLOCKS * 2 + 16; CLOCKS = xrealloc(CLOCKS, (size_t)CAPCLOCKS * sizeof *CLOCKS); }
                CLOCKS[NCLOCKS].node = a[0]; CLOCKS[NCLOCKS++].line = line;
            }
        }
    }
    switch (t->op) {
    case OP_BUF:
        return a[0];
    case OP_NOT:
        return all_word_dot(a[0]) ? sfmt("!%s", a[0]) : sfmt("!(%s)", a[0]);
    case OP_AND:
        for (i = 0; i < t->nins; i++) {
            if (i) sb_str(&b, " & ");
            if (and_operand_plain(a[i])) sb_str(&b, a[i]);
            else { sb_str(&b, "("); sb_str(&b, a[i]); sb_str(&b, ")"); }
        }
        return sb_done(&b);
    case OP_OR:
        sb_str(&b, "(");
        for (i = 0; i < t->nins; i++) {
            if (i) sb_str(&b, " # ");
            sb_str(&b, a[i]);
        }
        sb_str(&b, ")");
        return sb_done(&b);
    case OP_XOR:
        sb_str(&b, "(");
        for (i = 0; i < t->nins; i++) {
            if (i) sb_str(&b, " $ ");
            sb_str(&b, "("); sb_str(&b, a[i]); sb_str(&b, ")");
        }
        sb_str(&b, ")");
        return sb_done(&b);
    }
    r = NULL;
    die_msg("internal: operator");
    return r;
}

static void eq_add(char *lhs, const char *suffix, int reg, char *rhs)
{
    if (NEQ == CAPEQ) { CAPEQ = CAPEQ * 2 + 256; EQ = xrealloc(EQ, (size_t)CAPEQ * sizeof *EQ); }
    EQ[NEQ].lhs = lhs; EQ[NEQ].suffix = (char *)suffix; EQ[NEQ].reg = reg; EQ[NEQ].rhs = rhs;
    EQ[NEQ].text = sfmt("%s%s %s %s;", lhs, suffix, reg ? ":=" : "=", rhs);
    NEQ++;
}

static int cmp_pind(const void *a, const void *b) { return strcmp(((const struct pind *)a)->pin, ((const struct pind *)b)->pin); }
static int cmp_node(const void *a, const void *b) { return strcmp(((const struct node *)a)->name, ((const struct node *)b)->name); }
static int cmp_clk(const void *a, const void *b) { return strcmp(((const struct clk *)a)->node, ((const struct clk *)b)->node); }

static char *wrap(const char *text)
{
    /* break long statements after an operator (a statement ends at its semicolon, so the text means the same) */
    struct sb out = {0, 0, 0};
    const char *p = text;
    int firstline = 1;
    for (;;) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        char *line = xstrndup(p, n);
        if (!firstline) sb_str(&out, "\n");
        firstline = 0;
        while (strlen(line) > 100) {
            static const char *const ops[3] = {" # ", " & ", " $ "};
            long k = -1, best;
            size_t len = strlen(line);
            int i;
            for (i = 0; i < 3; i++) {
                long j;
                for (j = 97; j >= 0; j--)
                    if (!strncmp(line + j, ops[i], 3)) { if (j > k) k = j; break; }
            }
            if (k <= 8) {
                best = -1;
                for (i = 0; i < 3; i++) {
                    const char *f = len >= 100 ? strstr(line + 100, ops[i]) : NULL;
                    if (f && (best < 0 || f - line < best)) best = (long)(f - line);
                }
                k = best;
                if (k < 0) break;
            }
            sb_add(&out, line, (size_t)k + 2);
            sb_str(&out, "\n");
            line = sfmt("    %s", line + k + 3);
        }
        sb_str(&out, line);
        if (!nl) break;
        p = nl + 1;
    }
    return sb_done(&out);
}

static int megablock_of_pin(const char *p)     /* megablock letter of the I/O cell of package pin p */
{
    int i, best = -1;
    for (i = 0; i < DIE->npin; i++)
        if (!strcmp(DIE->pin[i].dev, DEVFILE) && starts(DIE->pin[i].cell, "IO") && !strcmp(vid(DIE->pin[i].pin), p))
            best = atoi(DIE->pin[i].cell + 2);
    if (best < 0) die_msg("internal: pin %s has no I/O cell", p);
    return 65 + best / 16;
}

static const char *cell_of_pin(const char *p)
{
    int i;
    const char *c = NULL;
    for (i = 0; i < DIE->npin; i++)
        if (!strcmp(DIE->pin[i].dev, DEVFILE) && starts(DIE->pin[i].cell, "IO") && !strcmp(vid(DIE->pin[i].pin), p)) c = DIE->pin[i].cell;
    return c;
}

static int is_glb_node(const char *s, size_t *len)     /* N_[A-H]\d+_O\d at the start of s */
{
    const char *p = s;
    if (p[0] != 'N' || p[1] != '_' || p[2] < 'A' || p[2] > 'H' || !isdig((unsigned char)p[3])) return 0;
    for (p += 3; isdig((unsigned char)*p); p++) ;
    if (p[0] != '_' || p[1] != 'O' || !isdig((unsigned char)p[2])) return 0;
    *len = (size_t)(p + 3 - s);
    return 1;
}

/* a three-state pin read back by logic whose output pin lies in another megablock, with more enable signals in
   that megablock than the fitter accepts: the refit with every pin locked may fail (fitter error 34208) */
static void readback_warnings(void)
{
    struct pair { const char *r, *t; } *pairs = NULL;
    int npairs = 0, i, j, k;
    struct sl tri = {0, 0, 0}, trioe = {0, 0, 0};
    for (i = 0; i < NEQ; i++)
        if (EQ[i].lhs[0] == 'P' && !strcmp(EQ[i].suffix, ".oe")) { sl_add(&tri, EQ[i].lhs + 1); sl_add(&trioe, EQ[i].rhs); }
    for (i = 0; i < NEQ; i++) {
        size_t nl;
        const char *node, *rhs = EQ[i].rhs;
        if (EQ[i].lhs[0] != 'P' || EQ[i].suffix[0] || EQ[i].reg) continue;
        node = rhs[0] == '!' ? rhs + 1 : rhs;
        if (!is_glb_node(node, &nl) || node[nl]) continue;
        /* the three-state pins the equations of this node read */
        for (j = 0; j < NEQ; j++) {
            const char *s;
            size_t ll;
            if (!is_glb_node(EQ[j].lhs, &ll) || EQ[j].lhs[ll] || strcmp(EQ[j].lhs, node)) continue;
            for (s = EQ[j].rhs; *s; s++) {
                const char *found = NULL;
                if (s > EQ[j].rhs && isword((unsigned char)s[-1])) continue;
                if (s[0] == 'P' && isword((unsigned char)s[1])) {
                    const char *e = s + 1;
                    while (isword((unsigned char)*e)) e++;
                    if (!strncmp(e, ".pin", 4) && !isword((unsigned char)e[4])) {
                        char *p = xstrndup(s + 1, (size_t)(e - s - 1));
                        if (sl_has(&tri, p)) found = p;
                    }
                } else if (starts(s, "N_IO") && isdig((unsigned char)s[4])) {
                    const char *e = s + 4;
                    while (isdig((unsigned char)*e)) e++;
                    if (!isword((unsigned char)*e)) {
                        char *cell = xstrndup(s + 2, (size_t)(e - s - 2));
                        for (k = 0; k < tri.n; k++) {
                            const char *c = cell_of_pin(tri.v[k]);
                            if (c && !strcmp(c, cell)) found = tri.v[k];
                        }
                    }
                }
                if (found && megablock_of_pin(found) != megablock_of_pin(EQ[i].lhs + 1)) {
                    for (k = 0; k < npairs; k++)
                        if (!strcmp(pairs[k].r, EQ[i].lhs + 1) && !strcmp(pairs[k].t, found)) break;
                    if (k == npairs) {
                        pairs = xrealloc(pairs, (size_t)(npairs + 1) * sizeof *pairs);
                        pairs[npairs].r = EQ[i].lhs + 1; pairs[npairs++].t = found;
                    }
                }
            }
        }
    }
    /* order: by (length of the reading pin, reading pin, length of the three-state pin, three-state pin) */
    for (i = 0; i < npairs; i++)
        for (j = i + 1; j < npairs; j++) {
            const char *a[2], *b[2];
            int c;
            a[0] = pairs[i].r; a[1] = pairs[i].t; b[0] = pairs[j].r; b[1] = pairs[j].t;
            c = cmp_len_str(&a[0], &b[0]);
            if (!c) c = cmp_len_str(&a[1], &b[1]);
            if (c > 0) { struct pair t = pairs[i]; pairs[i] = pairs[j]; pairs[j] = t; }
        }
    WARN = xmalloc((size_t)(npairs + 1) * sizeof *WARN);
    for (i = 0; i < npairs; i++) {
        struct sl sig = {0, 0, 0};
        int m = megablock_of_pin(pairs[i].r);
        for (k = 0; k < tri.n; k++)
            if (megablock_of_pin(tri.v[k]) == m) sl_set(&sig, trioe.v[k]);
        for (j = 0; j < npairs; j++)
            if (megablock_of_pin(pairs[j].r) == m)
                for (k = 0; k < tri.n; k++)
                    if (!strcmp(tri.v[k], pairs[j].t)) sl_set(&sig, trioe.v[k]);
        if (sig.n > 2) {
            WARN[NWARN].r = (char *)pairs[i].r; WARN[NWARN].t = (char *)pairs[i].t;
            WARN[NWARN].mr = m; WARN[NWARN].mt = megablock_of_pin(pairs[i].t); WARN[NWARN++].n = sig.n;
        }
    }
}

/* combinational nodes of latches built from gates: every 'com' node that lies on a combinational cycle of the
   text, and every 'com' node such a node reads directly */
static void loop_nodes(void)
{
    int n = NNODES, i, j, *reads, *onloop, *seen, *todo;
    reads = xmalloc((size_t)n * n * sizeof *reads + 1);
    memset(reads, 0, (size_t)n * n * sizeof *reads);
    onloop = xmalloc((size_t)(n + 1) * sizeof *onloop);
    seen = xmalloc((size_t)(n + 1) * sizeof *seen);
    todo = xmalloc(((size_t)n * n + 1) * sizeof *todo);
    for (i = 0; i < NEQ; i++) {
        int a = node_find(EQ[i].lhs);
        const char *s;
        if (a < 0 || NODES[a].kind != 0 || EQ[i].suffix[0] || EQ[i].reg) continue;
        for (s = EQ[i].rhs; *s; ) {
            if (isword((unsigned char)*s) && (s == EQ[i].rhs || !isword((unsigned char)s[-1]))) {
                const char *e = s;
                while (isword((unsigned char)*e)) e++;
                if (s[0] == 'N' && s[1] == '_' && e - s > 2) {
                    char *w = xstrndup(s, (size_t)(e - s));
                    int b = node_find(w);
                    if (b >= 0 && NODES[b].kind == 0) reads[a * n + b] = 1;
                }
                s = e;
            } else
                s++;
        }
    }
    for (i = 0; i < n; i++) {
        int nt = 0;
        onloop[i] = 0;
        memset(seen, 0, (size_t)n * sizeof *seen);
        for (j = 0; j < n; j++) if (reads[i * n + j]) todo[nt++] = j;
        while (nt) {
            int x = todo[--nt];
            if (seen[x]) continue;
            seen[x] = 1;
            for (j = 0; j < n; j++) if (reads[x * n + j] && !seen[j]) todo[nt++] = j;
        }
        onloop[i] = seen[i];
    }
    for (i = 0; i < n; i++) {
        int in = onloop[i];
        for (j = 0; j < n && !in; j++) if (onloop[j] && reads[j * n + i]) in = 1;
        if (in) sl_add(&PROTECT, NODES[i].name);
    }
    sl_sort(&PROTECT);
    free(reads); free(onloop); free(seen); free(todo);
}

static struct sl ALLP;

static char *emit_abel(const char *module)
{
    struct pind *sp = xmalloc((size_t)NPINS * sizeof *sp);
    struct sl decl = {0, 0, 0}, ins_only = {0, 0, 0}, src = {0, 0, 0};
    int i, j, progress = 1;
    memcpy(sp, PINS, (size_t)NPINS * sizeof *sp);
    qsort(sp, (size_t)NPINS, sizeof *sp, cmp_pind);
    for (i = 0; i < NPINS; i++) {
        eq_add(sfmt("P%s", sp[i].pin), "", 0, e_expr(sp[i].v));
        if (sp[i].oe != N1) eq_add(sfmt("P%s", sp[i].pin), ".oe", 0, e_expr(sp[i].oe));
    }
    while (progress) {
        struct sl todo = {0, 0, 0};
        progress = 0;
        for (i = 0; i < NNODES; i++)
            if (!NODES[i].done) sl_add(&todo, NODES[i].name);
        sl_sort(&todo);
        for (j = 0; j < todo.n; j++) {
            int ni = node_find(todo.v[j]);
            char *n = NODES[ni].name;
            const char *k = NODES[ni].key;
            progress = 1;
            NODES[ni].done = 1;
            if (NODES[ni].kind == 0) {
                eq_add(n, "", 0, e_expr(sym(k)));
            } else {
                const struct stor s = STOR[stor_by_key(k)];
                eq_add(n, "", 1, e_expr(s.d));
                if (s.latch) {
                    /* the design flow builds the latch gate as the inverse of the ABEL ".le" expression: le = !gate */
                    if (NET[s.ck].op == OP_NOT) eq_add(n, ".le", 0, e_expr(NET[s.ck].ins[0]));
                    else eq_add(n, ".le", 0, sfmt("!(%s)", e_expr(s.ck)));
                } else
                    eq_add(n, ".clk", 0, e_expr(s.ck));
                if (NET[s.clr].op == OP_OR) eq_add(n, ".ar", 0, e_expr(NET[s.clr].ins[1]));
            }
        }
    }
    for (i = 0; i < NPINS; i++) sl_set(&ALLP, PINS[i].pin);
    for (i = 0; i < READ_PINS.n; i++) sl_set(&ALLP, READ_PINS.v[i]);
    if (ALLP.n > 1) qsort(ALLP.v, (size_t)ALLP.n, sizeof *ALLP.v, cmp_len_str);
    for (i = 0; i < ALLP.n; i++)
        if (!pin_driven(ALLP.v[i])) sl_add(&ins_only, sfmt("P%s", ALLP.v[i]));
    for (i = 0; i < ins_only.n; i += 12) {
        struct sl part;
        part.v = ins_only.v + i; part.n = ins_only.n - i < 12 ? ins_only.n - i : 12; part.cap = 0;
        sl_add(&decl, sfmt("%s pin;", sl_join(&part, ", ")));
    }
    for (i = 0; i < ALLP.n; i++)
        if (pin_driven(ALLP.v[i])) sl_add(&decl, sfmt("P%s pin istype 'com';", ALLP.v[i]));
    if (NNODES > 1) qsort(NODES, (size_t)NNODES, sizeof *NODES, cmp_node);
    for (i = 0; i < NNODES; i++)
        sl_add(&decl, sfmt("%s node istype '%s';", NODES[i].name, NODES[i].kind == 0 ? "com,keep" : NODES[i].kind == 1 ? "reg_d" : "latch"));
    if (RESET_OFF) sl_add(&PROPS, "Y1_AS_RESET OFF");
    for (i = 0, j = 0; i < ALLP.n; i++)
        if (is_open(sfmt("@%s", ALLP.v[i]), 0, 0, 0)) j = 1;
    if (j) sl_add(&PROPS, "ISP OFF");
    if (OD_PINS.n > 1) qsort(OD_PINS.v, (size_t)OD_PINS.n, sizeof *OD_PINS.v, cmp_len_str);
    if (BY_PINS.n > 1) qsort(BY_PINS.v, (size_t)BY_PINS.n, sizeof *BY_PINS.v, cmp_len_str);
    if (OD_IDLE) sl_add(&PROPS, "OPENDRAIN ON");
    else
        for (i = 0; i < OD_PINS.n; i++) sl_add(&PROPS, sfmt("OPENDRAIN P%s", OD_PINS.v[i]));
    for (i = 0; i < BY_PINS.n; i++) sl_add(&PROPS, sfmt("CRIT P%s", BY_PINS.v[i]));
    for (i = 0; i < PROPS.n; i++) sl_add(&decl, sfmt("PLSI PROPERTY '%s';", PROPS.v[i]));
    sl_add(&src, sfmt("MODULE %s", module));
    sl_add(&src, sfmt("TITLE 'decoded from a fuse file of %s'", PART));
    for (i = 0; i < NELEC; i++)
        sl_add(&src, sfmt("\" %s %s = %c (fuse %d): electrical option, not decoded: name only, meaning UNKNOWN, no compile could set it",
                          ELEC[i].owner, ELEC[i].name, ELEC[i].v, ELEC[i].k));
    for (i = 0; i < decl.n; i++) sl_add(&src, decl.v[i]);
    sl_add(&src, "EQUATIONS");
    for (i = 0; i < NEQ; i++) sl_add(&src, EQ[i].text);
    sl_add(&src, "END");
    sl_add(&src, "");
    loop_nodes();
    readback_warnings();
    return wrap(sl_join(&src, "\n"));
}

static char *lock_text(void)
{
    struct sl l = {0, 0, 0};
    struct sb b = {0, 0, 0};
    int i;
    for (i = 0; i < ALLP.n; i++) sl_add(&l, sfmt("P%s %s\n", ALLP.v[i], ALLP.v[i]));
    /* order of the signal names */
    for (i = 0; i < l.n; i++) *strchr(l.v[i], ' ') = 0;
    sl_sort(&l);
    for (i = 0; i < l.n; i++) { sb_str(&b, l.v[i]); sb_str(&b, " "); sb_str(&b, l.v[i] + 1); sb_str(&b, "\n"); }
    return sb_done(&b);
}

static char *clock_text(void)
{
    struct sb b = {0, 0, 0};
    int i;
    if (NCLOCKS > 1) qsort(CLOCKS, (size_t)NCLOCKS, sizeof *CLOCKS, cmp_clk);
    for (i = 0; i < NCLOCKS; i++) sb_str(&b, sfmt("%s %s\n", CLOCKS[i].node, CLOCKS[i].line));
    return sb_done(&b);
}

static char *protect_text(void)
{
    struct sb b = {0, 0, 0};
    int i;
    for (i = 0; i < PROTECT.n; i++) { sb_str(&b, PROTECT.v[i]); sb_str(&b, "\n"); }
    return sb_done(&b);
}

/* ---- delay-free Verilog model ----------------------------------------------------------------------------- */
static int *TJ_stack, *TJ_work, *TJ_it;

static int succ_ok(int i)                      /* a successor that is followed: a gate, not a storage output, not cut */
{
    return NET[i].op != OP_NONE && !NET[i].stor && !NET[i].cut;
}

/* strongly connected components of the gates with mask != 0, following only inputs with mask != 0;
   -> number of components; NET[].comp = component; sizes in *size (allocated), selfloop flags in *self */
static int scc(const int *nodes, int nn, int **size, int **self)
{
    int i, ncomp = 0, sp = 0, wp, n = 0;
    int *sz = xmalloc((size_t)(nn + 1) * sizeof *sz), *sf = xmalloc((size_t)(nn + 1) * sizeof *sf);
    for (i = 0; i < nn; i++) { NET[nodes[i]].idx = -1; NET[nodes[i]].onst = 0; NET[nodes[i]].comp = -1; }
    for (i = 0; i < nn; i++) {
        int root = nodes[i];
        if (NET[root].idx >= 0) continue;
        wp = 0;
        TJ_work[wp] = root; TJ_it[wp++] = 0;
        NET[root].idx = NET[root].low = n++; TJ_stack[sp++] = root; NET[root].onst = 1;
        while (wp) {
            int v = TJ_work[wp - 1], adv = 0;
            while (TJ_it[wp - 1] < NET[v].nins) {
                int w = NET[v].ins[TJ_it[wp - 1]++];
                if (!succ_ok(w) || !NET[w].mask) continue;
                if (NET[w].idx < 0) {
                    NET[w].idx = NET[w].low = n++; TJ_stack[sp++] = w; NET[w].onst = 1;
                    TJ_work[wp] = w; TJ_it[wp++] = 0; adv = 1;
                    break;
                } else if (NET[w].onst && NET[w].idx < NET[v].low)
                    NET[v].low = NET[w].idx;
            }
            if (adv) continue;
            wp--;
            if (wp && NET[v].low < NET[TJ_work[wp - 1]].low) NET[TJ_work[wp - 1]].low = NET[v].low;
            if (NET[v].low == NET[v].idx) {
                int w, k;
                sz[ncomp] = 0; sf[ncomp] = 0;
                do {
                    w = TJ_stack[--sp]; NET[w].onst = 0; NET[w].comp = ncomp; sz[ncomp]++;
                } while (w != v);
                if (sz[ncomp] == 1)
                    for (k = 0; k < NET[v].nins; k++)
                        if (NET[v].ins[k] == v && succ_ok(v) && NET[v].mask) sf[ncomp] = 1;
                ncomp++;
            }
        }
    }
    *size = sz; *self = sf;
    return ncomp;
}

struct fst { char *key; int kind; char *d, *c, *r; };   /* kind 0 loop, 1 dff, 2 latch */
static struct sl V_INPUTS, V_ASSIGN_W, V_ASSIGN_E;

static char *v_operand(int i)
{
    if (i == N0) return "1'b0";
    if (i == N1) return "1'b1";
    if (NET[i].stor) return sfmt("st_%s", STOR[NET[i].stor - 1].key);
    if (NET[i].cut) return sfmt("st_%s", NET[i].cut);
    if (NET[i].op != OP_NONE) return NET[i].done;
    sl_set(&V_INPUTS, NET[i].name);
    return NET[i].name;
}

static char *v_ev(int x)
{
    int sp = 0, cap = 256, *stack;
    if (x == N0 || x == N1 || NET[x].stor || NET[x].cut || NET[x].op == OP_NONE) return v_operand(x);
    if (NET[x].done) return NET[x].done;
    stack = xmalloc((size_t)cap * sizeof *stack);
    stack[sp++] = x;
    while (sp) {
        int y = stack[sp - 1], i, pend = 0;
        struct sb b = {0, 0, 0};
        const char *sep;
        if (NET[y].done) { sp--; continue; }
        for (i = 0; i < NET[y].nins; i++) {
            int in = NET[y].ins[i];
            if (NET[in].op != OP_NONE && !NET[in].stor && !NET[in].cut && !NET[in].done) {
                if (sp == cap) { cap *= 2; stack = xrealloc(stack, (size_t)cap * sizeof *stack); }
                stack[sp++] = in; pend = 1;
            }
        }
        if (pend) continue;
        switch (NET[y].op) {
        case OP_BUF: sb_str(&b, v_operand(NET[y].ins[0])); break;
        case OP_NOT: sb_str(&b, "~"); sb_str(&b, v_operand(NET[y].ins[0])); break;
        default:
            sep = NET[y].op == OP_XOR ? " ^ " : NET[y].op == OP_AND ? " & " : " | ";
            for (i = 0; i < NET[y].nins; i++) {
                if (i) sb_str(&b, sep);
                sb_str(&b, v_operand(NET[y].ins[i]));
            }
        }
        NET[y].done = sfmt("n_%s", vid(NET[y].name));
        sl_add(&V_ASSIGN_W, NET[y].done); sl_add(&V_ASSIGN_E, sb_done(&b));
        sp--;
    }
    free(stack);
    return NET[x].done;
}

static int cmp_fst(const void *a, const void *b) { return strcmp(((const struct fst *)a)->key, ((const struct fst *)b)->key); }
static int cmp_stor(const void *a, const void *b) { return strcmp(((const struct stor *)a)->key, ((const struct stor *)b)->key); }
struct fpin { char *pin, *v, *oe; };

static char *emit_verilog(const char *module)
{
    int i, j, k, *gates, ng = 0, nfst = 0, ncuts = 0, *cuts;
    struct fst *fs;
    struct fpin *fp;
    struct pind *sp;
    struct stor *ss;
    struct sl pins_in = {0, 0, 0}, ports = {0, 0, 0}, L = {0, 0, 0};
    /* a pin the device always drives and reads back: the reader sees what the device drives */
    for (i = 0; i < NPINS; i++) {
        int pn = symf("pin_%s", PINS[i].pin);
        if (PINS[i].oe == N1 && NET[pn].input) { NET[pn].input = 0; gnew1(pn, OP_BUF, PINS[i].v); }
    }
    for (i = 0; i < NNET; i++) if (NET[i].input) sl_set(&V_INPUTS, NET[i].name);
    gates = xmalloc((size_t)(NNET + 1) * sizeof *gates);
    cuts = xmalloc((size_t)(NNET + 1) * sizeof *cuts);
    TJ_stack = xmalloc((size_t)(NNET + 1) * sizeof(int)); TJ_work = xmalloc((size_t)(NNET + 1) * sizeof(int));
    TJ_it = xmalloc((size_t)(NNET + 1) * sizeof(int));
    for (i = 0; i < NNET; i++) if (NET[i].op != OP_NONE) gates[ng++] = i;
    /* cuts: one GLB output after the other until no cycle is left */
    for (;;) {
        int *size, *self, nc, any = 0, c;
        struct sl newcut = {0, 0, 0};
        for (i = 0; i < ng; i++) NET[gates[i]].mask = 1;
        nc = scc(gates, ng, &size, &self);
        for (c = 0; c < nc; c++) {
            struct sl keys = {0, 0, 0}, own = {0, 0, 0};
            int *comp, ncomp = 0;
            if (size[c] < 2 && !self[c]) continue;
            any = 1;
            comp = xmalloc((size_t)size[c] * sizeof *comp);
            for (i = 0; i < ng; i++) if (NET[gates[i]].comp == c) comp[ncomp++] = gates[i];
            for (i = 0; i < ncomp; i++)
                if (NET[comp[i]].fb && !NET[comp[i]].cut) sl_set(&keys, NET[comp[i]].fb);
            sl_sort(&keys);
            if (!keys.n) die_msg("unreadable: combinational loop without a feedback net");
            for (k = 0; k < keys.n; k++) {
                int *sub = xmalloc((size_t)ncomp * sizeof *sub), nsub = 0, *sz2, *sf2, n2, q, found = 0;
                int *savecomp = xmalloc((size_t)ncomp * sizeof *savecomp);
                for (i = 0; i < ng; i++) NET[gates[i]].mask = 0;
                for (i = 0; i < ncomp; i++) {
                    savecomp[i] = NET[comp[i]].comp;
                    if (!(NET[comp[i]].fb && strcmp(NET[comp[i]].fb, keys.v[k]))) { sub[nsub++] = comp[i]; NET[comp[i]].mask = 1; }
                }
                n2 = scc(sub, nsub, &sz2, &sf2);
                for (q = 0; q < n2; q++) if (sz2[q] > 1 || sf2[q]) found = 1;
                if (found) sl_add(&own, keys.v[k]);
                for (i = 0; i < ncomp; i++) NET[comp[i]].comp = savecomp[i];
                free(sub); free(sz2); free(sf2); free(savecomp);
            }
            if (own.n) { for (k = 0; k < own.n; k++) sl_add(&newcut, own.v[k]); }
            else sl_add(&newcut, keys.v[0]);
            free(comp);
        }
        free(size); free(self);
        if (!any) break;
        for (k = 0; k < newcut.n; k++)
            for (i = 0; i < NNET; i++)
                if (NET[i].fb && !strcmp(NET[i].fb, newcut.v[k]) && !NET[i].cut) NET[i].cut = sfmt("L%s", newcut.v[k]);
    }
    fs = xmalloc((size_t)(NNET + NSTOR + 1) * sizeof *fs);
    for (i = 0; i < NNET; i++) if (NET[i].cut) cuts[ncuts++] = i;
    /* in the order of the names of the cut nets */
    for (i = 0; i < ncuts; i++)
        for (j = i + 1; j < ncuts; j++)
            if (strcmp(NET[cuts[i]].name, NET[cuts[j]].name) > 0) { int t = cuts[i]; cuts[i] = cuts[j]; cuts[j] = t; }
    for (i = 0; i < ncuts; i++) {
        char *d = v_ev(NET[cuts[i]].ins[0]);
        const char *key = NET[cuts[i]].cut;
        for (j = 0; j < nfst; j++)
            if (!strcmp(fs[j].key, key)) break;
        if (j < nfst && strcmp(fs[j].d, d)) die_msg("unreadable: two different loop cuts with key %s", key);
        if (j == nfst) nfst++;
        fs[j].key = (char *)key; fs[j].kind = 0; fs[j].d = d; fs[j].c = "1'b1"; fs[j].r = "1'b0";
    }
    ss = xmalloc((size_t)(NSTOR + 1) * sizeof *ss);
    memcpy(ss, STOR, (size_t)NSTOR * sizeof *ss);
    if (NSTOR > 1) qsort(ss, (size_t)NSTOR, sizeof *ss, cmp_stor);
    for (i = 0; i < NSTOR; i++) {
        fs[nfst].key = (char *)ss[i].key; fs[nfst].kind = ss[i].latch ? 2 : 1;
        fs[nfst].d = v_ev(ss[i].d); fs[nfst].c = v_ev(ss[i].ck); fs[nfst].r = v_ev(ss[i].clr);
        nfst++;
    }
    sp = xmalloc((size_t)NPINS * sizeof *sp);
    memcpy(sp, PINS, (size_t)NPINS * sizeof *sp);
    qsort(sp, (size_t)NPINS, sizeof *sp, cmp_pind);
    fp = xmalloc((size_t)NPINS * sizeof *fp);
    for (i = 0; i < NPINS; i++) { fp[i].pin = sp[i].pin; fp[i].v = v_ev(sp[i].v); fp[i].oe = v_ev(sp[i].oe); }
    if (nfst > 1) qsort(fs, (size_t)nfst, sizeof *fs, cmp_fst);
    for (i = 0; i < V_INPUTS.n; i++)
        if (starts(V_INPUTS.v[i], "pin_")) sl_add(&pins_in, V_INPUTS.v[i]);
    sl_sort(&pins_in);
    if (!RESET_OFF) sl_add(&ports, "xreset");
    for (i = 0; i < pins_in.n; i++) sl_add(&ports, sfmt("P%s", pins_in.v[i] + 4));
    for (i = 0; i < NPINS; i++)
        if (!sl_has(&pins_in, sfmt("pin_%s", fp[i].pin))) sl_add(&ports, sfmt("P%s", fp[i].pin));
    if (RESET_OFF) sl_add(&L, sfmt("// delay-free model decoded from a fuse file of %s; the device reset is switched off", PART));
    else sl_add(&L, sfmt("// delay-free model decoded from a fuse file of %s; xreset is the device reset pin (active low)", PART));
    sl_add(&L, sfmt("module %s(%s);", module, sl_join(&ports, ", ")));
    if (!RESET_OFF) sl_add(&L, "  input xreset;");
    for (i = 0; i < pins_in.n; i++) {
        const char *p = pins_in.v[i] + 4;
        sl_add(&L, sfmt("  %s P%s;", pin_driven(p) ? "inout" : "input", p));
        sl_add(&L, sfmt("  wire %s = P%s;", pins_in.v[i], p));
    }
    for (i = 0; i < NPINS; i++)
        if (!sl_has(&pins_in, sfmt("pin_%s", fp[i].pin))) sl_add(&L, sfmt("  output P%s;", fp[i].pin));
    for (i = 0; i < nfst; i++)
        sl_add(&L, sfmt("  %s st_%s%s;", fs[i].kind == 0 ? "wire" : "reg", fs[i].key, fs[i].kind == 0 ? "" : " = 1'b0"));
    for (i = 0; i < V_ASSIGN_W.n; i++) sl_add(&L, sfmt("  wire %s = %s;", V_ASSIGN_W.v[i], V_ASSIGN_E.v[i]));
    for (i = 0; i < nfst; i++) {
        const char *key = fs[i].key;
        if (fs[i].kind == 0)
            sl_add(&L, sfmt("  assign st_%s = %s;", key, fs[i].d));
        else if (fs[i].kind == 1) {
            sl_add(&L, sfmt("  wire c_%s = %s; wire r_%s = %s;", key, fs[i].c, key, fs[i].r));
            sl_add(&L, sfmt("  always @(posedge c_%s or posedge r_%s) if (r_%s) st_%s <= 1'b0; else st_%s <= %s;", key, key, key, key, key, fs[i].d));
        } else
            sl_add(&L, sfmt("  always @* if (%s) st_%s = 1'b0; else if (%s) st_%s = %s;", fs[i].r, key, fs[i].c, key, fs[i].d));
    }
    for (i = 0; i < NPINS; i++)                /* an open-drain output drives 0 only */
        if (sl_has(&OD_PINS, fp[i].pin)) sl_add(&L, sfmt("  assign P%s = ((%s) && !(%s)) ? 1'b0 : 1'bz;", fp[i].pin, fp[i].oe, fp[i].v));
        else sl_add(&L, sfmt("  assign P%s = (%s) ? (%s) : 1'bz;", fp[i].pin, fp[i].oe, fp[i].v));
    sl_add(&L, "endmodule");
    sl_add(&L, "");
    return sl_join(&L, "\n");
}

/* ---- report ------------------------------------------------------------------------------------------------ */
static int cmp_used(const void *a, const void *b)
{
    const struct used *x = a, *y = b;
    int c = strcmp(x->rule, y->rule);
    return c ? c : strcmp(x->value, y->value);
}

static char *emit_report(void)
{
    struct sl R = {0, 0, 0};
    int i, glbn = 0, sreg = 0, sio = 0;
    for (i = 0; i < NNODES; i++) if (!starts(NODES[i].name, "N_IO")) glbn++;
    for (i = 0; i < NSTOR; i++) { if (starts(STOR[i].key, "IO")) sio++; else sreg++; }
    sl_add(&R, "DECODED");
    sl_add(&R, sfmt("part %s, die %s, package pin file %s", PART, DIE->name, DEVFILE));
    if (UES) {
        /* the user electronic signature: hexadecimal, first digit of the field = most significant bit; the text in
           quotes when every byte (first 8 digits = first character) is printable ASCII.  It sets no logic. */
        size_t n = strlen(UES), k, o = 0;
        char *ln = xmalloc(n / 4 + n / 8 + 16);
        int printable = n % 8 == 0;
        memcpy(ln, "UES ", 4); o = 4;
        for (k = 0; k + 4 <= n; k += 4)
            ln[o++] = "0123456789ABCDEF"[(UES[k] - '0') << 3 | (UES[k + 1] - '0') << 2 | (UES[k + 2] - '0') << 1 | (UES[k + 3] - '0')];
        for (k = 0; printable && k < n; k += 8) {
            int c = 0, q;
            for (q = 0; q < 8; q++) c = c << 1 | (UES[k + q] - '0');
            if (c < 32 || c > 126) printable = 0;
        }
        if (printable) {
            ln[o++] = ' '; ln[o++] = '"';
            for (k = 0; k < n; k += 8) {
                int c = 0, q;
                for (q = 0; q < 8; q++) c = c << 1 | (UES[k + q] - '0');
                ln[o++] = (char)c;
            }
            ln[o++] = '"';
        }
        ln[o] = 0;
        if (UES_SUM) ln = sfmt("%s (fuse checksum, %s)", ln, UES_SUM == 1 ? "matches" : "does not match");
        sl_add(&R, ln);
    }
    sl_add(&R, sfmt("driven pins %d, pins read %d, GLB outputs used %d (registered %d), I/O-cell registers and latches %d",
                    NPINS, READ_PINS.n, glbn, sreg, sio));
    if (RESET_OFF) sl_add(&R, "device reset: switched off; the pin RESET/Y1 is the clock input Y1 (fitter option Y1_AS_RESET OFF)");
    else sl_add(&R, "device reset pin: active low, clears every register (not written in the ABEL source: the design flow adds it)");
    if (PROTECT.n)
        sl_add(&R, sfmt("latches built from gates: nodes %s; their equations are written as the fuses hold them, redundant (hazard) "
                        "terms included; the protect list asks the fitter to keep them (it removes such terms otherwise)",
                        sl_join(&PROTECT, " ")));
    else
        sl_add(&R, "latches built from gates: none");
    if (PROPS.n) {
        sl_add(&R, "fitter attributes (PLSI PROPERTY lines of the ABEL source; a refit needs them):");
        for (i = 0; i < PROPS.n; i++) sl_add(&R, sfmt("  %s", PROPS.v[i]));
    }
    if (NELEC) {
        sl_add(&R, sfmt("electrical options at a value no compile shows: %d fuses; they set no logic and are not decoded; "
                        "every statement of this report is about logic only", NELEC));
        for (i = 0; i < NELEC; i++)
            sl_add(&R, sfmt("  %s %s = %c (fuse %d, row %d column %d): electrical option, not decoded: name only, meaning UNKNOWN, "
                            "no compile could set it", ELEC[i].owner, ELEC[i].name, ELEC[i].v, ELEC[i].k, ELEC[i].r, ELEC[i].c));
    }
    for (i = 0; i < NWARN; i++)
        sl_add(&R, sfmt("warning: pin %s (megablock %c) outputs logic that reads back the three-state pin %s (megablock %c), which makes %d "
                        "enable signals in megablock %c: refit with every pin locked may fail with fitter error 34208; leave the "
                        "reading pin unlocked", WARN[i].r, WARN[i].mr, WARN[i].t, WARN[i].mt, WARN[i].n, WARN[i].mr));
    sl_add(&R, "");
    sl_add(&R, "rules used (rule: value x count):");
    if (NUSED > 1) qsort(USED, (size_t)NUSED, sizeof *USED, cmp_used);
    for (i = 0; i < NUSED; i++) sl_add(&R, sfmt("  %s: %s x %d", USED[i].rule, USED[i].value, USED[i].n));
    sl_add(&R, "");
    return sl_join(&R, "\n");
}

/* ---- one decode -------------------------------------------------------------------------------------------- */
struct result { int refused; char *abel, *locks, *clocks, *protect, *verilog, *report; const char *name; };

static void reset_state(void)
{
    DIE = NULL; PART = DEVFILE = NULL; F = NULL; CELL = NULL; GLB_UP = GLB_LO = NULL; POOLROW = NULL; POOLMAP = NULL;
    OWN = NULL; NOWN = CAPOWN = 0; GLBS = NULL; NGLB = 0; IOS = NULL; NIO = 0; ORPS = NULL; NORP = CAPORP = 0;
    ELEC = NULL; NELEC = CAPELEC = 0; GOE0_PROGRAMMED = 0; RESET_OFF = 0; OD_IDLE = NULL; UES = NULL; UES_SUM = 0;
    memset(&OD_CELLS, 0, sizeof OD_CELLS); memset(&BY_CELLS, 0, sizeof BY_CELLS); memset(&OD_PINS, 0, sizeof OD_PINS);
    memset(&BY_PINS, 0, sizeof BY_PINS); memset(&PROPS, 0, sizeof PROPS);
    NET = NULL; NNET = CAPNET = 0; HASH = NULL; HCAP = 0; STOR = NULL; NSTOR = CAPSTOR = 0; PINS = NULL; NPINS = CAPPINS = 0;
    USED = NULL; NUSED = CAPUSED = 0; NODES = NULL; NNODES = CAPNODES = 0;
    memset(&READ_PINS, 0, sizeof READ_PINS); memset(&PROTECT, 0, sizeof PROTECT); memset(&ALLP, 0, sizeof ALLP);
    CLOCKS = NULL; NCLOCKS = CAPCLOCKS = 0; EQ = NULL; NEQ = CAPEQ = 0; WARN = NULL; NWARN = 0;
    memset(&V_INPUTS, 0, sizeof V_INPUTS); memset(&V_ASSIGN_W, 0, sizeof V_ASSIGN_W); memset(&V_ASSIGN_E, 0, sizeof V_ASSIGN_E);
}

static struct result decode(const unsigned char *raw, size_t n, const char *part, const char *module)
{
    static struct result r;
    memset(&r, 0, sizeof r);
    reset_state();
    if (setjmp(refuse_jmp)) {
        r.refused = 1;
        r.name = refuse_name;
        r.report = sfmt("REFUSED %s\n%s\n", refuse_name, refuse_detail);
        return r;
    }
    read_device(raw, n, part);
    build_model();
    r.abel = emit_abel(module);
    r.locks = lock_text();
    r.clocks = clock_text();
    r.protect = protect_text();
    r.verilog = emit_verilog(module);
    r.report = emit_report();
    return r;
}

/* text is kept as single bytes; it is written as UTF-8 */
static void write_text(const char *dir, const char *file, const char *text)
{
    char *path = sfmt("%s/%s", dir, file);
    FILE *f = fopen(path, "wb");
    const unsigned char *p;
    if (!f) die_msg("cannot write %s", path);
    for (p = (const unsigned char *)text; *p; p++) {
        if (*p < 0x80) fputc(*p, f);
        else { fputc(0xc0 | (*p >> 6), f); fputc(0x80 | (*p & 0x3f), f); }
    }
    if (fclose(f)) die_msg("cannot write %s", path);
}

static unsigned char *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf = NULL;
    size_t cap = 0, len = 0, got;
    if (!f) die_msg("cannot read %s", path);
    for (;;) {
        if (len + 65536 > cap) { cap = cap * 2 + 65536; buf = xrealloc(buf, cap + 1); }
        got = fread(buf + len, 1, 65536, f);
        len += got;
        if (got < 65536) break;
    }
    fclose(f);
    buf[len] = 0;
    *n = len;
    return buf;
}

/* ---- self-test: the program's own designs, kept as lists of programmed fuses -------------------------------- */
struct t_self { const char *part; int qf; const unsigned short *gaps; int ngaps; unsigned long long h[6]; const char *ues; };
#include "selftest_1000.h"
#include "selftest_2000.h"

static unsigned long long fnv64(const char *s)
{
    /* FNV-1a, 64 bits, over the UTF-8 form of the text */
    unsigned long long h = 0xcbf29ce484222325ull;
    const unsigned char *p;
    for (p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x80) { h ^= *p; h *= 0x100000001b3ull; }
        else {
            h ^= (unsigned char)(0xc0 | (*p >> 6)); h *= 0x100000001b3ull;
            h ^= (unsigned char)(0x80 | (*p & 0x3f)); h *= 0x100000001b3ull;
        }
    }
    return h;
}

static int selftest(void)
{
    int n1 = (int)(sizeof T_SELF / sizeof T_SELF[0]), n = n1 + (int)(sizeof T_SELF_2000 / sizeof T_SELF_2000[0]) - 1, i, j, bad = 0;
    for (i = 0; i < n; i++) {
        const struct t_self *t = i < n1 ? &T_SELF[i] : &T_SELF_2000[i - n1];
        struct sb b = {0, 0, 0};
        char *fuses = xmalloc((size_t)t->qf + 1), line[96];
        struct result r;
        const char *out[6];
        unsigned long sum = 0;
        int k, pos = -1, ok = 1;
        memset(fuses, '1', (size_t)t->qf);
        fuses[t->qf] = 0;
        for (k = 0; k < t->ngaps; k++) {
            pos += t->gaps[k];
            if (t->gaps[k] == 65535) continue;         /* a long distance is written in steps */
            if (pos < t->qf) fuses[pos] = '0';
        }
        for (k = 0; k < t->qf; k += 8) {
            unsigned v = 0;
            for (j = 0; j < 8 && k + j < t->qf; j++) if (fuses[k + j] == '1') v |= 1u << j;
            sum += v;
        }
        sprintf(line, "\002ispLSI fuse list\nPART NAME: %s\n*QF%d\n*F0\n", t->part, t->qf);
        sb_str(&b, line);
        for (k = 0; k < t->qf; k += 64) {
            sprintf(line, "L%05d ", k);
            sb_str(&b, line);
            sb_add(&b, fuses + k, (size_t)(t->qf - k < 64 ? t->qf - k : 64));
            sb_str(&b, "*\n");
        }
        sprintf(line, "C%04lX*\n", sum & 0xffff);
        sb_str(&b, line);
        if (t->ues && t->ues[0] == '=') {              /* a design with the field U directly after the field C (no note) */
            sb_str(&b, "U");
            sb_str(&b, t->ues + 1);
            sb_str(&b, "*\n");
        } else if (t->ues) {                           /* a design that carries a user electronic signature */
            sb_str(&b, "N User Electronic Signature Data*\nU");
            sb_str(&b, t->ues);
            sb_str(&b, "*\n");
        }
        sb_str(&b, "\003");
        r = decode((const unsigned char *)b.p, b.n, NULL, "dec");
        out[0] = r.abel; out[1] = r.locks; out[2] = r.clocks; out[3] = r.protect; out[4] = r.verilog; out[5] = r.report;
        for (j = 0; j < 6 && !r.refused; j++)
            if (fnv64(out[j]) != t->h[j]) ok = 0;
        if (r.refused) ok = 0;
        printf("selftest %2d %-22s %s%s\n", i + 1, t->part, ok ? "ok" : "FAILED", r.refused ? sfmt(" (refused: %s)", r.name) : "");
        if (!ok) bad++;
    }
    printf("selftest: %d designs, %d failed\n", n, bad);
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *part = NULL, *module = "dec", *pos[2] = {NULL, NULL};
    static const char *const files[6] = {".abl", ".locks", ".clocks", ".protect", ".v", NULL};
    unsigned char *raw;
    size_t n;
    struct result r;
    int i, np = 0;
    fprintf(stderr, TOOL " v" VERSION " by Darksoft. Use at your own risk.\n");
    if (argc == 2 && !strcmp(argv[1], "--version")) { printf(TOOL " v" VERSION "\n"); return 0; }
    if (argc == 2 && !strcmp(argv[1], "--selftest")) return selftest();
#ifdef ISPLSI_TEST
    if (argc == 3 && !strcmp(argv[1], "--map")) {      /* test build only: the fuse map of a die, one line per fuse */
        int k;
        for (i = 0; i < NDIES; i++) if (!strcmp(T_DIES[i].name, argv[2])) DIE = &T_DIES[i];
        for (i = 0; i < NDIES_2000; i++) if (!strcmp(T_DIES_2000[i].name, argv[2])) DIE = &T_DIES_2000[i];
        if (!DIE) return 1;
        build_map();
        for (k = 0; k < DIE->rows * DIE->cols; k++) {
            int rr = k / DIE->cols, c = jed_col(k % DIE->cols);
            struct cell *ce = &CELL[rr * DIE->cols + c];
            if (ce->used) printf("%d|%s|%s|%d|%s\n", k, ce->owner, ce->name, ce->dv, (ce->role & R_ORP) ? "ORP" : "");
            else {
                int ent = -1, a = -1, kk = rr - POOLROW0, cc = c % 20;
                if (POOLROW[rr]) {
                    if (cc >= 2 && cc <= 17) a = cc - 2;
                    if (a >= 0 && kk / SUBROWS < PM_B && kk % SUBROWS < PM_S) ent = POOLMAP[(kk / SUBROWS * PM_S + kk % SUBROWS) * 16 + a];
                    if (ent >= 0) printf("%d|column block %d|POOL block %d wire %d -> input %d of GLB group %d|None|\n", k, c / 20, kk / SUBROWS, ent / 16, a, ent % 16);
                    else printf("%d|column block %d|UNNAMED (pool band)|None|\n", k, c / 20);
                } else printf("%d|-|UNNAMED|None|\n", k);
            }
        }
        return 0;
    }
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--part") && i + 1 < argc) part = argv[++i];
        else if (!strcmp(argv[i], "--name") && i + 1 < argc) module = argv[++i];
        else if (np < 2) pos[np++] = argv[i];
        else np++;
    }
    if (np != 2) {
        fprintf(stderr, "usage: " TOOL " <file.jed> <out dir> [--part <part>] [--name <module>]\n"
                        "       " TOOL " --selftest | --version\n");
        return 1;
    }
    raw = read_file(pos[0], &n);
    {   /* the output directory, with the directories above it */
        char *d = xstrdup(pos[1]), *q;
        for (q = d + 1; *q; q++)
            if (*q == '/' || *q == '\\') { char c = *q; *q = 0; MKDIR(d); *q = c; }
        MKDIR(d);
    }
    for (i = 0; files[i]; i++) remove(sfmt("%s/%s%s", pos[1], module, files[i]));
    remove(sfmt("%s/REPORT.txt", pos[1]));
    r = decode(raw, n, part, module);
    if (!r.refused) {
        write_text(pos[1], sfmt("%s.abl", module), r.abel);
        write_text(pos[1], sfmt("%s.locks", module), r.locks);
        write_text(pos[1], sfmt("%s.clocks", module), r.clocks);
        write_text(pos[1], sfmt("%s.protect", module), r.protect);
        write_text(pos[1], sfmt("%s.v", module), r.verilog);
    }
    write_text(pos[1], "REPORT.txt", r.report);
    printf("%s %s\n", r.refused ? "REFUSED" : "DECODED", r.refused ? r.name : "");
    return r.refused ? 2 : 0;
}
