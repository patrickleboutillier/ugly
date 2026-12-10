#!/usr/bin/env python3
"""Prints where under a prefix this Python finds modules: the site directory
inside it with the shortest path (Debian's /usr is lib/python3/dist-packages,
its /usr/local lib/python3.X/dist-packages, a venv's lib/python3.X/site-packages),
else lib/python3.X/site-packages, which then needs PYTHONPATH."""
import os
import site
import sys

prefix = os.path.realpath(sys.argv[1])
best = None
for d in site.getsitepackages():
    rel = os.path.relpath(os.path.realpath(d), prefix)
    if rel != ".." and not rel.startswith(".." + os.sep):
        if best is None or rel.count(os.sep) < best.count(os.sep):
            best = rel
print(best or os.path.join("lib", "python%d.%d" % sys.version_info[:2], "site-packages"))
