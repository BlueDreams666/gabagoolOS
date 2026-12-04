#!/usr/bin/env python3
"""make-update.py: a GabagoolOS update file (.gbupdate) from a release zip.

The player checks an Ed25519 signature over the manifest with the public
key compiled into it (apps/sloppy/sloppy_ota_key.h), then the SHA-256 of
the zip and of every file. Only files under .rockbox/ are put in, never
.rockbox/sloppy/ (the owner's saves; the Gabagool clip is already there).

  make-update.py pubkey KEY.pem
      the lines for sloppy_ota_key.h (needs OpenSSL 3 for -outform DER of
      an Ed25519 key; 1.1.1 works too)
  make-update.py build --zip NEW.zip --version 1.1 [--min-from 1.0]
                 [--from OLD.zip] [--notes notes.json] [--build-date D]
                 [--boot-menu] -o OUT
      writes OUT.manifest.json and OUT.payload.zip. With --from only what
      changed goes in, and what is gone is listed to remove (then give
      --min-from the old version). notes.json: {"en": "...", "he": "..."}
      Every file is deflated, then unpacked from the payload the way the
      player does it: Rockbox's inflate (firmware/common/inflate.c, built
      here into inflate-check with CC, default cc) given exactly the entry's
      compressed size. A file whose stream fails that way goes in stored
      instead (the player calls it damaged otherwise); any file still not
      coming out right stops it.
  make-update.py sign --key KEY.pem OUT        (OpenSSL 3: pkeyutl -rawin)
      writes OUT.manifest.sig
  make-update.py pack OUT
      writes OUT.gbupdate from the three
  make-update.py all --key KEY.pem ...build arguments... -o OUT
      build, sign and pack
  make-update.py feed OUT.gbupdate
      writes gabagoolOS-update.txt beside it: the version, the file's name
      and its size, which Settings > Software update > Check for updates
      reads from the newest release on GitHub. Attach both to the release.
      The file names stay plain (letters, digits, . _ -) or the player
      refuses them.

OPENSSL=/path/to/openssl picks the openssl to run (default: openssl).
The file: b"GBUPDATE\\x01\\0\\0\\0", u32 LE manifest length, u32 LE 64,
the manifest, the signature, the zip."""
import argparse, datetime, hashlib, json, os, shutil, struct, subprocess, sys, tempfile, zipfile, zlib

MAGIC = b'GBUPDATE\x01\x00\x00\x00'
SKIP = ('.rockbox/sloppy/', '.rockbox/update/')
KEEP_NAMES = ('config.cfg', 'fixed.cfg', '.playlist_control', 'nvram.bin')
OK_CHARS = set('abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-+/ ')


def openssl():
    return os.environ.get('OPENSSL', 'openssl')


def files_of(zpath):
    """{path: bytes} of the program files a release zip carries"""
    out = {}
    with zipfile.ZipFile(zpath) as z:
        for i in z.infolist():
            n = i.filename
            if n.endswith('/') or not n.startswith('.rockbox/') or n.startswith(SKIP):
                continue
            base = n.rsplit('/', 1)[-1]
            if base in KEEP_NAMES or n.endswith(('.tcd', '.bmark')):
                continue
            if not set(n) <= OK_CHARS or len(n) > 200 or '/../' in n or '/./' in n:
                raise SystemExit(f'not a name the player takes: {n!r}')
            out[n] = z.read(i)
    if '.rockbox/rockbox.r1' not in out:
        print('note: no .rockbox/rockbox.r1 in', zpath, file=sys.stderr)
    return out


def inflate_check_tool(tmp):
    """inflate-check, built from the player's own inflate.c; checked on a stream
    that must come out and one cut short that must not"""
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.normpath(os.path.join(here, '..', '..'))
    tool = os.path.join(tmp, 'inflate-check')
    cmd = [os.environ.get('CC', 'cc'), '-O2', '-std=gnu11', '-I', os.path.join(here, 'inflate-check'),
           '-I', os.path.join(root, 'firmware', 'include'), '-o', tool,
           os.path.join(here, 'inflate-check', 'inflate-check.c'), os.path.join(root, 'firmware', 'common', 'inflate.c')]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True)
    except OSError as e:
        raise SystemExit(f'can\'t build inflate-check ({e}): no update is made without it')
    if r.returncode or not os.access(tool, os.X_OK):
        raise SystemExit('can\'t build inflate-check: no update is made without it\n' + ' '.join(cmd) + '\n' + r.stderr)
    data = b''.join(b'%d gabagool %d\n' % (i, i * i) for i in range(4000))
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    raw = c.compress(data) + c.flush()
    sample = os.path.join(tmp, 'sample')
    with open(sample, 'wb') as f:
        f.write(b'xx' + raw + b'yy')
    if unpack_check(tool, sample, 2, len(raw)) != data or unpack_check(tool, sample, 2, len(raw) - 1) is not None:
        raise SystemExit('inflate-check does not tell a whole stream from a cut one: no update is made')
    return tool


def unpack_check(tool, path, off, length):
    """what the player's inflate gives for that stream, or None when it fails"""
    try:
        r = subprocess.run([tool, path, str(off), str(length)], capture_output=True)
    except OSError as e:
        raise SystemExit(f'can\'t run inflate-check ({e}): no update is made without it')
    if r.returncode == 1:
        return None
    if r.returncode:
        raise SystemExit(f'inflate-check broke on {path} at {off}: {r.stderr.decode(errors="replace")}')
    return r.stdout


def player_unpacks(tool, payload, put):
    """unpack every entry of the payload as the player does: the names whose files
    did not come out exactly (a deflated stream its inflate fails on)"""
    bad = []
    with open(payload, 'rb') as f:
        zb = f.read()
    with zipfile.ZipFile(payload) as z:
        infos = z.infolist()
    if sorted(i.filename for i in infos) != sorted(put):
        raise SystemExit('the payload does not hold exactly the files it should')
    for i in infos:
        lo = i.header_offset
        if zb[lo:lo + 4] != b'PK\x03\x04' or i.flag_bits & 0x09 or i.file_size != len(put[i.filename]):
            raise SystemExit(f'{i.filename}: not an entry the player reads')
        nl, xl = struct.unpack('<HH', zb[lo + 26:lo + 30])
        data = lo + 30 + nl + xl
        if i.compress_type == zipfile.ZIP_STORED:
            if i.compress_size != i.file_size or zb[data:data + i.compress_size] != put[i.filename]:
                raise SystemExit(f'{i.filename}: stored, but not the file')
        elif i.compress_type == zipfile.ZIP_DEFLATED:
            if unpack_check(tool, payload, data, i.compress_size) != put[i.filename]:
                bad.append(i.filename)
        else:
            raise SystemExit(f'{i.filename}: a method the player can\'t unpack')
    return bad


def write_payload(payload, put, stored):
    with zipfile.ZipFile(payload, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in sorted(put):
            i = zipfile.ZipInfo(p, (2026, 1, 1, 0, 0, 0))
            i.compress_type = zipfile.ZIP_STORED if p in stored else zipfile.ZIP_DEFLATED
            z.writestr(i, put[p])


def build(a):
    new = files_of(a.zip)
    old = files_of(getattr(a, 'from_zip')) if getattr(a, 'from_zip', None) else None
    put = {p: b for p, b in new.items() if old is None or old.get(p) != b}
    remove = sorted(p for p in old if p not in new) if old else []
    if not put:
        raise SystemExit('nothing changed')
    payload = a.out + '.payload.zip'
    # the player's inflate reads no further than an entry's compressed size, and some
    # streams make it want bits past the end: those files go in stored (any player takes those)
    tmp = tempfile.mkdtemp(prefix='make-update.')
    try:
        tool = inflate_check_tool(tmp)
        write_payload(payload, put, ())
        stored = set(player_unpacks(tool, payload, put))
        if stored:
            write_payload(payload, put, stored)
            still = player_unpacks(tool, payload, put)
            if still:
                os.unlink(payload)
                raise SystemExit('the player would not unpack: ' + ', '.join(still))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    for p in sorted(stored):
        print(f'stored, not deflated (the player\'s inflate fails on its stream): {p}')
    zb = open(payload, 'rb').read()
    notes = json.load(open(a.notes, encoding='utf-8')) if a.notes else {}
    man = {
        'product': 'GabagoolOS',
        'version': a.version,
        'min_from': a.min_from or '',
        'build_date': a.build_date or datetime.date.today().isoformat(),
        'channel': 'stable',
        'zip': {'url': '', 'size': len(zb), 'sha256': hashlib.sha256(zb).hexdigest()},
        'files': [{'path': p, 'size': len(put[p]), 'sha256': hashlib.sha256(put[p]).hexdigest()} for p in sorted(put)],
        'needs_boot_menu': bool(a.boot_menu),
        'next_key': '',
    }
    # Left out when empty: players up to 1.2.3 read an empty list or object as a broken
    # manifest and refuse the update. Without the keys they take it.
    # --empty-lists writes them all the same: an update those players must go on refusing
    # (one whose install has not been tried on a player yet).
    if remove or a.empty_lists:
        man['remove'] = remove
    if notes or a.empty_lists:
        man['notes'] = notes
    with open(a.out + '.manifest.json', 'wb') as f:
        f.write(json.dumps(man, ensure_ascii=False, separators=(',', ':')).encode('utf-8'))
    print(f'{a.out}.manifest.json: {len(put)} files ({len(stored)} stored), {len(remove)} to remove; '
          f'payload {len(zb)} bytes, every file checked through the player\'s inflate')


def sign(key, out):
    subprocess.run([openssl(), 'pkeyutl', '-sign', '-inkey', key, '-rawin', '-in', out + '.manifest.json',
                    '-out', out + '.manifest.sig'], check=True)


def pack(out):
    m = open(out + '.manifest.json', 'rb').read()
    s = open(out + '.manifest.sig', 'rb').read()
    z = open(out + '.payload.zip', 'rb').read()
    if len(s) != 64:
        raise SystemExit('the signature is not 64 bytes: is the key Ed25519?')
    with open(out + '.gbupdate', 'wb') as f:
        f.write(MAGIC + struct.pack('<II', len(m), len(s)) + m + s + z)
    print(out + '.gbupdate', len(MAGIC) + 8 + len(m) + len(s) + len(z), 'bytes')


def feed(gbupdate):
    b = open(gbupdate, 'rb').read()
    if b[:12] != MAGIC:
        raise SystemExit('not a .gbupdate')
    mlen, = struct.unpack('<I', b[12:16])
    man = json.loads(b[20:20 + mlen].decode('utf-8'))
    name = os.path.basename(gbupdate)
    if not set(name) <= set('abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-') or len(name) > 80:
        raise SystemExit(f'the player takes only plain names (letters, digits, . _ -): {name!r}')
    out = os.path.join(os.path.dirname(os.path.abspath(gbupdate)), 'gabagoolOS-update.txt')
    with open(out, 'w', encoding='ascii', newline='\n') as f:
        f.write(f"GBFEED1\nversion {man['version']}\nfile {name}\nsize {len(b)}\n")
    print(out, man['version'], name, len(b), 'bytes')


def pubkey(key):
    der = subprocess.run([openssl(), 'pkey', '-in', key, '-pubout', '-outform', 'DER'], check=True,
                         capture_output=True).stdout
    raw = der[-32:]
    if len(der) != 44:
        raise SystemExit('not an Ed25519 key')
    print('#define SL_OTA_KEY_SET 1')
    print('#define SL_OTA_KEY { ' + ', '.join('0x%02x' % b for b in raw) + ' }')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('pubkey'); p.add_argument('key')
    for name in ('build', 'all'):
        p = sp.add_parser(name)
        p.add_argument('--zip', required=True)
        p.add_argument('--version', required=True)
        p.add_argument('--min-from')
        p.add_argument('--from', dest='from_zip')
        p.add_argument('--notes')
        p.add_argument('--build-date')
        p.add_argument('--boot-menu', action='store_true')
        p.add_argument('--empty-lists', action='store_true')
        p.add_argument('-o', dest='out', required=True)
        if name == 'all':
            p.add_argument('--key', required=True)
    p = sp.add_parser('sign'); p.add_argument('--key', required=True); p.add_argument('out')
    p = sp.add_parser('pack'); p.add_argument('out')
    p = sp.add_parser('feed'); p.add_argument('gbupdate')
    a = ap.parse_args()
    if a.cmd == 'pubkey': pubkey(a.key)
    elif a.cmd == 'build': build(a)
    elif a.cmd == 'sign': sign(a.key, a.out)
    elif a.cmd == 'pack': pack(a.out)
    elif a.cmd == 'feed': feed(a.gbupdate)
    else: build(a); sign(a.key, a.out); pack(a.out)


if __name__ == '__main__':
    main()
