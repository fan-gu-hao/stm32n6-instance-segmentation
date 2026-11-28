# STM32N6 分割模型與取像改版

本版將同一份模型的匯出選項與韌體的取像、紀錄方式分開測試。模型已完成電腦端量化和影像回歸。四種韌體組合都以原 A1 模型的產碼完成 Cortex-M55 交叉編譯與連結。新模型的 Neural-ART 產碼、燒錄、實際幀率與板端辨識仍待實機驗證。上一版的 48.61 毫秒推論與單人每秒 8.07 次更新屬於[原板端量測](../a3_performance_20260918/README.md)。

## 模型結果

以雜湊與專案紀錄相同的原始權重，沿用 Ultralytics 8.3.157 的 TFLite 目標偵測頭、固定 256 × 256 及第 19 版算子集，重建 ONNX。把同一份 ONNX 分別用 onnx2tf 1.26.3 匯出，兩組僅改變傳給轉換器的 `optimization_for_gpu_delegate`，再以相同四張校正圖及 ST 程式逐通道量化。每組的偵測與遮罩輸出依形狀辨認，依各自尺度與零點還原。

| 同批 50 張圖，59 名人物 | 乘法節點 | 全圖節點 | 找對／誤報／漏掉 | 小人物組 | 多人組 | 已配對遮罩平均 IoU |
|---|---:|---:|---:|---:|---:|---:|
| 同輪重建，開啟選項 | 332 | 557 | 39／5／20 | 2／9 | 14／30 | 0.7694 |
| 同輪重建，關閉選項 | 68 | 293 | 39／4／20 | 2／9 | 14／30 | 0.7635 |
| ST 官方 256 模型 | 68 | 293 | 40／11／19 | 3／9 | 14／30 | 0.7565 |

以相同 50 張影像比較兩份浮點模型，兩個完整輸出逐元素相同。量化後，兩組找對的人數相同，候選少一次誤報，平均遮罩重疊度下降約 0.006。66 處 SiLU 各少四個逐元素乘法，其他算子類型的數量相同。模型節點數無法換算為板端毫秒。

測試核對原 A2 影像、標註與裁切後 RGB 像素的 SHA-256。新版電腦評估採各類別獨立抑制重疊框、浮點分數大於 0.25、最多十個物件，依 64 × 64 人工標註遮罩計算配對 IoU。小人物組為全圖人物都低於 64 像素高，多人組為至少五人的影像。此次重建控制檔的雜湊與 A1 保存的歷史量化檔不同；表中三列均以本次同一套評估程式產生。這組測試未涵蓋板端的 C 後處理。[模型雜湊、各算子數量與測試環境](host-results.json)

## 韌體結果

第二條影像管線把快照寫入獨立、32 位元組對齊的 192 KiB 外部記憶體暫存區。影格完成中斷發布時間與序號，主程式讀取完整影像並複製到既有模型輸入，接著立即啟動下一張快照，再執行本張推論。每次只有一個快照請求，攝影機和模型各自使用獨立的區域。原始模型輸入與其中一個原始輸出共用 40,704 位元組，這個設計避免在後處理期間覆寫輸出。[韌體實作](../../firmware/Application/STM32N6570-DK/Src/main.c) · [A1 模型輸出入位址](../a3_performance_20260918/validation/probe/runtime_info.json)

| 準備模式 | 取像 | 紀錄 | 用途 |
|---|---|---|---|
| `baseline` | 循序 | 每幀明細 | 對照已發布的循序版本 |
| `quiet` | 循序 | 區域事件、錯誤、每千次更新摘要 | 量逐幀文字及遮罩像素統計的成本 |
| `overlap` | 重疊 | 同上 | 與 quiet 比較取像排程 |

已用 GNU Arm 14.3.1、原 A1 產碼和雜湊符合 A1 的執行期函式庫交叉編譯，沿用 CubeIDE 的編譯與連結選項，省略 ST 專用的程式複雜度報告選項。兩個設定開關的四種組合皆成功連結。重疊版的連結符號顯示暫存區起點為 `0x9124B0A0`，大小 `0x30000`；循序版無這筆額外配置。主機測試涵蓋時間計數器回捲、統計視窗邊界與第 95 百分位數。模擬亦檢查延遲或遺失的影格中斷，實機仍須驗證攝影機與 NPU 同時存取時的匯流排競爭、影像內容與顯示。

## 從原 Ubuntu 專案重現

以下在新版倉庫根目錄執行。原工作目錄提供 ONNX、校正圖、既有開發環境，以及已初始化的 ST 模型工具庫和巢狀 STM32N6 子專案。每次使用新的工作目錄，以便保留不同批次的結果。

```bash
ORIGINAL="$HOME/STM32N6ai/course14_yolov8n_seg_n6"
EXPORT_PY="$HOME/STM32N6ai/course13_yolov8_coco80_n6/env_export/bin/python"
ZOO="$ORIGINAL/stm32ai-modelzoo-services"
RUN="$(mktemp -d "$HOME/STM32N6ai/n6-perf-XXXXXX")"
MODEL=yolov8n_256_quant_pc_ii_seg_coco-st.tflite
```

**重建與比較模型。** `gpu_on` 與 `gpu_off` 共用模型、校正資料與量化程式。轉換器會優先使用新版倉庫根目錄的轉換樣本，亦可透過 `--converter-sample` 明確指定本機樣本。此樣本用於轉換器檢查，ST 量化使用的是 `--calibration` 指定的圖片。

```bash
"$EXPORT_PY" scripts/compare_segmentation_exports.py export \
  --onnx "$ORIGINAL/models/yolov8n-seg.onnx" \
  --calibration "$ORIGINAL/datasets/coco8-seg/images/val" \
  --quantizer "$ZOO/tutorials/scripts/yolov8_quantization/tflite_quant.py" \
  --baseline "$ORIGINAL/models/st_quantized/$MODEL" \
  --output "$RUN/models"
CONTROL="$RUN/models/gpu_on/quantized/$MODEL"
CANDIDATE="$RUN/models/gpu_off/quantized/$MODEL"
```

**驗證人物與遮罩。** 下列資料集取自 A2 記錄中的原始位址。程式會逐張檢查檔案雜湊及全部 RGB 張量雜湊。可將官方模型路徑接在同一行最後，一次比較三個模型。

```bash
curl -fL https://github.com/ultralytics/assets/releases/download/v0.0.0/coco128-seg.zip -o "$RUN/coco128-seg.zip"
echo "8219f78b7d5ec2a164b2f8bca873918c34d275bc94e3bd87cf01b15d97fe1cad  $RUN/coco128-seg.zip" | sha256sum -c - && unzip -q "$RUN/coco128-seg.zip" -d "$RUN"
"$EXPORT_PY" scripts/evaluate_segmentation_pc.py --dataset "$RUN/coco128-seg" "$CONTROL" "$CANDIDATE"
```

**準備韌體及本機模型編譯。** 每種模式建立獨立的 ST 專案副本，核對 A1 來源後套用本版原始碼。這些命令完成後可在 `$RUN/zoo-overlap/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/STM32CubeIDE` 匯入工程，以 `ModelZoo` 組態建置。下列分析腳本會使用本機 ST Edge AI Core，保存實際模型及配置；輸出的編譯估計與實板執行時間要分開記錄。

```bash
for mode in baseline quiet overlap; do
  python3 scripts/prepare_n6_perf.py "$RUN/zoo-$mode" --source-zoo "$ZOO" --mode "$mode" || exit 1
done
bash scripts/n6_benchmark_local.sh --model-zoo "$RUN/zoo-overlap" --model "$CONTROL"
bash scripts/n6_benchmark_local.sh --model-zoo "$RUN/zoo-overlap" --model "$CANDIDATE"
```

**板端驗收。** 部署命令會重新產碼、建置、簽章並寫入連接的開發板。先用原 A1 量化檔，在相同相機、照明與場景依序測試三種模式，可單獨量出減少紀錄與重疊取像的效果。再固定 `overlap` 模式改用候選模型。下列是最後一組的命令。

```bash
bash scripts/deploy_n6_seg.sh --model-zoo "$RUN/zoo-overlap" --model "$CANDIDATE"
```

- 透過每秒 115,200 位元的串列埠讀取紀錄。確認開機的 `PERF_CONFIG`。完整紀錄版保留 `FRAME / DET / END / PROFILE`，精簡版於暖機後每 1,000 個顯示更新間隔輸出一次 `PERF`，欄位順序見啟動時的 `PERF_HEADER`。
- 每秒更新數等於 `1000 × samples / elapsed_ms`；各階段平均毫秒等於其 `total_ms / samples`。比對 `wait_total_ms`、`prep_total_ms`、`inference_total_ms`，以及從來源影格完成至判定、顯示提交的第 95 百分位數。窗間用一個影格重新建立起點，排除送出摘要本身的耗時。序號記錄推論管線收到的快照。
- 固定模型後比較無人和一人場景，各至少取得完整 1,000 次更新。每秒 15 次是單人場景的第一個工程目標。純模型另以同一塊板的 NPU 驗證程式，對原始、候選與官方模型做相同輸入、暖機後各 30 次的對照。
- 單人長時間留在區域內時，核對遮罩、人物框與區域事件。現有進入／離開採連續 3／5 幀，幀率提高後，相同幀數對應的秒數會改變。最後重跑冷開機、取像逾時與長時間穩定性驗收。

若已保存產品模式的串列文字紀錄，下列指令把摘要換算成每秒更新數、平均推論時間、平均等候時間與第 95 百分位影格年齡。

```bash
awk -F, '$1=="PERF" && NF==19 && $6>0 && $7>0 {printf "%.2f updates/s, inference %.2f ms, wait %.2f ms, decision P95 %s ms, display P95 %s ms\n", 1000*$6/$7, $16/$6, $14/$6, $9, $11}' camera.log
```
