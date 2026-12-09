"""Runs a session with --quiet: only its results are shown (test repl-quiet)."""
import subprocess
import sys

repl, session = sys.argv[1:3]
out = subprocess.run([sys.executable, repl, "--quiet", "--strict", session],
                     capture_output=True, text=True)
want = "21\n42\n"
if out.returncode != 0 or out.stdout != want:
    sys.exit(f"status {out.returncode}, wanted {want!r}, got {out.stdout!r}\n{out.stderr}")
