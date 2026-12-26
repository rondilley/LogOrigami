#!/usr/bin/env python3
"""Writes small files that are difficult for a lossless log compressor.

usage: edge_cases.py OUTDIR
Each run gives the same bytes. The random data uses a constant seed.
"""
import random
import sys
from datetime import datetime, timezone
from pathlib import Path

BLOCK = 16 * 1024 * 1024
TS = "2026-12-22T00:00:01-08:00 host "


def lines(items, end="\n"):
    return "".join(i + end for i in items).encode()


def size_text(n, digits=4, near=False, k=1024, i=""):
    """n bytes in the largest unit. digits: after the point, or 4 = three digits in total. near: not cut."""
    if n < k:
        return f"{n} B"
    u = 0
    while u < 4 and n // k ** (u + 1) >= k:
        u += 1
    if near:
        whole, rest, unit = n // k ** (u + 1), n % k ** (u + 1), k ** (u + 1)
    else:
        whole, rest, unit = n // k ** (u + 1), n // k ** u % k, k
    d = digits if digits < 4 else 2 if whole < 10 else 1 if whole < 100 else 0
    f = (whole * unit + rest) * 10 ** d + (unit // 2 if near else 0)
    f //= unit
    return (f"{f // 10 ** d}.{f % 10 ** d:0{d}d}" if d else str(f)) + f" {'KMGTP'[u]}{i}B"


def cases():
    rng = random.Random(20261225)

    # File shape
    yield "empty", b""
    yield "one_newline", b"\n"
    yield "only_newlines", b"\n" * 5000
    yield "one_byte", b"x"
    yield "no_final_newline", b"Dec 22 00:00:01 host app[1]: start\nDec 22 00:00:02 host app[1]: stop"
    yield "crlf", lines([f"Dec 22 00:00:{s:02d} host app[{s}]: ok" for s in range(60)], "\r\n")
    yield "mixed_line_ends", b"a 1\r\na 2\na 3\r\n\ra 4\n\r\n\n"
    yield "spaces_and_tabs", lines([" lead 1", "trail 1 ", "\ttab\t2\t", "two  spaces  3", " ", "\t"])

    # Bytes
    yield "nul_bytes", b"app 1\0 2\0\0 3\n\0\n\0\0\0\nend\0"
    yield "all_bytes", bytes(range(256)) * 16
    yield "high_bytes", "caf\u00e9 1 \u65e5\u672c 22\n".encode() + b"bad \xff\xfe 3 \xc3\n"
    yield "random_binary", rng.randbytes(300000)

    # Numbers
    big = [0, 1, 9, 10, 2**31, 2**32 - 1, 2**32, 2**63 - 1, 2**63, 2**64 - 1, 2**64, 2**64 + 1, 10**19, 10**20, 10**40]
    yield "integers", lines([f"n={v} -{v} +{v} {v}.{v}" for v in big])
    yield "leading_zeros", lines([f"id={v:0{w}d} x" for w in range(1, 23) for v in (0, 1, 7, 42)])
    yield "width_changes", lines([f"frac=0.{v:03d} n={v}" for v in range(1000)])
    yield "hex", lines(["0x0", "0x00", "0xdeadbeef", "0xDEADBEEF", "0xDeadBeef", "deadbeef", "dead01", "DEAD01",
                        "Dead01", "0x", "0xg1", "0x1g", "00ff", "ffffffffffffffff", "1ffffffffffffffff",
                        "1e5", "12345678", "1234567a", "a1", "0X1F"])

    # Addresses
    yield "ipv4", lines(["0.0.0.0", "255.255.255.255", "256.1.1.1", "1.2.3", "1.2.3.4.5", "01.2.3.4", "1.2.3.04",
                         "1.2.3.4x", "x1.2.3.4", "1.2.3.4:80", "1.2.3.4/24", "1..2.3", "1.2.3.", "1.2.3.4."])
    yield "ipv6", lines(["::", "::1", "1::", "fe80::1051:c539:a9d1:eb96", "FE80::1", "fe80:0:0:0:0:0:0:1",
                         "2001:db8:0:1:1:1:1:1", "2001:0db8::1", "1:2:3:4:5:6:7:8", "1:2:3:4:5:6:7:8:9", "1::2::3",
                         "::ffff:1.2.3.4", "fe80::1%eth0", "[::1]:80", "2001:db8::1:0:0:1", "2001:db8:0:0:1::1",
                         ":::", "12345::1", "1:2:3:4:5:6:7::"])
    yield "mac", lines(["00:30:18:cb:55:74", "00:30:18:CB:55:74", "00:30:18:cB:55:74", "00-30-18-cb-55-74",
                        "00:30:18-cb:55:74", "00:30:18:cb:55", "00:30:18:cb:55:74:00", "0:30:18:cb:55:74",
                        "0030.18cb.5574"])

    # Time and date
    yield "dates_syslog", lines([d + " host app: x" for d in (
        "Dec 31 23:59:59", "Jan  1 00:00:00", "Feb 28 23:59:59", "Feb 29 00:00:00", "Feb 30 00:00:00",
        "Jan 01 00:00:00", "Jan 1 00:00:00", "Jan  0 00:00:00", "Jan 32 00:00:00", "Jun 30 23:59:60",
        "Dec  9 24:00:00", "Dec  9 9:00:00", "dec  9 09:00:00", "DEC  9 09:00:00", "Dex  9 09:00:00",
        "Dec  9 09:00:00.1", "Dec  9 09:00:00.123456789", "Dec  9 09:00:00.1234567890", "Dec  9 09:00:0")])
    yield "dates_iso", lines([d + " host app: x" for d in (
        "2026-12-22T00:00:01-08:00", "2026-12-22T00:00:01Z", "2026-12-22T00:00:01z", "2026-12-22t00:00:01Z",
        "2026-12-22 00:00:01", "2026-12-22T00:00:01.5Z", "2026-12-22T00:00:01.000000-08:00",
        "2026-12-22T00:00:01,123", "2026-12-22T00:00:01+0530", "2026-12-22T00:00:01-00:00",
        "2026-12-22T00:00:01+00:00", "2026-12-22T00:00:01+14:60", "2026-12-22T00:00:01+99:99",
        "2026-13-01T00:00:00Z", "2026-02-29T00:00:00Z", "2024-02-29T00:00:00Z", "0000-01-01T00:00:00Z",
        "0001-01-01T00:00:00Z", "9999-12-31T23:59:59Z", "2026-12-22T00:00", "2026-12-22", "00:00:01")])
    yield "dates_web", lines(["[Sun Dec 04 04:47:44 2005] [error] x", "[Mon Dec 04 04:47:44 2005] wrong weekday",
                              "[Sun Dec  4 04:47:44 2005] x", '1.2.3.4 - - [04/Dec/2005:04:47:44 -0800] "GET /"',
                              '1.2.3.4 - - [31/Feb/2005:04:47:44 -0800] "GET /"'])
    yield "dates_dot", lines([f"[{d}] app.exe - host:80 open" for d in (
        "10.30 16:49:06", "02.29 00:00:00", "02.30 00:00:00", "12.31 23:59:59", "01.01 00:00:00", "13.01 10:00:00",
        "00.10 10:00:00", "10.00 10:00:00", "10.30 24:00:00", "10.30 16:49:60", "10.30 16:49:06.5", "10.30 16:49:06,123",
        "10.30 16:49:06.1234567890", "10.30 16:49:06x", "1.10.30 16:49:06", "10.30.16 16:49:06", "10.30  16:49:06",
        "10.30 16:49", "110.30 16:49:06")])
    yield "dates_dot_years", lines([f"{m:02d}.{d:02d} {h:02d}:00:01 tick" for m in (12, 1, 2, 6) for d in (1, 28, 29, 31) for h in (0, 23)])
    yield "seconds_1970", lines([f"{1145552216 + 7 * i} node-{i % 9} up {i}" for i in range(3000)])
    yield "seconds_1970_random", lines([f"node-{rng.randrange(9)} {rng.randrange(1003000000, 1146000000)} state" for _ in range(3000)])
    yield "seconds_1970_and_ids", lines([f"user {rng.choice((1234567890, 1999999999, 1000000001))} id {rng.randrange(10**9, 10**10)} n {i}"
                                         for i in range(3000)])
    yield "seconds_1970_limits", lines([f"{v} x{k}" for k in "abcdefgh" for v in (
        999999999, 1000000000, 1000000001, 2147483647, 2147483648, 4294967296, 9999999999, 10000000000)] * 40)
    yield "seconds_1970_and_clock", lines([f"{1145552216 + 60 * i} at 12:{i % 60:02d}:00 on 2006-04-20 until {1145552300 + 60 * i}.25"
                                           for i in range(500)] + ["12:00:00 only"] * 40)
    # Sizes that the decoder calculates from the number before them, and texts that look like such a size
    rnd = random.Random(9)
    counts = [rnd.randrange(1 << rnd.randrange(1, 64)) for _ in range(1500)]
    counts += [v + d for u in range(1, 7) for k in (1000, 1024) for v in (k ** u, 10 * k ** u, 100 * k ** u) for d in (-1, 0, 1)]
    counts += [0, 1, 999, 1023, 1024, 2 ** 64 - 1, 2820740, 21600955]
    for name, form in (("cut", {}), ("near", {"near": True}), ("1000", {"k": 1000}), ("kib_2", {"digits": 2, "near": True, "i": "i"}),
                       ("whole", {"digits": 0}), ("three", {"digits": 3, "k": 1000, "near": True})):
        yield f"sizes_{name}", lines([f"app-{n % 7}: sent {n} bytes ({size_text(n, **form)}), {n % 5} errors" for n in counts])
    rows = []
    for i, n in enumerate(counts):
        a, b = size_text(n), size_text(n, 1, True, 1000, "i")
        rows += [(f"{n} bytes ({a}) and ({b})", f"{n} bytes ({a}) of {n // 3} ({size_text(n // 3)})", f"no number ({a})", f"{n} [{a}]",
                  f"{n} ({a} )", f"{n} ({a}", f"{n} ({a[:-1]})", f"{n} ({a[:-1]}b)", f"{n} (0{a})", f"{n} ({a})({a})", f"n0{n} ({a})",
                  f"{n} ({a.replace('.', ',')})", f"{n} ({n + 1} B)", f"{n} (1.2.3.4 B) (1.2345 KB) (. KB) (7. KB) (5 QB)",
                  f"{n} user{n % 50} {i} ({a})", f"{1766361600 + i} ({size_text(1766361600 + i)}) x")[i % 16]]
    yield "sizes_mixed", lines(rows)
    yield "sizes_fixed", lines([f"limit 34151 bytes (33.3 KB), now {n} ({size_text(n)}), limit 34151 (33.3 KB)" for n in counts])
    yield "sizes_words", lines([f"disk {n} {w}{n % 3} ({size_text(n)}) free" for n in counts[:300] for w in ("byte", "octet", "b", "used", "x", "y", "z")])
    yield "sizes_words_2", lines([f"disk {n} {'abcdefghijklmnopqrstuvwxyz'[n % 26]}q ({size_text(n)}) free" for n in counts])
    yield "sizes_change", lines([f"{n} bytes ({size_text(n, i // 100 % 5, i // 300 % 2 == 1)})" for i, n in enumerate(counts)])

    # Times such as 2005-06-03-15.42.50.363779 and 201811-14:7:0:125, and texts that look like them
    yield "dates_minus", lines([f"R{i % 9} {d} ok" for i, d in enumerate((
        "2005-06-03-15.42.50.363779", "2005-06-03-15.42.50", "2005-06-03-24.42.50.1", "2005-06-03-15.60.50.1", "2005-02-30-15.42.50.1",
        "2005-06-03-15.42.50.1234567890", "2005-06-03-15.42.50,123", "2005-06-03-15.42.50.", "2005-06-03-15.42.50Z", "2005-06-03-15.42.50x",
        "2005-06-03-15:42:50", "2005-06-03-5.42.50", "2005-06-03-15.42", "2005-06-03-15.42.50.5-06", "0001-01-01-00.00.00", "9999-12-31-23.59.59.9"))] * 5)
    yield "dates_short", lines([f"{d}:{h}|x{i % 3}" for i, (d, h) in enumerate((d, h) for d in (
        "20171223", "201811", "2018111", "2018121", "2018112", "20181111", "2018229", "2016229", "20180101", "2018011", "2018101", "201801",
        "201813", "2018131", "20181331", "2018", "20189", "2018999", "18991231", "21001231", "19991231", "2018110", "123456", "201811234")
        for h in ("0-1:2:3:4",))] + [f"{d}-{h}|y" for d in ("20171223", "201811", "2018111", "2018121") for h in (
        "0:0:0:0", "23:59:59:999", "24:0:0:0", "1:60:0:0", "1:0:60:0", "1:2:3:1000", "01:2:3:4", "1:02:3:4", "1:2:03:4", "1:2:3:04", "1:2:3:00",
        "1:2:3", "1:2:3:4:5", "1:2:3:4x", "1:2:3:", "1:2:3:4.5", "111:2:3:4")] * 3)
    t0, rows = 1514038529606, []
    for i in range(9000):
        t0 += rnd.choice((0, 1, 3, 9, 200, 1500, 900000))
        d = datetime.fromtimestamp(t0 / 1000, timezone.utc)
        rows.append(f"{d.year}{d.month}{d.day}-{d.hour}:{d.minute}:{d.second}:{t0 % 1000}|{('Step', 'Ext', 'SDM')[rnd.randrange(3)]}|steps {i}")
    yield "dates_short_year", lines(rows)

    # Fractions of the line time: many forms, different digits in one block, lines without a time, time steps back
    def stamp(us, digits, form):
        d = datetime.fromtimestamp(us // 10**6, timezone.utc)
        f = f"{us % 10**6 * 1000:09d}"[:digits]
        return d.strftime(("%Y-%m-%d %H:%M:%S", "%Y-%m-%dT%H:%M:%S", "%b %d %H:%M:%S", "%Y-%m-%d-%H.%M.%S")[form]) + ("." + f if digits else "")
    for name, forms in (("us", [(6, 3)]), ("ms", [(3, 0)]), ("one", [(1, 1)]), ("ns", [(9, 1)]), ("mixed", [(3, 0), (6, 1), (9, 3), (0, 0), (1, 2), (5, 1), (3, 0)])):
        us, rows = 1766361600 * 10**6, []
        for i in range(6000):
            us += rnd.choice((0, 7, 150, 2000, 14000, 14500, 700000, -3000, 5000000))
            k = rnd.randrange(5)
            t = stamp(us, *forms[k % len(forms)])
            rows.append((f"{t} app: open {i}", f"{t} db: query {rnd.randrange(99)} ms at {stamp(us, 3, 0)}", f"{t} net: up", f"no time {i}",
                         f"{t} fs: until {stamp(us + 10**6, 6, 0)}")[k])
        yield f"fractions_{name}", lines(rows)
    yield "fractions_few", lines([f"{stamp(1766361600 * 10**6 + i * 777, 3, 0)} x" for i in range(63)])
    yield "fractions_random", lines([f"{stamp(1766361600 * 10**6 + rnd.randrange(10**9), 6, 1)} x{i % 40}y" for i in range(3000)])

    # A sequence number for the lines of all templates: up, down, large, with zeros at the start, with gaps, with other numbers
    for name, first, steps, text in (("up", 1000, (1, 1, 1, 2, 5), "{}"), ("down", 9000000, (-1, -1, -3, 1, 40), "{}"), ("zeros", 0, (1,), "{:06d}"),
                                     ("large", 2 ** 64 - 3000, (1, 2, 1), "{}"), ("same", 77, (0, 0, 0, 1), "{}")):
        n, rows = first, []
        for i in range(6000):
            n = max(0, n + rnd.choice(steps)) % 2 ** 64
            s = text.format(n)
            rows.append((f"{s} node-{i % 9} up", f"{s} disk {rnd.randrange(10 ** 6)} full", f"<{s}>: 2026-12-22 10:{i // 100:02d}:00 user u{i % 7} ref {s}",
                         f"no number, {rnd.randrange(50)} errors", f"{rnd.randrange(10 ** 9)} other {s}", f"{s} retry {n + 1 if n < 2 ** 63 else 5}",
                         f"rec {s} ({size_text(n)}) saved", "text only")[rnd.randrange(8)])
        yield f"sequence_{name}", lines(rows)
    yield "sequence_few", lines([f"{i + 500} {'abcdefg'[i % 7]}q" for i in range(70)])

    # UUIDs in the two cases, UUIDs that occur again in other templates, and texts that look like a UUID
    def uid():
        h = f"{rnd.getrandbits(128):032x}"
        return "-".join((h[:8], h[8:12], h[12:16], h[16:20], h[20:]))
    fixed, special = uid(), ["00000000-0000-0000-0000-000000000000", "ffffffff-ffff-ffff-ffff-ffffffffffff", "12345678-1234-1234-1234-123456789012",
                             "abcdefab-cdef-abcd-efab-cdefabcdefab", "20171223-1234-4234-8234-123456789012", "abcdefab-1234-1234-1234-123456789012"]
    open_ids, rows = [uid() for _ in range(4)], []
    for i in range(6000):
        if rnd.random() < 0.3:
            open_ids[rnd.randrange(4)] = uid()
        u = rnd.choice(open_ids)
        rows.append((f"[req-{u}] GET /v2/{u}/x", f"{u} open host {fixed}", f"id={{{u.upper()}}} n {i}", f"close {u}", f"{rnd.choice(special)} s",
                     f"a {uid()} b {u}")[rnd.randrange(6)])
    yield "uuids", lines(rows)
    rows = []
    for u in special + [uid() for _ in range(30)]:
        rows += [u, u.upper(), u[:-1], u + "0", u + "g", u + "-", u + "-1", "0" + u, "x-" + u, "1-" + u, u + ":" + u, u + "/" + u, u[:20] + u[20:].upper(),
                 u[:9].upper() + u[9:], u.replace("-", "_"), u.replace("-", ""), u[:8] + "-" + u[14:], u[:23], u[:24], u[:12] + "g" + u[13:], u + "." + u, u + " 2"]
    yield "uuids_limits", lines(rows)
    yield "uuids_words", lines([w for k in range(300) for w in (f"abcdefab-{k % 100 + 1000}-1234-1234-12345678901", f"abcdefab-{k % 100 + 1000}-1234-1234-123456789012",
                                                              f"abcdefab-{k} x", f"deadbeef-{k:04d}-dead-beef-{k:012x}")])

    # Quoted texts: web lines, and quotes in all places that can be a problem for the state machine
    agents = [f"Mozilla/5.0 (X{k}; rv:{k}.0) Gecko/{20100101 + k} Firefox/{k}.{k % 7}" for k in range(60)] + ["", "-", "curl/8.7.1", "2x", "7 \\\" z"]
    def web(i):
        path = "/".join(rnd.choice(["wp", "admin", "a.php", "x1", "007", ".env", "%22", "deadbeef", "img", "css", "q?a=1&b=2"]) for _ in range(rnd.randrange(1, 5)))
        return (f"10.0.{i % 7}.{rnd.randrange(256)} - - [10/Oct/2025:13:{i // 60 % 60:02d}:{i % 60:02d} -0700] \"GET /{path} HTTP/1.1\" "
                f"{rnd.choice([200, 302, 404])} {rnd.randrange(9999)} \"{rnd.choice(['', '-', 'http://h/' + path])}\" \"{rnd.choice(agents)}\"")
    rows = [web(i) for i in range(9000)]
    yield "quotes_web", lines(rows)
    odd = ['"', '""', '"""', '""""', '"a', 'a"', '"a"b', '"a""b"', '"1"', '"1', '"1 x) "y"', '"1 x)"', '"1x"', '"abc def', '\\"a b\\"', '"a\\"b" c', '"a\\', '"a\\\\"',
           '"\\', '"2025-01-02 03:04:05" x', '"Jan  2 03:04:05 h"', '"10.1.2.3"', '"::1"', '"fe80::1"', '"deadbeef12"', '"0x1f"', '"9 KB" (9 KB)', '" "', '5" x 6"',
           '"a":1,"b":"c d","e":[1,2],"f":{"g":"2025-01-02T03:04:05Z"}', '"\x00"', '"a\x00b" 1', '"\r"', "\"\u00e9 x\"", '"Mon Jan  2" "Tue"']
    yield "quotes_limits", lines([" ".join(rnd.choice(odd) for _ in range(rnd.randrange(1, 4))) if i % 3 else rows[i] for i in range(9000)])
    # The first part has no quotes, or a different type of quotes
    yield "quotes_change", lines([f"{i} plain line {i * 7}" for i in range(60000)] + rows + [f'k="{i % 5}" v="w{i % 3}" n={i}' for i in range(9000)])

    yield "time_goes_back", lines([f"2026-12-22T{h:02d}:{m:02d}:00-08:00 host app: tick"
                                   for h, m in ((9, 0), (8, 59), (23, 59), (0, 0), (12, 30))])
    yield "dst_change", lines(["2026-11-01T01:59:59-07:00 host app: x", "2026-11-01T01:00:00-08:00 host app: x",
                               "2026-03-08T01:59:59-08:00 host app: x", "2026-03-08T03:00:00-07:00 host app: x"])
    yield "year_rollover", lines([f"{d} host app[7]: x" for d in ("Dec 31 23:59:58", "Dec 31 23:59:59",
                                                                "Jan  1 00:00:00", "Feb 29 12:00:00",
                                                                "Dec 31 23:59:59", "Jan  1 00:00:00")])
    yield "date_differs_from_header", lines([
        f"{TS}date=2026-12-21 time=23:59:59 x=1", f"{TS}date=2026-12-22 time=00:00:01 x=2",
        f"{TS}date=1970-01-01 time=00:00:00 x=3", f"{TS}date=2026-12-32 time=25:00:00 x=4"])

    # Templates and strings
    yield "format_characters", lines([TS + s for s in ("%s %d %%", "%s 1", "\\n 2", "{} 3", "\x01\x02\x08 4", "$1 `5`")])
    yield "many_templates", lines([TS + "w" + "".join(rng.choices("abcdefghijklmnop", k=8)) + f" n={i}"
                                   for i in range(100000)])
    yield "many_strings", lines([TS + "msgid=" + "".join(rng.choices("0123456789abcdefghijklmnopqrstuvwxyz", k=20))
                                 for _ in range(100000)])
    yield "many_fields", lines([" ".join(str(i * k) for i in range(20000)) for k in (1, 2, 3)])
    yield "long_word", ("x1" * 200000 + "\n").encode() + lines(["y2" * 5000] * 3)
    yield "base64_words", lines([TS + "key=" + "".join(rng.choices(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", k=344)) + "==" for _ in range(200)])
    yield "same_line", lines([TS + "app[12]: the same line 7"] * 50000)

    # Block limits: one line longer than a block, and a line that ends at the limit
    yield "line_longer_than_block", b"a 1\n" + b"0123456789abcdef " * (BLOCK // 17 + 1000) + b"\nb 2\n"
    row = b"Dec 22 00:00:01 host app[12]: ok\n"
    yield "ends_at_block_limit", row * (BLOCK // len(row)) + b"z" * (BLOCK % len(row) - 1) + b"\n" + row * 3

    # Relations between columns: sessions with interleaved lines, a sum, line times in other units, fixed fields
    rnd = random.Random(3)
    rows, open_ids = [], []
    for i in range(6000):
        t = 1766361600 + i // 3
        ts = f"Dec 22 {i // 3 // 3600:02d}:{i // 3 // 60 % 60:02d}:{i // 3 % 60:02d} host "
        if len(open_ids) < 5 or rnd.random() < 0.5:
            s = (rnd.randrange(1 << 48), rnd.randrange(100000), f"10.{rnd.randrange(4)}.7.{rnd.randrange(250)}", "u7" + "".join(rnd.choices("ghijk", k=9)), rnd.randrange(1 << 48))
            open_ids.append(s)
            rows.append(ts + f"smtpd[77]: {s[0]:012x} open pid {s[1]} from {s[2]} user {s[3]} mac {':'.join(f'{s[4]:012x}'[k:k + 2] for k in range(0, 12, 2))}")
        else:
            s = open_ids.pop(rnd.randrange(len(open_ids)))
            rows.append(ts + f"smtpd[77]: {s[0]:012x} close pid {s[1]} from {s[2]} user {s[3]} mac {':'.join(f'{s[4]:012x}'[k:k + 2] for k in range(0, 12, 2))}")
        if i % 3 == 0:
            n = rnd.randrange(1 << 30)
            rows.append(ts + f"disk: used {n} limit {n + 4096} uptime {t - 1700000000} ms {t * 1000 + rnd.randrange(1000)} ns {t * 10**9 + 5}")
    yield "related_columns", lines(rows)
    yield "related_columns_small", lines(rows[:60])

    # IPv6 sessions: the same address is in lines with different templates.
    rnd = random.Random(6)
    rows, open_ids = [], []
    for i in range(6000):
        ts = f"2026-12-20T{i // 3600:02d}:{i // 60 % 60:02d}:{i % 60:02d}+00:00 gw "
        if len(open_ids) < 5 or (len(open_ids) < 20 and rnd.random() < 0.4):
            open_ids.append((f"2001:db8:{rnd.randrange(1, 9)}::{rnd.randrange(1, 65536):x}:{rnd.randrange(1, 65536):x}", rnd.randrange(1024, 65536)))
            rows.append(ts + f"sshd: accept from {open_ids[-1][0]} port {open_ids[-1][1]}")
        elif rnd.random() < 0.5:
            s = rnd.choice(open_ids)
            rows.append(ts + f"fw: pass src={s[0]} dst=2001:db8:ffff::{rnd.randrange(1, 4)} spt={s[1]} len={rnd.randrange(40, 1500)}")
        else:
            s = open_ids.pop(rnd.randrange(len(open_ids)))
            rows.append(ts + f"sshd: disconnect {s[0]} after {rnd.randrange(1, 9000)} s")
    yield "related_ipv6", lines(rows)

    # The same large numbers in lines with different templates, far from each other, and in the two directions.
    rnd = random.Random(7)
    rows, blocks = [], [rnd.getrandbits(63) for _ in range(3000)]
    for i in range(30000):
        b = blocks[min(2999, max(0, i // 10 + rnd.randrange(-400, 400)))]
        rows.append(("receiving block blk_%d from dn", "block blk_%d received ok", "map updated: blk_%d is added", "served blk_%d")[rnd.randrange(4)] % b)
    yield "far_links", lines(rows)

    # Lines at the limits of the lexer: each of these was an overflow of a buffer in the encoder (2026-12-26).
    yield "many_ipv6_fields", b"::1 " * 200000 + b"\n"
    yield "many_nul_bytes", b"start\n" + b"\0" * 12000000 + b"\nend 1\n"
    # Strings that become text make a template longer.
    word = lambda n: "".join(chr(97 + (n * 7919 + k * k) % 26) for k in range(240)) + "7"
    yield "long_fixed_strings", lines([" ".join(word(n) for n in range(4000)) + " zz" * 13000] * 40)
    # Millions of short words, and thousands of columns.
    yield "many_short_words", lines([" ".join(chr(97 + rnd.randrange(26)) for _ in range(300000)) for _ in range(8)])
    yield "many_columns", lines([chr(97 + i % 4) + "x " + " ".join(str(rnd.randrange(1000000, 9999999)) for _ in range(4000)) for i in range(140)])
    # Strings that had the same hash for each seed.
    base, rows = bytes(97 + rnd.randrange(26) for _ in range(255)) + b"7", []
    for m in range(8000):
        w = bytearray(base)
        for k in range(13):
            if m >> k & 1:
                for at in (7, 11, 15):
                    w[16 * k + at] ^= 0x80
        rows.append(b"a " + bytes(w))
    yield "same_hash", b"\n".join(rows) + b"\n"


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = Path(sys.argv[1])
    try:
        out.mkdir(parents=True, exist_ok=True)
        count = 0
        for name, data in cases():
            (out / f"{name}.log").write_bytes(data)
            count += 1
    except OSError as e:
        sys.exit(f"ERROR: cannot write the edge cases: {e}")
    print(f"{count} edge case files in {out}")


if __name__ == "__main__":
    main()
