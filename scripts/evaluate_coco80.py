"""Evaluate deployed box and mask decisions on cropped COCO val2017 images."""

import argparse
import csv
import ctypes as ct
import hashlib
import os
import subprocess
import tempfile
import zipfile
from collections import defaultdict
from contextlib import nullcontext
from pathlib import Path

import cv2
import numpy as np
from pycocotools import mask as coco_mask
from pycocotools.coco import COCO
from scipy.optimize import linear_sum_assignment

ROOT = Path(__file__).resolve().parents[1]
BRIDGE = ROOT / "tests/coco80"
BOARD = Path("Application/STM32N6570-DK")
LIB = Path("Middlewares/stm32-vision-models-postprocessing/lib_vision_models_pp")
CHINESE = [
    "人",
    "自行車",
    "汽車",
    "機車",
    "飛機",
    "公車",
    "火車",
    "卡車",
    "船",
    "紅綠燈",
    "消防栓",
    "停車標誌",
    "停車計時器",
    "長椅",
    "鳥",
    "貓",
    "狗",
    "馬",
    "羊",
    "牛",
    "大象",
    "熊",
    "斑馬",
    "長頸鹿",
    "背包",
    "雨傘",
    "手提包",
    "領帶",
    "行李箱",
    "飛盤",
    "雙板滑雪板",
    "單板滑雪板",
    "球",
    "風箏",
    "棒球棒",
    "棒球手套",
    "滑板",
    "衝浪板",
    "網球拍",
    "瓶子",
    "酒杯",
    "杯子",
    "叉子",
    "刀子",
    "湯匙",
    "碗",
    "香蕉",
    "蘋果",
    "三明治",
    "柳橙",
    "花椰菜",
    "胡蘿蔔",
    "熱狗",
    "披薩",
    "甜甜圈",
    "蛋糕",
    "椅子",
    "沙發",
    "盆栽",
    "床",
    "餐桌",
    "馬桶",
    "電視",
    "筆電",
    "滑鼠",
    "遙控器",
    "鍵盤",
    "手機",
    "微波爐",
    "烤箱",
    "烤麵包機",
    "水槽",
    "冰箱",
    "書",
    "時鐘",
    "花瓶",
    "剪刀",
    "泰迪熊",
    "吹風機",
    "牙刷",
]


def build_decoder(sdk, temporary):
    src = sdk / LIB / "Src"
    binary = temporary / "decode.so"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-O2",
            "-shared",
            "-fPIC",
            "-I",
            BRIDGE,
            "-I",
            sdk / BOARD / "Inc",
            "-I",
            sdk / LIB / "Inc",
            BRIDGE / "decode.c",
            src / "iseg_pp_yolov8.c",
            src / "vision_models_pp.c",
            src / "vision_models_pp_maxi_is8.c",
            "-lm",
            "-o",
            binary,
        ],
        check=True,
    )
    library = ct.CDLL(str(binary))
    # This symbol is present in the firmware with the deployed small-person policy.
    if not hasattr(library, "ProjectKeepBox"):
        raise ValueError("Use the STM32N6 SDK prepared with --mode current")
    decode = library.decode
    array = np.ctypeslib.ndpointer
    i8 = array(dtype=np.int8, flags="C_CONTIGUOUS")
    decode.argtypes = [
        i8,
        i8,
        ct.c_int,
        ct.c_float,
        ct.c_int,
        ct.c_float,
        array(dtype=np.float32, flags="C_CONTIGUOUS"),
        array(dtype=np.uint8, flags="C_CONTIGUOUS"),
    ]
    decode.restype = ct.c_int
    return decode


def load_model(path):
    try:
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        from tensorflow.lite.python.interpreter import Interpreter
    net = Interpreter(model_path=path, num_threads=2)
    net.allocate_tensors()
    (inp,) = net.get_input_details()
    scale, zero = inp["quantization"]
    if (
        tuple(inp["shape"]) != (1, 256, 256, 3)
        or inp["dtype"] != np.int8
        or zero != -128
        or not np.isclose(scale, 1 / 255)
    ):
        raise ValueError(f"Unexpected input in {path}")
    outputs = {tuple(t["shape"]): t for t in net.get_output_details()}
    det, proto = outputs[(1, 116, 1344)], outputs[(1, 64, 64, 32)]
    if any(o["dtype"] != np.int8 or o["quantization"][0] <= 0 for o in (det, proto)):
        raise ValueError(f"Unexpected outputs in {path}")
    return net, inp["index"], det, proto


def sample(coco, image_id, category_index, folder, archive):
    info = coco.imgs[image_id]
    h, w = info["height"], info["width"]
    file = info["file_name"]
    raw = (folder / file).read_bytes() if archive is None else archive.read("val2017/" + file)
    pixels = np.frombuffer(raw, np.uint8)
    image = cv2.imdecode(pixels, cv2.IMREAD_COLOR)
    if image is None or image.shape[:2] != (h, w):
        image = cv2.imdecode(pixels, cv2.IMREAD_COLOR | cv2.IMREAD_IGNORE_ORIENTATION)
    if image is None or image.shape[:2] != (h, w):
        raise ValueError(file)
    side = min(h, w)
    x, y = (w - side) // 2, (h - side) // 2
    rgb = cv2.cvtColor(cv2.resize(image[y : y + side, x : x + side], (256, 256)), cv2.COLOR_BGR2RGB)
    truth, crowd = defaultdict(list), defaultdict(list)
    for ann in coco.imgToAnns[image_id]:
        mask = np.ascontiguousarray(coco.annToMask(ann)[y : y + side, x : x + side])
        left, top, bw, bh = cv2.boundingRect(mask)
        if not bw or not bh:
            continue
        c = category_index[ann["category_id"]]
        if ann["iscrowd"]:
            crowd[c].append(np.array([left, top, bw, bh]) / side)
        else:
            truth[c].append((np.array([left, top, left + bw, top + bh]) / side, mask))
    return (rgb.astype(np.int16) - 128).astype(np.int8)[None], truth, crowd


def predict(model, decode, image):
    net, index, det, proto = model
    net.set_tensor(index, image)
    net.invoke()
    rows = np.empty((10, 6), np.float32)
    masks = np.empty((10, 64, 64), np.uint8)
    ds, dz = det["quantization"]
    ps, pz = proto["quantization"]
    count = decode(
        net.get_tensor(det["index"])[0],
        net.get_tensor(proto["index"])[0],
        dz,
        ds,
        pz,
        ps,
        rows,
        masks,
    )
    if not 0 <= count <= len(rows):
        raise ValueError("Invalid detection count from C postprocessor")
    pred = defaultdict(list)
    for (cls, _, x, y, w, h), mask in zip(rows[:count], masks[:count]):
        if not 0 <= cls < 80 or int(cls) != cls:
            raise ValueError("Invalid class from C postprocessor")
        box = np.clip([x - w / 2, y - h / 2, x + w / 2, y + h / 2], 0, 1)
        if min(box[2:] - box[:2]) > 0:
            pred[int(cls)].append((box, mask))
    return pred


def score(truth, crowd, predictions, totals):
    for cls in truth.keys() | predictions.keys():
        gt = truth.get(cls, [])
        pred = predictions.get(cls, [])
        free = np.ones(len(pred), bool)
        mask_ious = []
        if gt and pred:
            gb = np.array([v[0] for v in gt])[:, None, :]
            pb = np.array([v[0] for v in pred])[None, :, :]
            inter = np.maximum(
                0, np.minimum(gb[:, :, 2:], pb[:, :, 2:]) - np.maximum(gb[:, :, :2], pb[:, :, :2])
            ).prod(2)
            union = (
                (gb[:, :, 2:] - gb[:, :, :2]).prod(2)
                + (pb[:, :, 2:] - pb[:, :, :2]).prod(2)
                - inter
            )
            iou = inter / np.maximum(union, 1e-9)
            # At most ten predictions. Prioritize the number of valid pairs, then IoU.
            rows, cols = linear_sum_assignment(np.where(iou >= 0.5, 11 + iou, 0), maximize=True)
            for row, col in zip(rows, cols):
                if iou[row, col] < 0.5:
                    continue
                free[col] = False
                box, mask = pred[col]
                real = gt[row][1]
                side = real.shape[0]
                grid = (np.arange(side) + 0.5) / side
                inside = ((grid >= box[1]) & (grid < box[3]))[:, None] & (
                    (grid >= box[0]) & (grid < box[2])
                )
                got = (cv2.resize(mask, (side, side), interpolation=cv2.INTER_NEAREST) > 0) & inside
                mask_ious.append(np.count_nonzero(got & real) / np.count_nonzero(got | real))
        ignored = 0
        if free.any() and crowd.get(cls):
            boxes = [[b[0], b[1], b[2] - b[0], b[3] - b[1]] for b, _ in pred]
            inside = coco_mask.iou(boxes, crowd[cls], [1] * len(crowd[cls])).max(axis=1) >= 0.5
            ignored = int((free & inside).sum())
        tp = len(mask_ious)
        totals[cls] += [
            tp,
            len(pred) - tp - ignored,
            len(gt) - tp,
            sum(mask_ious),
            sum(v >= 0.5 for v in mask_ious),
            ignored,
        ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--sdk", type=Path, required=True, help="STM32N6 subproject prepared with --mode current"
    )
    parser.add_argument("--annotations", type=Path, required=True, help="instances_val2017.json")
    parser.add_argument(
        "--images", type=Path, required=True, help="val2017.zip or directory of JPEGs"
    )
    parser.add_argument(
        "--model", nargs=2, action="append", required=True, metavar=("NAME", "TFLITE")
    )
    parser.add_argument("--output", type=Path, required=True, help="CSV destination")
    group = parser.add_mutually_exclusive_group()
    group.add_argument(
        "--reference256", action="store_true", help="use the original 256-image holdout"
    )
    group.add_argument(
        "--image-id", action="append", type=int, help="evaluate a specific COCO image; repeatable"
    )
    args = parser.parse_args()
    if len(dict(args.model)) != len(args.model):
        parser.error("Each model needs a distinct name")
    coco = COCO(str(args.annotations))
    cats = sorted(coco.cats)
    names = [coco.cats[c]["name"] for c in cats]
    if names != (ROOT / "configs/coco80_classes.txt").read_text().splitlines():
        parser.error("COCO category order differs from the firmware labels")
    mapping = {c: i for i, c in enumerate(cats)}
    ids = sorted(coco.imgs)
    if args.reference256:
        excluded = {
            a["image_id"] for a in coco.anns.values() if a["category_id"] == 1 and a["iscrowd"]
        }
        ids = sorted(
            set(ids) - excluded, key=lambda i: hashlib.sha256(f"n6-accept-1/{i}".encode()).digest()
        )[:256]
    elif args.image_id:
        ids = list(dict.fromkeys(args.image_id))
    models = {name: load_model(path) for name, path in args.model}
    totals = {name: np.zeros((80, 6)) for name in models}
    source = nullcontext(None) if args.images.is_dir() else zipfile.ZipFile(args.images)
    with tempfile.TemporaryDirectory() as tmp, source as archive:
        decode = build_decoder(args.sdk, Path(tmp))
        for pos, image_id in enumerate(ids, 1):
            image, truth, crowd = sample(coco, image_id, mapping, args.images, archive)
            for name, model in models.items():
                score(truth, crowd, predict(model, decode, image), totals[name])
            if pos % 128 == 0 or pos == len(ids):
                print(pos, "/", len(ids), flush=True)
    with args.output.open("w", newline="", encoding="utf-8-sig") as stream:
        writer = csv.writer(stream)
        writer.writerow(
            [
                "模型",
                "中文",
                "英文",
                "標註",
                "找對",
                "誤報",
                "漏檢",
                "精確率",
                "召回率",
                "配對遮罩平均交並比",
                "配對遮罩達標數",
                "群體忽略數",
            ]
        )
        for name, table in totals.items():
            for cls, (tp, fp, fn, overlap, ok, ignored) in enumerate(table):
                writer.writerow(
                    [
                        name,
                        CHINESE[cls],
                        names[cls],
                        int(tp + fn),
                        int(tp),
                        int(fp),
                        int(fn),
                        tp / (tp + fp) if tp + fp else "",
                        tp / (tp + fn) if tp + fn else "",
                        overlap / tp if tp else "",
                        int(ok),
                        int(ignored),
                    ]
                )
            print(name, "找對／誤報／漏檢", *table[:, :3].sum(axis=0).astype(int))


if __name__ == "__main__":
    main()
