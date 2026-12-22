#!/usr/bin/env python3
"""Does a project still build the game's .fev after someone has used it in FMOD Designer?

    resave_check.py --designer DIR [--wine WINE] [--prefix DIR] <project folder> <game .fev>

Builds the project as it is, then does in Designer's own window what a person does: opens it,
saves, builds (the .fev only), saves again. Then it builds the saved project and compares both
.fev files with the game's. fmod_designercl alone misses what saving changes: Designer rounds
the numbers it writes, and later builds start from those.

Exit code: 0 both match, 1 one of them differs, 2 the check could not run.

Linux only: Wine, Xvfb, libX11 and libXtst, and Designer 4.32.09 (for 0x00400000 files) or
4.36.04 (for 1.11's RIFF files) in --designer. The project is copied first, not changed.
A project with Z:\\ paths needs a prefix whose z: is its _drives/z folder and whose y: is /.
"""
import argparse, ctypes as C, filecmp, os, pathlib, shutil, subprocess, sys, tempfile, time

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('--designer', required=True, type=pathlib.Path)
ap.add_argument('--wine', default='wine')
ap.add_argument('--prefix', default=os.environ.get('WINEPREFIX', os.path.expanduser('~/.wine')))
ap.add_argument('project', type=pathlib.Path)
ap.add_argument('fev', type=pathlib.Path)
args = ap.parse_args()

def stop(why):
    print('could not run:', why)
    raise SystemExit(2)

work = pathlib.Path(tempfile.mkdtemp(prefix='resave_check_'))
project = work / 'project'
shutil.copytree(args.project, project)
fdps = sorted(project.glob('*.fdp'))
if len(fdps) != 1: stop(f'{len(fdps)} .fdp files in {args.project}')
fdp = fdps[0]

# An X server of its own, so no other window is in the way.
rfd, wfd = os.pipe()
xvfb = subprocess.Popen(['Xvfb', '-displayfd', str(wfd), '-screen', '0', '1280x900x24'], pass_fds=[wfd], stderr=subprocess.DEVNULL)
os.close(wfd)
display = ':' + os.read(rfd, 16).decode().strip()
if display == ':': stop('Xvfb did not start')
env = dict(os.environ, WINEPREFIX=str(args.prefix), WINEDEBUG='-all', DISPLAY=display)
drive = 'Y:' if os.path.realpath(os.path.join(args.prefix, 'dosdevices/z:')) != '/' else 'Z:'
win = lambda p: drive + str(pathlib.Path(p).resolve()).replace('/', '\\')

def build(name):
    out = work / name
    out.mkdir()
    subprocess.run([args.wine, win(args.designer / 'fmod_designercl.exe'), '-pc', '-s', '2', '-b', win(out), fdp.name],
                   cwd=project, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=900)
    built = [p for p in out.iterdir() if p.suffix.lower() == '.fev']
    if not built: stop(f'the {name} project does not build')
    return built[0]

# ── Designer's window, through X ──
X, T = C.CDLL('libX11.so.6'), C.CDLL('libXtst.so.6')
handler = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p)(lambda *_: 0)  # windows may close while we look
X.XSetErrorHandler(handler)
X.XOpenDisplay.restype, X.XStringToKeysym.restype, X.XDefaultRootWindow.restype = C.c_void_p, C.c_ulong, C.c_ulong
X.XDefaultRootWindow.argtypes = [C.c_void_p]
X.XQueryTree.argtypes = [C.c_void_p, C.c_ulong] + [C.c_void_p] * 4
X.XFetchName.argtypes = X.XGetWindowAttributes.argtypes = [C.c_void_p, C.c_ulong, C.c_void_p]
d = C.c_void_p(X.XOpenDisplay(display.encode()))

def flush():
    X.XFlush(d)
    time.sleep(.15)

def click(x, y):
    T.XTestFakeMotionEvent(d, -1, x, y, 0); flush()
    for down in (1, 0): T.XTestFakeButtonEvent(d, 1, down, 0); flush()

def key(*names):
    codes = [X.XKeysymToKeycode(d, C.c_ulong(X.XStringToKeysym(n.encode()))) for n in names]
    for c in codes: T.XTestFakeKeyEvent(d, c, 1, 0); flush()
    for c in reversed(codes): T.XTestFakeKeyEvent(d, c, 0, 0); flush()

def windows():
    """(id, x, y, width, height, title) of every window on screen."""
    root, parent, kids, n = C.c_ulong(), C.c_ulong(), C.POINTER(C.c_ulong)(), C.c_uint()
    X.XQueryTree(d, X.XDefaultRootWindow(d), C.byref(root), C.byref(parent), C.byref(kids), C.byref(n))
    found = []
    for i in range(n.value):
        a, title = (C.c_int * 40)(), C.c_char_p()
        if not X.XGetWindowAttributes(d, kids[i], a) or a[23] != 2: continue  # map_state: viewable
        X.XFetchName(d, kids[i], C.byref(title))
        found.append((kids[i], a[0], a[1], a[2], a[3], (title.value or b'').decode('latin1')))
    return found

def wait(what, seconds, test):
    end = time.time() + seconds
    while time.time() < end:
        if (v := test()): return v
        time.sleep(.5)
    stop(f'waited {seconds} s for {what}; on screen: {[w[1:] for w in windows()]}')

titled = lambda text: next((w for w in windows() if text in w[5]), None)
stamp = lambda: fdp.stat().st_mtime_ns

def use_designer():
    app = subprocess.Popen([args.wine, win(args.designer / 'fmod_designer.exe'), win(fdp)], cwd=project, env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait('the project to open', 180, lambda: titled(fdp.name))
        time.sleep(4)
        main = titled(fdp.name)
        before = stamp()
        for _ in range(5):                               # Designer's message log can take the focus
            click(main[1] + 300, main[2] + 12); key('Escape')
            key('Control_L', 's')
            time.sleep(3)
            if stamp() != before: break
        wait('the first save', 60, lambda: stamp() != before)
        time.sleep(1.5)
        for _ in range(5):
            click(main[1] + 300, main[2] + 12); key('Escape')
            key('Control_L', 'b')
            time.sleep(3)
            if titled('Build project'): break
        dialog = wait('the build window', 30, lambda: titled('Build project'))
        time.sleep(1)
        click(dialog[1] + 465, dialog[2] + 183)          # Select none: no banks, only the .fev
        known = {w[0] for w in windows()}
        click(dialog[1] + 465, dialog[2] + 232)          # Build
        wait('the build to end', 600, lambda: next((w for w in windows() if w[0] not in known and w[3] < 400 and w[4] < 200), None))
        time.sleep(3)
        key('Return'); time.sleep(1.5)                   # "Build complete"
        if (dialog := titled('Build project')): click(dialog[1] + 465, dialog[2] + 296); time.sleep(1.5)
        before = stamp()
        key('Control_L', 's')                            # does nothing when the build changed nothing
        end = time.time() + 15
        while time.time() < end and stamp() == before: time.sleep(.5)
        time.sleep(2)
    finally:
        app.terminate()
        app.wait(30)

try:
    first = build('unsaved')
    use_designer()
    second = build('saved')
    ok = True
    for name, built in (('as exported', first), ('saved in Designer', second)):
        same = filecmp.cmp(built, args.fev, shallow=False)
        ok = ok and same
        print(f'{name}: {"identical to the game" if same else "DIFFERS from the game: " + str(built)}')
    if ok: shutil.rmtree(work)
    sys.exit(0 if ok else 1)
except subprocess.TimeoutExpired as e:
    stop(e)
finally:
    xvfb.terminate()
