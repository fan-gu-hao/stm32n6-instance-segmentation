# STM32N6 微控制器級邊緣人工智慧｜NPU 加速即時實例分割

**繁體中文** | [English](README.en.md)

這是一套採用**邊緣運算**（Edge Computing）的**即時影像物件辨識與實例分割系統**。STM32N6570-DK 開發板一上電，就會從外部快閃記憶體啟動。影像直接在鏡頭旁的微控制器上分析，辨識結果隨即疊回板載液晶螢幕（LCD）的即時畫面。

把鏡頭對準桌上的筆電、杯子或走進畫面的人，螢幕會為辨識到的物件標上名稱、畫框標出位置，並用彩色遮罩描出各自的外形。如果同時辨識到兩個杯子，每個杯子都有自己的框和遮罩，這就是**實例分割（Instance Segmentation）**。韌體也能判斷畫面中的指定區域是否有人，並在區域從無人變成有人、或恢復無人時，透過串列埠回報進入或離開事件。

攝影機同時提供兩路影像。一路持續更新螢幕背景，另一路產生 **256 × 256 彩色影像（RGB）**，交給晶片內建的神經網路加速器（NPU）執行 **YOLOv8n-seg**。模型經過 8 位元整數量化（INT8），可辨識 COCO 資料集的 **80 類物件**。相機拍攝下一幀時，加速器可以同時辨識已擷取的影像。同一批測試影像也分別交給電腦上的浮點模型、量化模型與板上的量化模型，以檢查轉換及部署對辨識結果的影響。[模型量化上板後的辨識準確度](#模型量化上板後的辨識準確度)

單人實測時，展示版（`small_person_1`）的**相機背景預覽為 30.11 幀／秒**。前景的框與遮罩則隨每輪辨識結果更新。另一次 **30.1 分鐘**的板上長測共更新 **47,000 次**辨識結果，**平均 26.003 次／秒**，最快的一組連續 1,000 次更新達 **27.671 次／秒**。[板上量測方法與紀錄](docs/performance-update/README.md#單人場景與持續運作)

![STM32N6570-DK 顯示人物、筆電、杯子與瓶子的辨識框和分割遮罩](assets/demo/stm32n6-instance-segmentation.jpg)

## 系統功能與驗證範圍

- 在板上處理 **256 × 256 RGB** 模型輸入，辨識 **80 類物件**，輸出類別、位置與每個物件的分割遮罩。
- 斷電重上後可獨立開機。韌體與模型保存在外部 NOR 快閃記憶體，應用程式採**載入後執行（Load and Run，LRUN）**，在晶片內部靜態記憶體（SRAM）運行。
- 串接攝影機擷取、同步推論與分割後處理。液晶螢幕（LCD）的背景圖層持續顯示相機預覽，前景圖層疊上辨識框與分割遮罩。
- 透過結構化串列資料傳回影格與物件資訊，並加入人物進入／離開指定區域的狀態判定。
- 完成模型正確性、完整處理週期、記憶體配置、來源重建與板端穩定性檢查。
- 保存操作方法、程式修改、工具版本、模型雜湊、實驗結果與失敗紀錄，形成可追溯的公開專案。

### 從上電到第一張相機畫面

1. **晶片載入第一階段啟動程式（FSBL）。** STM32N6570-DK 的兩個開機開關向左時，上電後由晶片內建開機程式（Boot ROM）從外部 NOR 的 `0x70000000` 讀取啟動映像，載入內部 SRAM2，再交給 FSBL 執行。[開機流程圖](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/Doc/Boot-Overview.md#boot-from-flash-with-first-stage-boot-loader)
2. **FSBL 把展示韌體搬進內部 SRAM。** FSBL 啟用處理器快取、設定時脈與腳位，將第二組高速序列介面（XSPI2）上的 NOR 設為記憶體映射模式，讓處理器能按位址讀取快閃記憶體。它把應用映像（`app_signed.bin`）連同標頭，從 `0x70100000` 複製到 `0x34000000`。[載入位址設定](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Projects/STM32N6570-DK/Templates/Template_FSBL_LRUN/FSBL/Inc/stm32_extmem_conf.h#L71-L99)
3. **切換中斷向量表與堆疊。** FSBL 把向量表位址暫存器（VTOR）設為 `0x34000400`，用表中第一格設定主堆疊指標（MSP），再跳到第二格指定的重設處理函式（`Reset_Handler`）。應用程式接著設定自己的堆疊下限、執行系統初始化（`SystemInit()`）、準備 C 語言的全域資料，才進入 `main()`。[交接程式](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Middlewares/ST/STM32_ExtMem_Manager/boot/stm32_boot_lrun.c#L207-L261) · [應用啟動程式](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/STM32Cube_FW_N6/Drivers/CMSIS/Device/ST/STM32N6xx/Source/Templates/gcc/startup_stm32n657xx_fsbl.s#L58-L100)
4. **應用程式啟動相機與辨識。** 此時程式已在內部 SRAM 執行，`SystemInit()` 可以重設 XSPI2 及其多工器（XSPIM）。進入 `main()` 後，`Hardware_init()` 透過 XSPI1 初始化並映射外部擬靜態記憶體（PSRAM），供相機與顯示緩衝區讀寫，再透過 XSPI2 重新映射 NOR 以讀取模型資料。主程式隨後初始化神經網路、分割後處理、相機與 LCD，啟動連續預覽。[控制器重設](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/STM32Cube_FW_N6/Drivers/CMSIS/Device/ST/STM32N6xx/Source/Templates/system_stm32n6xx_fsbl.c#L248-L255) · [展示版記憶體初始化](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L461-L505) · [相機預覽入口](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L184-L221)

<details>
<summary>查看開機位址、記憶體用途與斷電驗證</summary>

| 記憶體與位址 | 在展示版的用途 |
| --- | --- |
| 外部 NOR `0x70100400` → 內部 SRAM `0x34000400` | 應用向量表位於映像起點後 `0x400`（1,024 位元組）。搬移後，第一格存放初始堆疊頂端 `0x34100000`，下一格 `0x34000404` 存放重設處理函式入口。 |
| 外部 NOR `0x70380000`、`0x71380000` | 分別保存模型權重與神經網路加速器（NPU）的執行命令。應用映像可單獨更新，更換模型時可一併更新對應的資料區。 |
| 外部 PSRAM `0x91000000` 起的 16 MiB | 連結腳本保留給應用的外部工作區，用來存放相機取像緩衝區、LCD 背景和前景疊圖緩衝區。 |

[應用向量表與堆疊配置](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld#L3-L28) · [外部記憶體區段](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld#L152-L164) · [燒錄配置](docs/a5_acceptance_20260919/DELIVERY.md#L20-L25)

交接時，FSBL 暫停系統計時中斷（SysTick）並停用啟動階段的快取。它保存中斷遮罩（PRIMASK），暫時遮蔽一般中斷，切換向量表，清除舊的堆疊下限（MSPLIM）並載入應用堆疊，最後恢復原中斷遮罩並跳轉。[交接程式](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Middlewares/ST/STM32_ExtMem_Manager/boot/stm32_boot_lrun.c#L207-L261)

展示版接手後，將中央處理器設為 800 MHz、NPU 設為 1 GHz、主要周邊匯流排（HCLK）設為 200 MHz。原始韌體的開機驗收包含三次斷電冷開機，每次觀察約 30 秒串列輸出，三次均確認螢幕影像持續更新。[展示版時脈](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L975-L999) · [三次冷開機紀錄](docs/a5_acceptance_20260919/cold_boots.json)

</details>

**修正 ST 官方範例的韌體封裝版本相容性。STM32CubeProgrammer 自 v2.21 起，封裝這款 STM32N6 應用映像（v2.3 標頭）時須明確指定對齊。ST 手動操作說明已加入 `--align`，實例分割範例 v2.3.1 的自動部署設定仍沿用舊指令。本專案在 v2.23.0 明確設定 `-of 0x80000000` 與 `-align`，逐位元組確認應用程式從映像檔偏移 `0x400`（1,024 位元組）開始，並以燒錄讀回及三次斷電冷開機驗證。** [ST 手動指令](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/v2.3.1/README.md#program-the-firmware-in-the-external-flash) · [ST 自動部署設定](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/v2.3.1/stmaic_STM32N6570-DK.conf#L46) · [專案封裝修正](patches/instance_segmentation_signing_alignment.patch) · [映像位元組核對](docs/publication_supplement_20261113/uart_it/deploy_20260914_060547_683657/deploy_uart_it_v1.py#L66-L68) · [燒錄讀回](docs/a1_reproducible_20260918/flash_manifest.json) · [三次冷開機](docs/a5_acceptance_20260919/cold_boots.json)

## 開發流程與實機驗證

### 建立電腦上的辨識基準

先在 Ubuntu 電腦上執行原始 YOLOv8n-seg 浮點模型。用測試照片核對輸出的框與遮罩，再接上攝影機，確認實際畫面也能顯示辨識結果。這份電腦基準提供了比較起點，後續才能分辨量化與編譯上板各自帶來的差異。[電腦上的原始模型與測試影像](docs/pc_baseline.md)

### 模型轉換與產碼路線

把電腦模型搬到 STM32N6，要先匯出運算圖，再把部署用模型編譯給神經網路加速器（NPU）。原始 PyTorch 模型先匯出為 ONNX，再轉為 TensorFlow SavedModel。ST 的量化工具使用四張 COCO8-seg 校正影像，產生逐通道 8 位元整數模型（INT8 TFLite）。ST 編譯器讀入這份模型後，建立第二份供編譯用的內部 ONNX，安排運算和記憶體，產出模型程式、權重與執行命令。 浮點版 TFLite 留在電腦作為參照，板上使用 ST 從 SavedModel 量化出的版本。

將這些產物接進韌體後，攝影機提供 256 × 256 彩色影像，後處理程式把模型的兩組輸出還原成物件框與遮罩，螢幕才有可顯示的辨識結果。應用程式、啟動映像與模型資料燒入外部快閃記憶體後，便能讓同一塊板子獨立開機，接受後續的固定圖與相機測試。

<details>
<summary>展開模型轉換圖、建置步驟與對應程式（階段 1～6）</summary>

```mermaid
flowchart TD
  subgraph Export["第一段：原始模型匯出"]
    PT["預訓練 YOLOv8n-seg（.pt）"] --> ONNX1["ONNX 匯出與簡化"]
    ONNX1 --> TF["onnx2tf → TensorFlow SavedModel"]
    TF --> FP32["浮點 TFLite：電腦參考"]
    TF --> Other["匯出器 INT8 TFLite：另存產物"]
  end
  subgraph Quant["正式量化：ST 逐通道 INT8"]
    TF --> Q["ST 量化工具"]
    Cal["四張 COCO8-seg 校正影像"] --> Q
    Q --> TFLite["正式 ST INT8 TFLite"]
  end
  subgraph Compile["第二段：ST Edge AI／Neural-ART 編譯"]
    TFLite --> ONNX2["內部 ONNX ＋ 量化描述 JSON"]
    ONNX2 --> NPU["Neural-ART：排程與記憶體配置"]
    Config["Neural-ART 設定與記憶體池"] --> NPU
    NPU --> Code["模型與介面程式（C／H）"]
    NPU --> Weights["模型權重"]
    NPU --> Commands["模型執行命令資料（EC blob）"]
  end
  Code --> App["韌體整合、建置與映像封裝"]
  Weights --> Board["燒錄 STM32N6570-DK"]
  Commands --> Board
  App --> Board
  FSBL["第一階段啟動程式（FSBL）"] --> Board
```

匯出使用 Ultralytics 8.3.157、ONNX 1.16.1（算子集 19）、onnxslim 0.1.96、onnx2tf 1.26.3 與 TensorFlow 2.18.0。[套件清單](requirements/) · [工程流程](docs/engineering-workflow.md) · [完整工作與程式索引](docs/WORK_IMPLEMENTATION_INDEX.md)

| 階段 | 工作內容 | 程式與紀錄 |
| --- | --- | --- |
| **1．開發平台、工具環境與官方來源** | 準備 Ubuntu、STM32N6570-DK、攝影機、LCD 與 ST-LINK；區分供電、除錯、串列及啟動模式，固定開發工具、兩套 Python 環境與官方來源版本。 | [工具版本](results/checkpoints/2026-09-09/source_versions.json)、[環境清單](requirements/)、[來源對照](docs/PUBLIC_SOURCE_MAP.md) |
| **2．原始模型匯出與 ST INT8 量化** | 建立 YOLOv8n-seg 圖片／攝影機基準，完成 **PyTorch → 第一段 ONNX → SavedModel → ST 逐通道 INT8 TFLite**。以四張 COCO8-seg 影像校正，核對 256 × 256 輸入、80 類、張量形狀及量化參數，比較原始、浮點與量化模型。 | [電腦基準](docs/pc_baseline.md)、[匯出日誌](results/checkpoints/2026-09-09/logs/03_export_seg.log)、[量化設定](configs/yolov8n_seg_int8_int8.yaml)、[量化日誌](results/checkpoints/2026-09-09/logs/04_st_quantization_seg.log)、[模型比較](scripts/check_seg_models_pc.sh) |
| **3．後處理介面適配與部署前檢查** | 修改模型工具庫產生器，依形狀辨識偵測／遮罩原型，正確配對尺度與零點；檢查 80 類、1344 候選、32 個係數及 64 × 64 原型，整合官方 NMS 與遮罩重建核心。 | [產生器修改](tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py)、[標頭檢查](scripts/check_n6_seg_header.py) |
| **4．Neural-ART 編譯與 NPU 模型產碼** | 修正產碼參數與記憶體池傳遞，以 UINT8／NHWC 銜接攝影機。完成 **ST INT8 TFLite → ST 內部 ONNX／量化描述 → Neural-ART → 模型程式、權重與執行命令資料**，保存排程與記憶體報告。 | [產碼流程修改](tools/model_zoo_overrides/common/benchmarking/common_benchmark.py)、[產碼腳本](scripts/n6_benchmark_local.sh)、[Neural-ART 設定](configs/n6_neuralart_baseline.json) |
| **5．執行期、記憶體配置與韌體燒錄** | 對齊 Cortex-M55 執行期與標頭，配置模型命令及後處理工作區；修正映像標頭／對齊，完成啟動程式、應用、權重與命令資料燒錄，以及獨立開機。 | [建置組態](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject)、[連結腳本](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld)、[映像修補](patches/instance_segmentation_signing_alignment.patch)、[部署腳本](scripts/deploy_n6_seg.sh) |
| **6．攝影機、串列通訊與人物區域事件** | 整合影像擷取、快取維護、推論、分割顯示、結構化 UART 與人物進出事件；加入分段計時及失效處理，保存串列中斷傳送的歷史實驗與還原紀錄。 | [主程式](firmware/Application/STM32N6570-DK/Src/main.c)、[攝影機流程](firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c)、[區域事件](firmware/Application/STM32N6570-DK/Inc/project_region_event.h)、[串列實驗](docs/publication_supplement_20261113/uart_it/source_snapshot/README.md) |

</details>

### 模型量化上板後的辨識準確度

第一版能畫出物件框之後，先檢查轉換過程是否改變了辨識結果。同一張圖分別交給電腦上的浮點模型（FP32）、電腦上的量化模型（INT8）以及板上的同一個量化模型。前兩組用來觀察量化的影響，後兩組用來觀察編譯上板的影響。三組使用相同的 256 × 256 RGB 像素，各自依輸入型別編碼，再由同一套電腦後處理產生框與遮罩。

先用 4 張固定圖核對模型原始輸出、框與遮罩，再以 **50 張圖、59 個可見人物標註**計分，其中 25 張有人、25 張無人。預測框與人工標註框的交並比（IoU）至少為 0.5 才算找對，每個標註最多配對一次。精確率回答「報出的人物框有多少個找對」，召回率回答「標註的 59 個人找到了多少個」。

| 執行版本 | 找對 | 誤報 | 漏檢 | 人物精確率 | 人物召回率 |
|---|---:|---:|---:|---:|---:|
| 電腦浮點模型（FP32） | 41 | 8 | 18 | 83.7% | 69.5% |
| 電腦量化模型（INT8） | 41 | 6 | 18 | 87.2% | 69.5% |
| STM32N6 量化模型（INT8） | **40** | **6** | **19** | **87.0%** | **67.8%** |

**量化前後都找對 41 人，誤報從 8 個降到 6 個。編譯上板後找對 40 人，誤報仍為 6 個。** 另將電腦與板端量化模型的預測互相比對，45 個配對人物框的平均交並比為 **0.961**，對應遮罩為 **0.959**。[固定圖測試方法](docs/a2_validation_20260918/README.md) · [逐張配對與評分](docs/a2_validation_20260918/regression50/evaluation.json)

### 量出原始韌體每次辨識的耗時

固定圖檢查的是辨識結果。接回相機後，還要知道螢幕多久才收到一組新的框與遮罩。原始韌體每次先等相機取像，再執行推論與分割後處理，繪圖和串列輸出也占用同一個更新週期。無人及單人場景各量 **1,000 個完整辨識週期**。兩種場景的相機背景皆設定為 **30 幀／秒**，這次只記錄了辨識週期，背景幀率沒有獨立實測值。

| 原始韌體的板端量測 | 無人 | 單人 |
|---|---:|---:|
| 等待相機取像（毫秒／次） | 39.000 | **50.636** |
| 模型推論（毫秒／次） | 49.055 | **49.056** |
| 分割後處理（毫秒／次） | 0.456 | 2.813 |
| 串列結果、事件與效能紀錄（毫秒／次） | 7.091 | 13.942 |
| 繪製與提交顯示（毫秒／次） | 3.027 | 6.260 |
| **完整辨識週期（毫秒／次）** | **99.539** | **123.971** |
| **辨識更新率（次／秒）** | **10.046** | **8.066** |

單人入鏡時，每次更新共 **123.971 毫秒**，其中等待相機 **50.636 毫秒**、模型推論 **49.056 毫秒**，合計 **99.692 毫秒**，占整個週期 **80.4%**。若要讓框與遮罩每秒更新 25 次，每次只有 **40 毫秒**。即使完全重疊取像等待，原始模型的一次推論仍超過預算。這兩筆量測決定了改版方向。[原始韌體分段計時](docs/a3_performance_20260918/pipeline/baselines.json)

為了再看清模型內部的耗時，從先前的固定圖中選一張，對 58 個已編譯的執行區塊分別計時。最耗時的兩個區塊合計占區塊總時間的 **56.71%**。[固定輸入與執行區塊量測](docs/a3_performance_20260918/README.md)

<details>
<summary>展開原始韌體的記憶體、重建與穩定性檢查（階段 7～8）</summary>

| 階段 | 工作內容 | 程式與紀錄 |
| --- | --- | --- |
| **7．檢查辨識結果、執行時間與記憶體配置** | 用固定圖比對三組模型輸出，量測相機完整週期與模型執行區塊，再縮減可分配給 NPU 的記憶體，比對占用量、推論時間與輸出。 | [模型輸出比對](docs/a2_validation_20260918/README.md) · [分段計時](docs/a3_performance_20260918/README.md) · [記憶體配置對照](docs/a4_memory_20260918/README.md) |
| **8．重建韌體並驗證板端運作** | 固定來源、修補及相依檔，乾淨重建後核對燒錄讀回。板端驗收包含三次冷開機、人物進出、30 分鐘長測重測、模擬擷取逾時及正式韌體恢復。 | [來源與重建紀錄](docs/a1_reproducible_20260918/README.md) · [穩定性與故障驗收](docs/a5_acceptance_20260919/README.md) · [交付索引](docs/a5_acceptance_20260919/DELIVERY.md) |

</details>

### 依據瓶頸修改模型與取像流程

- **縮短模型推論。** 沿用原本的 ONNX 和預訓練權重，在轉為 SavedModel 時關閉針對圖形處理器的匯出最佳化（`optimization_for_gpu_delegate=False`），再用相同的四張校正圖重新量化、編譯。66 處活化函數共少了 264 個乘法節點，整張圖的乘法節點從 332 個降到 68 個。[轉換前後的運算圖](docs/performance-update/README.md#模型結果)
- **讓相機在推論期間繼續取像。** 先加一塊 192 KiB 緩衝區，把完成的影像複製給模型後就要求相機拍下一張快照，讓下一次取像和本次推論重疊。再改成硬體交替寫入兩塊緩衝區。為解決直接連續取像的首幀逾時，韌體先取得第一張快照，再切換至硬體雙緩衝。複製影像時遇到換幀就重試。[取像與首幀處理](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_hw_capture.h)
- **減少每幀的繪圖與紀錄。** 人物遮罩同一橫列內連續的色塊合併繪製，前景緩衝頁只清除上次畫過的區域。效能紀錄改為每 1,000 次更新彙總，人物進入或離開時仍即時回報。[疊圖更新程式](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_overlay_damage.h)

站定的人曾被誤報離開區域，因此區域判定改用人物框裁切到可見畫面後的底邊中心。對於 256 × 256 輸入中可見框高小於 64 像素的人物，另將信心門檻從 0.25 放寬至 0.20，其他類別沿用原門檻。[區域判定](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_region_event.h) · [小人物門檻](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_person_score.h)

### 重測展示版的辨識結果與更新速度

先用原來的 50 張圖比較兩種浮點匯出設定，每張圖的偵測輸出與遮罩原型輸出均逐元素相同。再把同一張固定圖送進同一塊板子，量化舊模型與展示版模型的純推論時間分別是 **48.844** 與 **31.517 毫秒**。另用 5,000 張 COCO 驗證圖在電腦評分全部 80 類，展示版的整體精確率為 **74.25%**、召回率為 **35.06%**。[浮點輸出比對](docs/performance-update/README.md#模型結果) · [同板固定圖對照](docs/performance-update/README.md#三個模型在同一塊開發板的比較) · [80 類逐項成績](docs/performance-update/evidence/coco5000-by-class.csv)

接回相機後，背景預覽與辨識疊圖各自計數。下表把首次啟用雙緩衝的版本與加入影格選取、人物區域判定及小人物分數規則的展示版分別列出。

| 實機條件 | 相機背景預覽（幀／秒） | 辨識疊圖更新（次／秒） |
| --- | --- | --- |
| 首次啟用硬體雙緩衝，單人 1,000 次更新 | 30.11 實測 | 26.529 |
| 展示版，原站位單人 1,000 次更新 | 30.11 實測 | 25.284 |
| 展示版，瓶子、杯子、人與桌子同時入鏡，3,000 次更新 | 30.13 實測 | 22.449 |
| 展示版，連續 30.1 分鐘、47,000 次更新 | 設定 30，同期未記錄背景幀數 | 平均 **26.003**，最快的連續 1,000 次為 **27.671** |

[單人逐版實測](docs/performance-update/README.md#單人韌體演進) · [多物件串列紀錄](docs/performance-update/evidence/mixed-scene.log) · [展示版長測紀錄](docs/performance-update/host-results.json)

<details>
<summary>展開逐版實作、區域判定修正與測試紀錄（階段 9.1～9.6）</summary>

| 階段 | 工作內容 | 程式與紀錄 |
| --- | --- | --- |
| **9.1．從同一模型重新匯出與量化** | 沿用同一份 ONNX，關閉圖形處理器（GPU）專用匯出最佳化。以相同四張影像重新校正，經 ST 逐通道量化後編譯給 NPU。66 處活化函數合計省去 264 個乘法節點。 | [轉換程式](scripts/compare_segmentation_exports.py) · [圖結構與浮點輸出比對](docs/performance-update/README.md#模型結果) |
| **9.2．讓取像、推論重疊，精簡遮罩與紀錄** | 新增 192 KiB 取像緩衝區，將本幀複製給模型後，立即要求下一張快照。遮罩按橫列合併填色，逐幀除錯紀錄改為每 1,000 次更新彙總，進出事件仍即時回報。 | [取像流程與緩衝區](docs/performance-update/README.md#先前重疊快照版本的實作與編譯) |
| **9.3．修復首幀逾時，啟用硬體雙緩衝與局部疊圖** | 直接從連續取像啟動曾在第 0 幀逾時。改為先取得一張快照，再切換硬體雙緩衝。遇到跨幀複製就重試，擷取異常可退回快照。前景只清除該緩衝頁上次畫過的區域。 | [取像與退回快照](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_hw_capture.h) · [疊圖更新](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_overlay_damage.h) |
| **9.4．選取較新的影格，修正站定時誤報離開** | 下一張影格即將完成時短暫等待，單人測試的取像完成至顯示提交延遲第 95 百分位從 66 降至 58 毫秒。人物區域判定改用框的水平中心與裁切至畫面內的底邊，站定 1,000 次更新均維持占用。 | [區域判定](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_region_event.h) · [單人實機紀錄](docs/performance-update/host-results.json) |
| **9.5．只放寬畫面中較小的人物框** | 在 256 × 256 輸入中，可見框高度小於 64 像素的人物採用 0.20 信心門檻，其餘人物與其他類別使用 0.25。以標註圖比較漏檢與誤報，再於原站位及遠距驗證。 | [分數判定](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_person_score.h) · [門檻比較](docs/performance-update/README.md#單人場景與持續運作) |
| **9.6．驗證展示版，與 ST 官方模型同板比較** | 三模型各跑相同固定輸入與兩個單人千幀視窗。展示版另量 47,000 次連續更新及 3,000 次多物件更新，並用 5,000 張 COCO 驗證圖在電腦評分全部 80 類。 | [三模型同板實測](docs/performance-update/README.md#三個模型在同一塊開發板的比較) · [多物件原始紀錄](docs/performance-update/evidence/mixed-scene.log) · [逐類成績](docs/performance-update/evidence/coco5000-by-class.csv) |

</details>

## 攝影機、推論與顯示如何配合

展示版（`small_person_1`）讓相機背景持續更新，辨識完成時才在前景畫出新的框與遮罩。**30.1 分鐘長測共提交 47,000 次辨識疊圖，平均 26.003 次／秒，最快的完整千幀視窗達 27.671 次／秒。** 背景幀率由相機預覽管線每完成一張影像計數，液晶面板的掃描更新率需另行量測。[47 個千幀視窗](docs/performance-update/host-results.json) · [背景影格計數](firmware/small_person_1/Application/STM32N6570-DK/Src/app_camerapipeline.c)

- **相機在推論期間繼續拍攝。** 硬體輪流寫入兩個取像緩衝區。主程式挑一張完成的影像複製給 NPU，若複製時發生換幀便重試。首次採用硬體雙緩衝的單人測試，同一視窗量得背景 **30.11 幀／秒**、辨識 **26.529 次／秒**。[逐版實測](docs/performance-update/README.md#單人韌體演進)
- **模型縮短每張影像的運算時間。** 重新匯出後，66 處活化函數（SiLU）各少 4 個乘法節點。同板固定輸入的推論從舊模型 **48.844 毫秒**降至展示版 **31.517 毫秒**。[模型與同板比較](docs/performance-update/README.md#三個模型在同一塊開發板的比較)
- **疊圖只重繪用到的部分。** 遮罩按橫列合併連續區段，前景只清除該緩衝頁上次畫過的區域。瓶子、杯子、人與桌子同時入鏡時，133.639 秒內收到 **4,027 張背景影像（30.13 幀／秒）**，同時提交 **3,000 次辨識疊圖（22.449 次／秒）**。[同場景串列紀錄](docs/performance-update/evidence/mixed-scene.log)

## 與 ST 官方 YOLOv8n-seg 參考模型比較

三份模型採用相同架構、256 × 256 輸入與 80 類、8 位元整數（INT8）量化規格，各自的量化檔可由雜湊識別。板上測試共用同一塊 STM32N6570-DK、相機程式、後處理與顯示設定。固定圖暖機兩次後取 30 次同步推論的平均，單人辨識疊圖更新率則各收兩個 1,000 次更新的視窗。

| 指標 | 本專案舊模型 | 本專案目前模型 | ST 官方參考模型 |
|---|---:|---:|---:|
| 同板純推論時間（毫秒） | 48.844 | **31.517** | 31.719 |
| 相機背景預覽設定（幀／秒） | 30 | 30 | 30 |
| 同板相機取像速率（由辨識管線的影格序號估算，幀／秒） | 約 30.1 | 約 30.1 | 約 30.1 |
| 背景預覽直接計數（另輪單人實測，幀／秒） | 無獨立紀錄 | **30.11** | 無獨立紀錄 |
| 同板單人辨識疊圖更新（次／秒） | 17.223 | **25.112** | 25.110 |
| 電腦端 5,000 張、80 類整體精確率 | 75.30% | **74.25%** | 71.70% |
| 電腦端 5,000 張、80 類整體召回率 | 34.56% | **35.06%** | 35.54% |
| 電腦端已配對物件的平均遮罩交並比（IoU） | 0.7545 | **0.7550** | 0.7505 |

三模型同板測試保存了辨識取像的影格序號，可用來估算相機取像節奏。背景預覽另有專用計數器，展示版在獨立單人測試中，39.551 秒收到 1,191 張背景影像。這筆實測只列在目前模型欄。[背景與疊圖的計時方式](docs/performance-update/README.md#相機背景與辨識疊圖的計時方式)

電腦評分採用展示版的分數門檻，中央裁切後共有 31,652 個可見的逐件標註。與 ST 相比，本專案目前模型少找對 150 個物件，也少了 591 個誤報。展示版另測 3,000 次多物件更新，背景 30.13 幀／秒、辨識疊圖 22.449 次／秒，平均每次推論 31.503、後處理 5.390、繪製與提交 4.431 毫秒。遮罩分數只平均同類辨識框成功配對的物件。ST 的板端對照涵蓋固定圖及單人場景。三個模型都採用本專案的一般分數門檻 0.25，小人物放寬至 0.20。ST 官方部署範例的一般門檻為 0.50。[ST 量化模型](https://github.com/stm32-hotspot/ultralytics/blob/be7d885c94ed8fafe00f03776e5f9e5fcde61dd1/examples/YOLOv8-STEdgeAI/stedgeai_models/segmentation/yolov8n_256_quant_pc_ii_seg_coco-st.tflite) · [ST 部署範例](https://github.com/STMicroelectronics/stm32ai-modelzoo-services/blob/a07f68a173bb42169e0dea9dbe0ae3a73f9e35a3/instance_segmentation/config_file_examples/deployment_n6_yolov8n_seg_config.yaml) · [80 類逐項成績](docs/performance-update/evidence/coco5000-by-class.csv) · [同板量測方法](docs/performance-update/README.md)

[展示版韌體原始碼](firmware/small_person_1/) · [重建與燒錄](docs/performance-update/README.md#重建展示韌體)

## 模型介面與後處理適配

| 介面 | 形狀／表示 | 整合內容 |
| --- | --- | --- |
| 浮點模型輸入 | `1 × 256 × 256 × 3`，浮點 RGB | 核對輸入尺寸與前處理 |
| 正式 TFLite 輸入 | INT8；尺度約 `1/255`，零點 `−128` | 依模型中繼資料處理像素表示 |
| N6 產碼輸入 | UINT8，NHWC | 銜接攝影機 RGB888 像素 |
| 偵測資料 | `1 × 116 × 1344` | 4 個框座標＋80 個類別分數＋32 個遮罩係數 |
| 遮罩原型 | `1 × 64 × 64 × 32` | 與物件遮罩係數組合，重建各物件遮罩 |

實際 TFLite 的輸出列表是**遮罩原型在前、偵測資料在後**。本專案修改設定產生器，以形狀判斷輸出角色，將尺度、零點與後處理設定正確配對；模型本體輸出順序維持原樣。前八階段沿用 ST 的非極大值抑制（NMS）與遮罩重建，並修正輸出介面。階段 9 在抑制重疊框前加入小人物分數規則，保留候選框的原始分數。[展示版後處理](firmware/small_person_1/Middlewares/stm32-vision-models-postprocessing/lib_vision_models_pp/Src/iseg_pp_yolov8.c)

## 實際解決的工具與部署整合問題

| 整合問題 | 本專案修改 | 程式 |
| --- | --- | --- |
| 設定產生器對兩組輸出的角色假設不符實際模型 | 依張量形狀辨識角色，核對型別、類別數、遮罩係數與排序條件，產生正確參數 | [gen_h_file.py](tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py) |
| 本機產碼需要正確傳入配置與資料介面 | 補齊 Neural-ART 配置、記憶體池、UINT8／INT8 與通道排列參數，修正引號處理 | [common_benchmark.py](tools/model_zoo_overrides/common/benchmarking/common_benchmark.py) |
| 產碼、標頭與推論執行期必須相容 | 對齊 `NetworkRuntime1201_CM55_GCC.a`、標頭與正式 ModelZoo 建置組態 | [相依紀錄](patches/a1_source_20260918/dependencies.json)、[組態](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) |
| 模型命令與後處理暫存需放入指定區段 | 整合命令資料的 `.flash_blob` 與後處理工作區的 `.psram_bss`，核對連結布局 | [連結腳本](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld)、[組態](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) |
| 應用映像需符合開機標頭與對齊要求 | 修正映像產生命令的 `-of 0x80000000` 與 `-align` 參數，完成封裝與實板部署 | [映像修補](patches/instance_segmentation_signing_alignment.patch) |

## 基準韌體的應用程式整合

階段 1～8 的基準韌體使用**單一主迴圈與攝影機中斷回呼**，完成影像擷取、同步推論、分割後處理、區域狀態、串列輸出與畫面更新。

| 功能 | 實作內容 | 程式 |
| --- | --- | --- |
| 攝影機與推論 | 顯示持續擷取、模型單次擷取、完成通知、輸入整理與快取維護 | [main.c](firmware/Application/STM32N6570-DK/Src/main.c)、[app_camerapipeline.c](firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c) |
| 結構化串列 | 共用影格序號的 `FRAME／DET／END`，輸出類別、信心、框座標與 64 × 64 遮罩非零計數；傳回遮罩摘要，並以 `EVENT／ERROR／PROFILE` 回報事件、錯誤與效能 | [串列修改](patches/uart_inference_result.patch)、[main.c](firmware/Application/STM32N6570-DK/Src/main.c) |
| 人物區域事件 | 以人物框底邊中心判定區域；連續三幀有人觸發進入、五幀無人觸發離開，顯示區域狀態與確認進度 | [project_region_event.h](firmware/Application/STM32N6570-DK/Inc/project_region_event.h) |
| 失效處理 | 檢查物件資料；擷取等待超過 2000 毫秒或推論／後處理異常時回報失效、清除舊框、停止發布結果並等待人工重設 | [區域與錯誤處理](firmware/Application/STM32N6570-DK/Inc/project_region_event.h) |
| 分段量測 | 記錄擷取、推論、後處理、區域、串列、顯示及快取時間，處理暖機與日誌自身成本 | [量測修改](docs/a3_performance_20260918/instrumentation/a3_profile.patch) |

串列中斷傳送另有歷史實驗：環形佇列、完整列提交、重要訊息預留空間、中斷回呼與錯誤統計，相關[程式與部署／還原紀錄](docs/publication_supplement_20261113/uart_it/source_snapshot/README.md)均已保存。原始正式韌體使用阻塞傳送，這項實驗未作為已量測的加速成果。

## 程式、環境與重建入口

- [完整工作與程式索引](docs/WORK_IMPLEMENTATION_INDEX.md)：逐項對應開發工作、修改與結果。
- [工程流程與實作說明](docs/engineering-workflow.md)：模型轉換、介面與部署脈絡。
- [操作腳本](scripts/)與[模型／部署設定](configs/)：電腦推論、標頭檢查、本機產碼與部署入口。
- 階段 9 的取像、顯示、區域事件與後處理可從[展示版韌體目錄](firmware/small_person_1/)查閱。
- [早期韌體](firmware/Application/)、[應用設定](firmware/Application/STM32N6570-DK/Inc/app_config.h)與[模型工具庫修改](tools/model_zoo_overrides/)：應用程式與工具適配來源。
- [來源對照](docs/PUBLIC_SOURCE_MAP.md)、[固定修補與相依紀錄](patches/a1_source_20260918/)及[交付索引](docs/a5_acceptance_20260919/DELIVERY.md)：來源版本、還原材料與燒錄產物位置。
- [歷史程式與補充資料](docs/publication_supplement_20261113/README.md)：串列中斷實驗、數值分析、產碼報告及原始日誌。

已使用的建置工具包含 STM32CubeIDE 2.2.0、GCC 14.3.1、ST Edge AI 4.0.1-20581 與 STM32CubeProgrammer 2.23.0。模型工具環境沿用前期偵測專案的 `env_export` 與 `env_mz`，詳細版本見[環境清單](requirements/)。`firmware/` 保存核心程式碼副本，編譯需搭配固定版本的官方專案、SDK 與相依檔案。

## 第三方來源與開發延續

- [ST Model Zoo](https://github.com/STMicroelectronics/stm32ai-modelzoo-services)
- [ST STM32N6 實例分割應用程式](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation)
- [上游授權文件](licenses/)與[來源／修改對照](docs/PUBLIC_SOURCE_MAP.md)

預訓練模型、驅動、推論執行期與分割後處理核心保留上游來源；本專案完成模型流程、介面適配、工具與部署修補，以及通訊、區域事件與失效處理整合。第三方檔案保留原始著作權與授權資訊。

後續[雙模型語音找物作品](https://github.com/fan-gu-hao/stm32n6-voice-object-finder)延續本作品的視覺部署經驗，再加入收音、客製關鍵字模型與 FreeRTOS 雙模型協作；各作品保存各自模型與量測版本。

## 原始 A1～A5 測試、量測與驗收結果

| 階段 | 方法與主要結果 | 完整紀錄 |
| --- | --- | --- |
| **A1：來源與重建** | 固定官方基底與修補；還原核對 100 份來源及三份二進位相依，完成既有環境乾淨重建與燒錄讀回。 | [A1 報告](docs/a1_reproducible_20260918/README.md) |
| **A2：模型正確性** | 四張固定輸入的數值／後端／框／遮罩分析，再進行 50 張人物回歸。N6 人物精確率 **0.870**、召回率 **0.678**；電腦 INT8 為 **0.872／0.695**。電腦 INT8 與 N6 已配對人物的平均框／遮罩交並比（IoU）為 **0.961／0.959**。 | [A2 報告](docs/a2_validation_20260918/README.md) |
| **A3：效能與瓶頸** | 兩次暖機、30 次一般模式及三次逐區塊量測，核對 35 次輸出。一般推論平均 **48.6066 毫秒**；58 個量測區塊的前兩項占 **56.71%**。無人／一人場景各量測 1000 個完整週期，含日誌的辨識處理速率約 **8.066～10.046 次／秒**。相機背景設定為 30 幀／秒，這輪未保存預覽完成幀計數。 | [A3 報告](docs/a3_performance_20260918/README.md) |
| **A4：記憶體配置** | 將 npuRAM6 可分配容量 **448 → 320 KiB**，編譯器回報的實體 RAM 池已用量減少 **162.5625 KiB**；50 張板端輸出與原 N6 基準逐位元組一致。 | [A4 報告](docs/a4_memory_20260918/README.md) |
| **A5：板端驗收** | 三次冷啟動、三次人物進出、30 分鐘穩定性重測與模擬擷取逾時檢查通過；確認失效提示、清除舊框與停止發布結果，最後恢復正式韌體。 | [A5 報告](docs/a5_acceptance_20260919/README.md) |

### 結果的量測範圍

- **A1 重建範圍：** 乾淨重建在既有環境完成；隔離目錄完成來源與相依檔還原核對，未在該目錄重新編譯。全新電腦的自動環境安裝與完整重建尚未驗證。
- **A2 資料與後處理：** 50 張包含有人、無人各 25 張，共 59 個人物標註，屬固定部署回歸集，並非標準 COCO mAP。採中央裁切、雙線性縮放至 256 × 256、RGB 與共同電腦後處理；攝影機 DCMIPP 像素及板端 C 後處理等價性未由此測試直接驗證。
- **數值一致性：** 電腦 INT8 與 N6 原始輸出存在差異；A4 的逐位元組一致是 B 配置與原 N6 基準之間的比較。
- **A3 時間範圍：** 模型執行包含硬體、混合與軟體區塊；攝影機完整週期另計擷取、後處理、顯示與日誌，兩者分開呈現。
- **A4 配置與時間：** RAM 數字來自編譯器配置報告。A／B 平均推論 **48.6079／48.5992 毫秒**，差異約 **0.02%**，未據此宣稱明確加速；正式攝影機韌體維持原配置，B 保留為實驗版本。
- **A5 長測與故障：** 首次長測的序號不連續與未通過判定仍保留，根因未確定；後續從新開機同步的 30 分鐘重測通過。逾時驗收使用軟體故障注入，測試後已恢復正式 A1 韌體。
- **公開重現材料：** 部分臨時終端測試尚未保存為成套操作腳本；完整模型、原始張量、SDK、函式庫與可燒錄映像依來源及雜湊索引準備，儲存庫尚未提供完整離線建置套件。

## 技術關鍵字

邊緣運算（Edge Computing）・微控制器級人工智慧（MCU-class AI）・嵌入式人工智慧（Embedded AI）・STM32N6570-DK・Arm Cortex-M55・神經網路處理器（NPU）・YOLOv8n-seg・ONNX・TensorFlow SavedModel・逐通道 INT8 量化・ST Edge AI／Neural-ART・C 韌體・攝影機擷取（DCMIPP）・後處理介面適配・記憶體配置・快取維護・串列通訊（UART）・獨立開機。
