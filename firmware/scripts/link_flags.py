"""Select embedded formatting and link-time optimizations (ADR-0031)."""

from pathlib import Path

Import("env")  # noqa: F821


def place_lto_in_flash(source, target, env):
    # Core 3.1.2 selects Flash text by object suffix. Extend only the build-local
    # copy, inside .irom0.text, without moving any of the SDK's IRAM sections.
    script = Path(target[0].get_abspath())
    contents = script.read_text(encoding="utf-8")
    rule = "*.cc.o(.literal* .text*)"
    if contents.count(rule) != 1:
        raise RuntimeError("ESP8266 linker layout changed. Check LTO placement in .irom0.text.")
    lto_rule = "*.ltrans*.o(.literal* .text*)"
    if lto_rule not in contents:
        contents = contents.replace(rule, rule + "\n    " + lto_rule)
    # SdFat's two Unicode tables are compiled with -mforce-l32 below. Place
    # their original .rodata input sections in the same Flash output section
    # as the reader, so a clean build cannot depend on an objcopy post-action.
    tables = "*(.rodata._ZL11lookupTable .rodata._ZL8mapTable)"
    anchor = "    *(.rodata._ZTV*) /* C++ vtables */"
    if contents.count(anchor) != 1:
        raise RuntimeError("ESP8266 linker layout changed. Check SdFat table placement.")
    if tables not in contents:
        contents = contents.replace(anchor, anchor + "\n    " + tables)
    script.write_text(contents, encoding="utf-8")


if env.BoardConfig().get("build.mcu") == "esp8266":  # noqa: F821
    # The ESP8266 core explicitly retains optional newlib float conversions.
    # Keep all other -u pairs, in particular the boot and exception vectors.
    flags = env["LINKFLAGS"]  # noqa: F821
    for i in range(len(flags) - 2, -1, -1):
        if flags[i] == "-u" and flags[i + 1] in ("_printf_float", "_scanf_float"):
            del flags[i:i + 2]
    env.Append(LINKFLAGS=[  # noqa: F821
        "-flto", "-flto-partition=one", "-mlongcalls", "-mtext-section-literals",
        "-fdata-sections", "-ffunction-sections", "-Wl,--relax,--size-opt",
        "-Wl,--wrap=__register_frame_info",
        "-Wl,-Map=$BUILD_DIR/firmware.map",
    ])
    env.AddPostAction("$BUILD_DIR/ld/local.eagle.app.v6.common.ld", place_lto_in_flash)  # noqa: F821
else:
    # Append nano.specs after the ESP32 Arduino builder's nosys.specs.
    env.Append(LINKFLAGS=["--specs=nano.specs"])  # noqa: F821
    if env.subst("$PIOENV") in ("esp32", "esp32c3", "esp32_net", "esp32c3_net"):  # noqa: F821
        env.Append(LINKFLAGS=["-flto-partition=one"])  # noqa: F821
