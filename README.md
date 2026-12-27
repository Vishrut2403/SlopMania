# SlopMania

*WWE Immortals, back from the dead on Mali phones.*

**This project is intentionally slop.** WWE Immortals was shut down in 2019, nostalgia got the best of me, and I wanted to play it again so I let Claude rain carnage and here we are. It's mostly AI-written, it does one thing for one game, and it worked on my phone. Expect nothing more. Maybe I will tinker to have fun lol.

## What it does

The PowerVR build of WWE Immortals 2.6.3 ships PVRTC textures, which Mali GPUs can't read. This is a tiny library that sits between the game and the graphics driver:

- when the game asks what the GPU supports, it adds PVRTC to the answer
- when the game uploads a PVRTC texture, it unpacks it and re-compresses it to ETC2, which Mali can read, using all CPU cores. GPUs without ETC2 get plain RGBA

Everything else goes straight to the real driver.

It also cuts the game off from the internet. The servers are dead, the old ad trackers aren't worth talking to, and the game can hang looking for files that no longer exist. The patch removes the internet permission and makes every network call answer "no connection", so you can leave your Wi-Fi on while you play.

And it uses more of your screen: the game was stuck at 1.86:1, now it goes up to 2.03:1 with the navigation buttons hidden (swipe from the edge to get them back). Any wider and the menu artwork runs out. That's `MAX_ASPECT` in `patch.py` if you want to try.

**Tested on:** one Galaxy A33 (Mali-G68, Android 16). Menus and two arenas looked right at about 60 fps in a short test. That is the entire test matrix.

## What you need

- your own copy of the original 2.6.3 PowerVR APK and its two OBB files. **There are no game files here**
- a phone that still runs 32-bit apps: `adb shell getprop ro.product.cpu.abilist` must list `armeabi-v7a`
- Python 3.8+, `clang`, `lld`, a JDK and `adb`
- `smali-2.5.2.jar` and `baksmali-2.5.2.jar` from [the smali downloads page](https://bitbucket.org/JesusFreke/smali/downloads/), saved as `tools/smali.jar` and `tools/baksmali.jar`

## Use

Uninstall any existing copy of the game first. That deletes its save.

```sh
python3 patch.py your-own.apk
adb install --bypass-low-target-sdk-block build/patched.apk

P=com.wb.wwe.brawler2014
adb shell mkdir -p /sdcard/Android/obb/$P
adb push main.5109.$P.obb patch.5109.$P.obb /sdcard/Android/obb/$P/
adb shell "chmod 775 /sdcard/Android/obb/$P; chmod 664 /sdcard/Android/obb/$P/*.obb"
```

Skip the `chmod` and the game crashes on launch. The first launch after the permission screen may drop you back to the home screen; just open it again. Only the single-player part works.

## Known slop

- Textures get compressed twice, so they lose a little quality. I can't see it.
- ETC2 textures still take up to 4 times the memory of the originals. The game used about 430 MB at the start of a match.
- The library is compiled for ARMv8 CPUs running 32-bit code, so it won't work on really old phones.
- Sound, long sessions, the store and later arenas are untested.
- No support, no roadmap. Fork it if you want it to be good.

## Legal

Unofficial fan project, not affiliated with or endorsed by WWE, Warner Bros., NetherRealm Studios or Imagination Technologies. All trademarks belong to their owners.

MIT licensed. The PVRTC decoder is based on Imagination's [PowerVR Native SDK](https://github.com/powervr-graphics/Native_SDK), also MIT.
