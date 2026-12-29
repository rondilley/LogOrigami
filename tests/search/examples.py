#!/usr/bin/env python3
"""Tests of "logami --search" against the reference program.

usage: examples.py LOGAMI                    the examples, and logs with random addresses
       examples.py LOGAMI FILE.log ...       addresses and texts from these files, and terms near them

The log can have an example many times with different numbers, so that logami makes columns, or only one time.
"""
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

import reference as ref

HERE = os.path.dirname(os.path.abspath(__file__))
WORKERS = 8
MAC, UUID = ref.find_form(ref.MAC), ref.find_form(ref.UUID)


def expected(terms, lines):
    """The lines for each term. It examines each line one time for each kind of address. A tuple: all its terms."""
    one = sorted({x for t in terms for x in (t if isinstance(t, tuple) else (t,))})
    has = dict(zip(one, numbers(one, lines)))
    out = []
    for t in terms:
        n = has[t] if isinstance(t, str) else set.intersection(*[set(has[x]) for x in t])
        out.append(b''.join(lines[i] + b'\n' for i in sorted(n)))
    return out


def numbers(terms, lines):
    """The line numbers for each term."""
    kinds = [ref.find_ipv4, ref.find_ipv6, MAC, UUID]
    want = [{} for _ in kinds]
    key = []
    for t in terms:
        value, find = ref.compile_term(t)
        if type_of(t) == 'text':
            key.append((None, [i for i, x in enumerate(lines) if find(x)]))
            continue
        k = 0 if find is ref.find_ipv4 else 1 if find is ref.find_ipv6 else 2 if len(value) == 6 else 3
        want[k][value] = []
        key.append((k, value))
    for w, find in zip(want, kinds):
        for i, x in enumerate(lines) if w else []:
            for value in {v for v in find(x) if v in w}:
                w[value].append(i)
    return [v if k is None else want[k][v] for k, v in key]


def type_of(term):
    value, find = ref.compile_term(term)
    return 'text' if value == term.encode() else find


def run(logami, term, name, *more):
    terms = term if isinstance(term, tuple) else (term,)
    return subprocess.run([logami, '-T%d' % (1 + len(term) % 8), *more] + [x for t in terms for x in ('--search', t)] + [name], capture_output=True)


FIELD = {b'DEC': rb'[0-9]+', b'HEX': rb'[0-9A-Fa-f]+', b'IPV4': ref.V4}


def numbers_good(logami, term, name, want):
    """--count and --summary: the numbers must agree with the lines, and each template with a sufficient number of lines."""
    lines = want.split(b'\n')[:-1]
    r = run(logami, term, name, '--count', '--no-index')
    if r.stdout.split() != [b'%d' % len(lines)] or r.returncode != (not lines):
        return 'count %r' % r.stdout
    r = run(logami, term, name, '--summary')
    rows = r.stdout.split(b'\n')[1:-1]
    if sum(int(x[:10]) for x in rows) != len(lines) or r.returncode != (not lines) or r.stderr:
        return 'summary %r' % r.stdout[:500]
    at = r.stdout.split(b'\n')[0].find(b'template')
    for row in rows[:5] if len(lines) < 5000 else []:
        if row[at:] != b'(no template)':
            parts = re.split(rb'<(DEC|HEX|IPV4|IPV6|MAC|STR|TIME|DATE|CLOCK|SIZE|UUID)>', row[at:])
            form = re.compile(b''.join(FIELD.get(x, b'.+') if i % 2 else re.escape(x) for i, x in enumerate(parts)), re.S)
            if len(parts) < 12 and sum(1 for x in lines if form.fullmatch(x)) < int(row[:10]):
                return 'template %r' % row
    return None


def search(logami, term, name):
    r = run(logami, term, name)
    if r.returncode == 2 or r.stderr:
        return b'ERROR ' + r.stderr
    if r.returncode != (0 if r.stdout else 1):
        return b'bad exit status %d' % r.returncode
    return r.stdout


def one_job(a):
    """job: (name, texts, terms, options)."""
    logami, z, (name, text, terms, opt) = a
    with open(z, 'wb') as f:
        f.write(b''.join(subprocess.run([logami] + opt, input=t, capture_output=True, check=True).stdout for t in text))
    if len(text) == 1:                                     # the searches for the lines use the index
        subprocess.run([logami, '--index', z], check=True)
    full = b''.join(text)
    lines = full[:-1].split(b'\n') if full[-1:] == b'\n' else full.split(b'\n') if full else []
    bad = 0
    for t, want in zip(terms, expected(terms, lines)):
        got = search(logami, t, z)
        wrong = numbers_good(logami, t, z, want) if want == got and len(want) % 3 == 0 else None
        if wrong:
            bad += 1
            print('FAILED: %s %s %s: %s' % (name, opt, t, wrong), flush=True)
        if want != got:
            bad += 1
            a, b = set(want.split(b'\n')), set(got.split(b'\n'))
            print('FAILED: %s %s %s: missing %r, not correct %r' % (name, opt, t, sorted(a - b)[:2], sorted(b - a)[:2]), flush=True)
    os.unlink(z)
    if len(text) == 1:
        os.unlink(z + '.lgi')
    return len(terms), bad


def compare(logami, jobs, tmp):
    """Returns the number of searches and the number of errors."""
    with ProcessPoolExecutor(WORKERS) as p:                # the reference is slow, and the jobs are independent
        r = list(p.map(one_job, [(logami, os.path.join(tmp, '%d.lgm' % k), j) for k, j in enumerate(jobs)]))
    return sum(x[0] for x in r), sum(x[1] for x in r)


def forms4(r, a):
    b = a.split('.')
    return r.choice([a, a, a, a, '.'.join(x.zfill(3) for x in b), 'ip' + a, a + '.443', '7.' + a, '::ffff:' + a, a + ':80', '"' + a + '"', a + '0'])


def forms6(r, a):
    b = ref.ipv6(a.encode())
    full = [b[i:i + 2].hex() for i in range(0, 16, 2)]
    return r.choice([a, a, a, a, ':'.join(full), ':'.join(full).upper(), a.upper(), ':'.join(x.lstrip('0') or '0' for x in full),
                     '[%s]:443' % a, a + ':', a + '/64', a + '%eth0', 'x' + a, a + ':1', '1:' + a, 'peer:' + a])


def forms_mac(r, a):
    h = a.replace(':', '')
    return r.choice([a, a, a, a.upper(), a.replace(':', '-'), '%s.%s.%s' % (h[:4], h[4:8], h[8:]), 'ff:ff:ff:ff:ff:ff:%s:08:00' % a, h, a + ':0', a + '0'])


def random_texts(r, lines, n):
    """Words, numbers, and parts of lines, some with a small change."""
    out = []
    for _ in range(4 * n):
        x = r.choice(lines).decode('utf-8', 'replace') if lines else ''
        w = re.findall(r'[0-9A-Za-z]+|[^0-9A-Za-z]', x)
        if not w:
            continue
        k = r.randrange(len(w))
        t = ''.join(w[k:k + r.choice([1, 1, 1, 2, 3, 4, 5, 8])])
        if r.random() < 0.15:
            t = r.choice([t[1:], t[:-1], t + '0', '0' + t, t.upper(), t.lower(), t + ' '])
        if t and len(t.encode()) <= 200 and '\ufffd' not in t and '\0' not in t and type_of(t) == 'text':
            out.append(t)
    return sorted(set(out[:n]))


def pairs(r, terms, n):
    return [tuple(r.choice(terms) for _ in range(r.choice([2, 2, 2, 3, 4]))) for _ in range(n)] if terms else []


def random_log(seed):
    r = random.Random(seed)
    v4 = ['%d.%d.%d.%d' % tuple(r.choice([0, 1, 10, 25, 100, r.randrange(256)]) for _ in range(4)) for _ in range(6)]
    v6 = ['2001:db8::1', '::1', 'fe80::1:2', '2001:db8:0:1::10', '1:2:3:4:5:6:7:8', '::', '::ffff:a00:1', 'fe80::']
    mac = [':'.join('%02x' % r.choice([0, 1, 0x1a, 0xff, r.randrange(256)]) for _ in range(6)) for _ in range(4)]
    uuid = ['%08x-%04x-%04x-%04x-%012x' % tuple(r.getrandbits(n) for n in (32, 16, 16, 16, 48)) for _ in range(3)]
    def text():
        return r.choice([
            lambda: str(r.randrange(300)), lambda: r.choice(['open', 'close', 'a-1', 'x.10', 'v1.2', '10.', 'node-1', '1.2.3']),
            lambda: forms4(r, r.choice(v4)), lambda: forms4(r, r.choice(v4)), lambda: forms6(r, r.choice(v6)), lambda: forms_mac(r, r.choice(mac)),
            lambda: r.choice(uuid), lambda: r.choice(uuid).upper(), lambda: '%02d:%02d:%02d' % (r.randrange(24), r.randrange(60), r.randrange(60)),
            lambda: '%x' % r.getrandbits(r.choice([8, 16, 32])), lambda: '"GET /%s HTTP/1.1"' % forms4(r, r.choice(v4)), lambda: 'word%d' % r.randrange(9999),
            lambda: '.'.join(str(r.randrange(12)) for _ in range(r.randrange(2, 7))), lambda: ':'.join('%x' % r.randrange(12) for _ in range(r.randrange(2, 10)))])
    lines = []
    for _ in range(r.randrange(1, 14)):                    # each shape gives one or more templates
        parts = [(r.choice([' ', ' ', '=', ':', '.', ', ', '/', '', '-', '(', '_']), text(), r.random() < 0.3) for _ in range(r.randrange(1, 6))]
        makers = [(sep, (lambda s=f(): s) if fixed else f) for sep, f, fixed in parts]
        head = r.choice(['', 'Dec 12 10:00:%02d h app: ', '2026-12-01T10:00:%02d.123Z x ', 'src', '10.', '::'])
        for i in range(r.choice([1, 2, 30, 400])):
            h = head % (i % 60) if '%' in head else head
            lines.append(h + ''.join(sep + f() for sep, f in makers))
    r.shuffle(lines)
    out = '\n'.join(lines).encode()
    if r.random() < 0.8:
        out += b'\n'
    texts = [out]
    if r.random() < 0.3:                                   # two files end to end. A line can go from one to the other
        k = r.randrange(len(out) + 1)
        texts = [out[:k], out[k:]]
    terms = v4 + v6 + mac + uuid[:2] + ['0.0.0.0', '1.2.3.4', '10.0.0.1']
    terms += random_texts(r, [x.encode() for x in lines], 12) + ['open', '1.2', '0']
    terms += pairs(r, terms, 8)
    return 'random %d' % seed, texts, terms, r.choice([['-1'], ['-3'], ['-9']])


def main():
    logami, files = os.path.abspath(sys.argv[1]), sys.argv[2:]
    jobs = []
    r = random.Random(1)
    if files:
        found = re.compile(rb'(?:\d{1,3}\.){3}\d{1,3}|(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}|[0-9A-Fa-f]{0,4}(?::[0-9A-Fa-f]{0,4}){2,7}|[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}')
        for name in files:
            with open(name, 'rb') as f:
                text = f.read()
            all_ = sorted({m.decode() for m in found.findall(text)})
            terms = []
            for t in r.sample(all_, min(len(all_), 200)):
                try:
                    if type_of(t) != 'text':
                        terms.append(t)
                except (SystemExit, ValueError):
                    pass
            kinds = {}
            for t in terms:
                kinds.setdefault(len(ref.compile_term(t)[0]), []).append(t)
            terms = [t for k in kinds.values() for t in k[:12]]
            terms += ['203.0.113.77', '2001:db8::77', '::1', '02:00:5e:10:00:77']
            terms += random_texts(r, text.split(b'\n')[:-1], 40)
            terms += pairs(r, terms, 12)
            jobs += [(name, [text], terms, ['-3']), (name, [text], terms[::3], ['-9'])]
    else:
        rows = [x.rstrip(b'\n').split(b'\t', 2) for x in open(os.path.join(HERE, 'examples.txt'), 'rb') if x[:1] not in b'#\n']
        terms = sorted({x[1].decode() for x in rows})
        one = [x[2] for x in rows]
        many = [x if i % 2 else b'n %d ' % i + x + b' %d' % (i * 7919 % 1000) for i in range(300) for x in one]
        for opt in ['-1'], ['-3'], ['-9']:
            jobs += [('examples', [b'\n'.join(one) + b'\n'], terms, opt), ('examples, many times', [b'\n'.join(many)], terms, opt)]
        few = r.sample(many, 300)
        words = random_texts(r, one, 120)
        jobs += [('texts', [b'\n'.join(few)], words[i::4] + pairs(r, words + terms, 20), ['-3']) for i in range(4)]
        # a line of two blocks and more, with the address at the end of a block
        for k in range(4):
            fill = b'z ' * ((16 << 20) // 2 - 3 - k)
            jobs.append(('long line', [b'first 10.1.2.3\n' + fill + b' 10.1.2.3 ' + fill + b'\nlast 10.1.2.3 x\n'], ['10.1.2.3', '10.1.2.4', 'last', 'z 10', ('z', '10.1.2.3')], ['-1']))
        jobs += [('empty', [b''], ['10.1.2.3'], []), ('no end', [b'a 10.1.2.3'], ['10.1.2.3', 'a', 'a 10', '3', ('a', '10.1.2.3'), ('a', 'b')], [])]
        jobs += [random_log(s) for s in range(int(os.environ.get('LOGS', '300')))]
    with tempfile.TemporaryDirectory() as tmp:
        n, bad = compare(logami, jobs, tmp)
    print('%d of %d searches are correct' % (n - bad, n))
    return bad > 0


if __name__ == '__main__':
    sys.exit(main())
