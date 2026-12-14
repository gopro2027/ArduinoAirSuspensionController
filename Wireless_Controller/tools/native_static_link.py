# PlatformIO extra script for [env:native]: link the host test binary statically.
Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

env.Append(LINKFLAGS=["-static"])  # noqa: F821
