#!/usr/bin/env python3
"""Reference for "logami --search": writes the lines of the source text that contain all terms.

It shares no code with logami and reads only the source text, so it can be slow. The match rule is here, and
examples.txt has examples of it. A search in a .lgm file must give the same lines.

usage: reference.py [--search TERM ...] TERM [FILE ...]      write the lines that agree
       reference.py --examples FILE      do a test of the rule: FILE has "yes|no TAB term TAB line"

The rule. An address agrees by its value: the letter case and zeros at the start are not important.
  all    There is no letter or digit (ASCII) directly before or after the address.
  IPv4   No digit and '.' directly before it. A fifth number can follow: tcpdump writes a port in this way.
  IPv6   Not a part of a longer row of groups: before it, no "::", and no ':' after a hex word of 1 to 4 digits.
         After it, no ':' with a ':' or a hex digit. The last two groups can be an IPv4 address. A port can then follow.
  MAC    00:11:22:33:44:55, 00-11-22-33-44-55, or 0011.2233.4455. It can be a part of a longer row, as in "MAC=" of iptables.
  UUID   8, 4, 4, 4, and 12 hex digits.
All other terms are texts: a word, a number, or more than one word. A text agrees by its bytes, so the letter case and zeros
at the start are important. If it starts with a letter or digit (ASCII), there is no letter or digit directly before it. If it
ends with one, there is none directly after it. Thus 22 is in "port 22" and in "10.22.1.1", but not in "220" or "ssh22".
"""
import re
import sys

AN = rb'[0-9A-Za-z]'
V4 = rb'\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}'


def ipv4(s):
    b = [int(x) for x in s.split(b'.')]
    return bytes(b) if max(b) < 256 else None


def groups(s):
    """The bytes of a row of groups, or None."""
    out = b''
    parts = s.split(b':') if s else []
    for i, g in enumerate(parts):
        if i == len(parts) - 1 and re.fullmatch(V4, g):
            a = ipv4(g)
            if a is None:
                return None
            out += a
        elif re.fullmatch(rb'[0-9A-Fa-f]{1,4}', g):
            out += int(g, 16).to_bytes(2, 'big')
        else:
            return None
    return out


def ipv6(s):
    if s.count(b'::') > 1 or b':::' in s:
        return None
    if b'::' in s:
        a, b = s.split(b'::')
        if b'.' in a:
            return None
        a, b = groups(a), groups(b)
        if a is None or b is None or len(a) + len(b) > 14:
            return None
        return a + bytes(16 - len(a) - len(b)) + b
    a = groups(s)
    return a if a is not None and len(a) == 16 else None


def hexes(s):
    return bytes.fromhex(re.sub(rb'[^0-9A-Fa-f]', b'', s).decode())


MAC = rb'(?:%s)' % b'|'.join([rb'[0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5}', rb'[0-9A-Fa-f]{2}(?:-[0-9A-Fa-f]{2}){5}',
                              rb'[0-9A-Fa-f]{4}(?:\.[0-9A-Fa-f]{4}){2}'])
UUID = rb'[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}'


def find_ipv4(line):
    # The lookahead makes no match text, so candidates can overlap.
    for m in re.finditer(rb'(?<!%s)(?<!\d\.)(?=(%s)(?!%s))' % (AN, V4, AN), line):
        yield ipv4(m[1])


def find_ipv6(line):
    for m in re.finditer(rb'(?<!%s)(?=((?:[0-9A-Fa-f]{1,4}|:):[0-9A-Fa-f:.]*))' % AN, line):
        at, run = m.start(), m[1]
        if line[max(at - 2, 0):at] == b'::' or re.search(rb'(?:^|[^0-9A-Za-z])[0-9A-Fa-f]{1,4}:$', line[max(at - 6, 0):at]):
            continue
        for n in range(2, min(len(run), 60) + 1):
            after = line[at + n:at + n + 2]
            if re.match(AN, after):
                continue
            if b'.' not in run[:n] and re.match(rb':[0-9A-Fa-f:]', after):
                continue
            yield ipv6(run[:n])


def find_form(form):
    return lambda line: (hexes(m[1]) for m in re.finditer(rb'(?<!%s)(?=(%s)(?!%s))' % (AN, form, AN), line))


def find_text(t):
    first, last = rb'(?<!%s)' % AN if re.match(AN, t) else b'', rb'(?!%s)' % AN if re.match(AN, t[-1:]) else b''
    form = re.compile(first + re.escape(t) + last)
    return lambda line: [t] if t in line and form.search(line) else []


def compile_term(term):
    t = term.encode()
    if re.fullmatch(V4, t) and ipv4(t):
        return ipv4(t), find_ipv4
    for form in MAC, UUID:
        if re.fullmatch(form, t):
            return hexes(t), find_form(form)
    if b':' in t and ipv6(t):
        return ipv6(t), find_ipv6
    if not t or b'\n' in t:
        raise SystemExit('reference.py: not a text in one line: %r' % term)
    return t, find_text(t)


def main():
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == '--examples':
        bad = n = 0
        with open(a[1], 'rb') as f:
            for row in f:
                if row[:1] in b'#\n':
                    continue
                want, term, line = row.rstrip(b'\n').split(b'\t', 2)
                value, find = compile_term(term.decode())
                got = value in find(line)
                n += 1
                if got != (want == b'yes'):
                    bad += 1
                    print('FAILED:', row.decode('utf-8', 'replace').rstrip())
        print('%d of %d examples are correct' % (n - bad, n))
        return bad > 0
    if not a:
        raise SystemExit(__doc__)
    more = []
    while len(a) > 2 and a[0] == '--search':
        more.append(a[1])
        a = a[2:]
    terms = [compile_term(t) for t in more + a[:1]]
    out, found = sys.stdout.buffer, 0
    for name in a[1:] or ['-']:
        with (open(name, 'rb') if name != '-' else sys.stdin.buffer) as f:
            for line in f:
                line = line[:-1] if line[-1:] == b'\n' else line
                if all(value in find(line) for value, find in terms):
                    found = 1
                    out.write(line + b'\n')
    return not found


if __name__ == '__main__':
    sys.exit(main())
