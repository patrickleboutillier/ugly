// The relay's JS leg (relay.py): sort, with an arrow function.

// make(nextLeg) is this leg: it changes the text and hands it on itself.
export function make(nextLeg) {
  return (s, log) => {
    const t = s.split(" ").sort((a, b) => a.length - b.length).join(" ");
    log.append("sort((a, b) => ...)\t" + t);
    return nextLeg(t, log);
  };
}
