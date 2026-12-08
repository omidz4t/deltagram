#!/bin/bash
set -euo pipefail
test "$(. /etc/os-release; echo "$VERSION_ID")" = 13
mkdir -p /build/archives/partial /build/lists/partial /build/debian /output
apt_options=(-o Dir::State::lists=/build/lists -o Dir::Cache::archives=/build/archives
  -o Dir::Cache::pkgcache=/build/pkgcache -o Dir::Cache::srcpkgcache=/build/srcpkgcache)
DEBIAN_PKGS=(
  libc6 musl-dev binutils patchelf squashfs-tools python3
  libwebkitgtk-6.0-4 libgtk-4-1 libegl1 libglx0 libgl1 libopengl0 libgbm1 libxkbcommon-x11-0
  glib-networking libglib2.0-bin ca-certificates fonts-dejavu-core xvfb xauth
  libbz2-1.0 libselinux1 libpcre2-8-0 libaudit1 libcap2 libcap-ng0 libmount1 libblkid1
  libsystemd0 liblzma5 libzstd1 libzstd-dev zlib1g libmd0 libbsd0 libnettle8t64 libgmp10
)
PKG_STAMP=$(printf '%s\n' "${DEBIAN_PKGS[@]}" | sha256sum | cut -d" " -f1)
if [[ "${DELTA_REFRESH_DEBIAN:-0}" == 1 ]] \
   || [[ ! -f /build/debian/.packages-stamp ]] \
   || [[ "$(cat /build/debian/.packages-stamp)" != "$PKG_STAMP" ]]; then
  apt-get "${apt_options[@]}" update
  apt-get "${apt_options[@]}" -y --download-only --reinstall --no-install-recommends install \
    "${DEBIAN_PKGS[@]}"
  for package in /build/archives/*.deb; do dpkg-deb -x "$package" /build/debian; done
  printf '%s\n' "$PKG_STAMP" > /build/debian/.packages-stamp
else
  echo "Using cached Debian 13 runtime in /build/debian (set DELTA_REFRESH_DEBIAN=1 to refresh)"
fi
export LD_LIBRARY_PATH=/build/debian/usr/lib/x86_64-linux-gnu
export PYTHONHOME=/build/debian/usr
/build/debian/usr/bin/python3 /builder/package.py
ZSTD_LEVEL=9
if [[ "${DELTA_FAST_SQUASHFS:-0}" == 1 ]]; then
  ZSTD_LEVEL=3
fi
/build/debian/usr/bin/python3 - "$ZSTD_LEVEL" <<'PY'
import concurrent.futures, ctypes, os, pathlib, struct, sys

level = int(sys.argv[1])
app = pathlib.Path('/build/AppDir')
out_path = pathlib.Path('/build/payload.dgz')
CHUNK_SIZE = 4 * 1024 * 1024  # 4 MiB chunks for high parallel extraction throughput

libzstd = ctypes.CDLL('/build/debian/usr/lib/x86_64-linux-gnu/libzstd.so.1')
libzstd.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
libzstd.ZSTD_compressBound.restype = ctypes.c_size_t
libzstd.ZSTD_compress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
libzstd.ZSTD_compress.restype = ctypes.c_size_t
libzstd.ZSTD_isError.argtypes = [ctypes.c_size_t]
libzstd.ZSTD_isError.restype = ctypes.c_uint

dirs = []
symlinks = []
files = []
for root, dirnames, filenames in os.walk(app):
    dirnames.sort()
    filenames.sort()
    rpath = pathlib.Path(root)
    for d in list(dirnames):
        p = rpath / d
        rel = p.relative_to(app).as_posix()
        if p.is_symlink():
            symlinks.append((rel, os.readlink(p)))
            dirnames.remove(d)
        else:
            dirs.append(rel)
    for f in filenames:
        p = rpath / f
        rel = p.relative_to(app).as_posix()
        if p.is_symlink():
            symlinks.append((rel, os.readlink(p)))
        else:
            st = p.lstat()
            files.append((rel, st.st_mode & 0o777, st.st_size, p))

chunk_specs = []
for fidx, (rel, mode, fsz, fpath) in enumerate(files):
    off = 0
    while off < fsz:
        rsz = min(CHUNK_SIZE, fsz - off)
        chunk_specs.append((fidx, off, rsz, fpath))
        off += rsz

def compress_chunk(spec):
    fidx, off, rsz, fpath = spec
    with open(fpath, 'rb') as fp:
        fp.seek(off)
        raw = fp.read(rsz)
    bound = libzstd.ZSTD_compressBound(len(raw))
    dst = ctypes.create_string_buffer(bound)
    csz = libzstd.ZSTD_compress(dst, bound, raw, len(raw), level)
    if libzstd.ZSTD_isError(csz):
        raise RuntimeError(f'ZSTD_compress failed on {fpath}')
    return (fidx, off, len(raw), dst.raw[:csz])

with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
    compressed = list(pool.map(compress_chunk, chunk_specs))

hdr = bytearray()
hdr += struct.pack('<I', len(dirs))
for d in dirs:
    b = d.encode('utf-8')
    hdr += struct.pack('<H', len(b)) + b
hdr += struct.pack('<I', len(symlinks))
for l, t in symlinks:
    lb, tb = l.encode('utf-8'), t.encode('utf-8')
    hdr += struct.pack('<H', len(lb)) + lb + struct.pack('<H', len(tb)) + tb
hdr += struct.pack('<I', len(files))
for rel, mode, fsz, _ in files:
    b = rel.encode('utf-8')
    hdr += struct.pack('<H', len(b)) + b + struct.pack('<IQ', mode, fsz)
hdr += struct.pack('<I', len(compressed))
data_start = 8 + len(hdr) + len(compressed) * 36
cursor = data_start
for fidx, off, rsz, cbytes in compressed:
    hdr += struct.pack('<IQQQQ', fidx, off, rsz, cursor, len(cbytes))
    cursor += len(cbytes)

with out_path.open('wb') as out:
    out.write(b'DGZ1')
    out.write(struct.pack('<I', len(hdr)))
    out.write(hdr)
    for _, _, _, cbytes in compressed:
        out.write(cbytes)

raw_total = sum(fsz for _, _, fsz, _ in files)
print(f'DGZ1 packed {len(files)} files ({raw_total/1e6:.1f} MB -> {out_path.stat().st_size/1e6:.1f} MB, zstd-{level}, {len(compressed)} chunks)')
PY
unset LD_LIBRARY_PATH PYTHONHOME
musl=/build/debian/usr/lib/x86_64-linux-musl
PAYLOAD_HASH=$(sha256sum /build/payload.dgz | cut -d" " -f1)
"$CC" -DDELTA_TEL_RUNTIME_ID="\"$PAYLOAD_HASH\"" -DDELTA_TEL_ZSTD -Os -fno-pie -ffunction-sections -fdata-sections -nostdinc \
  -isystem /build/debian/usr/include/x86_64-linux-musl \
  -I/build/debian/usr/include \
  -c /builder/launcher.c -o /build/launcher.o
"$CC" -static -no-pie -nostdlib -Wl,--gc-sections -o /build/launcher \
  "$musl/crt1.o" "$musl/crti.o" /build/launcher.o /build/debian/usr/lib/x86_64-linux-gnu/libzstd.a \
  -L"$musl" -lc \
  "$("$CC" -print-libgcc-file-name)" "$musl/crtn.o"
export LD_LIBRARY_PATH=/build/debian/usr/lib/x86_64-linux-gnu
export PYTHONHOME=/build/debian/usr
/build/debian/usr/bin/strip /build/launcher
export PATH=/usr/bin:/bin
if /build/debian/usr/bin/readelf -l /build/launcher | grep -q INTERP; then
  echo 'Launcher unexpectedly requires a dynamic interpreter' >&2; exit 1
fi
/build/debian/usr/bin/python3 - <<'PY'
import hashlib, pathlib, shutil, struct
version = pathlib.Path('/input/deltagram.version').read_text().strip()
target = pathlib.Path('/output') / '.deltagram.tmp'
with target.open('wb') as out:
    for name in ('/build/launcher', '/build/payload.dgz'):
        with open(name, 'rb') as source: shutil.copyfileobj(source, out)
    length = pathlib.Path('/build/payload.dgz').stat().st_size
    out.write(struct.pack('<Q', length))
target.chmod(0o755)
size = target.stat().st_size
digest = hashlib.file_digest(target.open('rb'), 'sha256').hexdigest()
target = target.replace(target.with_name('deltagram'))
target.with_suffix('.sha256').write_text(f'{digest}  {target.name}\n')
target.with_suffix('.version').write_text(version + '\n')
print(f'BUILT {target.name}: {size} bytes ({size / 1_000_000:.2f} MB)')
PY
