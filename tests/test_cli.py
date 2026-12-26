#!/usr/bin/env python3
"""End-to-end tests of the goliath CLI and libretro frontend. Usage: test_cli.py BUILD_DIR"""
import glob, json, os, shutil, stat, subprocess, sys, tempfile, unittest, zipfile

BUILD = os.path.abspath(sys.argv.pop(1) if len(sys.argv) > 1 else "build")
GOL = os.path.join(BUILD, "goliath")


class Cli(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.bin = os.path.join(self.tmp, "fakebin")
        os.mkdir(self.bin)
        self.env = dict(os.environ, GOLIATH_CONFIG_DIR=self.p("cfg"), GOLIATH_DATA_DIR=self.p("data"),
                        PATH=self.bin + os.pathsep + "/usr/bin:/bin")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def p(self, *a):
        return os.path.join(self.tmp, *a)

    def write(self, name, data, mode=0o644):
        path = self.p(name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        os.chmod(path, mode)
        return path

    def fake(self, name):
        """A stand-in backend program that records its argv and environment."""
        return self.write("fakebin/" + name,
                          b'#!/bin/sh\necho "PROG=$0"\nfor a; do echo "ARG=$a"; done\n'
                          b'env | grep -E "^(WINEPREFIX|STEAM_COMPAT|DPREFIX|ANDROID_APP|FORK)" || true\n', 0o755)

    def gol(self, *args, code=0, **kw):
        r = subprocess.run([GOL, *args], env=self.env, capture_output=True, text=True, **kw)
        if code is not None:
            self.assertEqual(r.returncode, code, f"{args}: {r.stdout}{r.stderr}")
        return r

    def exe(self, name="app.exe"):
        d = bytearray(512)
        d[0:2] = b"MZ"; d[60] = 128; d[128:134] = b"PE\0\0\x64\x86"
        return self.write(name, bytes(d))

    def apk(self):
        path = self.p("a.apk")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("classes.dex", "x" * 5000)
            z.writestr("AndroidManifest.xml", "x")
        return path

    def test_identify(self):
        j = json.loads(self.gol("identify", "--json", self.exe()).stdout)
        self.assertEqual((j["kind"], j["arch"], j["backend"]), ("windows", "x86_64", "wine"))
        self.assertEqual(json.loads(self.gol("identify", "--json", self.apk()).stdout)["kind"], "android")
        self.gol("identify", self.write("junk.txt", b"hello"), code=1)

    def test_native_elf_and_script_with_args(self):
        r = self.gol("run", "/bin/echo", "--", "a b", "{app}", "$(id)")
        self.assertEqual(r.stdout, "a b {app} $(id)\n")
        s = self.write("s.sh", b"#!/bin/sh\necho ran $1; exit 7\n")
        self.assertEqual(self.gol("run", s, "x", code=7).stdout, "ran x\n")

    def test_windows_via_wine(self):
        self.fake("wine")
        app = self.exe("My {prefix} app.exe")
        out = self.gol("run", app, "--", "-x", "two words").stdout
        self.assertIn(f"ARG={app}\nARG=-x\nARG=two words\n", out)
        prefix = [l for l in out.splitlines() if l.startswith("WINEPREFIX=")][0].split("=", 1)[1]
        self.assertTrue(os.path.isdir(prefix))
        self.assertTrue(prefix.startswith(self.p("data", "prefixes", "wine")))
        msi = self.write("s.msi", b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1" + bytes(100))
        self.assertIn("ARG=msiexec\nARG=/i\n", self.gol("run", msi).stdout)

    def test_missing_backend_is_reported(self):
        r = self.gol("run", self.apk(), code=2)
        self.assertIn("backend install atl", r.stderr)
        self.assertIn("missing :", self.gol("run", "--dry-run", self.apk()).stdout)

    def test_macho_darling_and_ios(self):
        m = bytearray(64); m[0:4] = b"\xcf\xfa\xed\xfe"; m[4:8] = b"\x07\x00\x00\x01"
        app = self.write("tool", bytes(m))
        self.fake("darling")
        out = self.gol("run", app).stdout
        self.assertIn(f"ARG=shell\nARG=/Volumes/SystemRoot{app}\n", out)
        self.assertIn("DPREFIX=", out)
        ipa = self.p("g.ipa")
        with zipfile.ZipFile(ipa, "w") as z:
            z.writestr("Payload/G.app/G", "x")
        self.fake("touchHLE")
        self.assertIn(f"ARG={ipa}", self.gol("run", ipa).stdout)

    def test_fork_from_local_source_with_build(self):
        src = self.p("forksrc")
        self.write("forksrc/wine.in", b'#!/bin/sh\necho "FORK-WINE $*"\n')
        self.gol("backend", "add", "myfork", "windows", src)
        self.gol("backend", "set", "myfork", 'build+=mkdir -p "$GOL_ROOT/bin"',
                 'build+=cp wine.in "$GOL_ROOT/bin/wine" && chmod +x "$GOL_ROOT/bin/wine"')
        self.gol("backend", "install", "myfork", input="n\n", code=1)
        self.gol("backend", "install", "myfork", "--yes")
        self.gol("backend", "use", "windows", "myfork")
        app = self.exe()
        self.assertIn(f"FORK-WINE {app}", self.gol("run", app).stdout)
        names = {b["name"]: b for b in json.loads(self.gol("backend", "list", "--json").stdout)}
        self.assertTrue(names["myfork"]["default"])
        self.gol("backend", "remove", "myfork")
        self.assertNotIn("myfork", self.gol("backend", "list").stdout)

    def test_install_release_archive_flattens(self):
        self.write("rel/GE-Proton1/proton", b'#!/bin/sh\necho "PROTON $*"\n', 0o755)
        tar = self.p("ge.tar.gz")
        subprocess.check_call(["tar", "-czf", tar, "-C", self.p("rel"), "GE-Proton1"])
        self.gol("backend", "set", "proton-ge", "source=file://" + tar)
        self.gol("backend", "install", "proton-ge", "--yes")
        app = self.exe()
        self.assertIn(f"PROTON run {app}", self.gol("run", "--backend", "proton-ge", app).stdout)

    def test_pin_and_custom_env(self):
        self.fake("wine"); self.fake("proton")
        app = self.exe()
        self.gol("pin", app, "proton")
        self.assertIn("ARG=run", self.gol("run", app).stdout)
        self.gol("unpin", app)
        self.gol("backend", "set", "wine", "env=WINEPREFIX={prefix};FORK_FLAG=1")
        self.assertIn("FORK_FLAG=1", self.gol("run", app).stdout)

    def test_rejects_bad_input(self):
        self.gol("backend", "add", "../x", "windows", "https://e.invalid/x", code=2)
        self.gol("backend", "add", "x", "windows", "ext::sh -c id")
        self.gol("backend", "install", "x", "--yes", code=2)
        self.gol("backend", "set", "x", "desc=a\nb", code=2)
        self.gol("backend", "use", "android", "wine", code=2)
        self.gol("run", "--backend", "atl", self.exe(), code=2)
        self.gol("run", self.p("nope"), code=2)


class Custom(unittest.TestCase):
    setUp, tearDown, p, write, gol, exe, fake = (Cli.setUp, Cli.tearDown, Cli.p, Cli.write,
                                                 Cli.gol, Cli.exe, Cli.fake)

    def ini(self, text):
        self.write("cfg/goliath.ini", text.encode())

    def test_every_table_can_be_overridden(self):
        self.ini("[extensions]\nxyz = snes\n[cores]\nsnes = mycore\n"
                 "[routes]\nlinux.windows = vm\n[guests]\nwindows = winbox\n"
                 "[doctor]\nmy-tool = custom\n")
        j = json.loads(self.gol("identify", "--json", self.write("g.xyz", bytes(64))).stdout)
        self.assertEqual((j["kind"], j["system"]), ("rom", "snes"))
        self.assertIn("mycore", self.gol("core", "list").stdout)
        self.assertIn("argv    : winbox", self.gol("run", "--dry-run", self.exe()).stdout)
        self.assertIn("my-tool", self.gol("doctor").stdout)

    def test_system_config_sits_between_shipped_and_user(self):
        self.env["GOLIATH_SYSTEM_CONFIG"] = self.write(
            "sys.ini", b"[defaults]\nwindows = corp\n[backend.corp]\nslot = windows\n"
                       b"command = corpwine {app}\n")
        self.fake("corpwine")
        app = self.exe()
        self.assertIn(f"ARG={app}", self.gol("run", app).stdout)
        self.gol("backend", "use", "windows", "wine")
        with open(self.p("cfg/goliath.ini")) as f:
            self.assertNotIn("corpwine", f.read())

    def test_new_slot_backend_without_rebuild(self):
        self.ini("[backend.other]\nslot = windows\ncommand = otherwine --flag {app}\n")
        self.fake("otherwine")
        self.assertIn("ARG=--flag", self.gol("run", "--backend", "other", self.exe()).stdout)

    def test_installed_app_launches_like_a_native_one(self):
        self.env["XDG_DATA_HOME"] = self.p("share")
        self.fake("wine")
        app = self.exe('odd $dir "x" 100%.exe')
        self.gol("app", "add", app, "My Game")
        entry, = glob.glob(self.p("share/applications/goliath-My_Game-*.desktop"))
        with open(entry) as f:
            text = f.read()
        self.assertIn("Name=My Game", text)
        # execute the Exec line the way a desktop environment parses it
        line = [l for l in text.splitlines() if l.startswith("Exec=")][0][5:]
        line = line.replace("\\\\", "\\").replace("%%", "%")
        import shlex
        # shlex keeps \$ and \` inside quotes; the Desktop Entry spec unescapes them
        argv = [a.replace("\\$", "$").replace("\\`", "`") for a in shlex.split(line)]
        r = subprocess.run(argv, env=self.env, capture_output=True, text=True)
        self.assertIn(f"ARG={app}", r.stdout, line + r.stderr)
        self.assertIn("My Game", self.gol("app", "list").stdout)
        self.gol("app", "remove", "My Game")
        self.assertFalse(os.path.exists(entry))
        self.gol("app", "associate")
        with open(self.p("share/applications/goliath.desktop")) as f:
            self.assertIn("application/x-msdownload", f.read())


class Regressions(unittest.TestCase):
    setUp, tearDown, p, write, gol, exe, fake = (Cli.setUp, Cli.tearDown, Cli.p, Cli.write,
                                                 Cli.gol, Cli.exe, Cli.fake)

    def test_remove_default_fork_and_readd(self):
        self.gol("backend", "add", "w1", "windows", "https://e.invalid/a")
        self.gol("backend", "use", "windows", "w1")
        self.gol("backend", "use", "android", "atl")
        self.gol("backend", "add", "w1", "windows", "https://e.invalid/b")
        self.fake("wine")
        self.assertIn("PROG=", self.gol("run", self.exe()).stdout)
        self.gol("backend", "remove", "w1")
        self.gol("backend", "use", "linux.foreign", "qemu-user")

    def test_chosen_backend_replaces_vm_route(self):
        elf = bytearray(64); elf[:8] = b"\x7fELF\x02\x01\x01\x09"; elf[18] = 62
        app = self.write("freebsd.bin", bytes(elf))
        self.assertIn("via     : vm", self.gol("run", "--dry-run", app).stdout)
        self.gol("backend", "add", "mybsd", "bsd", "https://e.invalid/x")
        self.gol("backend", "set", "mybsd", "command=mybsdrun {app}")
        self.fake("mybsdrun")
        self.assertIn(f"ARG={app}", self.gol("run", "--backend", "mybsd", app).stdout)

    def test_shebang_and_non_executable(self):
        s = self.write("s.py", b"#!/usr/bin/env python3\nprint('py ran')\n")
        self.assertEqual(self.gol("run", s).stdout, "py ran\n")
        elf = bytearray(64); elf[:7] = b"\x7fELF\x02\x01\x01"; elf[18] = 62
        self.assertIn("not executable", self.gol("run", self.write("a.out", bytes(elf)), code=2).stderr)

    def test_env_escape_and_custom_prefix_variable(self):
        self.fake("wine")
        self.gol("backend", "set", "wine", "env=FORK_A=x=n\\;y=n;FORK_DIR={prefix}")
        out = self.gol("run", self.exe()).stdout
        self.assertIn("FORK_A=x=n;y=n\n", out)
        d = [l for l in out.splitlines() if l.startswith("FORK_DIR=")][0][9:]
        self.assertTrue(os.path.isdir(d))

    def test_similar_names_do_not_collide(self):
        self.env["XDG_DATA_HOME"] = self.p("share")
        self.gol("app", "add", self.exe(), "Foo Bar")
        self.gol("app", "add", self.exe("b.exe"), "Foo_Bar")
        self.gol("app", "remove", "Foo Bar")
        self.assertEqual(len(glob.glob(self.p("share/applications/*.desktop"))), 1)

    def test_extension_can_name_any_kind(self):
        self.write("cfg/goliath.ini", b"[extensions]\nwsf = windows:batch\n")
        j = json.loads(self.gol("identify", "--json", self.write("x.wsf", bytes(16))).stdout)
        self.assertEqual((j["kind"], j["format"]), ("windows", "batch"))


@unittest.skipUnless(os.path.exists(os.path.join(BUILD, "goliath-retro")), "no SDL2")
class Retro(Cli.__bases__[0]):
    setUp, tearDown, p, write, gol = Cli.setUp, Cli.tearDown, Cli.p, Cli.write, Cli.gol

    def rom(self):
        return self.write("game.nes", b"NES\x1a\x01\x01" + bytes(10 + 16384 + 8192))

    def run_retro(self, rom, env=None):
        shot, saves = self.p("shot.bmp"), self.p("saves")
        os.makedirs(saves, exist_ok=True)
        self.gol("core", "set", "nes", os.path.join(BUILD, "testcore_libretro.so"))
        self.env.update(env or {"SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"})
        out = self.gol("run", rom, "--", "--frames", "5", "--screenshot", shot,
                       "--save-dir", saves, timeout=60).stdout
        self.assertIn("frames_run=5 frames_drawn=5 size=64x48", out)
        with open(shot, "rb") as f:
            bmp = f.read()
        off = int.from_bytes(bmp[10:14], "little")
        bpp = int.from_bytes(bmp[28:30], "little") // 8
        b, g, r = bmp[off:off + 3] if bpp >= 3 else (0, 0, 0)
        self.assertEqual((r, g, b), (255, 0, 0))
        with open(os.path.join(saves, "game.nes.srm"), "rb") as f:
            return f.read()[0]

    def test_software_core_and_battery_save_persists(self):
        rom = self.rom()
        self.assertEqual(self.run_retro(rom), 5)
        self.assertEqual(self.run_retro(rom), 10)

    @unittest.skipUnless(shutil.which("xvfb-run"), "no Xvfb")
    def test_opengl_core(self):
        real = os.path.join(BUILD, "goliath-retro")
        self.write("fakebin/goliath-retro",
                   f'#!/bin/sh\nexec xvfb-run -a -s "-screen 0 800x600x24" "{real}" "$@"\n'.encode(), 0o755)
        self.run_retro(self.rom(), {"TESTCORE_HW": "1", "SDL_AUDIODRIVER": "dummy"})


if __name__ == "__main__":
    unittest.main()
