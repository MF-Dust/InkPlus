"""PlatformIO pre-build hook: verify schema bindings and generate the embedded Emergency Font."""

import importlib.util
import pathlib
import shutil
import subprocess
import sys

Import("env")  # noqa: F821

project_dir = pathlib.Path(env.subst("$PROJECT_DIR")).resolve()  # noqa: F821
repo_root = project_dir.parent
font_script = repo_root / "tools" / "gen_builtin_fonts.py"


def _has_pillow(python_exe: str) -> bool:
    try:
        r = subprocess.run(
            [python_exe, "-c", "import PIL"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=10,
        )
        return r.returncode == 0
    except Exception:
        return False


def _run_emergency_font_generator() -> None:
    if not font_script.is_file():
        raise FileNotFoundError(f"Font generator missing: {font_script}")

    env_name = str(env.subst("$PIOENV"))  # noqa: F821
    charset = "minimal" if env_name.endswith("_net") else "standard"
    build_dir = pathlib.Path(env.subst("$BUILD_DIR")).resolve()  # noqa: F821
    generated_dir = build_dir / "generated"
    generated_dir.mkdir(parents=True, exist_ok=True)
    out_path = generated_dir / "emergency_font_data.inc"
    # Keep each PlatformIO environment's generated font independent. The tracked source
    # include remains a direct-compile fallback only.
    env.Append(CPPPATH=[str(build_dir)])  # noqa: F821
    env.Append(CPPDEFINES=["INKSLIP_GENERATED_ASSETS"])  # noqa: F821

    if importlib.util.find_spec("PIL") is not None:
        sys.path.insert(0, str(font_script.parent))
        try:
            import gen_builtin_fonts

            gen_builtin_fonts.generate_emergency_font(
                repo_root=repo_root, charset=charset, out_path=out_path
            )
        finally:
            if str(font_script.parent) in sys.path:
                sys.path.remove(str(font_script.parent))
    else:
        for cand in ("python3", "python"):
            exe = shutil.which(cand)
            if exe and pathlib.Path(exe).resolve() != pathlib.Path(sys.executable).resolve():
                if _has_pillow(exe):
                    subprocess.run(
                        [
                            exe,
                            str(font_script),
                            "--emergency-charset",
                            charset,
                            "--emergency-out",
                            str(out_path),
                        ],
                        check=True,
                    )
                    return
        raise RuntimeError(
            "Pillow is required to generate the Emergency Font. Run `python -m pip install pillow`."
        )


_run_emergency_font_generator()
