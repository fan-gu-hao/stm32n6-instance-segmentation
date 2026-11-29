"""在新目錄還原 A1 來源，再套用目前的取像與量測實作。"""

import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FREEZE = ROOT / "patches" / "a1_source_20260918"
SUBMODULE = Path("application_code/instance_segmentation/STM32N6")
BOARD = Path("Application/STM32N6570-DK")
MODES = {"baseline": (0, 1), "quiet": (0, 0), "overlap": (1, 0)}


def verify(path, digest):
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f"檔案雜湊與來源清單不符：{path}")


def restore(repository, source, target, lock):
    # 複製 Git 追蹤的來源，避免帶入原工作區的建置產物與本機修改。
    subprocess.run(["git", "clone", "-q", "--no-checkout", "--no-tags",
                    str(source), str(target)], check=True)
    if repository == "model_zoo":
        # 上游的 Python 登錄器會匯入各任務模組；只略過其他板端專案與教學。
        patterns = ["/*", "!/application_code/*", "/application_code/instance_segmentation/",
                    "!/tutorials/", "!/docker/"]
    else:
        patterns = ["/*", "!/Binary/"]
    subprocess.run(["git", "sparse-checkout", "set", "--no-cone", "--stdin"],
                   cwd=target, input="\n".join(patterns) + "\n", text=True, check=True)
    subprocess.run(["git", "checkout", "-q", "--detach", lock["base_commit"]],
                   cwd=target, check=True)
    subprocess.run(["git", "apply", "--whitespace=nowarn", str(FREEZE / lock["patch"])],
                   cwd=target, check=True)
    for relative in lock["new_files"]:
        dest = target / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(FREEZE / "new_files" / repository / relative, dest)
    for relative in lock["deleted_paths"]:
        (target / relative).unlink(missing_ok=True)
    for relative, digest in lock["sha256"].items():
        verify(target / relative, digest)


def install_firmware(sdk, mode):
    if mode == "current":
        release = ROOT / "firmware" / "small_person_1"
        manifest = json.loads((release / "source-sha256.json").read_text())
        for name, digest in manifest.items():
            verify(release / name, digest)
            target = sdk / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(release / name, target)
        return

    # 複製此分支的板端來源；固定模型的產碼與簽章設定仍取自 A1。
    firmware = ROOT / "firmware" / BOARD
    shutil.copyfile(firmware / "Src/main.c", sdk / BOARD / "Src/main.c")
    for header in (firmware / "Inc").glob("project_*.h"):
        shutil.copyfile(header, sdk / BOARD / "Inc" / header.name)
    config = sdk / BOARD / "Inc/project_perf_config.h"
    overlap, diagnostics = MODES[mode]
    values = {"PROJECT_OVERLAP_CAPTURE": overlap, "PROJECT_FRAME_DIAGNOSTICS": diagnostics}
    lines = config.read_text().splitlines()
    for key, value in values.items():
        index, = [i for i, line in enumerate(lines) if line.startswith(f"#define {key} ")]
        lines[index] = f"#define {key} {value}"
    config.write_text("\n".join(lines) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="新建的模型工具庫目錄")
    parser.add_argument("--source-zoo", type=Path, default=ROOT / "stm32ai-modelzoo-services",
                        help="原開發環境的模型工具庫，需含已初始化的 STM32N6 子專案")
    parser.add_argument("--runtime", type=Path, help="A1 的 Cortex-M55 執行期函式庫")
    parser.add_argument("--mode", choices=(*MODES, "current"), default="overlap",
                        help="baseline 逐幀輸出，quiet 只改輸出，overlap 使用重疊快照，current 套用已實測的展示版（small_person_1）")
    args = parser.parse_args()
    dest = args.destination.resolve()
    source = args.source_zoo.resolve()
    if dest.exists() or dest.is_relative_to(source):
        parser.error("請指定原模型工具庫以外、尚未存在的目的目錄")
    locks = json.loads((FREEZE / "source_lock.json").read_text())["repositories"]
    deps = json.loads((FREEZE / "dependencies.json").read_text())
    runtime = deps["binary_dependencies"]["M55執行期函式庫"]
    relative = Path(runtime["file_relative_to_project"]).relative_to(
        Path("stm32ai-modelzoo-services") / SUBMODULE)
    library = args.runtime or source / SUBMODULE / relative
    if not library.is_file() and args.runtime is None:
        library = Path(deps["sdk_directory"]) / deps["runtime_sdk_file"]
    verify(library, runtime["sha256"])

    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix=".n6-build-") as temporary:
        zoo = Path(temporary) / "zoo"
        restore("model_zoo", source, zoo, locks["model_zoo"])
        sdk = zoo / SUBMODULE
        subprocess.run(["git", "submodule", "init", "--", str(SUBMODULE)], cwd=zoo, check=True)
        restore("n6", source / SUBMODULE, sdk, locks["n6"])
        (sdk / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(library, sdk / relative)
        install_firmware(sdk, args.mode)
        zoo.rename(dest)
    print(f"模式：{args.mode}\n模型工具庫：{dest}\n"
          f"STM32CubeIDE 專案：{dest / SUBMODULE / BOARD / 'STM32CubeIDE'}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error)) from error
