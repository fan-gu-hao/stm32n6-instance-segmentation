"""Compare two STM32N6 segmentation exports from the same ONNX and calibration images."""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from collections import Counter
from importlib import metadata
from io import BytesIO
from pathlib import Path
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "configs/yolov8n_seg_int8_int8.yaml"
QUANTIZER = ROOT / "stm32ai-modelzoo-services/tutorials/scripts/yolov8_quantization/tflite_quant.py"
MODEL = "yolov8n_256_quant_pc_ii_seg_coco-st.tflite"
SAMPLE = "calibration_image_sample_data_20x128x128x3_float32.npy"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inspect_model(path):
    try:
        import tflite as schema
    except ImportError:
        from tensorflow.lite.python import schema_py_generated as schema

    data = path.read_bytes()
    if data[4:8] != b"TFL3":
        raise ValueError(f"Not a TFLite model: {path}")
    model = schema.Model.GetRootAsModel(data, 0)
    if model.SubgraphsLength() != 1:
        raise ValueError(f"Expected one segmentation subgraph: {path}")
    graph = model.Subgraphs(0)
    op_names = {v: k for k, v in vars(schema.BuiltinOperator).items() if isinstance(v, int)}
    dtype_names = {v: k for k, v in vars(schema.TensorType).items() if isinstance(v, int)}
    counts = Counter()
    for i in range(graph.OperatorsLength()):
        code = model.OperatorCodes(graph.Operators(i).OpcodeIndex())
        # Old FlatBuffers use the byte field for operators below 127.
        counts[op_names[max(code.BuiltinCode(), code.DeprecatedBuiltinCode())]] += 1

    def describe(index):
        tensor = graph.Tensors(index)
        quant = tensor.Quantization()
        return {
            "name": tensor.Name().decode(),
            "shape": [tensor.Shape(i) for i in range(tensor.ShapeLength())],
            "dtype": dtype_names[tensor.Type()],
            "scale": [quant.Scale(i) for i in range(quant.ScaleLength())] if quant else [],
            "zero_point": [quant.ZeroPoint(i) for i in range(quant.ZeroPointLength())] if quant else [],
        }

    return {
        "path": str(path.resolve()), "sha256": hashlib.sha256(data).hexdigest(),
        "operators": dict(sorted(counts.items())),
        "inputs": [describe(graph.Inputs(i)) for i in range(graph.InputsLength())],
        "outputs": [describe(graph.Outputs(i)) for i in range(graph.OutputsLength())],
    }


def convert(onnx, destination, gpu_delegate):
    import onnx2tf

    # Match Ultralytics 8.3.157 for SavedModel creation. Both passes omit the
    # auxiliary Ultralytics INT8 TFLites; the ST quantizer reads saved_model.pb.
    onnx2tf.convert(
        input_onnx_file_path=str(onnx), output_folder_path=str(destination),
        not_use_onnxsim=True, verbosity="error", enable_batchmatmul_unfold=True,
        output_signaturedefs=True, disable_group_convolution=False,
        output_integer_quantized_tflite=False,
        optimization_for_gpu_delegate=gpu_delegate,
    )


def converter_sample(run, requested):
    import numpy as np

    sample = run / SAMPLE
    source = requested or ROOT / SAMPLE
    if requested is not None or source.is_file():
        shutil.copyfile(source, sample)
    else:
        # onnx2tf reads this shape-check input from its working directory.
        # Fetch it once so both runs use identical data, even on different dates.
        url = "https://github.com/ultralytics/assets/releases/download/v8.3.0/" + SAMPLE + ".zip"
        with urlopen(url, timeout=30) as response, ZipFile(BytesIO(response.read())) as archive:
            with archive.open(SAMPLE) as member, sample.open("wb") as output:
                shutil.copyfileobj(member, output)
        if digest(sample) != "7760bb2bc187ab76c0a9249033ccfe2bf98423f075d6251d966a5deedc8a1379":
            raise ValueError(f"Unexpected content in the downloaded converter sample: {url}")
    array = np.load(sample, mmap_mode="r", allow_pickle=False)
    if array.shape != (20, 128, 128, 3) or array.dtype != np.float32:
        raise ValueError(f"Unexpected converter sample shape or dtype: {sample}")
    return sample


def run_logged(command, directory, filename):
    log_path = directory / filename
    print(f"Running {directory.name}: {log_path}", flush=True)
    with log_path.open("w") as log:
        status = subprocess.run(command, cwd=directory, stdout=log, stderr=subprocess.STDOUT)
    if status.returncode:
        raise RuntimeError(f"Command exited with status {status.returncode}; see {log_path}")


def export_pair(args):
    import onnx
    import tensorflow as tf
    import yaml

    source = args.onnx.resolve(strict=True)
    if not source.is_file():
        raise ValueError(f"Missing ONNX model: {source}")
    quantizer = args.quantizer.resolve(strict=True)
    python = str(args.quant_python.absolute())
    config = yaml.safe_load(CONFIG.read_text())
    images = sorted(p for p in args.calibration.iterdir() if p.is_file() and p.name.endswith(".jpg"))
    if not images:
        raise ValueError("The ST quantizer needs lowercase .jpg calibration images.")
    report = {
        "onnx": {"path": str(source), "sha256": digest(source)},
        "onnx2tf": metadata.version("onnx2tf"),
        "tensorflow_export": tf.__version__,
        "tensorflow_quantization": subprocess.check_output(
            [python, "-c", "import tensorflow as tf; print(tf.__version__)"], text=True).strip(),
        "quantizer": {"path": str(quantizer), "sha256": digest(quantizer)},
        "config_sha256": digest(CONFIG),
        "calibration": {}, "models": {},
    }
    for key in ("baseline", "official"):
        reference = getattr(args, key)
        if reference is not None:
            report["models"][key] = inspect_model(reference)
    run = args.output.resolve()
    # A new destination ensures retries cannot mix a stale model and a failed export.
    run.mkdir(parents=True, exist_ok=False)
    # The converter may rewrite ONNX inputs (including during op naming).
    # Embed any external data once, then give each export its own private copy.
    sample = converter_sample(run, args.converter_sample)
    report["converter_sample_sha256"] = digest(sample)
    frozen = run / "source.onnx"
    onnx.save_model(onnx.load_model(source), frozen)
    report["onnx"]["frozen_sha256"] = digest(frozen)
    calibration = run / "calibration"
    calibration.mkdir()
    for image in images:
        copied = calibration / image.name
        shutil.copyfile(image, copied)
        report["calibration"][image.name] = digest(copied)
    config["quantization"]["calib_dataset_path"] = str(calibration)
    for name in ("gpu_on", "gpu_off"):
        variant = run / name
        variant.mkdir()
        saved_model = variant / "saved_model"
        quantized = variant / "quantized"
        # Spawn separate conversion processes so TensorFlow/Keras state cannot
        # leak from the control into the candidate. Keep converter scratch out of the repo.
        shutil.copyfile(sample, variant / SAMPLE)
        variant_onnx = variant / source.name
        shutil.copyfile(frozen, variant_onnx)
        child = [sys.executable, str(Path(__file__).resolve()), "_convert", name, str(variant_onnx), str(saved_model)]
        run_logged(child, variant, "export.log")
        if not (saved_model / "saved_model.pb").is_file():
            raise RuntimeError(f"Missing SavedModel; see {variant / 'export.log'}")

        config["model"]["model_path"] = str(saved_model)
        config["quantization"]["export_path"] = str(quantized)
        config["hydra"]["run"]["dir"] = str(variant / "hydra")
        (variant / "quantization.yaml").write_text(yaml.safe_dump(config, sort_keys=False))
        quantize = [python, str(quantizer), "--config-path", str(variant), "--config-name", "quantization"]
        run_logged(quantize, variant, "quantization.log")
        result = inspect_model(quantized / MODEL)
        inputs, outputs = result["inputs"], result["outputs"]
        if (len(inputs) != 1 or inputs[0]["shape"] != [1, 256, 256, 3]
                or sorted(x["shape"] for x in outputs) != [[1, 64, 64, 32], [1, 116, 1344]]
                or any(x["dtype"] != "INT8" or not x["scale"] for x in inputs + outputs)):
            raise ValueError(f"Unexpected INT8 segmentation interface in {result['path']}")
        report["models"][name] = result
    if digest(source) != report["onnx"]["sha256"]:
        raise RuntimeError("Source ONNX changed during export; rerun using a stable file.")
    counts = {key: m["operators"].get("MUL", 0) for key, m in report["models"].items()}
    report["mul_removed"] = counts["gpu_on"] - counts["gpu_off"]
    (run / "comparison.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"MUL counts: {counts}; removed: {report['mul_removed']}")
    print(run / "comparison.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    inspect = commands.add_parser("inspect", help="read graph and quantized input/output metadata")
    inspect.add_argument("models", nargs="+", type=Path)
    export = commands.add_parser("export", help="re-export and quantize both variants")
    export.add_argument("--onnx", type=Path, default=ROOT / "models/yolov8n-seg.onnx")
    export.add_argument("--calibration", type=Path, default=ROOT / "datasets/coco8-seg/images/val")
    export.add_argument("--output", required=True, type=Path, help="new directory for both builds")
    export.add_argument("--baseline", type=Path, help="existing measured INT8 TFLite for comparison")
    export.add_argument("--official", type=Path, help="official 256x256 INT8 TFLite for comparison")
    export.add_argument("--converter-sample", type=Path, help="cached onnx2tf 20x128x128x3 float32 .npy")
    export.add_argument("--quant-python", type=Path, default=Path(sys.executable))
    export.add_argument("--quantizer", type=Path, default=QUANTIZER)
    args = parser.parse_args()
    if args.command == "inspect":
        print(json.dumps([inspect_model(p) for p in args.models], indent=2))
    else:
        export_pair(args)


if __name__ == "__main__":
    if sys.argv[1:2] == ["_convert"] and len(sys.argv) == 5:
        convert(Path(sys.argv[3]), Path(sys.argv[4]), sys.argv[2] == "gpu_on")
    else:
        main()
