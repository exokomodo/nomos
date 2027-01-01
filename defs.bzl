"""Shared compiler options for first-party nomos targets."""

# c2x rather than c23 so GCC 13 accepts it as well as newer Clang/GCC toolchains.
NOMOS_COPTS = [
    "-std=c2x",
    "-Wall",
    "-Wextra",
    "-Wpedantic",
    "-Werror",
]
