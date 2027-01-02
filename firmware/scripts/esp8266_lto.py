"""Limit Xtensa LTO to project code outside the entry point (ADR-0031)."""

from pathlib import Path

Import("env")  # noqa: F821

project = Path(env.subst("$PROJECT_DIR"))  # noqa: F821


def compile_project_cpp(env, node):
    source = Path(node.srcnode().get_abspath())
    # Only move these SdFat tables with their reader compiled for word-only Flash access.
    if source.parts[-4:] == ("ESP8266SdFat", "src", "common", "upcase.cpp"):
        return env.Object(node, CCFLAGS=env["CCFLAGS"] + ["-mforce-l32"])
    # Keep LTO off the core and SDK. Inlining across setup/loop costs stack on every call.
    if project / "lib" in source.parents or (
        project / "src" in source.parents and source != project / "src" / "main.cpp"
    ):
        # Keep native code in archive members for the SDK toolchain's ar/ranlib.
        return env.Object(node, CCFLAGS=env["CCFLAGS"] + ["-flto", "-ffat-lto-objects"])
    return node


env.AddBuildMiddleware(compile_project_cpp, "*.cpp")  # noqa: F821
