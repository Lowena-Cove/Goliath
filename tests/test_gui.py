#!/usr/bin/env python3
"""Drives the real Tk GUI against the real CLI. Needs a display (xvfb-run)."""
import os, shutil, sys, tempfile

build = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
tmp = tempfile.mkdtemp()
os.environ.update(GOLIATH_BIN=os.path.join(build, "goliath"), GOLIATH_CONFIG_DIR=tmp + "/cfg",
                  GOLIATH_DATA_DIR=tmp + "/data")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "gui"))
import goliath_gui  # noqa: E402

app = goliath_gui.Goliath()
app.update()
names = app.tree.get_children()
assert "wine" in names and "darling" in names, names
# paste a fork URL into an existing layer and make it the default
app.tree.selection_set("proton")
app.update()
app.fields["source"].set("https://example.invalid/my-proton-fork.git")
assert app.save()
app.make_default()
app.update()
assert any(b["name"] == "proton" and b["default"] and b["source"].endswith("fork.git")
           for b in app.backends)
# pick a ROM: identified, matching layers offered
rom = tmp + "/game.nes"
open(rom, "wb").write(b"NES\x1a" + bytes(32))
app.file.set(rom)
app.update()
assert "rom" in app.info.get() and app.choice.get() == "goliath-retro", app.info.get()
assert set(app.combo["values"]) == {"goliath-retro", "retroarch"}, app.combo["values"]
# run a native program through the Run button and see its output
app.file.set("/bin/echo")
app.args.set("'gui says hi'")
app.run_app()
for _ in range(100):
    app.update()
    app.after(50)
    if "[exit 0]" in app.log.get("1.0", "end"):
        break
    import time; time.sleep(0.05)
log = app.log.get("1.0", "end")
assert "\ngui says hi\n" in log, log
shot = os.environ.get("SHOT")
if shot:
    import subprocess
    app.tabs.select(1); app.tree.selection_set("wine"); app.update(); time.sleep(0.5); app.update()
    subprocess.run(["import", "-window", "root", shot])
app.destroy()
shutil.rmtree(tmp)
print("gui ok")
