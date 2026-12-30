/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* logami: template log compressor. Internal interfaces. Format: docs/FORMAT.md */
#ifndef LGM_H
#define LGM_H
#if defined(_WIN32) && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64      /* files of 2 GB and more. All files include lgm.h first. */
#endif
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t i64;

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#define LGM_VERSION 1
#define FILE_HDR 48
#define BLOCK_HDR 64
#define DIR_ENT 12
#define END_PAYLOAD 32

#define BLOCK_DEFAULT (16u << 20)
#define BLOCK_LIMIT (64u << 20)
#define TMPL_LIMIT (1u << 24)     /* format limit */
#define DICT_LIMIT (64u << 20)    /* format limit: see dict_cost */
#define TMPL_DEFAULT (1u << 18)
#define TMPL_FIELDS 4096
#define TMPL_BYTES (1u << 20)
#define TMPL_MAXFIX (TMPL_BYTES + TMPL_FIELDS * 48u)   /* the longest text of a template, without its strings */
#define THREADS_MAX 256
#define PAD 64                    /* readable bytes after each input buffer */

enum { B_LOG = 1, B_PLAIN, B_DICT, B_END };
enum { S_TDEF, S_SLEN, S_SBYTES, S_TTAB, S_TID, S_TIME, S_ENC, S_SAME, S_INT, S_ADDR, S_HEX,
       S_RANK, S_SREF, S_ILEN, S_IBYTES, S_RLEN, S_RBYTES, S_REL, S_LINK, S_FRAC, S_SEQ, NSTREAM };
enum { F_LIT, F_DEC, F_DECW, F_HEXL, F_HEXU, F_IPV4, F_IPV6, F_MAC, F_STR, F_TIME, F_DATE, F_CLOCK, F_SIZE, F_UUID, F_MAX };
enum { E_CONST, E_PLAIN, E_DELTA, E_TABLE, E_SPLIT, E_INLINE, E_MAX };
#define E_SAME 0x10
enum { T_ALL, T_BITS, T_COLUMNS };           /* first byte of S_TIME */
enum { FR_LINES, FR_COLUMNS };               /* first byte of S_FRAC and S_SEQ */
/* Bits 5 to 7 of a column encoding: the relation to other data. */
enum { R_NONE, R_TIME, R_LINE, R_LINK, R_FRAC, R_SEQ, R_MAX };
#define E_REL(r) ((r) << 5)
/* The parameter of F_SIZE. Bits 0 to 2: digits after the point, 0 to 3, or 4 = three digits in total. */
#define SIZE_ROUND 8                         /* if not, the text is cut */
#define SIZE_1000 16                         /* units of 1000, not 1024 */
#define SIZE_I 32                            /* "KiB", not "KB" */
#define SIZE_FORMS 64
#define SIZE_OK(f) ((f) < SIZE_FORMS && ((f) & 7) <= 4)
#define SIZE_LEN 13                          /* the longest text */

/* ---- growable buffer ---- */
typedef struct { u8 *p; size_t n, cap; } Buf;
void die_oom(void) __attribute__((noreturn, cold));
void *xrealloc(void *p, size_t n);
extern u64 source_at;                                      /* the bytes read from the source file, for --progress */
size_t source_read(void *p, size_t n, FILE *in);
void buf_grow(Buf *b, size_t add);
void buf_free(Buf *b);
static inline u8 *buf_room(Buf *b, size_t add) {
    if (unlikely(b->cap - b->n < add)) buf_grow(b, add);
    return b->n ? b->p + b->n : b->p;                      /* NULL + 0 is not defined in C before C2y */
}
static inline void buf_put(Buf *b, const void *s, size_t n) {
    if (n) { memcpy(buf_room(b, n), s, n); b->n += n; }
}
/* ---- memory with a limit, for the decoder ----
   Threads can share a Pool. A Quota is the part of one thread. The contents of a Mem are not kept when it grows. */
typedef struct { u64 used, max; } Pool;
typedef struct { Pool *pool; u64 held; int full; } Quota;   /* pool NULL: no limit. full: a request was refused. */
typedef struct { void *p; size_t cap; } Mem;
int mem_grow(Quota *q, Mem *m, size_t n);
static inline int mem_room(Quota *q, Mem *m, size_t n) { return likely(m->cap >= n) || mem_grow(q, m, n); }   /* 0: above the limit */
void mem_drop(Quota *q, Mem *m);
void mem_trim(void);                              /* gives free memory back to the system */
static inline u8 *put_vint(u8 *p, u64 v) {
    while (v > 127) { *p++ = (u8)(v | 128); v >>= 7; }
    *p++ = (u8)v;
    return p;
}
static inline void buf_vint(Buf *b, u64 v) { u8 *p = buf_room(b, 10); b->n = (size_t)(put_vint(p, v) - b->p); }
static inline unsigned vint_len(u64 v) { return (unsigned)(70 - __builtin_clzll(v | 1)) / 7; }
static inline u64 zigzag(i64 v) { return ((u64)v << 1) ^ (u64)(v >> 63); }
static inline i64 unzigzag(u64 v) { return (i64)((v >> 1) ^ (0 - (v & 1))); }

static inline void st16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static inline void st32(u8 *p, u32 v) { st16(p, (u16)v); st16(p + 2, (u16)(v >> 16)); }
static inline void st64(u8 *p, u64 v) { st32(p, (u32)v); st32(p + 4, (u32)(v >> 32)); }
static inline u16 ld16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static inline u32 ld32(const u8 *p) { return ld16(p) | (u32)ld16(p + 2) << 16; }
static inline u64 ld64(const u8 *p) { return ld32(p) | (u64)ld32(p + 4) << 32; }
static inline u64 ne64(const void *p) { u64 v; memcpy(&v, p, 8); return v; }

u64 checksum(const void *p, size_t n);            /* XXH64, seed 0 */
/* In-memory tables only. The seed is random, so that text in a log cannot make many values collide.
   No output depends on a hash. */
extern u64 hash_seed, hash_mul;
void hash_init(void);
void mem_init(int threads, u32 block);            /* optional, for speed */
static inline u64 mix64(u64 x) { x = (x ^ hash_seed) * 0x9e3779b97f4a7c15ull; x ^= x >> 32; x *= 0xd6e8feb86659fd93ull; return x ^ x >> 32; }
/* The two halves of the 128-bit product. With a known multiplier, and only its low half, a change of some bits in
   one word can cancel a change in the word before it, for each seed. */
static inline u64 mul_fold(u64 a, u64 b) {
#ifdef __SIZEOF_INT128__
    const unsigned __int128 r = (unsigned __int128)a * b;
    return (u64)r ^ (u64)(r >> 64);
#else
    const u64 al = (u32)a, ah = a >> 32, bl = (u32)b, bh = b >> 32, m = ah * bl + (al * bl >> 32), n = al * bh + (u32)m;
    return a * b ^ (ah * bh + (m >> 32) + (n >> 32));
#endif
}
static inline u64 hash_bytes(const u8 *p, size_t n) {
    u64 h = hash_seed ^ n * 0x9e3779b97f4a7c15ull;
    for (; n >= 8; p += 8, n -= 8) h = mul_fold(h ^ ne64(p), hash_mul);
    if (n) { u64 v = 0; memcpy(&v, p, n); h = mul_fold(h ^ v, hash_mul); }
    return h ^ h >> 29;
}

/* ---- character classes: bits 0-3 digit value or hex value, then the flags ---- */
#define C_DIGIT 0x10
#define C_WORD 0x20
#define C_HEXL 0x40     /* 0-9 a-f */
#define C_HEXU 0x80     /* 0-9 A-F */
extern const u8 cclass[256];

/* ---- time ---- */
typedef struct { u8 layout, digits, fsep, zone; int zmin; } TimeFmt;
typedef struct { TimeFmt f; u32 len, frac; i64 secs; } TimeVal;
i64 day_number(int y, int m, int d);
void day_civil(i64 days, int *y, int *m, int *d);
#define DAY_MIN (-719162)   /* 0001-01-01 */
#define DAY_MAX 2932896     /* 9999-12-31 */
#define TIME_OK(s) ((s) >= (i64)DAY_MIN * 86400 && (s) < ((i64)DAY_MAX + 1) * 86400)
#define T_EPOCH 7           /* the layout with only the seconds: a number of 10 digits */
#define T_SHORT 9           /* the layout with no zeros at the start of a number: YYYYMD-h:m:s:mmm */
#define EPOCH_OK(s) ((s) >= 1000000000 && (s) <= 9999999999)
/* Each returns 1 if the text at s has the form. s must have PAD readable bytes after its line. */
int time_iso(const u8 *s, TimeVal *t, int *date_only);
int time_month(const u8 *s, i64 near, TimeVal *t);
int time_short(const u8 *q, u32 n, u32 v, i64 near, TimeVal *t);   /* q: the '-' after a number v of n digits */
int time_dot(const u8 *s, i64 near, TimeVal *t);
int time_weekday(const u8 *s, TimeVal *t);
int time_clf(const u8 *s, TimeVal *t);
int time_clock(const u8 *s, u32 *secs);
typedef struct { i64 day; int y, m, d; u8 iso[12]; } DayCache;
u8 *time_render(u8 *o, const TimeFmt *f, i64 secs, u32 frac, DayCache *c);   /* secs must be in range */
u8 *date_render(u8 *o, i64 day, DayCache *c);
u8 *clock_render(u8 *o, u32 secs);

/* ---- numbers and addresses ---- */
u8 *dec_render(u8 *o, u64 v);
u8 *decw_render(u8 *o, u64 v, unsigned w);
typedef struct { u64 whole; u32 frac, digits, unit, i; } SizeText;   /* unit: 0 is bytes, 1 is K. i: 'i' after the unit */
void size_text(SizeText *t, u64 n, unsigned form);
u8 *size_render(u8 *o, u64 n, unsigned form);
u8 *hex_render(u8 *o, u64 v, unsigned w, int upper);
u8 *ipv4_render(u8 *o, u32 v);
u8 *uuid_render(u8 *o, const u8 a[16], int upper);
u8 *ipv6_render(u8 *o, const u8 a[16]);
u8 *mac_render(u8 *o, u64 v, u8 sep, int upper);
unsigned ipv6_parse(const u8 *s, u8 a[16]);       /* text length, or 0 */
extern const u64 pow10tab[20];

/* ---- templates ---- */
typedef struct {
    u8 type, a, b, c;         /* DECW, HEX: a=width. SIZE: a=form. UUID: a=case. MAC: a=sep b=case. TIME: a=layout b=digits c=fsep d=zone */
    u8 d, is_0x;
    u8 quoted, pad;           /* quoted: encoder: a field directly after an opening quote */
    u32 len;                  /* literal: bytes. TIME: zone minutes (int) */
    u32 off;                  /* literal: offset in Tset.def */
    u32 key;                  /* literal: offset of this element in the lexer key */
} Op;
/* The values of an element. SIZE has none: its text comes from the last DEC field before it. */
static inline unsigned op_values(const Op *o) { return o->type == F_LIT || o->type == F_SIZE ? 0 : 1 + (o->type == F_TIME && o->b); }
typedef struct {
    u32 op, nop;              /* range in Tset.ops */
    u32 nval, minlen;         /* columns plus line time; smallest text length */
    u32 maxfix;               /* largest text length without STR fields */
    int lt;                   /* value index of the line time, or -1 */
    u32 def, deflen;          /* range in Tset.def */
    u32 key, keylen;          /* encoder: range in Lex keys */
    u32 guide;                /* encoder: the expected-template path is safe. Bit 0: with Lex.quote 0, bit 1: with 1 */
    u32 quotes;               /* encoder: bytes of the key in quoted text */
    u32 hash;                 /* encoder: of the definition */
} Tmpl;
typedef struct {
    Tmpl *t; u32 n, cap;
    Op *ops; size_t nop, opcap;
    Buf def;                  /* all definitions, end to end */
} Tset;
/* Parses one definition at p. Returns the bytes used, or 0 if it is not valid. */
size_t tset_add(Tset *s, const u8 *p, size_t n);
void tset_cut(Tset *s, u32 n);
void tset_free(Tset *s);
/* The size of the dictionary for its limit. It counts the tables also, so that a small file cannot
   make a decoder use much memory. The constants are part of the format. */
static inline u64 dict_cost(const Tset *s, u64 nstr, u64 str_bytes) {
    return s->def.n + 24 * (u64)s->nop + 48 * (u64)s->n + str_bytes + 4 * nstr;
}

/* The digits in the fraction of the line time of t. */
static inline u32 line_digits(const Tset *s, const Tmpl *t) {
    if (t->lt < 0) return 0;
    const Op *o = s->ops + t->op;
    while (o->type != F_TIME) o++;
    return o->b;
}
/* S_FRAC: the fraction of the line before, in units of the fraction of this line. */
typedef struct { u64 v; u32 digits; } PrevFrac;
static inline u64 prev_frac(const PrevFrac *p, u32 digits) {
    return p->digits == digits ? p->v : p->digits < digits ? p->v * pow10tab[digits - p->digits] : p->v / pow10tab[p->digits - digits];
}

/* ---- lexer ---- */
#define LINE_VALUES (2 * TMPL_FIELDS + 16)
#define FP_HEADER 1u          /* start-of-line timestamp without the state machine */
#define FP_SAMETIME 2u        /* reuse the timestamp of the line before */
#define FP_TEMPLATE 4u        /* expected template */
#define FP_ALL 7u
typedef struct {
    u8 *key; u32 klen;
    u64 *val; u32 nval;       /* values of this line. The caller gives LINE_VALUES places. */
    u32 nfield;
    const u8 *num_end;        /* end of the last DEC or DECW field */
    u32 dec_at;               /* 1 + the place in val of the last DEC field, or 0 */
    u8 form;                  /* form of the last SIZE field in this block */
    const u8 *block;
    u8 *v6; u32 nv6, v6cap;   /* IPv6 addresses and UUIDs of the block, 16 bytes each */
    i64 near;                 /* time of the line before: selects the date of layouts 1, 6, and 9 */
    TimeVal lt; const u8 *lt_text;   /* FP_SAMETIME */
    u32 *pos;                 /* guided parse: source offset of each op */
    unsigned fast;
    u8 quote;                 /* 1 = a quoted text that does not start with a digit is one STR field */
    u8 qstate;                /* Q_OUT, Q_START, Q_IN: the place of the next byte */
} Lex;
enum { Q_OUT, Q_START, Q_IN };
static inline u8 quote_step(u8 st, u8 c) { return c == '"' ? (st == Q_OUT ? Q_START : Q_OUT) : st == Q_START ? Q_IN : st; }
void lex_init(Lex *x, unsigned fast, u32 block);
void lex_free(Lex *x);
void lex_block(Lex *x, const u8 *block);
/* Parses the line at p, which ends with '\n'. p[-1] must be readable. Returns its '\n', or NULL
   for a line above the limits. */
const u8 *lex_line(Lex *x, const u8 *p);
/* Expected template. Returns the '\n' if the line has template t. If not, NULL: *resume is the
   place where lex_resume continues, with the good part of the key and values kept. */
const u8 *lex_guided(Lex *x, const Tset *s, const u8 *keys, const Tmpl *t, const u8 *p, const u8 *end, const u8 **resume);
const u8 *lex_resume(Lex *x, const u8 *q);
int tmpl_guidable(const Tmpl *t, const u8 *key);
void tmpl_quotes(Tset *s, Tmpl *t);                /* sets Op.quoted, quotes, and bit 1 of guide */
void key_to_def(const u8 *key, u32 n, Buf *def);

/* ---- one block, decoder side ---- */
typedef struct { const u8 *p, *e; } Cur;
typedef struct {              /* the dictionary of the file */
    Tset ts;
    u32 *soff; u32 ns, scap;  /* soff[i]..soff[i+1] in sbytes */
    Buf sbytes;
    u32 max_tmpl, max_dict;
} Dict;
#define STR_INLINE ((u64)1 << 63)                  /* a STR value: offset in S_IBYTES << 32 | length. If not, a string ID. */
typedef struct {              /* one template of the block. Entry 0 is for the raw lines. */
    u64 *v; u32 cnt, next;    /* v: cnt values of the first column, then of the next */
    const Tmpl *t;
    u32 col0, row0, digits;
    u32 seq;                  /* 1 + the value index of the sequence number, or 0 */
} Local;
typedef struct {
    Cur s[NSTREAM]; const u8 *ibase; u32 v6n;
    const Local *loc; u32 nloc, cur, ncol;   /* the template and the column at this time */
    i64 base;                                /* the first line time of the block */
} Ctx;
typedef struct {              /* the memory of one decoder thread */
    Dict k;                   /* a copy of the structure, not of the data */
    Quota q;                  /* for the memory below. dec_init sets no limit. */
    Mem loc;                  /* the templates of the block */
    Mem val;                  /* u64 */
    Mem tid;                  /* u32: template of each line */
    Mem row;                  /* u32: line number of each row, for R_LINK */
    Mem cls;                  /* u8: class of each column */
    Mem miss;                 /* u64: the values without a link */
    Mem table;                /* u64: a value table */
    Mem v6;                   /* 16 bytes for each IPv6 address and UUID */
    DayCache day;
} Dec;
extern const u8 stream_of[F_MAX];                  /* the stream with the values of each field type */
/* Columns of the same class can have an R_LINK relation. The fraction of a time is F_DEC. */
static inline u8 class_of(u8 ty) { return ty == F_IPV4 || ty == F_MAC || ty == F_IPV6 || ty == F_UUID ? ty : stream_of[ty]; }
static inline u32 addr_width(u8 ty) { return ty == F_IPV4 ? 4 : ty == F_MAC ? 6 : ty == F_IPV6 || ty == F_UUID ? 16 : 0; }
void dict_init(Dict *d, u32 max_tmpl, u32 max_dict);
void dict_free(Dict *d);
/* Gets the memory for the new entries in s. After this, dict_add does not move the data, so other threads
   can read the old entries. Returns 0 if it must move the data for this and move is 0. */
int dict_room(Dict *d, const Cur s[NSTREAM], int move);
void dec_init(Dec *d);
void dec_free(Dec *d);                             /* also without a limit. Another use needs dec_init. */
void dec_drop(Dec *d);                             /* frees the memory, but keeps the limit */
/* Return NULL, or the reason for the error. out needs raw + DEC_SLACK bytes. If cmp is not NULL,
   dec_log compares the text with cmp in small parts, and out does not get the full text. */
#define DEC_SLACK (TMPL_BYTES + TMPL_FIELDS * 64u + 64)
extern const char dict_large[];                    /* the message of dict_add for a dictionary above max_dict */
const char *dict_add(Dict *d, const Cur s[NSTREAM]);
const char *dec_log(Dec *d, const Cur s[NSTREAM], u32 lines, u32 raw, int no_nl, i64 first_time, u8 *out, const u8 *cmp);
/* Parts of dec_log, for part.c. dec_line writes one line without its '\n', and returns the end or NULL. */
const char *dec_fractions(Ctx *x, const Tset *ts, Local *loc, u64 nt, const u32 *tid, u32 lines);
const char *dec_sequence(Ctx *x, const Tset *ts, Local *loc, u64 nt, const u32 *tid, u32 lines);
u8 *dec_line(Dec *d, const Ctx *x, const Local *l, u32 row, u8 *o, const u8 *lim, const char **why);

/* ---- files ---- */
#define DICT_STREAMS (1u << S_TDEF | 1u << S_SLEN | 1u << S_SBYTES)
typedef struct {              /* the memory for one block, and the fields of its header */
    void *z;                  /* ZSTD_DCtx */
    Mem pay, arena, text;     /* dec.q is the limit for these also */
    Dec dec;
    int stop;                 /* there is not sufficient memory for this thread */
    Cur s[NSTREAM];
    u32 seq, raw, lines, ns, len, num, t0, s0; u8 type, no_nl; i64 first; u64 sum, paysum, limit;
} Job;
extern const u8 lgm_magic[8];
/* These return NULL, or the reason for the error. */
const char *file_header(const u8 h[FILE_HDR], u32 *maxb, u32 *maxt, u32 *maxd);
const char *block_header(const u8 h[BLOCK_HDR], u32 maxb, Job *j);
/* Finds the streams of the payload, and decompresses those in the mask. They can have most bytes. */
const char *streams(void *z, const u8 *pay, size_t n, u32 ns, u64 limit, u32 mask, u64 most, Quota *q, Mem *m, Cur s[NSTREAM]);
/* The parts of the memory limit for the dictionary and for one block. */
u32 dict_part(u64 mem);
u64 block_part(u64 mem);
typedef struct {
    u64 in, out, lines, raw_lines, blocks, plain_blocks, templates, strings, guided;
    u64 sraw[NSTREAM], sz[NSTREAM], dict_copy;
} Stats;
typedef struct {
    int level; u32 block; unsigned fast; u32 max_tmpl, max_dict;
    int threads;              /* the output is the same for each number */
    int verify;               /* debug: decode each LOG block and compare it with the source */
    u64 test_seed;            /* not 0: random permitted encodings, for the tests */
} EncOpt;
void enc_defaults(EncOpt *o);
/* Return 0, or -1 with a message in err. */
int lgm_compress(FILE *in, FILE *out, const EncOpt *o, Stats *st, char err[256]);
/* mem: the limit for the memory in bytes, 0 = no limit. If the blocks of all threads do not fit, it uses fewer threads.
   One block can use 7/16 of the limit. This does not change with the number of threads. */
#define MEM_DEFAULT ((u64)2048 << 20)             /* the dictionary part is then the format limit */
#define MEM_THREAD ((u64)256 << 20)               /* for each thread, if this is more: level 9 has blocks of 64 MB */
int lgm_decompress(FILE *in, FILE *out, int threads, u64 mem, Stats *st, char err[256]);   /* out NULL = test only */
/* Writes all blocks that are good. in must be a file on disk. It shows the damage on stderr if name is not
   NULL. Returns 1 if it did not get all the text. */
int lgm_recover(FILE *in, FILE *out, const char *name, u64 mem, Stats *st, char err[256]);

/* ---- a part of a block, for the search ----
 * It decodes only the values that the selected lines use. A row is the place of a line in its template: 0 is the
 * first line of the block with this template. */
typedef struct {
    u64 at;                   /* the place of its first value in Dec.val. The bits have the same places. */
    u32 tmpl, op, source;     /* source: for R_LINE and R_LINK, a column before this one */
    u32 rows, given, n;       /* given: rows without a link. n: values in the file, without those of E_SAME */
    u32 link, link_end, same, data, rank;   /* the places in the streams. E_INLINE: data in S_ILEN, and rank in S_IBYTES */
    u8 ty, e, hit, need;      /* hit, need: it has one of these bits, or more */
} Column;
typedef struct {
    const Job *j; Dec *d; void *z;
    Ctx x;
    Mem arena[8], cols, first, hits, need, sel, eq, counts;
    u32 counted[16], ncounted;                     /* the templates with a table in counts: refer to lines_to */
    u32 loaded, narena;       /* the streams that are decompressed */
    u32 nt, ncol, nrow; u64 nval;
    int wide, have_tid;       /* wide: line templates with more than one byte */
} Part;
const char *part_streams(Part *p, u32 mask);       /* decompresses these streams, if this is not done */
const char *part_open(Part *p);                    /* the templates and the columns. d->loc has nt + 1 templates. */
/* Finds the value in the address columns: sets hits. num: for IPv4 and MAC. */
const char *part_match(Part *p, u8 ty, const u8 *val, u64 num, int *hit);
const char *part_select(Part *p);                  /* gets the memory for sel, all bits 0: row0 + row */
/* Calls put for each value in the address streams. Links have no values, so it is not one call for each line. */
void part_addresses(Part *p, void (*put)(void *to, u8 ty, u64 hi, u64 lo), void *to);
int part_hits(Part *p, u32 tmpl);                  /* selects the rows of this template with hits. 0: there are none */
enum { P_STRINGS = 1, P_NUMBERS = 2 };
int part_wants(const Part *p, const Column *c, u8 what);   /* is this one of the columns for part_fields? */
const char *part_fields(Part *p, const u8 *what);  /* decodes the strings or numbers of each template, for all rows */
const char *part_times(Part *p);                   /* decodes the line times of the templates with selected rows */
const char *part_values(Part *p);                  /* decodes all values of the selected rows */
/* Gets the line numbers of n rows, from low to high. *line has a place for each row, but only these are set. */
const char *part_lines(Part *p, u32 tmpl, const u32 *rows, u32 n, const u32 **line);
static inline int bit(const void *b, u64 i) { return ((const u64 *)b)[i >> 6] >> (i & 63) & 1; }
static inline void set_bit(void *b, u64 i) { ((u64 *)b)[i >> 6] |= (u64)1 << (i & 63); }
static inline u64 next_bit(const void *b, u64 i, u64 end) {   /* the first bit from i, or end */
    const u64 *w = b;
    if (i >= end) return end;
    for (u64 k = i >> 6, m = w[k] >> (i & 63) << (i & 63);; m = w[k]) {
        if (m) { i = k * 64 + (unsigned)__builtin_ctzll(m); return i < end ? i : end; }
        if (++k * 64 >= end) return end;
    }
}

/* ---- the index: refer to index.c ---- */
extern const u8 lgi_magic[8];
enum { IX_EXAMINE = 1, IX_NO_ADDR = 2 };           /* flags of a block. IX_NO_ADDR: its addresses are not in the index */
enum { IX_TMPL, IX_STR, IX_INLINE, IX_PAGES, IX_SECTIONS };
typedef struct { u64 hi, lo; u32 type, block; } Addr;      /* IPv4 and MAC: only lo */
typedef struct {                                   /* the contents of one block. tmpl, str, slen: u32. addr: Addr */
    u8 flags; Buf tmpl, str, addr, slen, sbytes;
} Gather;
typedef struct IndexMaker IndexMaker;
IndexMaker *index_new(void);
void index_add(IndexMaker *m, const Gather *a);    /* the next block */
/* size: that of the .lgm file. heads: the checksum of its block headers. *bytes: the size of the index */
const char *index_write(IndexMaker *m, FILE *out, const Buf *sizes, u64 size, u64 heads, u32 ntmpl, u32 nstr, u64 *bytes);
void index_free(IndexMaker *m);
typedef struct {
    FILE *f; u64 most, size, heads, end, raw[IX_SECTIONS], z[IX_SECTIONS], sum[IX_SECTIONS], at[IX_SECTIONS];
    u32 blocks, ntmpl, nstr, ninl, pages; u8 *sec[IX_SECTIONS];
} Index;
const char *index_open(Index *x, FILE *f, u64 most);       /* most: the limit for each part in memory */
const char *index_section(Index *x, int i, Cur *c);
int index_list(Cur *c, u32 blocks, u8 *mark, u8 bits);     /* adds the bits for each block of a list. mark NULL: goes over it */
const char *index_find(Index *x, const Addr *a, u8 *mark, u8 bits);
void index_close(Index *x);                        /* does not close the file */

/* ---- search ---- */
typedef struct Term Term;
#define TERM_LEN 250
#define TERMS 16
/* An IPv4, IPv6, or MAC address, or a UUID. All other texts are words. Returns NULL if the text is empty, too long, or
   more than one line. */
Term *term_new(const char *text);
void term_free(Term *t);
typedef struct {
    u64 in, out, lines, found, blocks, hits;       /* found: lines that agree. hits: blocks with a full line that agrees */
    u64 skipped;                                   /* blocks that the index rejected */
    const char *note;                              /* why the search did not use the index, or NULL */
} FindStats;
enum { SHOW_LINES, SHOW_COUNT, SHOW_SUMMARY, SHOW_INDEX };   /* the count is in FindStats, and not in out */
/* Finds the lines that contain all n terms. out NULL: only count them. index: NULL, or the open index file.
   Returns 0, or -1 with a message in err. */
int lgm_search(FILE *in, FILE *out, Term *const *t, int n, int show, int threads, u64 mem, FILE *index, FindStats *f, char err[256]);
/* Makes the index. f->found is its size. share: the addresses of a block can use this part of its size, and its strings
   also. If they need more, they are not in the index. 0: no limit. */
#define INDEX_SHARE 8
int lgm_index(FILE *in, FILE *out, int threads, u64 mem, u32 share, FindStats *f, char err[256]);
#endif
