#!/usr/bin/env python3
"""Build the shim, point the game at it, repack and sign. Usage: patch.py your-own-2.6.3.apk
Needs clang, lld, a JDK, and smali.jar + baksmali.jar in tools/ (see README). No NDK."""
import hashlib, subprocess, sys, zipfile
from pathlib import Path

R = Path(__file__).resolve().parent
sys.path.insert(0, str(R))
import nonet
B = R / "build"
SRC, TMP, OUT, KEY = Path(sys.argv[1]) if len(sys.argv) == 2 else sys.exit(__doc__), B / "unsigned.apk", B / "patched.apk", B / "debug.keystore"
GAME, SHIM = "lib/armeabi-v7a/libWWEImmortals.so", "lib/armeabi-v7a/libGLESvP.so"
OLD, NEW = b"libGLESv2.so\0", b"libGLESvP.so\0"
# Same-length rename: Android ignores permissions it doesn't know, so the app loses internet access.
NET, NONET = "android.permission.INTERNET", "android.permission.INTERNEX"
CC = ["clang", "--target=armv7a-linux-androideabi21", "-mcpu=cortex-a55", "-mfloat-abi=softfp", "-mfpu=neon-fp-armv8", "-O3",
      "-ffreestanding", "-fPIC", "-fvisibility=hidden", "-shared", "-nostdlib", "-fuse-ld=lld", "-Wl,--hash-style=both", "-Wl,-z,max-page-size=4096"]

def run(*a): subprocess.run([str(x) for x in a], check=True)

if hashlib.sha256(SRC.read_bytes()).hexdigest() != "2fcc93c6b263387a63f2c423f91691687c2dada33c437c9a52ac7c229bf94ca6":
    sys.exit("Not the original, unmodified 2.6.3 PowerVR APK this was written for.")
if missing := [j for j in ("smali.jar", "baksmali.jar") if not (nonet.TOOLS / j).exists()]:
    sys.exit(f"Missing in tools/: {', '.join(missing)}. See README.")
B.mkdir(exist_ok=True)
stubs = []  # empty stand-ins: the linker only needs the names, the phone has the real ones
(B / "empty.c").write_text("")
for lib in ("GLESv2", "log", "dl", "c"):
    stubs.append(B / f"lib{lib}.so")
    run(*CC, f"-Wl,-soname,lib{lib}.so", B / "empty.c", "-o", stubs[-1])
run(*CC, "-Wall", "-Wno-incompatible-library-redeclaration", "-Wl,-soname,libGLESvP.so", R / "shim.c", *stubs, "-o", B / "libGLESvP.so")

with zipfile.ZipFile(SRC) as i, zipfile.ZipFile(TMP, "w") as o:
    for e in i.infolist():
        if e.filename.startswith("META-INF/"): continue  # old signature
        d = i.read(e)
        if e.filename == GAME:
            assert d.count(OLD) == 1
            d = d.replace(OLD, NEW)
        if e.filename == "classes.dex": d = nonet.rewrite(d)
        if e.filename == "AndroidManifest.xml":
            enc = next(x for x in ("utf-8", "utf-16-le") if NET.encode(x) in d)
            assert d.count(NET.encode(enc)) == 1
            d = d.replace(NET.encode(enc), NONET.encode(enc))
        n = zipfile.ZipInfo(e.filename, e.date_time)
        n.compress_type, n.external_attr = e.compress_type, e.external_attr
        o.writestr(n, d)
    o.write(B / "libGLESvP.so", SHIM, zipfile.ZIP_DEFLATED)
if not KEY.exists():
    run("keytool", "-genkeypair", "-keystore", KEY, "-storepass", "android", "-alias", "k", "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000", "-dname", "CN=local build")
run("jarsigner", "-keystore", KEY, "-storepass", "android", "-sigalg", "SHA256withRSA", "-digestalg", "SHA-256", "-signedjar", OUT, TMP, "k")
TMP.unlink()
print("\nDone:", OUT, "\nKeep build/debug.keystore: without it you can't update the app without losing your save.")
