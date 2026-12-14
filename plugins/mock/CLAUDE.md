# The mock plugin

Notes for Claude Code, loaded when working in this directory. Shared rules: `plugins/CLAUDE.md` and the root `CLAUDE.md`.

**`mock/`** is a small language in C (lenient, Perl-like conversions) that implements every plugin rule and every fixture.

- `want = STRING` on BYTES checks UTF-8 (`valid_utf8`), as every plugin must: a STRING is always UTF-8.
- Its keyed collection is the table (`M_TABLE`, `make_table()`): ENTRIES, with keys equal when they are the same kind and value (objects: the same object), and one method, `count`, which an entry may be named too (`table_method()`).
- Interruption (rule 10; both capabilities, as its flag is atomic): `mock_interrupt` sets `stop` in the runtime, and `poll` (in `spin`/`spin_after` and at every iterator step) exchanges it, then asks `ugly_interrupted`: the pattern for the real plugins. `spin` raises `TimeoutError` after a minute, so a broken interrupt fails a test instead of hanging it.
