from pathlib import Path
import queue
import sys
import threading
import time
import uuid
import pyte
from winpty import PtyProcess


def check(executable, rows, cols):
    database = Path('work') / f'终端测试-{uuid.uuid4()}.db'
    database.parent.mkdir(exist_ok=True)
    terminal = PtyProcess.spawn([str(executable), '--db', str(database), '--seed', '0', '--no-audio'], dimensions=(rows, cols))
    screen = pyte.Screen(cols, rows)
    stream = pyte.Stream(screen)
    chunks = queue.Queue()

    def read():
        try:
            while True:
                chunks.put(terminal.read(8192))
        except (EOFError, ConnectionAbortedError):
            chunks.put(None)

    threading.Thread(target=read, daemon=True).start()

    def wait_for(*words):
        content = ''
        deadline = time.monotonic()+5
        while time.monotonic()<deadline:
            try:
                chunk = chunks.get(timeout=0.15)
            except queue.Empty:
                continue
            if chunk is None:
                break
            stream.feed(chunk)
            # ConPTY 分块可能恰好切在宽字符中间，直接读取终端单元。
            content = '\n'.join(''.join(screen.buffer[y][x].data for x in range(screen.columns)) for y in range(screen.lines))
            if all(word in content for word in words):
                return
        raise AssertionError((words, [s.rstrip() for s in content.splitlines()]))

    try:
        wait_for('爱恩斯坦棋', '开始新局', '退出')
        if cols == 96:
            # 用终端显示单元定位菜单，通过 SGR 鼠标协议发送点击。
            for y in range(rows):
                for x in range(cols):
                    if screen.buffer[y][x].data == '始':
                        terminal.write(f'\x1b[<0;{x+1};{y+1}M\x1b[<0;{x+1};{y+1}m')
        else:
            terminal.write('1')
        wait_for('人机对弈', '智能布阵')
        terminal.write('g')
        wait_for('第 1 手', 'R2', 'B1', '待掷骰')
        terminal.write(' ')
        wait_for('可动 R2', '(2,3)')
        terminal.write('l')
        wait_for('按编号选走法')
        terminal.write('\x1b')
        time.sleep(0.3)
        terminal.write('s')
        wait_for('输入存档名称')
        terminal.write('棋局 01\r')
        wait_for('已保存', '棋局 01')
        terminal.write('1 3 2 3\r')
        wait_for('第 3 手', 'B3', '待掷骰')
        terminal.write('h')
        wait_for('棋谱  /', '2 / 2')
        terminal.write('\x1b[D')
        wait_for('1 / 2')
        terminal.write('\x1b')
        wait_for('第 3 手')
        if cols==120:
            terminal.setwinsize(19, 70)
            screen.resize(19, 70)
            wait_for('至少需要')
            terminal.setwinsize(rows, cols)
            screen.resize(rows, cols)
            wait_for('窗口已恢复')
            terminal.write('\r')
            wait_for('第 3 手')
        terminal.write('m0')
        wait_for('退出程序并停止')
        terminal.write('y')
        deadline = time.monotonic()+4
        while terminal.isalive() and time.monotonic()<deadline:
            time.sleep(0.05)
        assert not terminal.isalive()
        print(f'PASS {cols}x{rows}')
    finally:
        terminal.close()
        database.unlink(missing_ok=True)


if __name__ == '__main__':
    for height, width in [(24, 80), (28, 96), (34, 120)]:
        check(Path(sys.argv[1]).resolve(), height, width)
