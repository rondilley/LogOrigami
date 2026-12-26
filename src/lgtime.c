/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* Time and date text. Each test looks at the separators in their known positions first. */
#include "lgm.h"

static const char mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
static const char wday[] = "SunMonTueWedThuFriSat";

i64 day_number(int y, int m, int d) {
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

void day_civil(i64 z, int *y, int *m, int *d) {
    z += 719468;
    i64 era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400) + (*m <= 2);
}

static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static int month_len(int y, int m) {
    static const u8 l[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return l[m - 1] + (m == 2 && leap(y));
}
/* Two digits, or a value above 99. */
static inline unsigned two(const u8 *s) {
    unsigned a = s[0] - '0', b = s[1] - '0';
    return a > 9 || b > 9 ? 100 : a * 10 + b;
}
static int month(const u8 *s) {
    for (int i = 0; i < 12; i++)
        if (s[0] == mon[i * 3] && s[1] == mon[i * 3 + 1] && s[2] == mon[i * 3 + 2]) return i + 1;
    return 0;
}

/* hh:mm:ss without a test of the text after it. Returns 86400 if it is not a time. */
static inline u32 hms(const u8 *s) {
    if (s[2] != ':' || s[5] != ':') return 86400;
    unsigned h = two(s), m = two(s + 3), c = two(s + 6);
    return h > 23 || m > 59 || c > 59 ? 86400 : h * 3600 + m * 60 + c;
}

/* A fraction of 1 to 9 digits after '.', or 3 digits after ','. Returns its length with the separator. */
static u32 fraction(const u8 *s, TimeVal *t) {
    if ((*s != '.' && *s != ',') || !(cclass[s[1]] & C_DIGIT)) return 0;
    u32 v = 0, n = 0;
    while (cclass[s[1 + n]] & C_DIGIT) { if (n == 9) return 0; v = v * 10 + (cclass[s[1 + n]] & 15); n++; }
    if (*s == ',' && n != 3) return 0;
    t->f.digits = (u8)n; t->f.fsep = *s; t->frac = v;
    return n + 1;
}

/* +hh:mm (form 2) or +hhmm (form 3). Returns the length. */
static u32 zone(const u8 *s, TimeVal *t) {
    if (*s != '+' && *s != '-') return 0;
    unsigned c = s[3] == ':', h = two(s + 1), m = h > 99 ? 100 : two(s + 3 + c);
    if (h > 23 || m > 59 || (*s == '-' && !(h | m))) return 0;
    t->f.zone = (u8)(3 - c);
    t->f.zmin = (int)(h * 60 + m) * (*s == '-' ? -1 : 1);
    return 5 + c;
}
static inline int ends(const u8 *s) { return !(cclass[*s] & C_WORD) && *s != ':'; }

/* s starts with four digits and '-'. */
int time_iso(const u8 *s, TimeVal *t, int *date_only) {
    if (s[7] != '-') return 0;
    unsigned y1 = two(s), y2 = two(s + 2), m = two(s + 5), d = two(s + 8), y = y1 * 100 + y2;
    if (y1 > 99 || y2 > 99 || !y || m - 1 > 11 || !d || d > 31 || d > (unsigned)month_len((int)y, (int)m)) return 0;
    i64 day = day_number((int)y, (int)m, (int)d);
    memset(t, 0, sizeof *t);
    if (s[10] == 'T' || s[10] == ' ') {
        u32 c = hms(s + 11);
        if (c < 86400) {
            u32 n = 19 + fraction(s + 19, t);
            if (s[n] == 'Z') { t->f.zone = 1; n++; }
            else {
                u32 z = zone(s + n, t);
                if (z && !ends(s + n + z)) { t->f.zone = 0; t->f.zmin = 0; z = 0; }
                n += z;
            }
            if (ends(s + n)) {
                t->f.layout = s[10] == 'T' ? 2 : 3;
                t->secs = day * 86400 + c; t->len = n; *date_only = 0;
                return 1;
            }
        }
    }
    if (s[10] == '-' && s[13] == '.' && s[16] == '.') {    /* YYYY-MM-DD-hh.mm.ss */
        unsigned h = two(s + 11), mi = two(s + 14), c = two(s + 17);
        u32 n = h < 24 && mi < 60 && c < 60 ? 19 + fraction(s + 19, t) : 0;
        if (n && ends(s + n)) {
            t->f.layout = 8; t->secs = day * 86400 + h * 3600 + mi * 60 + c; t->len = n; *date_only = 0;
            return 1;
        }
        memset(t, 0, sizeof *t);
    }
    if (cclass[s[10]] & C_WORD) return 0;
    t->secs = day; t->len = 10; *date_only = 1;
    return 1;
}

/* The time with this month, day, and second of the day that is nearest to near. Returns 0 if there is none. */
static int nearest_year(int m, int d, u32 c, i64 near, i64 *secs) {
    int y, ym, yd, have = 0;
    i64 best = 0;
    day_civil((near - (near % 86400 + 86400) % 86400) / 86400, &y, &ym, &yd);
    for (int k = 0; k <= 8 && !(have && k > 1); k++)      /* the nearest leap year is at most 8 years away */
        for (int g = -1; g <= 1; g += 2) {
            int yy = y + g * k;
            if (yy < 1 || yy > 9999 || d > month_len(yy, m)) continue;
            i64 v = day_number(yy, m, d) * 86400 + c, a = v > near ? v - near : near - v;
            if (!have || a < (best > near ? best - near : near - best)) { best = v; have = 1; }
        }
    *secs = best;
    return have;
}

/* Mmm dd hh:mm:ss. near is the time of the line before: it selects the year. */
int time_month(const u8 *s, i64 near, TimeVal *t) {
    if (s[3] != ' ' || s[6] != ' ' || s[9] != ':' || s[12] != ':') return 0;
    /* The usual line has the same date as the line before: no calendar arithmetic is necessary. */
    static _Thread_local struct { u8 text[8]; i64 day; } same = { .day = INT64_MIN };
    if (!memcmp(s, same.text, 7) && near / 86400 == same.day && near >= 0) {
        u32 sec = hms(s + 7);
        memset(t, 0, sizeof *t);
        u32 l = 15 + fraction(s + 15, t);
        if (sec == 86400 || !ends(s + l)) return 0;
        t->f.layout = 1; t->secs = same.day * 86400 + sec; t->len = l;
        return 1;
    }
    int m = month(s), d = s[4] == ' ' ? (s[5] >= '1' && s[5] <= '9' ? s[5] - '0' : 0) : s[4] != '0' ? (int)two(s + 4) : 0;
    u32 c = hms(s + 7);
    if (!m || !d || d > month_len(2024, m) || c == 86400) return 0;
    memset(t, 0, sizeof *t);
    u32 n = 15 + fraction(s + 15, t);
    if (!ends(s + n)) return 0;
    i64 best;
    if (!nearest_year(m, d, c, near, &best)) return 0;
    t->f.layout = 1; t->secs = best; t->len = n;
    if (best >= 0) { memcpy(same.text, s, 7); same.day = best / 86400; }
    return 1;
}

/* MM.DD hh:mm:ss. near selects the year, as in time_month. */
int time_dot(const u8 *s, i64 near, TimeVal *t) {
    if (s[2] != '.' || s[5] != ' ' || s[8] != ':' || s[11] != ':') return 0;
    unsigned m = two(s), d = two(s + 3);
    u32 c = hms(s + 6);
    if (m - 1 > 11 || !d || d > (unsigned)month_len(2024, (int)m) || c == 86400) return 0;
    memset(t, 0, sizeof *t);
    u32 n = 14 + fraction(s + 14, t);
    if (!ends(s + n) || !nearest_year((int)m, (int)d, c, near, &t->secs)) return 0;
    t->f.layout = 6; t->len = n;
    return 1;
}

/* A number with a maximum of max digits and no zeros at the start. Returns its end, or NULL. */
static const u8 *short_number(const u8 *s, u32 max, u32 *v) {
    u32 n = 0; *v = 0;
    for (; cclass[s[n]] & C_DIGIT; n++) { if (n == max || (n && !*v)) return NULL; *v = *v * 10 + (cclass[s[n]] & 15); }
    return n ? s + n : NULL;
}
/* YYYYMD-h:m:s:mmm, without zeros at the start. 2018111 has two meanings: near selects one.
   q: the '-' after the date, a number of n digits (6 to 8) with the value date. */
int time_short(const u8 *q, u32 n, u32 date, i64 near, TimeVal *t) {
    static const u32 ten[] = { 1, 10, 100, 1000, 10000 };
    u32 v[4]; const u8 *s = q;
    for (int i = 0; i < 4; i++) if (*q++ != ":-"[!i] || !(q = short_number(q, 2 + (i == 3), v + i))) return 0;
    const u32 y = date / ten[n - 4], md = date % ten[n - 4];
    if (v[0] > 23 || v[1] > 59 || v[2] > 59 || !ends(q) || y < 1900 || y > 2099) return 0;
    int have = 0;
    for (u32 k = 1; k <= 2; k++) {                         /* k: digits of the month */
        const u32 l = n - 4 - k;                           /* digits of the day */
        if (n - 4 <= k || l > 2) continue;
        const u32 m = md / ten[l], d = md % ten[l];
        if (m < ten[k - 1] || d < ten[l - 1] || m > 12 || d > (u32)month_len((int)y, (int)m)) continue;
        i64 z = day_number((int)y, (int)m, (int)d) * 86400 + v[0] * 3600 + v[1] * 60 + v[2];
        if (have && (z > near ? z - near : near - z) >= (t->secs > near ? t->secs - near : near - t->secs)) continue;
        memset(t, 0, sizeof *t);
        t->secs = z; have = 1;
    }
    if (!have) return 0;
    t->f.layout = T_SHORT; t->f.digits = 3; t->f.fsep = ':'; t->frac = v[3]; t->len = n + (u32)(q - s);
    return 1;
}

/* Www Mmm dd hh:mm:ss YYYY */
int time_weekday(const u8 *s, TimeVal *t) {
    if (s[3] != ' ' || s[7] != ' ' || s[10] != ' ' || s[19] != ' ' || s[13] != ':' || s[16] != ':') return 0;
    unsigned d = two(s + 8), y1 = two(s + 20), y2 = two(s + 22), y = y1 * 100 + y2;
    int m = month(s + 4);
    u32 c = hms(s + 11);
    if (!m || !d || y1 > 99 || y2 > 99 || !y || d > (unsigned)month_len((int)y, m) || c == 86400 || !ends(s + 24)) return 0;
    i64 day = day_number((int)y, m, (int)d);
    if (memcmp(s, wday + ((day + 4) % 7 + 7) % 7 * 3, 3)) return 0;
    memset(t, 0, sizeof *t);
    t->f.layout = 4; t->secs = day * 86400 + c; t->len = 24;
    return 1;
}

/* dd/Mmm/YYYY:hh:mm:ss, with an optional " +hhmm" */
int time_clf(const u8 *s, TimeVal *t) {
    if (s[2] != '/' || s[6] != '/' || s[11] != ':' || s[14] != ':' || s[17] != ':') return 0;
    unsigned d = two(s), y1 = two(s + 7), y2 = two(s + 9), y = y1 * 100 + y2;
    int m = month(s + 3);
    u32 c = hms(s + 12);
    if (!m || !d || y1 > 99 || y2 > 99 || !y || d > (unsigned)month_len((int)y, m) || c == 86400 || !ends(s + 20)) return 0;
    memset(t, 0, sizeof *t);
    u32 n = 20;
    if (s[20] == ' ' && zone(s + 21, t) == 5 && ends(s + 26)) { t->f.zone = 4; n = 26; }
    else { t->f.zone = 0; t->f.zmin = 0; }
    t->f.layout = 5; t->secs = day_number((int)y, m, (int)d) * 86400 + c; t->len = n;
    return 1;
}

int time_clock(const u8 *s, u32 *secs) {
    *secs = hms(s);
    return *secs < 86400 && ends(s + 8);
}

/* ---- text ---- */
static inline void day_set(DayCache *c, i64 day) {
    if (likely(c->day == day)) return;
    c->day = day; day_civil(day, &c->y, &c->m, &c->d);
    decw_render(c->iso, (u64)c->y, 4); c->iso[4] = '-';
    decw_render(c->iso + 5, (u64)c->m, 2); c->iso[7] = '-';
    decw_render(c->iso + 8, (u64)c->d, 2);
}
u8 *clock_render(u8 *o, u32 s) {
    decw_render(o, s / 3600, 2); o[2] = ':';
    decw_render(o + 3, s / 60 % 60, 2); o[5] = ':';
    return decw_render(o + 6, s % 60, 2);
}
u8 *date_render(u8 *o, i64 day, DayCache *c) {
    day_set(c, day);
    memcpy(o, c->iso, 10);
    return o + 10;
}
u8 *time_render(u8 *o, const TimeFmt *f, i64 secs, u32 frac, DayCache *c) {
    i64 day = secs / 86400, sod = secs % 86400;
    if (sod < 0) { sod += 86400; day--; }
    day_set(c, day);
    const char *mn = mon + c->m * 3 - 3;
    switch (f->layout) {
    case 1:
        memcpy(o, mn, 3); o[3] = ' ';
        decw_render(o + 4, (u64)c->d, 2); if (c->d < 10) o[4] = ' ';
        o[6] = ' '; o = clock_render(o + 7, (u32)sod);
        break;
    case 2: case 3:
        o = date_render(o, day, c); *o++ = f->layout == 2 ? 'T' : ' ';
        o = clock_render(o, (u32)sod);
        break;
    case 4:
        memcpy(o, wday + ((day + 4) % 7 + 7) % 7 * 3, 3); o[3] = ' ';
        memcpy(o + 4, mn, 3); o[7] = ' ';
        decw_render(o + 8, (u64)c->d, 2); o[10] = ' ';
        clock_render(o + 11, (u32)sod); o[19] = ' ';
        return decw_render(o + 20, (u64)c->y, 4);
    case 6:
        decw_render(o, (u64)c->m, 2); o[2] = '.';
        decw_render(o + 3, (u64)c->d, 2); o[5] = ' ';
        o = clock_render(o + 6, (u32)sod);
        break;
    case 8:
        o = date_render(o, day, c); *o = '-';
        clock_render(o + 1, (u32)sod); o[3] = o[6] = '.';
        o += 9;
        break;
    case T_SHORT:
        o = decw_render(o, (u64)c->y, 4);
        o = dec_render(o, (u64)c->m); o = dec_render(o, (u64)c->d); *o++ = '-';
        o = dec_render(o, (u64)sod / 3600); *o++ = ':';
        o = dec_render(o, (u64)sod / 60 % 60); *o++ = ':';
        o = dec_render(o, (u64)sod % 60); *o++ = ':';
        return dec_render(o, frac);
    case T_EPOCH: return dec_render(o, (u64)secs);         /* the caller did the range test */
    default:
        decw_render(o, (u64)c->d, 2); o[2] = '/';
        memcpy(o + 3, mn, 3); o[6] = '/';
        decw_render(o + 7, (u64)c->y, 4); o[11] = ':';
        o = clock_render(o + 12, (u32)sod);
    }
    if (f->digits) { *o++ = f->fsep; o = decw_render(o, frac, f->digits); }
    if (f->zone == 1) *o++ = 'Z';
    else if (f->zone) {
        unsigned z = (unsigned)(f->zmin < 0 ? -f->zmin : f->zmin);
        if (f->zone == 4) *o++ = ' ';
        *o++ = f->zmin < 0 ? '-' : '+';
        o = decw_render(o, z / 60, 2);
        if (f->zone == 2) *o++ = ':';
        o = decw_render(o, z % 60, 2);
    }
    return o;
}
