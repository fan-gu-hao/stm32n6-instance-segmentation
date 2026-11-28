#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MZ="$ROOT/stm32ai-modelzoo-services"

MAMBA="${N6_MAMBA:-$HOME/STM32N6ai/tools/bin/micromamba}"
ENV_MZ="${N6_MODELZOO_ENV:-$HOME/STM32N6ai/course13_yolov8_coco80_n6/stm32ai-modelzoo-services/env_mz}"

MODEL="$ROOT/models/st_quantized/yolov8n_256_quant_pc_ii_seg_coco-st.tflite"
CONFIG="$ROOT/configs/deployment_n6_seg_local.yaml"

usage() {
    echo "用法：bash scripts/deploy_n6_seg.sh [--model-zoo 模型工具庫目錄] [--model 量化模型檔]"
    echo "在指定工具庫的 STM32N6 子專案重新產碼、建置並燒錄；預設使用原開發環境。"
}

while (($#)); do
    case "$1" in
        --help|-h) usage; exit 0 ;;
        --model-zoo|--model)
            if (($# < 2)); then usage >&2; exit 2; fi
            if [[ $1 == --model-zoo ]]; then MZ="$2"; else MODEL="$2"; fi
            shift 2 ;;
        *) usage >&2; exit 2 ;;
    esac
done
MZ="$(realpath -e -- "$MZ")"
MODEL="$(realpath -e -- "$MODEL")"
CLASSES="$ROOT/configs/coco80_classes.txt"

export STM32_AI_EXE="${STM32_AI_EXE:-$HOME/ST/STEdgeAI/4.0/Utilities/linux/stedgeai}"
export STM32_CUBE_IDE_EXE="${STM32_CUBE_IDE_EXE:-/opt/st/stm32cubeide_2.2.0/stm32cubeide}"

export STM32_CUBE_PROG_EXE="${STM32_CUBE_PROG_EXE:-/usr/local/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI}"
export STM32_SIGNINGTOOL_CLI="${STM32_SIGNINGTOOL_CLI:-/usr/local/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_SigningTool_CLI}"

export PATH="$(dirname "$STM32_CUBE_PROG_EXE"):$(dirname "$STM32_CUBE_IDE_EXE"):$PATH"

export CUDA_VISIBLE_DEVICES=""
export HYDRA_FULL_ERROR=1
export CLEARML_OFFLINE_MODE=1

cd "$ROOT"

test -x "$MAMBA"
test -x "$ENV_MZ/bin/python"
test -s "$MODEL"
test -s "$CONFIG"
test -s "$CLASSES"

mkdir -p "$ROOT/results/n6_deployment"

RUN="$(mktemp -d \
    "$ROOT/results/n6_deployment/run_$(date +%Y%m%d_%H%M%S)_XXXXXX")"

# 失敗時也能找到這次紀錄。
printf '%s\n' "$RUN" > "$ROOT/results/n6_deployment/latest_run.txt"

cp "$CONFIG" "$RUN/deployment_requested.yaml"

sha256sum "$MODEL" > "$RUN/model.sha256"

git -C "$MZ" rev-parse HEAD > "$RUN/modelzoo_commit.txt"

BOARD="$MZ/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK"
sha256sum "$BOARD/Src/main.c" > "$RUN/firmware_source.sha256"
if [[ -f "$BOARD/Inc/project_perf_config.h" ]]; then
    cp "$BOARD/Inc/project_perf_config.h" "$RUN/"
fi

cp \
  "$MZ/application_code/instance_segmentation/STM32N6/stmaic_STM32N6570-DK.conf" \
  "$RUN/"

printf '\n===== 尋找 ST-LINK =====\n'

"$STM32_CUBE_PROG_EXE" -l stlink \
  2>&1 | tee "$RUN/stlink_list.log"

mapfile -t SERIALS < <(
    awk -F':' '
      /ST-LINK SN/ {
        sn=$2
        gsub(/[[:space:]\r]/, "", sn)
        if (sn != "") print sn
      }
    ' "$RUN/stlink_list.log" \
    | sort -u
)

if [ "${#SERIALS[@]}" -ne 1 ]; then
    printf '預期只有一個 ST-LINK，實際找到 %s 個，停止。\n' \
      "${#SERIALS[@]}"
    printf '請保留 stlink_list.log，不繼續燒錄。\n'
    exit 1
fi

SERIAL="${SERIALS[0]}"
printf '%s\n' "$SERIAL" > "$RUN/stlink_serial.txt"

# ST 的設定解析器會以未展開的字串讀取 OmegaConf 設定。
# 保存實際使用的檔名、工具路徑與板號，讓解析與事後核對使用同一份設定。
"$ENV_MZ/bin/python" - "$CONFIG" "$RUN" "$MODEL" "$CLASSES" "$SERIAL" <<'PY'
import os
import sys
from pathlib import Path

import yaml

template, run_dir, model, classes, serial = sys.argv[1:]
config = yaml.safe_load(Path(template).read_text())
config["model"]["model_path"] = model
config["dataset"]["classes_file_path"] = classes
config["tools"]["stedgeai"]["path_to_stedgeai"] = os.environ["STM32_AI_EXE"]
config["tools"]["path_to_cubeIDE"] = os.environ["STM32_CUBE_IDE_EXE"]
config["deployment"]["hardware_setup"]["stlink_serial_number"] = serial
config["hydra"]["run"]["dir"] = run_dir
config["hydra"].setdefault("job", {})["chdir"] = False
output = Path(run_dir) / "deployment_effective.yaml"
output.write_text(yaml.safe_dump(config, sort_keys=False, allow_unicode=True))
PY

printf '\n===== 測試目標板 SWD 連線 =====\n'

"$STM32_CUBE_PROG_EXE" \
  -c port=SWD mode=HOTPLUG "sn=$SERIAL" \
  2>&1 | tee "$RUN/connection.log"

printf '\n===== 開始模型庫正式部署 =====\n'
printf '目標 ST-LINK：%s\n' "$SERIAL"
printf '量化模型：%s\n' "$MODEL"
printf '部署設定：%s\n' "$RUN/deployment_effective.yaml"
printf '結果目錄：%s\n' "$RUN"

# 相對 C 專案路徑以這個工作目錄為基準。
cd "$MZ/instance_segmentation"

"$MAMBA" run \
  -p "$ENV_MZ" \
  python -u stm32ai_main.py \
  --config-path "$RUN" \
  --config-name deployment_effective \
  2>&1 | tee "$RUN/console.log"

printf '\n===== 模型庫部署命令已正常結束 =====\n'
printf '結果目錄：%s\n' "$RUN"
printf '請確認完整燒錄紀錄，再切換正常開機模式。\n'
