"""Rewrite the game's Java code so every network call fails the way it does with no connection.
Needed because removing the INTERNET permission alone makes Android throw SecurityException, which old SDKs don't catch.
Also hides the navigation buttons while playing, since this is where the Java code gets edited."""
import re, subprocess, tempfile
from pathlib import Path
TOOLS = Path(__file__).resolve().parent / "tools"
CM = "Landroid/net/ConnectivityManager;"
CALL = re.compile(r"invoke-(?:virtual|interface|static)(/range)? (\{[^}]*\}), (L[^;]+;)->(\w+)\(([^)]*)\)(\S+)")
HTTP = {"Lorg/apache/http/client/HttpClient;", "Lorg/apache/http/impl/client/DefaultHttpClient;", "Lorg/apache/http/impl/client/AbstractHttpClient;", "Landroid/net/http/AndroidHttpClient;"}

def wanted(cls, name):
    return (cls == "Ljava/net/URL;" and name in ("openConnection", "openStream") or cls in HTTP and name == "execute"
            or cls == "Ljava/net/InetAddress;" and name in ("getByName", "getAllByName") or cls == CM and name in ("getActiveNetworkInfo", "getNetworkInfo", "getAllNetworkInfo", "getAllNetworks"))

def rewrite(dex: bytes) -> bytes:
    with tempfile.TemporaryDirectory() as t:
        t = Path(t); (t / "in.dex").write_bytes(dex); stubs, n = {}, 0
        subprocess.run(["java", "-jar", TOOLS / "baksmali.jar", "d", "-a", "22", "-o", t / "s", t / "in.dex"], check=True)
        def sub(m):
            nonlocal n
            rng, regs, cls, name, args, ret = m.groups()
            if not wanted(cls, name): return m[0]
            n += 1; sig = f"{name}({'' if cls == 'Ljava/net/InetAddress;' else cls}{args}){ret}"
            if name.startswith("getAll") and cls == CM: body = f"    const/4 v0, 0x0\n    new-array v0, v0, {ret}\n    return-object v0"
            elif name == "getActiveNetworkInfo" or name == "getNetworkInfo" and args != "I": body = "    const/4 v0, 0x0\n    return-object v0"
            elif name == "getNetworkInfo":  # a disconnected network of the requested type
                body = ('    new-instance v0, Landroid/net/NetworkInfo;\n    const/4 v1, 0x0\n    const-string v2, ""\n'
                        "    invoke-direct {v0, p1, v1, v2, v2}, Landroid/net/NetworkInfo;-><init>(IILjava/lang/String;Ljava/lang/String;)V\n    return-object v0")
            else: body = ('    new-instance v0, Ljava/net/UnknownHostException;\n    const-string v1, "offline build"\n'
                          "    invoke-direct {v0, v1}, Ljava/net/UnknownHostException;-><init>(Ljava/lang/String;)V\n    throw v0")
            stubs[sig] = f".method public static {sig}\n    .locals 3\n{body}\n.end method\n"
            return f"invoke-static{rng or ''} {regs}, Loffline/Net;->{sig}"
        for f in (t / "s").rglob("*.smali"):
            a = f.read_text(); b = CALL.sub(sub, a)
            # A constructor can't be swapped for a static call, so fail just before it, inside the same try block.
            b = re.sub(r"(?m)^( *)(invoke-direct \{[^}]*\}, Ljava/net/Socket;-><init>\(Ljava/lang/String;I\)V)", r"\1invoke-static {}, Loffline/Net;->fail()V\n\n\1\2", b)
            if a != b: f.write_text(b)
        # Play Games sign-in runs inside Google's app, which does have internet: report "failed" at once instead.
        g = t / "s/com/google/example/games/basegameutils/GameHelper.smali"; me = "Lcom/google/example/games/basegameutils/GameHelper;"
        a, k = re.subn(r"(?ms)^\.method public beginUserInitiatedSignIn\(Z\)V.*?^\.end method", ".method public beginUserInitiatedSignIn(Z)V\n    .locals 1\n"
                       "    const/4 v0, 0x0\n    invoke-virtual {p0, v0}, " + me + "->notifyListener(Z)V\n    return-void\n.end method", g.read_text())
        assert k == 1; g.write_text(a)
        # Immersive mode, set before the drawing surface exists and again whenever the game regains focus.
        g = t / "s/com/epicgames/virtuos/UnrealEngine3/UE3JavaApp.smali"
        a, k = re.subn(r"(?ms)(^\.method (?:protected onResume\(\)V|public onWindowFocusChanged\(Z\)V)\n.*?^    \.prologue\n)",
                       r"\1    invoke-static/range {p0 .. p0}, Loffline/Net;->immersive(Landroid/app/Activity;)V\n", g.read_text())
        assert k == 2; g.write_text(a)
        stubs["immersive"] = (".method public static immersive(Landroid/app/Activity;)V\n    .locals 2\n    invoke-virtual {p0}, Landroid/app/Activity;->getWindow()Landroid/view/Window;\n"
                              "    move-result-object v0\n    invoke-virtual {v0}, Landroid/view/Window;->getDecorView()Landroid/view/View;\n    move-result-object v0\n    const/16 v1, 0x1706\n"
                              "    invoke-virtual {v0, v1}, Landroid/view/View;->setSystemUiVisibility(I)V\n    return-void\n.end method\n")
        stubs["fail"] = ('.method public static fail()V\n    .locals 2\n    new-instance v0, Ljava/net/UnknownHostException;\n    const-string v1, "offline build"\n'
                         "    invoke-direct {v0, v1}, Ljava/net/UnknownHostException;-><init>(Ljava/lang/String;)V\n    throw v0\n.end method\n")
        (t / "s/offline").mkdir(); (t / "s/offline/Net.smali").write_text(".class public final Loffline/Net;\n.super Ljava/lang/Object;\n\n" + "\n".join(stubs.values()))
        subprocess.run(["java", "-jar", TOOLS / "smali.jar", "a", "-a", "22", "-o", t / "out.dex", t / "s"], check=True)
        # Check: read it back and make sure no direct call is left.
        subprocess.run(["java", "-jar", TOOLS / "baksmali.jar", "d", "-a", "22", "-o", t / "v", t / "out.dex"], check=True)
        left = [m[0] for f in (t / "v").rglob("*.smali") for m in CALL.finditer(f.read_text()) if wanted(m[3], m[4])]
        assert n and not left, left[:5]
        print(f"{n} network calls redirected to {len(stubs)} stand-ins, none left")
        return (t / "out.dex").read_bytes()
