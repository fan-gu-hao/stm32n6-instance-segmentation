#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MZ="$ROOT/stm32ai-modelzoo-services"
MODEL="$ROOT/models/st_quantized/yolov8n_256_quant_pc_ii_seg_coco-st.tflite"
usage() { echo "用法：bash scripts/n6_benchmark_local.sh [--model MODEL.tflite] [--model-zoo STAGED_DIR]"; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --help|-h) usage; exit 0 ;;
    --model|--model-zoo)
      if [[ $# -lt 2 ]]; then usage >&2; exit 2; fi
      if [[ "$1" == --model ]]; then MODEL="$(realpath -- "$2")"; else MZ="$(realpath -- "$2")"; fi
      shift 2 ;;
    *) usage >&2; exit 2 ;;
  esac
done

MAMBA="${MICROMAMBA_EXE:-$HOME/STM32N6ai/tools/bin/micromamba}"
ENV_MZ="${STM32_MODELZOO_ENV:-$HOME/STM32N6ai/course13_yolov8_coco80_n6/stm32ai-modelzoo-services/env_mz}"
STEDGEAI="${STM32_AI_EXE:-$HOME/ST/STEdgeAI/4.0/Utilities/linux/stedgeai}"
PROFILE="$ROOT/configs/n6_neuralart_baseline.json"
POOL="$MZ/application_code/instance_segmentation/STM32N6/Model/my_mpools/stm32n6-app2_STM32N6570-DK.mpool"

test -x "$MAMBA"
test -x "$ENV_MZ/bin/python"
test -x "$STEDGEAI"
test -s "$MODEL"
test -s "$PROFILE"
test -s "$POOL"
MAMBA="$(realpath -- "$MAMBA")"
ENV_MZ="$(realpath -- "$ENV_MZ")"
STEDGEAI="$(realpath -- "$STEDGEAI")"

mkdir -p "$ROOT/results/n6_analysis"
RUN="$(mktemp -d "$ROOT/results/n6_analysis/run_$(date +%Y%m%d_%H%M%S)_XXXXXX")"
printf '%s\n' "$RUN" > "$ROOT/results/n6_analysis/latest_run.txt"

# 保存這次實際使用的模型與記憶體池，換模型時也能回溯。
mkdir "$RUN/model"
cp -- "$MODEL" "$RUN/model/"
cp -- "$POOL" "$RUN/"
sha256sum "$RUN/model/$(basename "$MODEL")" > "$RUN/model.sha256"
printf '%s\n' "$MODEL" > "$RUN/model_source.txt"
git -C "$MZ" rev-parse HEAD > "$RUN/modelzoo_commit.txt"
"$STEDGEAI" --version > "$RUN/stedgeai_version.txt" 2>&1

"$ENV_MZ/bin/python" - "$ROOT" "$RUN" "$MODEL" "$STEDGEAI" "$PROFILE" "$POOL" <<'PY'
import json
import sys
from pathlib import Path

import yaml

root, run, model, compiler, profile, pool = map(Path, sys.argv[1:])
settings = json.loads(profile.read_text())
settings["Profiles"]["default"]["memory_pool"] = str(run / pool.name)
(run / profile.name).write_text(json.dumps(settings, indent=2) + "\n")

name = "benchmark_n6_seg_local.yaml"
config = yaml.safe_load((root / "configs" / name).read_text())
config["model"]["model_path"] = str(run / "model" / model.name)
config["tools"]["stedgeai"]["path_to_stedgeai"] = str(compiler)
config["mlflow"]["uri"] = str(root / "experiments/mlruns")
config["hydra"] = {"run": {"dir": str(run)}, "job": {"chdir": False}}
(run / name).write_text(yaml.safe_dump(config, sort_keys=False))
PY

export CUDA_VISIBLE_DEVICES=""
export HYDRA_FULL_ERROR=1
export CLEARML_OFFLINE_MODE=1
export STM32N6_NEURALART_PROFILE="default@$RUN/$(basename "$PROFILE")"

cd "$MZ/instance_segmentation"
printf '本次分析結果：%s\n' "$RUN"
"$MAMBA" run -p "$ENV_MZ" python stm32ai_main.py \
  --config-path "$RUN" --config-name benchmark_n6_seg_local \
  2>&1 | tee "$RUN/console.log"

printf '\n===== 本機分析程序結束 =====\n'
printf '結果位置：%s\n' "$RUN"
printf '尚未建置或燒錄完整的板端應用程式。\n'
