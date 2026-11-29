#!/usr/bin/env python3
"""在固定的 50 張影像上，一致地比較不同 INT8 模型的電腦端人物框與遮罩。"""
import argparse
import hashlib
import json
from pathlib import Path

import cv2
import numpy as np
from scipy.optimize import linear_sum_assignment

REFERENCE = Path(__file__).resolve().parents[1] / "docs/a2_validation_20260918/regression50"
SIZE = 256
MASK = 64
CONFIDENCE = 0.25
NMS_IOU = 0.5
MAX_DETECTIONS = 10
SMALL_PERSON_HEIGHT = 64


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_sample(root, entry, lines):
    image_path = root / "images/train2017" / Path(entry["image"]).name
    label_path = root / "labels/train2017" / Path(entry["label"]).name
    if digest(image_path) != entry["image_sha256"] or digest(label_path) != entry["label_sha256"]:
        raise ValueError(f"影像或標註不符合固定版本：{image_path.name}")
    image = cv2.imread(str(image_path))
    height, width = image.shape[:2]
    x, y, w, h = entry["crop_xywh"]
    crop = image[y:y+h, x:x+w]
    rgb = cv2.cvtColor(cv2.resize(crop, (SIZE, SIZE)), cv2.COLOR_BGR2RGB)
    labels = label_path.read_text().splitlines()
    truth = []
    for number in lines:
        label, *coords = labels[number - 1].split()
        if int(label) != 0:
            raise ValueError(f"固定的人物標註列與檔案不符：{label_path.name}, {number}")
        points = np.array(coords, np.float32).reshape(-1, 2) * [width, height]
        full = np.zeros((height, width), np.uint8)
        cv2.fillPoly(full, [np.rint(points).astype(np.int32)], 1)
        region = full[y:y+h, x:x+w]
        rx, ry, rw, rh = cv2.boundingRect(region)
        box = np.array([rx, ry, rx+rw, ry+rh]) * (SIZE / w)
        mask = cv2.resize(region, (MASK, MASK), interpolation=cv2.INTER_NEAREST).astype(bool)
        truth.append((box, mask))
    return rgb, truth


def box_iou(box, others):
    intersection = np.maximum(np.minimum(box[2:], others[:, 2:])
                              - np.maximum(box[:2], others[:, :2]), 0).prod(axis=1)
    area = np.maximum(box[2:] - box[:2], 0).prod()
    areas = np.maximum(others[:, 2:] - others[:, :2], 0).prod(axis=1)
    return intersection / np.maximum(area + areas - intersection, 1e-9)


def predict_people(runner, input_info, outputs, rgb, confidence, small_person_confidence=None):
    runner.set_tensor(input_info["index"], (rgb.astype(np.int16) - 128).astype(np.int8)[None])
    runner.invoke()

    def output(shape):
        detail = outputs[shape]
        scale, zero = detail["quantization"]
        if detail["dtype"] != np.int8 or scale <= 0:
            raise ValueError(f"需要每個輸出各自的 INT8 量化資訊：{detail['name']}")
        return (runner.get_tensor(detail["index"])[0].astype(np.float32) - zero) * scale

    pred = output((1, 116, 1344)).T
    proto = output((1, 64, 64, 32))
    classes = pred[:, 4:84].argmax(axis=1)
    scores = pred[np.arange(len(pred)), 4 + classes]
    centers, half = pred[:, :2] * SIZE, pred[:, 2:4] * (SIZE / 2)
    boxes = np.column_stack((centers - half, centers + half))
    eligible = scores > confidence
    if small_person_confidence is not None:
        height = np.clip(boxes[:, 3], 0, SIZE) - np.clip(boxes[:, 1], 0, SIZE)
        small = (classes == 0) & (height > 0) & (height < SMALL_PERSON_HEIGHT)
        eligible |= small & (scores > small_person_confidence)
    order = np.argsort(-scores, kind="stable")
    order = order[eligible[order]]
    keep = []
    while len(order) and len(keep) < MAX_DETECTIONS:
        i = order[0]
        keep.append(i)
        others = order[1:]
        overlap = box_iou(boxes[i], boxes[others])
        order = others[(classes[others] != classes[i]) | (overlap <= NMS_IOU)]

    result = []
    yy, xx = np.ogrid[:MASK, :MASK]
    for i in keep:
        if classes[i] != 0:
            continue
        box = np.clip(boxes[i], 0, SIZE)
        x1, y1, x2, y2 = box * (MASK / SIZE)
        mask = (proto @ pred[i, 84:] > 0) & (xx >= x1) & (xx < x2) & (yy >= y1) & (yy < y2)
        result.append((box, mask))
    return result


def evaluate(model, samples, confidence, small_person_confidence=None):
    try:
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        from tensorflow.lite.python.interpreter import Interpreter
    runner = Interpreter(model_path=str(model), num_threads=1)
    runner.allocate_tensors()
    input_info, = runner.get_input_details()
    scale, zero = input_info["quantization"]
    if (tuple(input_info["shape"]) != (1, SIZE, SIZE, 3) or input_info["dtype"] != np.int8
            or zero != -128 or not np.isclose(scale, 1/255)):
        raise ValueError("此回歸僅適用於原專案約定的 INT8 RGB 輸入")
    outputs = {tuple(detail["shape"]): detail for detail in runner.get_output_details()}
    if outputs.keys() != {(1, 116, 1344), (1, 64, 64, 32)}:
        raise ValueError(f"輸出形狀不符：{list(outputs)}")

    tp = fp = fn = 0
    mask_ious = []
    groups = {"small": [0, 0], "crowded": [0, 0]}
    for entry, rgb, truth in samples:
        predictions = predict_people(runner, input_info, outputs, rgb, confidence, small_person_confidence)
        matched = 0
        if truth and predictions:
            boxes = np.array([p[0] for p in predictions])
            ious = np.stack([box_iou(t[0], boxes) for t in truth])
            # 一個有效配對的分數大於整張圖所有 IoU 之和。
            valid = ious >= 0.5
            rows, cols = linear_sum_assignment(np.where(valid, MAX_DETECTIONS+1+ious, 0), maximize=True)
            for i, j in zip(rows, cols):
                if valid[i, j]:
                    matched += 1
                    a, b = truth[i][1], predictions[j][1]
                    union = (a | b).sum()
                    if union:
                        mask_ious.append(float((a & b).sum() / union))
        tp += matched
        fp += len(predictions) - matched
        fn += len(truth) - matched
        for name, selected in (("small", bool(truth) and entry["max_person_height_px"] < SMALL_PERSON_HEIGHT),
                               ("crowded", len(truth) >= 5)):
            if selected:
                groups[name][0] += matched
                groups[name][1] += len(truth)
    return {"model": model.name, "sha256": digest(model), "tp": tp, "fp": fp, "fn": fn,
            "mean_matched_mask_iou": float(np.mean(mask_ious)) if mask_ious else None,
            "small_matched_total": groups["small"], "crowded_matched_total": groups["crowded"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dataset", type=Path, required=True, help="解壓縮後的 coco128-seg 目錄")
    parser.add_argument("models", type=Path, nargs="+")
    parser.add_argument("--confidence", type=float, default=CONFIDENCE, help="所有模型共用的分數門檻")
    parser.add_argument("--small-person-confidence", type=float, help="只放寬可見框高小於 64 像素的人物分數門檻")
    args = parser.parse_args()
    if not 0 <= args.confidence <= 1:
        parser.error("分數門檻必須介於 0 和 1 之間")
    if args.small_person_confidence is not None and not 0 <= args.small_person_confidence <= args.confidence:
        parser.error("小人物門檻必須介於 0 和一般門檻之間")
    manifest = json.loads((REFERENCE / "inputs_manifest.json").read_text())
    gt = json.loads((REFERENCE / "evaluation.json").read_text())["gt_label_lines"]
    samples = [(e, *load_sample(args.dataset, e, gt[str(e["image_id"])])) for e in manifest["images"]]
    checksum = hashlib.sha256(b"".join(rgb.tobytes() for _, rgb, _ in samples)).hexdigest()
    if checksum != manifest["arrays"]["uint8"]["tensor_sha256"]:
        raise ValueError("解碼後的 RGB 像素與 A2 固定輸入不同")
    reports = [evaluate(model, samples, args.confidence, args.small_person_confidence) for model in args.models]
    report = {"target": "PC", "confidence": args.confidence, "rgb_sha256": checksum,
              "images": len(samples), "results": reports}
    if args.small_person_confidence is not None:
        report.update(small_person_confidence=args.small_person_confidence, small_person_height_lt_px=SMALL_PERSON_HEIGHT)
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
