# Contributing

1. Read [CLEANROOM.md](CLEANROOM.md) first. It protects the MIT licence, and
   opening a pull request confirms that you followed it.
2. Build and run the tests as described in [README.md](README.md).
3. Keep `src/core` free of operating system, window and GPU calls. It is C11
   and every function in it can be tested without a display.
4. The app layer in `src/app` may use C-style C++: no exceptions, RTTI or STL.
5. Lay code out with `clang-format` (version 18) before you commit: one
   statement per line, lines up to 120 columns. The settings are in
   `.clang-format`; `third_party/` is left alone.
6. Add a test in `tests/` for each core change or bug fix.
7. New dependencies must be permissively licensed and listed in
   `THIRD_PARTY.md`.
