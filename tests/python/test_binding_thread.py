# The Python binding imported first on a thread that isn't the main one:
# its teardown (atexit, on the main thread) still deletes Python's runtime,
# so a Python value another language holds is released at exit.
import sys
import threading

print("1..2")  # first: without the teardown, test 2 is missing
sys.stdout.flush()
got = {}


def first():
    import ugly
    got["ugly"] = ugly


t = threading.Thread(target=first)
t.start()
t.join()
ugly = got["ugly"]


class Noisy:
    def __del__(self):
        print("ok 2 - at exit, Python's runtime was deleted: a value Lua held was released")
        sys.stdout.flush()


keep = ugly.eval("lua", "function(x) kept = x end")
keep(Noisy())
print("ok 1 - ugly imported first on another thread, then used on the main thread")
sys.stdout.flush()
