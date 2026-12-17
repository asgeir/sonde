"""What the hidden checks share (design 0127): a step's line, `sonde`, and an example
application started on a local socket for the length of a check. Run in the container."""

import json
import os
import subprocess
import time


def step(name, ok, detail="", guard=False):
    """Prints one step's result, as run.py reads it. A guard checks that what worked before
    still works, so it passes with nothing changed too."""
    print(json.dumps({"step": name, "ok": bool(ok), "detail": str(detail)[-600:],
                      "guard": guard}), flush=True)


def sonde(root, *args, cwd=None, env=None):
    """Runs the copy's `sonde`: (exit status, stdout and stderr)."""
    done = subprocess.run([os.path.join(root, "build", "sonde"), *args], cwd=cwd,
                          capture_output=True, text=True, timeout=60,
                          env=dict(os.environ, **(env or {})))
    return done.returncode, done.stdout + done.stderr


class App:
    """The example program @p program (under build/examples/) listening on local socket @p name
    until the block ends."""

    def __init__(self, root, program, name):
        self.root, self.name = root, name
        self.path = os.path.join(root, "build", "examples", program)

    def __enter__(self):
        env = dict(os.environ, SONDE_LOCAL=self.name, QT_QPA_PLATFORM="offscreen")
        self.proc = subprocess.Popen([self.path], env=env, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL, cwd="/tmp")
        deadline = time.time() + 30
        while sonde(self.root, "--local", self.name, "tools")[0] != 0:
            if time.time() > deadline or self.proc.poll() is not None:
                self.__exit__()
                raise RuntimeError(f"{self.path} didn't answer on {self.name}")
            time.sleep(0.5)
        return self

    def call(self, *args):
        return sonde(self.root, "--local", self.name, *args)

    def __exit__(self, *exc):
        self.proc.terminate()
        try:
            self.proc.wait(10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
