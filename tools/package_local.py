from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED


root = Path(__file__).resolve().parents[1]
release = root / 'dist' / 'windows-x64'
fixture = 'v1-benchmark-340-games-with-moves.json'
records = root / 'tests' / 'fixtures' / fixture
if not records.exists():
    records = root.parent / 'v1-benchmark-340-logs' / fixture


def files(folder, suffixes):
    return sorted(p for p in folder.rglob('*') if p.is_file() and p.suffix in suffixes)


def pack(name, items):
    target = root / 'dist' / (name + '.zip')
    draft = target.with_suffix('.zip.part')
    with ZipFile(draft, 'x', compression=ZIP_DEFLATED) as archive:
        for src, dest in items:
            archive.write(src, name + '/' + dest.as_posix())
    with ZipFile(draft) as archive:
        if archive.testzip() is not None:
            raise RuntimeError('压缩包校验失败')
    draft.replace(target)
    print(target, target.stat().st_size)


if __name__ == '__main__':
    sources = [root / 'CMakeLists.txt', root / 'README.md']
    sources += files(root / 'src', {'.h', '.cpp', '.txt'})
    sources += files(root / 'tests', {'.h', '.cpp', '.py', '.ewn'})
    sources += files(root / 'docs', {'.md'})
    sources += files(root / 'third_party', {'.h', '.c', '.hpp', '.txt', '.MIT', '', '.zip', '.gz'})
    sources += [root / 'tools' / n for n in ['package_local.py', 'pack_botzone.py', 'sim_botzone.py']]
    sources += [root / 'data' / n for n in ['opening_book.bin', 'tb_k4.bin']]
    entries = [(p, p.relative_to(root)) for p in sources]
    entries.append((records, Path('tests/fixtures') / fixture))
    pack('ewn-source', entries)
    binaries = [release / 'ewn_cli.exe', release / 'data/tb_k4.bin', release / 'data/opening_book.bin']
    binaries += files(release / 'docs', {'.md'})
    binaries += files(release / 'licenses', {'', '.MIT', '.LESSER'})
    pack('ewn-windows-x64', [(p, p.relative_to(release)) for p in binaries])
