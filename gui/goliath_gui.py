#!/usr/bin/env python3
"""Goliath desktop client. A front end over the `goliath` CLI (GOLIATH_BIN)."""
import json, os, queue, shutil, subprocess, sys, threading
import tkinter as tk
from tkinter import filedialog, messagebox, simpledialog, ttk

SLOTS = ("windows", "linux", "bsd", "android", "macos", "ios", "retro")


def find_binary():
    here = os.path.dirname(os.path.abspath(__file__))
    for c in (os.environ.get("GOLIATH_BIN"), os.path.join(here, "goliath"),
              os.path.join(here, "..", "build", "goliath"), shutil.which("goliath")):
        if c and (os.path.isfile(c) or os.path.isfile(c + ".exe")):
            return c
    return "goliath"


class Goliath(tk.Tk):
    def __init__(self):
        super().__init__()
        self.bin = find_binary()
        self.title("Goliath")
        self.geometry("900x600")
        self.messages = queue.Queue()
        self.backends = []
        tabs = ttk.Notebook(self)
        tabs.pack(fill="both", expand=True)
        self.tabs = tabs
        self._run_tab(tabs)
        self._backend_tab(tabs)
        self._doctor_tab(tabs)
        self.log = tk.Text(self, height=9, state="disabled", wrap="word")
        self.log.pack(fill="x")
        self.after(100, self._drain)
        self.refresh()

    # -- CLI plumbing ----------------------------------------------------
    def cli(self, *args):
        try:
            r = subprocess.run([self.bin, *args], capture_output=True, text=True,
                               errors="replace", stdin=subprocess.DEVNULL, timeout=60)
        except (OSError, subprocess.TimeoutExpired) as e:
            return 127, "", str(e)
        return r.returncode, r.stdout, r.stderr

    def stream(self, *args, done=None):
        """Run a long command without freezing the window."""
        def work():
            try:
                p = subprocess.Popen([self.bin, *args], stdin=subprocess.DEVNULL,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, errors="replace")
                for line in p.stdout:
                    self.messages.put(("text", line))
                code = p.wait()
            except OSError as e:
                self.messages.put(("text", f"{e}\n"))
                code = 127
            self.messages.put(("done", (code, done)))
        self.say(f"$ goliath {' '.join(args)}\n")
        threading.Thread(target=work, daemon=True).start()

    def _drain(self):
        while not self.messages.empty():
            kind, value = self.messages.get()
            if kind == "text":
                self.say(value)
            else:
                code, done = value
                self.say(f"[exit {code}]\n")
                if done:
                    done()
        self.after(100, self._drain)

    def say(self, text):
        self.log.configure(state="normal")
        self.log.insert("end", text)
        self.log.see("end")
        self.log.configure(state="disabled")

    def checked(self, *args):
        code, out, err = self.cli(*args)
        if code:
            messagebox.showerror("Goliath", err.strip() or out.strip() or f"exit {code}")
        return code == 0

    # -- Run tab ---------------------------------------------------------
    def _run_tab(self, tabs):
        f = ttk.Frame(tabs, padding=12)
        tabs.add(f, text="Run")
        f.columnconfigure(1, weight=1)
        self.file, self.args, self.choice = tk.StringVar(), tk.StringVar(), tk.StringVar()
        self.info = tk.StringVar(value="Pick an app, APK, IPA, .app or ROM.")
        ttk.Label(f, text="Application").grid(row=0, column=0, sticky="w")
        ttk.Entry(f, textvariable=self.file).grid(row=0, column=1, sticky="ew", padx=6)
        ttk.Button(f, text="Browse…", command=self.browse).grid(row=0, column=2)
        ttk.Label(f, textvariable=self.info, justify="left").grid(row=1, column=1, sticky="w", pady=8)
        ttk.Label(f, text="Arguments").grid(row=2, column=0, sticky="w")
        ttk.Entry(f, textvariable=self.args).grid(row=2, column=1, sticky="ew", padx=6)
        ttk.Label(f, text="Compatibility").grid(row=3, column=0, sticky="w", pady=6)
        self.combo = ttk.Combobox(f, textvariable=self.choice, state="readonly")
        self.combo.grid(row=3, column=1, sticky="w", padx=6)
        bar = ttk.Frame(f)
        bar.grid(row=4, column=1, sticky="w", pady=8)
        ttk.Button(bar, text="Run", command=self.run_app).pack(side="left")
        ttk.Button(bar, text="Always use this", command=self.pin).pack(side="left", padx=6)
        self.file.trace_add("write", lambda *_: self.inspect())

    def browse(self):
        path = filedialog.askopenfilename(title="Choose an application or ROM")
        if path:
            self.file.set(path)

    def inspect(self):
        path = self.file.get()
        if not os.path.exists(path):
            self.info.set("")
            self.combo["values"] = []
            self.choice.set("")
            return
        _, out, err = self.cli("identify", "--json", path)
        try:
            j = json.loads(out)
        except ValueError:
            self.info.set(err.strip())
            return
        self.info.set(f"{j['kind']} ({j['format']}, {j['arch']}{' ' + j['system'] if j['system'] else ''})"
                      f" — runs via {j['via']}")
        slot = {"rom": "retro", "script": "linux", "unknown": ""}.get(j["kind"], j["kind"])
        self.combo["values"] = [b["name"] for b in self.backends if b["slot"] == slot]
        self.choice.set(j["backend"])

    def split_args(self):
        import shlex
        try:
            return shlex.split(self.args.get(), posix=os.name != "nt")
        except ValueError as e:
            messagebox.showerror("Goliath", f"Arguments: {e}")
            return None

    def run_app(self):
        args = self.split_args()
        path = self.file.get()
        if args is None or not os.path.exists(path):
            return
        cmd = ["run"]
        _, out, _ = self.cli("identify", "--json", path)
        # native / VM / WSL launches take no backend override
        if self.choice.get() and '"via":"backend"' in out:
            cmd += ["--backend", self.choice.get()]
        self.stream(*cmd, path, "--", *args)

    def pin(self):
        if os.path.exists(self.file.get()) and self.choice.get():
            if self.checked("pin", self.file.get(), self.choice.get()):
                self.say("Saved.\n")

    # -- Backends tab ----------------------------------------------------
    def _backend_tab(self, tabs):
        f = ttk.Frame(tabs, padding=8)
        tabs.add(f, text="Compatibility layers")
        cols = ("name", "slot", "default", "source")
        self.tree = ttk.Treeview(f, columns=cols, show="headings", height=9)
        for c, w in zip(cols, (140, 80, 60, 540)):
            self.tree.heading(c, text=c.title())
            self.tree.column(c, width=w, stretch=c == "source")
        self.tree.pack(fill="both", expand=True)
        self.tree.bind("<<TreeviewSelect>>", lambda _: self.load_form())
        form = ttk.Frame(f)
        form.pack(fill="x", pady=6)
        form.columnconfigure(1, weight=1)
        self.fields = {}
        for i, (key, label) in enumerate((("source", "Source URL (fork / alternative)"),
                                          ("ref", "Branch or tag"), ("command", "Launch command"),
                                          ("env", "Environment (K=V;K=V)"),
                                          ("path", "Install directory"))):
            ttk.Label(form, text=label).grid(row=i, column=0, sticky="w")
            self.fields[key] = tk.StringVar()
            ttk.Entry(form, textvariable=self.fields[key]).grid(row=i, column=1, sticky="ew", padx=6)
        bar = ttk.Frame(f)
        bar.pack(fill="x")
        for text, cmd in (("Save", self.save), ("Make default", self.make_default),
                          ("Install / update", self.install), ("Add fork…", self.add),
                          ("Remove / reset", self.remove)):
            ttk.Button(bar, text=text, command=cmd).pack(side="left", padx=3)

    def refresh(self, select=None):
        code, out, err = self.cli("backend", "list", "--json")
        if code:
            self.say(err or "cannot run goliath\n")
            return
        self.backends = json.loads(out)
        self.tree.delete(*self.tree.get_children())
        for b in self.backends:
            self.tree.insert("", "end", iid=b["name"], values=(
                b["name"], b["slot"], "yes" if b["default"] else "", b["source"]))
        if select and self.tree.exists(select):
            self.tree.selection_set(select)

    def selected(self):
        sel = self.tree.selection()
        return next((b for b in self.backends if sel and b["name"] == sel[0]), None)

    def load_form(self):
        b = self.selected()
        for k, v in self.fields.items():
            v.set(b[k] if b else "")

    def save(self):
        b = self.selected()
        if not b:
            return False
        changed = [f"{k}={v.get().strip()}" for k, v in self.fields.items() if v.get().strip() != b[k]]
        if changed and not self.checked("backend", "set", b["name"], *changed):
            return False
        self.refresh(b["name"])
        return True

    def make_default(self):
        b = self.selected()
        if b and self.checked("backend", "use", b["slot"], b["name"]):
            self.refresh(b["name"])

    def install(self):
        b = self.selected()
        if not b or not self.save():
            return
        b = self.selected()
        _, shown, _ = self.cli("backend", "show", b["name"])
        steps = "\n".join(l for l in shown.splitlines() if l.startswith("build ="))
        if messagebox.askyesno("Install", f"Download from\n{b['source']}\n{steps}\n\n"
                               "This may execute code from that source. Continue?"):
            self.stream("backend", "install", b["name"], "--yes",
                        done=lambda: self.refresh(b["name"]))

    def add(self):
        name = simpledialog.askstring("Add fork", "Short name (letters, digits, - _ .):")
        if not name:
            return
        slot = simpledialog.askstring("Add fork", "App type: " + ", ".join(SLOTS))
        url = slot and simpledialog.askstring("Add fork", "Paste the git or release-archive URL:")
        if url and self.checked("backend", "add", name, slot.strip(), url.strip()):
            self.refresh(name)

    def remove(self):
        b = self.selected()
        what = "Delete this custom layer" if b and not b["preset"] else "Reset to defaults and uninstall"
        if b and messagebox.askyesno("Goliath", f"{what}: {b['name']}?"):
            if self.checked("backend", "remove", b["name"]):
                self.refresh()

    # -- Doctor tab ------------------------------------------------------
    def _doctor_tab(self, tabs):
        f = ttk.Frame(tabs, padding=8)
        tabs.add(f, text="System")
        text = tk.Text(f, font="TkFixedFont")
        def check():
            text.delete("1.0", "end")
            text.insert("end", self.cli("doctor")[1] + "\nConsole cores:\n" + self.cli("core", "list")[1])
        ttk.Button(f, text="Check again", command=check).pack(anchor="w")
        text.pack(fill="both", expand=True)
        check()


if __name__ == "__main__":
    app = Goliath()
    if len(sys.argv) > 1:
        app.file.set(os.path.abspath(sys.argv[1]))
    app.mainloop()
