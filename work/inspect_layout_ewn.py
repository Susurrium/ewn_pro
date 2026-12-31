import collections
import queue
import threading
import time
import uuid
from pathlib import Path
import pyte
from winpty import PtyProcess


def inspect(w, h):
    db = Path('work') / f'layout-{uuid.uuid4()}.db'
    proc = PtyProcess.spawn([str(Path('dist/windows-x64/ewn_cli.exe').resolve()), '--db', str(db), '--no-audio', '--seed', '0'], dimensions=(h, w))
    q = queue.Queue()
    term = pyte.Screen(w, h)
    stream = pyte.Stream(term)

    def read():
        try:
            while True:
                q.put(proc.read(16000))
        except (EOFError, ConnectionAbortedError):
            q.put(None)

    def show(key, label, delay=0.37):
        if key:
            proc.write(key)
        deadline = time.monotonic() + delay
        while time.monotonic() < deadline:
            try:
                chunk = q.get(timeout=0.06)
            except queue.Empty:
                continue
            if chunk is None:
                break
            stream.feed(chunk)
        print(w,label)
        for y in range(h):
            line = ''.join(term.buffer[y][x].data for x in range(w)).strip('│╰╯─╭╮ ')
            if line:
                print(y+1,' '.join(line.split()))
        if label=='play':
            print(collections.Counter((cell.fg,cell.bg,cell.reverse) for row in term.buffer.values() for cell in row.values()).most_common(12))

    threading.Thread(target=read, daemon=True).start()
    try:
        show('', 'home', 0.75)
        show('1','setup')
        show('g ', 'play',0.8)
        show('1 3 2 3\r', 'after',1.3)
        show('i','panel')
        show(' ','roll2')
    finally:
        proc.close()
        db.unlink(missing_ok=True)

for dims in [(96,28)]:
    inspect(*dims)
