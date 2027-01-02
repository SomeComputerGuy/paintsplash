import os
import plistlib
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
MAC = sys.platform == "darwin"
failed = []


def check(name, ok, more=""):
    print(("ok     " if ok else "FAILED ") + name + (": " + more if more else ""), flush=True)
    if not ok:
        failed.append(name)
    return ok


def picture(path):
    d = open(path, "rb").read()
    at, body, w, h = 8, b"", 0, 0
    while at < len(d):
        n, kind = struct.unpack(">I4s", d[at:at + 8])
        if kind == b"IHDR":
            w, h = struct.unpack(">II", d[at + 8:at + 16])
        if kind == b"IDAT":
            body += d[at + 8:at + 8 + n]
        at += 12 + n
    raw = zlib.decompress(body)
    return w, h, lambda x, y: tuple(raw[y * (w * 4 + 1) + 1 + 4 * x:][:3])


def near(a, b, by=6):
    return all(abs(x - y) <= by for x, y in zip(a, b))


class Run:
    def __init__(self, program, home, words, **more):
        self.home, self.out = home, os.path.join(home, "out-%d.txt" % time.monotonic_ns())
        env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_STATE_HOME=home + "/state", **more)
        self.p = subprocess.Popen([program] + words, env=env, stdout=open(self.out, "w"), stderr=subprocess.STDOUT)

    def text(self):
        return open(self.out, errors="replace").read()

    def wait(self, pattern, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if m := re.search(pattern, self.text(), re.M):
                return m
            if self.p.poll() is not None:
                break
            time.sleep(0.2)
        return re.search(pattern, self.text(), re.M)

    def stop(self):
        self.p.send_signal(signal.SIGTERM)
        try:
            return self.p.wait(30)
        except subprocess.TimeoutExpired:
            self.p.kill()
            return "does not end"

    def show(self):
        print("---- output\n" + re.sub(r"(?m)^.*(test game: (alive|second) |device extensions:).*\n", "", self.text())[-9000:] + "\n----", flush=True)


def make_home(work, name):
    data = work + "/" + name + ("/Library/Application Support/PaintSplash" if MAC else "/data/paintsplash")
    os.makedirs(data)
    with open(data + "/settings", "w") as f:
        f.write("auto_update=0\n")  # a release would stop at the question about updates


def make_game(folder, *words):
    return subprocess.run([sys.executable, os.path.join(HERE, "test_game.py"), folder, *words], check=True, capture_output=True, text=True).stdout.splitlines()


def game_code(program, work, graphics):
    lines = make_game(work + "/game")
    more = dict(PAINTSPLASH_SELFTEST="1", PAINTSPLASH_DUMP_FRAMES="60,90") if graphics else {}
    run = Run(program, work + "/home", [work + "/game"], **more)
    ok = check("the game code is made and starts", bool(run.wait(re.escape(lines[-1]), 300)))
    for line in lines:
        ok &= check(line, line in run.text())
    ok &= check("the game goes on", bool(run.wait(r"test game: alive 12$", 30)))
    if graphics:
        drawing(run, work + "/home")
    code = run.stop()
    ok &= check("the program ends when asked", code == 0, str(code))
    if not ok:
        run.show()
    run = Run(program, work + "/home", [work + "/game"])
    began = time.monotonic()
    ok = check("the second start uses the code that is there", bool(run.wait(re.escape(lines[-1]), 60)), "%.1f s" % (time.monotonic() - began))
    run.stop()
    if not ok:
        run.show()


def drawing(run, home):
    ok = check("the renderer runs", bool(run.wait(r"\[selftest\] frame 300", 90)))
    state = home + ("/Library/Logs/PaintSplash" if MAC else "/state/paintsplash")
    file = state + "/frame_90.png"
    if check("a frame is written", os.path.exists(file)):
        w, h, at = picture(file)
        def left(x, y):
            return at(int(w * (0.025 + 0.45 * (x + 0.5) / 256)), int(h * (0.9 - 0.8 * (y + 0.5) / 256)))
        for x, y in ((16, 16), (48, 16), (144, 208), (240, 240)):
            want, got = (x, y, 255 if (x // 32 + y // 32) & 1 else 64), left(x, y)
            ok &= check("picture at %d,%d" % (x, y), near(got, want), "%s, wanted %s" % (got, want))
        for bx, by in ((2, 2), (9, 4), (14, 13)):
            r, g, b = bx * 2, by * 4, ((bx ^ by) & 1) * 31
            want = (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)
            got = at(int(w * (0.525 + 0.45 * (bx + 0.5) / 16)), int(h * (0.9 - 0.8 * (by + 0.5) / 16)))
            ok &= check("packed picture at %d,%d" % (bx, by), near(got, want), "%s, wanted %s" % (got, want))
        for x, y, want in ((0.02, 0.5, (255, 255, 255)), (0.5, 0.05, (255, 255, 255)), (0.98, 0.5, (255, 255, 255)), (0.27, 0.27, (10, 10, 64))):
            got = at(int(w * (0.3 + 0.4 * x)), int(h * (0.09 - 0.08 * y)))
            ok &= check("edge colour at %s,%s" % (x, y), near(got, want, 10), "%s, wanted %s" % (got, want))
    if MAC:
        m = run.wait(r"\[selftest\] settings (\d+)x(\d+) in a window of (\d+)x(\d+)", 30)
        ok &= check("the settings fill the window", bool(m) and int(m[1]) > 1 and m.groups()[:2] == m.groups()[2:], m[0] if m else "silent")
        speed = {}
        for window, covered in (("visible", "0"), ("minimised", "1")):
            m = run.wait(r"\[selftest\] %s: covered (\d), ([\d.]+) frames a second" % window, 60)
            speed[window] = float(m[2]) if m and m[1] == covered else 0
            print(m[0] if m else window + ": silent", flush=True)
        ok &= check("the visible game runs", speed["visible"] >= 5)
        ok &= check("the game keeps its speed while minimised", speed["minimised"] >= max(0.5 * speed["visible"], 4))
    print("".join(l + "\n" for l in run.text().splitlines() if re.search(r"\[selftest\] frame|\[vk\] (device: |.*swapchain|the window)|\[window\]|\[gpu-clock\]|\[mvk", l)), end="")
    if not ok:
        run.show()


def states(program, work):
    make_game(work + "/frames", "--frames")
    run = Run(program, work + "/home2", [work + "/frames"], PAINTSPLASH_STATE_SAVE_AT="60:1", PAINTSPLASH_STATE_LOAD_AT="300:1")
    ok = check("a state is written", bool(run.wait(r"\[savestate\].*written", 300)))
    ok &= check("the threads are elsewhere before the load", bool(run.wait(r"test game: second 60$", 60)))
    ok &= check("the state is loaded", bool(run.wait(r"\[savestate\].*restored in", 60)))
    time.sleep(3)
    after = run.text().rsplit("restored in", 1)[-1]
    for who, most in (("second", 49), ("alive", 100)):
        n = re.search(r"test game: %s (\d+)$" % who, after, re.M)
        ok &= check("thread %s goes on from the state" % who, bool(n) and int(n[1]) <= most, n[1] if n else "silent")
    code = run.stop()
    ok &= check("the program ends when asked after a load", code == 0, str(code))
    if not ok:
        run.show()


def main(given):
    work = os.path.realpath(tempfile.mkdtemp())
    make_home(work, "home")
    make_home(work, "home2")
    program = os.path.abspath(given)
    if given.endswith(".zip"):
        subprocess.run(["ditto", "-x", "-k", given, work + "/app"], check=True)
        app = work + "/app/PaintSplash.app"
        subprocess.run(["codesign", "--verify", "--deep", "--strict", "--verbose=2", app], check=True)
        info = plistlib.load(open(app + "/Contents/Info.plist", "rb"))
        check("the app names its program", info["CFBundleExecutable"] == "paintsplash" and os.path.exists(app + "/Contents/Resources/paintsplash.icns"))
        program = app + "/Contents/MacOS/paintsplash"
    try:
        game_code(program, work, "--no-graphics" not in sys.argv)
        states(program, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("%d failed" % len(failed))
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
