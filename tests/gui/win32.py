#!/usr/bin/env python3
"""Test of logami-gui.exe. It operates the windows with messages, and compares each result with that of logami.exe.
usage: python tests/gui/win32.py logami-gui.exe logami.exe NEW_FOLDER
NEW_FOLDER must not exist. The test writes only there, deletes nothing, and does not use the settings of the user."""
import ctypes as C, ctypes.wintypes as W, os, random, subprocess, sys, threading, time

u = C.WinDLL('user32')
u.SendMessageW.argtypes = u.PostMessageW.argtypes = [W.HWND, W.UINT, C.c_void_p, C.c_void_p]
u.SendMessageW.restype = C.c_ssize_t
u.GetDlgItem.restype = u.FindWindowExW.restype = W.HWND
u.GetDlgItem.argtypes = [W.HWND, C.c_int]
u.FindWindowExW.argtypes = [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
CALL = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
OK, CANCEL, OUT, LEVEL, VERIFY, INDEX, EXISTS, RECOVER, STATUS, LOG, PAUSE = 1, 2, 302, 305, 308, 309, 310, 311, 314, 316, 317
TERMS, LINES, COUNT, SUMMARY, USE_INDEX, SAVE, PREVIEW = 319, 320, 321, 322, 323, 327, 329

def text(h):
    n = u.SendMessageW(h, 14, None, None); b = C.create_unicode_buffer(n + 2)
    u.SendMessageW(h, 13, n + 1, C.cast(b, C.c_void_p)); return b.value
def name(h): b = C.create_unicode_buffer(99); u.GetClassNameW(h, b, 99); return b.value
def children(h, all_windows=False, pid=0):
    out = []
    def f(w, _):
        p = W.DWORD(); u.GetWindowThreadProcessId(w, C.byref(p))
        if u.IsWindowVisible(w) and (not pid or p.value == pid): out.append(w)
        return True
    (u.EnumWindows(CALL(f), 0) if all_windows else u.EnumChildWindows(h, CALL(f), 0)); return out
def until(f, what, t=40):
    end = time.time() + t
    while time.time() < end:
        r = f()
        if r: return r
        time.sleep(.02)
    raise SystemExit('TIMEOUT: ' + what)
def set_text(h, s): b = C.create_unicode_buffer(s); u.SendMessageW(h, 12, None, C.cast(b, C.c_void_p))
def click(w, i):
    # Not BM_CLICK: it does not always operate if the window is not active. This is the message that the button sends.
    b = u.GetDlgItem(w, i); until(lambda: u.IsWindowEnabled(b), f'button {i}'); u.PostMessageW(w, 0x111, i, b)
def check(w, i, on): u.SendMessageW(u.GetDlgItem(w, i), 0xF1, int(on), None)
def choose(w, i, k): u.SendMessageW(u.GetDlgItem(w, i), 0x14E, k, None)
def item(w, i): return text(u.GetDlgItem(w, i))

starts = threading.Lock()
class App:
    # The program collects the files of processes that start at the same time, as Windows Explorer does. So wait between tests.
    def __init__(self, *a, alone=True):
        if alone and a[0].startswith('--'):
            with starts: self.run(*a); time.sleep(.8)
        else: self.run(*a)
    def run(self, *a):
        self.p = subprocess.Popen([GUI, *a], env=dict(os.environ, LOGAMI_GUI_CONF=os.path.join(DIR, 'gui.conf')))
    def window(self, title): return until(lambda: next((w for w in children(None, True, self.p.pid) if title in text(w)), None), title)
    def end(self): return self.p.wait(20)
def cli(*a, code=0):
    r = subprocess.run([CLI, *a], capture_output=True)
    assert r.returncode == code, (a, r)
    return r.stdout
def path(*a): return os.path.join(DIR, *a)
def read(p):
    with open(p, 'rb') as f: return f.read()
def write(p, b):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'xb') as f: f.write(b)
    return p
def no_temporary(*d): return not any(f.endswith('.tmp') for _, _, l in os.walk(path(*d)) for f in l)
lock = threading.Lock(); count = [0, 0]
def ok(good, what):
    with lock:
        count[0] += 1; count[1] += not good
        print('ok  ' if good else 'BAD ', what, flush=True)
def finish(a, state='Done - '):
    w = a.window(state); s, l = item(w, STATUS), item(w, LOG)
    click(w, CANCEL); a.end(); return s, l

def dark(w, i):
    """The parts of the black and white pixels in the control i of the window w. The window draws in memory, so other windows have no effect."""
    r, c = W.RECT(), W.RECT(); u.GetWindowRect(w, C.byref(r)); u.GetWindowRect(u.GetDlgItem(w, i), C.byref(c)); g = C.WinDLL('gdi32'); P = C.c_void_p
    u.GetDC.restype = g.CreateCompatibleDC.restype = g.CreateCompatibleBitmap.restype = g.SelectObject.restype = P
    u.GetDC.argtypes = [W.HWND]; g.CreateCompatibleDC.argtypes = [P]; g.CreateCompatibleBitmap.argtypes = [P, C.c_int, C.c_int]; g.SelectObject.argtypes = [P, P]
    u.PrintWindow.argtypes = [W.HWND, P, W.UINT]; g.GetPixel.argtypes = [P, C.c_int, C.c_int]; g.GetPixel.restype = W.DWORD
    s = u.GetDC(w); m = g.CreateCompatibleDC(s); g.SelectObject(m, g.CreateCompatibleBitmap(s, r.right - r.left, r.bottom - r.top)); u.PrintWindow(w, m, 2)
    v = [g.GetPixel(m, x, y) & 255 for y in range(c.top - r.top, c.bottom - r.top, 3) for x in range(c.left - r.left, c.right - r.left, 3)]
    return sum(x < 90 for x in v) / len(v), sum(x > 250 for x in v) / len(v)

def web(n, seed):
    r = random.Random(seed)
    return ''.join(f'10.1.{r.randrange(4)}.{r.randrange(250)} - - [29/Dec/2026:12:{i // 60 % 60:02}:{i % 60:02} +0000] "GET /page/{r.randrange(900)} HTTP/1.1" {r.choice([200, 200, 404, 500])} {r.randrange(9000)}\n' for i in range(n)).encode()
def uni(): return ''.join(f'Dec 29 10:00:{i % 60:02} host app[{i}]: user müller{i % 7} opened\tfile {i * 3}\r\n' for i in range(3000)).encode()

def t_compress():
    for level in (1, 3, 9):
        src = write(path('compress', f'level {level}', 'größe 日本 & (1) %PATH%.log'), web(20000, level))
        a = App('--add', src); d = a.window('Compress'); choose(d, LEVEL, level - 1); check(d, VERIFY, level == 3); check(d, INDEX, level == 9); click(d, OK); finish(a)
        ok(read(src + '.lgm') == cli(f'-{level}', '-c', src), f'compression, level {level}: the same bytes as logami')
        ok(os.path.exists(src + '.lgm.lgi') == (level == 9), f'compression, level {level}: index only if selected')
    ok(read(src + '.lgm.lgi') == cli('--index', '-c', src + '.lgm'), 'index after compression: the same bytes as logami')
    ok(no_temporary('compress'), 'compression: no temporary files')
def t_folder():
    a_, b_ = web(500, 1), uni(); src = path('folder', 'in'); write(path('folder', 'in', 'a.log'), a_); write(path('folder', 'in', 'x', 'y', 'b.log'), b_); write(path('folder', 'in', 'empty.log'), b'')
    a = App('--add', src); d = a.window('Compress'); set_text(u.GetDlgItem(d, OUT), path('folder', 'out')); click(d, OK); s, _ = finish(a)
    ok('3 OK, 0 with' in s, 'folder: 3 files')
    a = App('--extract', path('folder', 'out')); d = a.window('Extract'); set_text(u.GetDlgItem(d, OUT), path('folder', 'back')); click(d, OK); finish(a)
    ok([read(path('folder', 'back', 'out', 'in', *p)) for p in (['a.log'], ['x', 'y', 'b.log'], ['empty.log'])] == [a_, b_, b''], 'folder: compression and extraction give the same files')
def t_exists():
    src = write(path('exists', 'a.log'), web(300, 2)); old = write(path('exists', 'a.log.lgm'), b'old file')
    for k, what in ((2, 'skip'), (3, 'keep both'), (1, 'replace')):
        a = App('--add', src); d = a.window('Compress'); choose(d, EXISTS, k); click(d, OK); s, _ = finish(a); new = cli('-c', src)
        if k == 2: ok(read(old) == b'old file' and '1 skipped' in s, 'the file exists: skip')
        if k == 3: ok(read(old) == b'old file' and read(path('exists', 'a.log (2).lgm')) == new, 'the file exists: keep both files')
        if k == 1: ok(read(old) == new, 'the file exists: replace')
    old = write(path('exists', 'b.log.lgm'), b'old file'); src = write(path('exists', 'b.log'), web(300, 2))
    a = App('--add-here', src); w = a.window('% - logami')
    q = until(lambda: next((x for x in children(None, True, a.p.pid) if text(x) == 'logami' and name(x) == '#32770'), None), 'question'); time.sleep(.3)
    u.PostMessageW(q, 0x466, CANCEL, None); s, _ = finish(a, 'Cancelled - ')
    ok(read(old) == b'old file', 'the file exists: Cancel in the question')
    a = App('--add', src); d = a.window('Compress'); set_text(u.GetDlgItem(d, OUT), src); choose(d, EXISTS, 1); click(d, OK); finish(a, 'Errors - ')
    ok(read(src) == web(300, 2), 'the result has the name of the source: refused')
def t_damage():
    src = write(path('damage', 'a.log'), web(300000, 3)); b = bytearray(cli('-c', src)); b[len(b) // 2] ^= 255; bad = write(path('damage', 'bad.lgm'), bytes(b))
    cli('--recover', '-o', path('damage', 'cli.txt'), bad, code=1)
    a = App('--test', bad); s, l = finish(a, 'Errors - '); ok('1 with an error' in s and len(l) > 5, 'test of a damaged file: error')
    a = App('--extract-here', bad); finish(a, 'Errors - '); ok(not os.path.exists(path('damage', 'bad')) and no_temporary('damage'), 'extraction of a damaged file: no file')
    a = App('--recover', bad); d = a.window('Recover'); set_text(u.GetDlgItem(d, OUT), 'part.txt'); click(d, OK); finish(a, 'Errors - ')
    r = read(path('damage', 'part.txt')); ok(len(r) > 0 and r == read(path('damage', 'cli.txt')), 'recovery: the same bytes as logami')
    good = write(path('damage', 'good.lgm'), cli('-c', src)); a = App('--test', good); s, _ = finish(a); ok('1 OK' in s, 'test of a good file')
    a = App(good); w = a.window('Search'); until(lambda: 'lines' in item(w, STATUS) and 'start of the file' in item(w, STATUS), 'preview'); ok(True, 'first lines of a file'); u.PostMessageW(w, 0x10, None, None); ok(a.end() == 0, 'the program stops')
def t_percent():
    # Two files of the same size, with an index. The question about the second file stops the work at exactly 50%. The index must not count.
    b = web(100000, 7); src = [write(path('percent', n), b) for n in ('a.log', 'b.log')]; write(path('percent', 'b.log.lgm'), b'old file'); seen = []
    a = App('--add', *src); d = a.window('Compress'); choose(d, EXISTS, 0); check(d, INDEX, True); click(d, OK); w = a.window('% - logami')
    def question():
        seen.append(int(text(w).split('%')[0]))
        return next((x for x in children(None, True, a.p.pid) if text(x) == 'logami' and name(x) == '#32770'), None)
    q = until(question, 'question'); time.sleep(.5); x = text(w)
    ok(x == '50% - logami', 'percentage after 1 of 2 files and its index, 50%: ' + x); ok(max(seen) <= 50, f'percentage during the first file and its index, 50% or less: {max(seen)}%')
    u.PostMessageW(q, 0x466, 102, None); s, _ = finish(a); ok('2 OK, 0 with an error, 2 skipped' in s, 'percentage: the work is complete. ' + s)
def t_cancel():
    src = write(path('cancel', 'big.log'), web(100000, 4) * 60); old = write(path('cancel', 'big.log.lgm'), b'old file')
    a = App('--add', src); d = a.window('Compress'); choose(d, LEVEL, 8); choose(d, EXISTS, 1); choose(d, 306, 2); click(d, OK); w = a.window('% - logami')
    until(lambda: text(w)[0] not in '0', 'progress'); click(w, PAUSE); until(lambda: 'Paused' in item(w, STATUS), 'pause'); time.sleep(.3); x = text(w); time.sleep(1); ok(x == text(w), 'Pause stops the work: ' + x)
    click(w, PAUSE); until(lambda: text(w) != x, 'continue'); ok(True, 'Continue'); click(w, CANCEL); finish(a, 'Cancelled - ')
    ok(read(old) == b'old file' and no_temporary('cancel'), 'Cancel: the old file is the same, no temporary file')
def t_many():
    src = [write(path('many', f'{i}.log'), web(200, i)) for i in range(12)]
    with starts: l = [App('--add-here', s, alone=False) for s in src]; time.sleep(1)
    w = until(lambda: next((x for a in l for x in children(None, True, a.p.pid) if 'Done - ' in text(x)), None), 'one window')
    ok('12 OK' in item(w, STATUS), '12 programs from Windows Explorer: one window. ' + item(w, STATUS)); click(w, CANCEL)
    for a in l: a.end()
    ok(all(read(s + '.lgm') == cli('-c', s) for s in src), '12 programs: the same bytes as logami')
def t_search():
    a_ = write(path('search', 'a.lgm'), cli('-c', write(path('search', 'a.log'), web(50000, 5)))); b_ = write(path('search', 'b.lgm'), cli('-c', write(path('search', 'b.log'), uni())))
    cli('--index', a_)
    a = App('--search', a_, b_); w = a.window('Search'); n = 0
    def run(terms, show, index=True, files=2):
        nonlocal n
        set_text(u.GetDlgItem(w, TERMS), '\r\n'.join(terms)); u.SendMessageW(w, 0x111, 0, None)
        for i in (LINES, COUNT, SUMMARY): check(w, i, i == show)
        check(w, USE_INDEX, index); u.SendMessageW(w, 0x111, OK, None); until(lambda: 'agree' in item(w, STATUS), 'search'); s = item(w, STATUS)
        n += 1; out = path('search', f'result {n}.txt'); click(w, SAVE); d = a.window('Save the results')
        e = until(lambda: next((x for x in children(d) if name(x) == 'Edit'), None), 'name'); time.sleep(.5); set_text(e, out); time.sleep(.1); click(d, OK); until(lambda: os.path.exists(out) and 'in the file' in item(w, STATUS), 'save'); return s, read(out)
    for terms, what in ((['10.1.2.77'], 'address'), (['404', '10.1.3.9'], '2 terms'), (['müller3'], 'UTF-8 text'), (['notthere'], 'no result')):
        q = [x for t in terms for x in ('--search', t)]; want = b''.join(subprocess.run([CLI, *q, f], capture_output=True).stdout for f in (a_, b_)); k = want.count(b'\n')
        s, r = run(terms, LINES); ok(r == want and s.startswith(f'{k:,} of 53,000'), f'search, {what}: the same lines as logami, {k}')
    ok(run(['404', '10.1.3.9'], LINES, False)[1].count(b'\n') > 0, 'search without the index')
    s, r = run(['404'], COUNT); c = [int(cli('--count', '--search', '404', a_)), int(subprocess.run([CLI, '--count', '--search', '404', b_], capture_output=True).stdout)]
    ok([int(x.split()[0].replace(b',', b'')) for x in r.splitlines()] == c, f'number of lines: {c}')
    s, r = run(['404'], SUMMARY); ok(all(x in r for x in cli('--summary', '--search', '404', a_).splitlines()), 'templates: the same as logami')
    # Only the windows: after a system file dialog, the end of a process waits for all disks, also those that do not answer.
    u.PostMessageW(w, 0x10, None, None); until(lambda: a.p.poll() is not None or not children(None, True, a.p.pid), 'close'); ok(True, 'search: the window closes')
def t_main():
    src = write(path('main', 'a.log'), web(500, 6)); a = App(path('main')); w = a.window('main - logami'); time.sleep(.3); u.SendMessageW(w, 0x111, 214, None); u.PostMessageW(w, 0x111, 201, None)
    d = a.window('Compress'); click(d, OK); p = a.window('Done - '); ok(read(src + '.lgm') == cli('-c', src), 'main window: compression'); click(p, CANCEL)
    until(lambda: '2 items' in text(u.FindWindowExW(w, None, 'msctls_statusbar32', None)) or '1 selected' in text(u.FindWindowExW(w, None, 'msctls_statusbar32', None)), 'refresh'); ok(True, 'main window: the list shows the new file')
    u.PostMessageW(w, 0x111, 217, None); d = a.window('About logami'); time.sleep(.3); b, k = dark(d, 334)
    ok(.1 < b < .5 and k > .4, f'About: the logo, {b:.0%} black and {k:.0%} white'); click(d, OK); until(lambda: not u.IsWindow(d), 'About closes')
    e = u.FindWindowExW(w, None, 'Edit', None)               # the list changes many times, with a refresh in the queue
    for k in range(25):
        u.PostMessageW(w, 0x111, 211, None)
        for i in range(12): u.SendMessageW(w, 0x111, 212, None)
        set_text(e, path('main')); u.SendMessageW(e, 0x100, 13, None)
    ok(a.p.poll() is None and text(w).startswith('main'), 'main window: many changes of the folder')
    for i in range(12): u.SendMessageW(w, 0x111, 212, None)
    ok(text(w).startswith('Computer'), 'main window: Up to the drives: ' + text(w)); u.PostMessageW(w, 0x10, None, None); ok(a.end() == 0, 'main window: the program stops')

if len(sys.argv) != 4: raise SystemExit(__doc__)
GUI, CLI, DIR = map(os.path.abspath, sys.argv[1:]); os.mkdir(DIR)
def guard(f):
    try: f()
    except BaseException as e: ok(False, f'{f.__name__}: {e!r}')
t = [threading.Thread(target=guard, args=(f,)) for n_, f in list(globals().items()) if n_.startswith('t_')]
for x in t: x.start()
for x in t: x.join()
print(f'{count[0] - count[1]} of {count[0]} tests are correct'); sys.exit(count[1] != 0)
