"""Run on an interactive Windows desktop with the Release HTTP fixture and Chrome."""
import json
import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from web_smoke import CDPClient, find_chrome, launch_chrome


def fixture(name):
    import tkinter as tk
    import threading
    import queue
    ctypes.windll.user32.SetProcessDpiAwarenessContext(-4)
    root = tk.Tk()
    events = []
    commands = queue.Queue()

    def configure(win, title, geometry):
        win.title(title)
        win.geometry(geometry)
        win.configure(bg='teal' if title == 'Target' else 'orange')
        win.bind('<KeyPress>', lambda e: events.append([title, e.keysym]))
        def clicked(event):
            near_center = (abs(event.x - win.winfo_width() / 2) < 12 and
                           abs(event.y - win.winfo_height() / 2) < 35)
            events.append([title, 'click' if near_center else f'click at {event.x},{event.y}'])

        win.bind('<ButtonPress-1>', clicked)
        win.bind('<ButtonRelease-1>', lambda e: events.append([title, 'up']))
        win.lift()
        win.focus_force()

    configure(root, name, '640x400+100+100')
    dialog = None

    def poll():
        nonlocal dialog
        if not commands.empty():
            cmd = commands.get()
            if cmd.startswith('grant '):
                ctypes.windll.user32.AllowSetForegroundWindow(int(cmd.split()[1]))
            elif cmd == 'reset':
                events.clear()
            elif cmd == 'open':
                dialog = tk.Toplevel(root)
                dialog.transient(root)
                configure(dialog, 'Dialog', '360x240+210+160')
            elif cmd == 'close':
                dialog.destroy()
                root.focus_force()
            elif cmd == 'focus':
                root.lift()
                hwnd = ctypes.windll.user32.GetAncestor(root.winfo_id(), 2)
                user = ctypes.windll.user32
                user.SetForegroundWindow(hwnd)
                if user.GetForegroundWindow() != hwnd:
                    root.attributes('-topmost', True)
                    root.update_idletasks()
                    point = (root.winfo_rooty() + 25) << 32 | (root.winfo_rootx() + 25)
                    if user.GetAncestor(user.WindowFromPoint(ctypes.c_int64(point)), 2) == hwnd:
                        user.SetCursorPos(root.winfo_rootx() + 25, root.winfo_rooty() + 25)
                        user.mouse_event(2, 0, 0, 0, 0)
                        user.mouse_event(4, 0, 0, 0, 0)
                    root.attributes('-topmost', False)
                root.focus_force()
            elif cmd == 'stop':
                root.destroy()
                return
            print(json.dumps(events), flush=True)
        root.after(10, poll)

    def read():
        for line in sys.stdin:
            commands.put(line.strip())

    threading.Thread(target=read, daemon=True).start()
    root.report_callback_exception = lambda *args: sys.exit(1)
    root.after(10, poll)
    root.mainloop()


def command(proc, cmd='events'):
    print(cmd, file=proc.stdin, flush=True)
    return json.loads(proc.stdout.readline())


def run(host_path, tmp):
    from ctypes import wintypes
    cursor = wintypes.POINT()
    ctypes.windll.user32.GetCursorPos(ctypes.byref(cursor))
    children = []
    cdp = None

    def spawn(*args):
        proc = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        children.append(proc)
        return proc

    try:
        other = spawn(sys.executable, __file__, 'Other')
        command(other)
        target = spawn(sys.executable, __file__, 'Target')
        command(target, 'focus')
        host = spawn(host_path, ROOT / 'web', tmp, str(target.pid))
        url = 'http://127.0.0.1:' + str(int(host.stdout.readline()))
        def windows():
            with urllib.request.urlopen(url + '/api/status?windows=only', timeout=4) as response:
                return json.load(response)['windows']

        source = next(w for w in windows() if w['name'] == 'Target')
        chrome, ws = launch_chrome(find_chrome(), tmp / 'profile')
        children.append(chrome)
        cdp = CDPClient(ws)
        tab = cdp.call('Target.createTarget', {'url': 'about:blank'})['targetId']
        sid = cdp.call('Target.attachToTarget', {'targetId': tab, 'flatten': True})['sessionId']

        def call(method, **args):
            return cdp.call(method, args, session_id=sid)

        def js(expression):
            return cdp.evaluate(expression, sid)

        def wait(expr, timeout=15):
            until = time.monotonic() + timeout
            while time.monotonic() < until:
                if js(expr):
                    return
                time.sleep(.15)
            raise AssertionError((expr, js('[location.pathname,document.body.innerText.slice(0,400),document.querySelector("video")?.videoWidth]'), windows()))

        def video(source):
            started = time.monotonic()
            wait(f'location.pathname.endsWith("{source["id"]}") && document.querySelector("video")?.readyState >= 2 && document.querySelector("video").videoWidth === {source["pixelWidth"] & ~1}')
            print('Wait for video (ms)', round((time.monotonic() - started) * 1000), flush=True)
            time.sleep(.5)
            print('video', source['name'], js('document.querySelector("video").videoWidth'), flush=True)

        def send():
            x, y = js('(()=>{const r=document.querySelector("video").getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()')
            for action in ['mousePressed', 'mouseReleased']:
                call('Input.dispatchMouseEvent', type=action, button='left', x=x, y=y, clickCount=1)
                time.sleep(.08)
            for action in ['keyDown', 'keyUp']:
                call('Input.dispatchKeyEvent', type=action, code='KeyA', key='a', windowsVirtualKeyCode=65)
            time.sleep(.4)

        def verify(title=None):
            if title:
                assert any(w['active'] and w['name'] == title for w in windows())
            before = command(target)
            send()
            received = command(target)[len(before):]
            stray = command(other)
            print('expected', title, 'received', received, 'other', stray, flush=True)
            assert not stray
            assert received == ([[title, event] for event in ('click', 'up', 'a')] if title else [])

        call('Page.navigate', url=url + '/display/' + source['id'])
        video(source)
        with urllib.request.urlopen(url + '/api/status', timeout=4) as response:
            session = json.load(response)['sessions'][0]
            assert session['capture'] == 'wgc_bridge', session.get('capture')
        js('window.initialStream = document.querySelector("video").srcObject')
        for _ in range(12):
            command(target, 'focus')
            time.sleep(.25)
            if any(w['active'] for w in windows()):
                break
        verify('Target')
        command(target, 'open')
        time.sleep(.1)
        verify()
        wait('!document.querySelector("#windowNotice").hidden && document.querySelector("#windowNotice").textContent.includes("Dialog")')
        dialog = next(w for w in windows() if w['name'] == 'Dialog')
        assert dialog['owner'] == source['id']
        verify()
        js('document.querySelector("#windowNotice").click()')
        video(dialog)
        assert js('document.querySelector("video").srcObject === window.initialStream'), 'Window switch renegotiated WebRTC'
        verify('Dialog')
        command(target, 'close')
        time.sleep(.1)
        verify()
        wait('!document.querySelector("#windowNotice").hidden && document.querySelector("#windowNotice").textContent.includes("Target")')
        verify()
        js('document.querySelector("#windowNotice").click()')
        video(source)
        verify('Target')
        command(target, f'grant {other.pid}')
        command(other, 'focus')
        time.sleep(.25)
        pid = ctypes.c_ulong()
        user = ctypes.windll.user32
        user.GetWindowThreadProcessId(user.GetForegroundWindow(), ctypes.byref(pid))
        assert pid.value == other.pid, 'Foreground process did not switch'
        assert not any(w['active'] for w in windows())
        command(other, 'reset')
        for _ in range(4):
            verify()
        command(other, f'grant {target.pid}')
        command(target, 'focus')
        time.sleep(.3)
        verify('Target')
        print('PASS window E2E')
    finally:
        ctypes.windll.user32.SetCursorPos(cursor.x, cursor.y)
        if cdp:
            cdp.close()
        for child in reversed(children):
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=5)


if __name__ == '__main__':
    if sys.argv[1] in ('Other', 'Target'):
        fixture(sys.argv[1])
    else:
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
            run(sys.argv[1], Path(directory))
