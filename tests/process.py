import csv
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import uuid


def run(args, commands=(), expected=0):
    result = subprocess.run([exe, '--db', db, '--seed', '0', *args], cwd=work,
                            input=''.join(c+'\n' for c in commands), encoding='utf-8',
                            capture_output=True, timeout=30)
    assert result.returncode == expected, (result.returncode, result.stdout[-500:], result.stderr)
    assert '\x1b' not in result.stdout
    return result.stdout+result.stderr


def check():
    assert '启动入口冲突' in run(['--scenario', '1', '--load', '2'], expected=2)
    assert not db.exists()
    text = run(['--plain'], ['1', 'g', 'roll', '0 1 2 2', 's', '现场 01', 'm', '2'])
    assert '坐标越界' in text and '已保存' in text and '可动 R2' in text
    con = sqlite3.connect(db)
    try:
        key, meta = con.execute("select id, meta from games where kind='手动'").fetchone()
        args = ['--load', str(key)]
        text = run(args, ['1 3 2 3', 'h', 'j', str(output)])
        assert '第 3 手' in text and '已导出' in text
        data = json.loads(output.read_text(encoding='utf-8'))
        assert data['games'][0]['count'] == 2
        assert '成功导入 1 局' in run(['--import', str(output)], ['y'])
        con.execute('BEGIN IMMEDIATE')
        try:
            locked = run(args, expected=1)
            assert 'locked' in locked, locked
        finally:
            con.rollback()
        assert con.execute('select meta from games where id=?', (key,)).fetchone()[0] == meta
        corrupt = json.loads(meta)
        corrupt['turn'] ^= 1
        con.execute('update games set meta=? where id=?', (json.dumps(corrupt), key))
        con.commit()
        assert '重演与快照' in run(args, expected=1)
        text = run([], ['5', '2', '4', '1', 'g', 'c', str(summary), 'j', str(output), 'y'])
        assert '完整配对 1' in text, text[-600:]
        with summary.open(encoding='utf-8', newline='') as f:
            results = list(csv.DictReader(f))
        games = json.loads(output.read_text(encoding='utf-8'))['games']
        assert len(games) == len(results) == 2
        for row, game in zip(results, games):
            assert int(row['plies']) == game['count'] and int(row['winner']) == game['winner']
        assert games[0]['seed'] == games[1]['seed']
        assert '红方胜 · 进角' in run(['--scenario', '5'], ['g', '4 4 5 5', 's', '终局记录'])
        assert '红方胜' in run(['--scenario', '6'], ['g', '2 2 3 2'])
        legacy = Path(__file__).resolve().parent/'fixtures'/'legacy.ewn'
        text = run(['--import', str(legacy)], ['y'])
        assert '成功导入 1 局' in text, text
        saved = json.loads(con.execute("select meta from games where name='legacy'").fetchone()[0])
        assert saved['die'] == 4 and saved['turn'] == 1 and saved['count'] == 1
        assert '残局库 缺失' in run(['--data-dir', str(work)], ['0'])
    finally:
        con.close()


if __name__ == '__main__':
    exe = Path(sys.argv[1]).resolve()
    work = Path('work').resolve()
    work.mkdir(exist_ok=True)
    stem = '窗口 测试 '+str(uuid.uuid4())
    db, output, summary = [work/(stem+suffix) for suffix in ('.sqlite3', '.json', '.csv')]
    try:
        check()
        print('PASS process / SQLite / CSV / JSON')
    finally:
        for owned in (db, output, summary):
            owned.unlink(missing_ok=True)
