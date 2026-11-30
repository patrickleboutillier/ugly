"""The relay: one call through all seven languages, each calling the next.

Python hands a sentence to Lua, Lua to JS, JS to Perl, Perl to Java, Java to
C#, C# to Haskell, and Haskell back to Python. It's one call, nested: at the
bottom, every interpreter has a frame on the same C stack, and each leg
called the next itself, through the core, with no Python in between. Each
leg changes the text with something its language is known for, and is a
module of its own beside this script: relay.lua, relay.js, Relay.pm,
Relay.java (relay.jar), Relay.cs (Relay.dll) and Relay.hs (Relay.so).

Each leg also appends a line to a Python list that goes down with the text:
the list at the bottom is the one this script made, after being a proxy in
six languages. Then the relay runs again with the bottom raising a Python
exception: it goes up through the six others (Perl's eval sees it go by
and rethrows it), and Python catches its own exception object.

Run it from the build tree, where Meson puts the scripts beside the
compiled legs: python3 build/examples/relay/relay.py
"""
import os
import sys

import ugly

here = os.path.dirname(os.path.abspath(__file__))
ugly.configure("lua", path=os.path.join(here, "?.lua"))
ugly.configure("js", path=[here])
ugly.configure("perl5", path=[here])
ugly.configure("java", classpath=[os.path.join(here, "relay.jar")])
ugly.configure("dotnet", path=[here])
ugly.configure("haskell", path=[here])

# Each leg: its language, its module, and the name of its make(next_leg).
LEGS = [
    ("lua", "relay", "make"),
    ("js", "relay", "make"),
    ("perl5", "Relay", "make"),
    ("java", "Relay", "make"),
    ("dotnet", "Relay", "Make"),
    ("haskell", "Relay", "make"),
]

START = "the quick brown fox jumps over the lazy dog"
FINISH = "5:QUICK,BROWN,JUMPS / 4:Over,Lazy / 3:The,Fox,Dog"


def build(bottom):
    """The relay, from the bottom up: each language's make() is given the leg after it."""
    leg = bottom
    for lang, module, make in reversed(LEGS):
        leg = getattr(ugly.module(lang, module), make)(leg)
    return leg


DOWN = [lang for lang, _, _ in LEGS] + ["python"]


def show(log, start):
    """The legs, one step deeper each: the language, the text it passed on, and
    what it used. Gives the lines appended after the bottom, on the way up."""
    rows = [("python", start, "")] + [(lang, *line.split("\t")[::-1]) for lang, line in zip(DOWN, log)]
    width = max(len(text) + depth for depth, (_, text, _) in enumerate(rows))
    for depth, (lang, text, what) in enumerate(rows):
        print(f"{' ' * depth}{lang:<9}{text:<{width - depth}}  {what}".rstrip())
    return log[len(DOWN):]


failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


# The relay.
log = []


at_bottom = []


def arrive(s, log_at_bottom):
    """The bottom: Python again, under the six others."""
    at_bottom.append(log_at_bottom)
    log_at_bottom.append(f"the bottom: seven languages on one stack\t{s}")
    return s


print("The relay: Python -> Lua -> JS -> Perl -> Java -> C# -> Haskell -> Python, one call.\n")
result = build(arrive)(START, log)
show(log, START)
print(f"\nBack at the top: {result!r}")
print(f"The list that went down with it came back to Python as itself: {at_bottom[0] is log}")
check(at_bottom[0] is log, "the list at the bottom is the one Python sent down")
check(result == FINISH, f"the result: {result!r}")
check(len(log) == len(DOWN), f"every leg ran: {log!r}")


# The same relay, dropped at the bottom.
class Dropped(Exception):
    pass


dropped = Dropped("the baton, at the bottom")


def drop(s, log_at_bottom):
    log_at_bottom.append(f"raise Dropped(...)\t{s}")
    raise dropped


print("\nAgain, with Python raising at the bottom:\n")
log = []
caught = None
try:
    build(drop)(START, log)
except Dropped as e:
    caught = e
for line in show(log, START):    # on the way up: Perl's eval
    what, message = line.split("\t")
    print(f"{' ' * (DOWN.index('perl5') + 1)}perl5    {what}: {message}")
print(f"\nPython caught its own exception object: {caught is dropped}")
check(caught is dropped, f"the exception that came back: {caught!r}")
check(any(line.startswith("eval saw a python Dropped") for line in log), f"Perl saw it go by: {log!r}")

if failures:
    sys.exit("relay: " + "; ".join(failures))
