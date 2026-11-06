"""Run the real listOfActions player with a simulated clock and command queue.

Usage: python tests/run_list_of_actions_tests.py [--cc gcc|clang|cl]
For cl or clang on Windows, run from a Visual Studio Developer Command Prompt.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    args = parser.parse_args()
    compiler = shutil.which(args.cc)
    if compiler is None:
        parser.error(f"Compiler not found: {args.cc}")

    root = Path(__file__).resolve().parents[1]
    build = root / "tests" / ".build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="list_of_actions_", dir=build) as tmp:
        work = Path(tmp)
        # Hardware APIs are provided by the test; stdcommand.h is the real API.
        for header in (
            "virtualSlots.h", "freertos/FreeRTOS.h", "freertos/task.h",
            "freertos/queue.h", "esp_log.h", "stateConfig.h", "stdreport.h",
            "reporter.h", "executor.h", "me_slot_config.h",
            "generated_files/gen_listOfActions.h",
        ):
            path = work / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("/* Host test stub */\n", encoding="utf-8")
        includes = [str(work), str(root / "components/me_slot_config/include")]
        source = str(root / "tests/list_of_actions_test.c")
        binary = work / ("test.exe" if os.name == "nt" else "test")
        if Path(compiler).stem.lower() == "cl":
            command = [compiler, "/nologo", "/std:c11", "/W4", "/WX",
                       "/wd4100", "/wd4127", "/D_CRT_SECURE_NO_WARNINGS",
                       "/D_CRT_NONSTDC_NO_DEPRECATE"]
            command += ["/I" + path for path in includes]
            command += [source, "/Fe:" + str(binary), "/Fo:" + str(work) + os.sep]
        else:
            command = [compiler, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                       "-Wno-unused-parameter"]
            if os.name == "nt":
                command += ["-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_DEPRECATE"]
                if Path(compiler).stem.lower() == "clang":
                    command += ["--target=x86_64-pc-windows-msvc"]
            command += ["-I" + path for path in includes]
            command += [source, "-o", str(binary)]
        subprocess.run(command, cwd=work, check=True)
        subprocess.run([str(binary)], cwd=work, check=True, timeout=10)


if __name__ == "__main__":
    main()
