"""PlatformIO post-build configuration for the ESP32 family (ADR-0031)."""

Import("env")  # noqa: F821

# The Arduino builder always supplies nosys.specs. Append nano.specs after it so
# newlib's size-oriented printf implementation is selected for ESP32 targets.
env.Append(LINKFLAGS=["--specs=nano.specs"])  # noqa: F821
if env.subst("$PIOENV") in ("esp32", "esp32c3"):  # noqa: F821
    env.Append(LINKFLAGS=["-flto-partition=one"])  # noqa: F821
