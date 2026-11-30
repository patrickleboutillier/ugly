// The relay's C# leg (relay.py): LINQ, GroupBy.

using Ugly;

public static class Relay {
    // Make(nextLeg) is this leg: it changes the text and hands it on itself.
    // The Haskell leg arrives as a Func, and this lambda goes back out as a callable.
    public static Func<object?, object?, object?> Make(Func<object?, object?, object?> nextLeg) =>
        (s, log) => {
            var t = string.Join(" ", ((string)s!).Split(' ')
                .GroupBy(w => w.Length)
                .Select(g => $"{g.Key}:{string.Join(",", g)}"));
            ((Foreign)log!).Invoke("append", "GroupBy(w => w.Length)\t" + t);
            return nextLeg(t, log);
        };
}
