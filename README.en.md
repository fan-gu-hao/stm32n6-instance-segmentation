# STM32N6 MCU-Class Edge AI: NPU-Accelerated Real-Time Instance Segmentation

[繁體中文](README.md) | **English**

This project uses **edge computing** to recognize and segment objects in live camera video on an STM32N6 microcontroller. When powered on, the STM32N6570-DK boots from external flash. The microcontroller analyzes the camera image locally and overlays the results on the live view on its own LCD.

Point the camera at a laptop, a cup on a desk or a person walking into view. For each object it recognizes, the display shows its name, draws a box around its location and overlays a colored mask that follows its shape. If it detects two cups, each cup gets its own box and mask. This is **instance segmentation**. The firmware also reports an entry or exit event over its serial port when a marked region gains its first person or the last person leaves.

The camera feeds two paths. One keeps the live background on the LCD moving. The other supplies **256 × 256 RGB images** to the on-chip neural processing unit (NPU), which runs **YOLOv8n-seg**. The model uses 8-bit integer quantization (INT8) and supports the **80 COCO object classes**. The NPU can process one image while the camera captures the next. The project also compares detection results on the same images before quantization, after quantization on a computer, and after deployment to the board. [Detection accuracy after quantization and deployment](#detection-accuracy-after-quantization-and-deployment)

In a single-person test, the demonstration firmware (`small_person_1`) delivered **30.11 camera preview frames/s**. The foreground boxes and masks update with each new inference result. A separate **30.1-minute** board run recorded **47,000 overlay updates**, averaging **26.003 updates/s** and reaching **27.671 updates/s** over its fastest stretch of 1,000 consecutive updates. [Board measurements and test conditions](docs/performance-update/README.md#單人場景與持續運作)

![Live camera view on the STM32N6570-DK with boxes and colored masks over a person, a bottle, a cup and a tablet](assets/demo/stm32n6-instance-segmentation.jpg)

The model detected all the items on the tabletop in this scene. The boxes mark object locations, and the colored masks show which parts of the image belong to each object. Green marks the person, yellow the bottle, pink the cup and purple the tablet.

## Project Goal and Deliverables

After a power cycle, the board boots from external NOR flash. The firmware and model persist in flash. The application uses **Load and Run (LRUN)** and executes from on-chip SRAM.

The model processes **256 × 256 RGB input** for **80-class instance segmentation**, and the board displays object classes, bounding boxes and individual masks. It publishes structured results over UART and detects people entering or leaving a defined region. Camera capture, synchronous inference and postprocessing run on the board. The LCD background layer shows the live camera preview while the foreground layer draws boxes and masks.

The deliverables include application source, Model Zoo adaptation patches, model and deployment configurations, operational scripts, pinned versions, and records of correctness, performance, memory allocation, rebuilds and board operation.

### From power-on to the first camera frame

1. **The chip loads the first-stage bootloader (FSBL).** With both boot switches to the left on the STM32N6570-DK, the on-chip boot ROM reads the boot image from external NOR flash at `0x70000000`, loads it into on-chip SRAM2 and transfers control to the FSBL. [Boot diagram](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/Doc/Boot-Overview.md#boot-from-flash-with-first-stage-boot-loader)
2. **The FSBL copies the application into on-chip SRAM.** It enables the CPU caches, sets up clocks and pins, and puts the NOR flash on XSPI2 into memory-mapped mode so the CPU can read it by address. It copies the application image (`app_signed.bin`), including its header, from `0x70100000` to `0x34000000`. [Load addresses](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Projects/STM32N6570-DK/Templates/Template_FSBL_LRUN/FSBL/Inc/stm32_extmem_conf.h#L71-L99)
3. **The FSBL switches the interrupt vector table and stack.** It points the vector table offset register (VTOR) to `0x34000400`, loads the main stack pointer (MSP) from the first entry and branches to the reset handler named by the second entry. The application’s `Reset_Handler` sets its stack limit, calls `SystemInit()` and initializes C runtime data before entering `main()`. [Handoff code](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Middlewares/ST/STM32_ExtMem_Manager/boot/stm32_boot_lrun.c#L207-L261) · [Application startup](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/STM32Cube_FW_N6/Drivers/CMSIS/Device/ST/STM32N6xx/Source/Templates/gcc/startup_stm32n657xx_fsbl.s#L58-L100)
4. **The application starts the camera and inference pipeline.** Its code is now running from on-chip SRAM, so `SystemInit()` can reset XSPI2 and its multiplexer (XSPIM). In `main()`, `Hardware_init()` initializes and maps external PSRAM on XSPI1 for the camera and display buffers, then maps the NOR flash on XSPI2 again for model data. The application initializes the neural network, postprocessing, camera and LCD, then starts the continuous preview. [Controller reset](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/b99b83fe4fcd66c9fa11b6f6528bf9215dc55ab2/STM32Cube_FW_N6/Drivers/CMSIS/Device/ST/STM32N6xx/Source/Templates/system_stm32n6xx_fsbl.c#L248-L255) · [Memory setup](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L461-L505) · [Preview startup](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L184-L221)

#### Boot addresses, memory use and cold-boot verification

| Memory and address | Role in the demonstration firmware |
| --- | --- |
| External NOR `0x70100400` → on-chip SRAM `0x34000400` | The vector table begins `0x400` bytes (1,024 bytes) into the image. After the copy, its first entry holds the initial stack top `0x34100000`. The next entry at `0x34000404` holds the reset handler address. |
| External NOR `0x70380000` and `0x71380000` | These regions hold model weights and NPU execution commands, respectively. The application image can be updated separately. A model change can update the corresponding data regions. |
| External PSRAM, 16 MiB starting at `0x91000000` | The linker reserves this application workspace for buffers including camera capture, the LCD background and its foreground overlays. |

[Vector table and stack layout](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld#L3-L28) · [External RAM section](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld#L152-L164) · [Flash layout](docs/a5_acceptance_20260919/DELIVERY.md#L20-L25)

During handoff the FSBL suspends the SysTick interrupt and disables the boot-time caches. It saves PRIMASK, masks configurable interrupts, switches vector tables, clears the old stack limit (MSPLIM) and loads the application stack. It then restores PRIMASK and branches to the reset handler. [Handoff code](https://github.com/STMicroelectronics/STM32CubeN6/blob/v1.3.0/Middlewares/ST/STM32_ExtMem_Manager/boot/stm32_boot_lrun.c#L207-L261)

The demonstration firmware sets the CPU to 800 MHz, the NPU to 1 GHz and the peripheral bus clock (HCLK) to 200 MHz. In the original firmware acceptance test, the operator power-cycled the board three times. Each run recorded about 30 seconds of serial output and confirmed that the display kept updating. [Demonstration clock settings](firmware/small_person_1/Application/STM32N6570-DK/Src/main.c#L975-L999) · [Cold-boot records](docs/a5_acceptance_20260919/cold_boots.json)

**Firmware packaging compatibility in ST’s example. From STM32CubeProgrammer v2.21, packaging this STM32N6 application with a v2.3 image header requires explicit alignment. ST’s manual instructions include `--align`. The instance segmentation example’s v2.3.1 automated deployment configuration still uses the earlier command. This project sets `-of 0x80000000` and `-align` with v2.23.0, checks the application payload byte for byte at file offset `0x400` (1,024 bytes), and verifies the result by flash readback and three cold boots.** [ST manual instructions](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/v2.3.1/README.md#program-the-firmware-in-the-external-flash) · [ST deployment configuration](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation/blob/v2.3.1/stmaic_STM32N6570-DK.conf#L46) · [Packaging patch](patches/instance_segmentation_signing_alignment.patch) · [Payload check](docs/publication_supplement_20261113/uart_it/deploy_20260914_060547_683657/deploy_uart_it_v1.py#L66-L68) · [Flash readback](docs/a1_reproducible_20260918/flash_manifest.json) · [Cold boots](docs/a5_acceptance_20260919/cold_boots.json)

## Development and board validation

### Establish a detection baseline on the computer

The first reference was the original floating-point YOLOv8n-seg model on an Ubuntu computer. Test photos established that it produced boxes and masks, and a webcam confirmed that detections could be drawn over live video. These results gave the later conversion and deployment tests a starting point. [Original model and test images](docs/pc_baseline.md)

### Model Conversion and Deployment Route

Running the model on the STM32N6 required two steps. The original PyTorch model was exported to ONNX and converted to TensorFlow SavedModel. ST’s quantizer used four COCO8-seg calibration images to produce the deployment model with per-channel 8-bit integer quantization (INT8 TFLite). ST’s compiler then read that model, built a second ONNX graph for its own use, scheduled operations and allocated memory. It generated the model interface, weights and execution commands. The floating-point TFLite file served as a host reference. The board ran the version quantized by ST from SavedModel.

In the first firmware, the camera supplied 256 × 256 RGB images and postprocessing decoded the two model outputs into boxes and masks for the LCD. Flashing the boot image, application and model data to external flash let the board boot independently and run both fixed-image and live-camera tests.

#### Model conversion diagram, build steps and source files (stages 1–6)

```mermaid
flowchart TD
    P["Pretrained YOLOv8n-seg .pt"] --> O["First ONNX: export and simplify"]
    O --> T["onnx2tf"]
    T --> S["TensorFlow SavedModel"]
    S --> F["FP32 TFLite: PC reference"]
    S --> E["Exporter INT8 TFLite: separately retained"]
    S --> Q["ST per-channel INT8 quantization"]
    C["Four COCO8-seg calibration images"] --> Q
    Q --> D["ST INT8 TFLite: deployment model"]
    D --> I["ST Edge AI: internal ONNX and quantization JSON"]
    M["Neural-ART profile and memory pools"] --> N["Neural-ART compilation"]
    I --> N
    N --> G["Generated model and interface C/H"]
    N --> W["External model weights"]
    N --> B["Execution command data"]
    G --> A["Runtime, postprocessing and application build"]
    A --> R["Image packaging and board flashing"]
    W --> R
    B --> R
    L["First-stage bootloader"] --> R
```

The export used Ultralytics 8.3.157, ONNX 1.16.1 (opset 19), onnxslim 0.1.96, onnx2tf 1.26.3 and TensorFlow 2.18.0. The board build used ST Edge AI 4.0.1, STM32CubeIDE 2.2.0, GCC 14.3.1 and STM32CubeProgrammer 2.23.0. [Dependencies](requirements/) · [Engineering workflow](docs/engineering-workflow.md) · [Development and code index](docs/WORK_IMPLEMENTATION_INDEX.md)

| Stage | Work | Code and records |
| --- | --- | --- |
| **1. Development platform, tools and upstream sources** | Prepare Ubuntu, STM32N6570-DK, camera, LCD and ST-LINK; distinguish power, debugging, serial communication and boot modes; pin development tools, both Python environments and upstream revisions. | [Tool versions](results/checkpoints/2026-09-09/source_versions.json) · [Environments](requirements/) · [Source map](docs/PUBLIC_SOURCE_MAP.md) |
| **2. Original model export and ST INT8 quantization** | Establish YOLOv8n-seg image/webcam baselines, then complete **PyTorch → first ONNX → SavedModel → ST per-channel INT8 TFLite**. Calibrate with four COCO8-seg images; check 256 × 256 input, 80 classes, tensor shapes and quantization parameters; compare original, floating-point and quantized models. | [PC baseline](docs/pc_baseline.md) · [Export log](results/checkpoints/2026-09-09/logs/03_export_seg.log) · [Quantization settings](configs/yolov8n_seg_int8_int8.yaml) · [Quantization log](results/checkpoints/2026-09-09/logs/04_st_quantization_seg.log) · [Model comparison](scripts/check_seg_models_pc.sh) |
| **3. Postprocessing adaptation and deployment checks** | Modify the Model Zoo generator to identify detection/prototype roles from shapes and map scales/zero points correctly; check 80 classes, 1,344 candidates, 32 coefficients and 64 × 64 prototypes while integrating upstream NMS and mask reconstruction. | [Modified generator](tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py) · [Header checker](scripts/check_n6_seg_header.py) |
| **4. Neural-ART compilation and NPU code generation** | Correct generation arguments and memory-pool handling, using UINT8/NHWC for camera input. Complete **ST INT8 TFLite → ST internal ONNX / quantization metadata → Neural-ART → model code, weights and execution command data**, preserving scheduling and memory reports. | [Generation adaptation](tools/model_zoo_overrides/common/benchmarking/common_benchmark.py) · [Generation script](scripts/n6_benchmark_local.sh) · [Neural-ART profile](configs/n6_neuralart_baseline.json) |
| **5. Runtime, memory placement and firmware flashing** | Align Cortex-M55 runtime headers/libraries, place model commands and postprocessing workspaces, correct image headers/alignment, and flash the bootloader, application, weights and command data for standalone boot. | [Build configuration](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) · [Linker script](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld) · [Image patch](patches/instance_segmentation_signing_alignment.patch) · [Deployment script](scripts/deploy_n6_seg.sh) |
| **6. Camera, UART and person-region events** | Integrate capture, cache maintenance, inference, segmentation display, structured UART and person entry/exit events; add timing and failure handling, and retain the historical interrupt-driven UART experiment and restoration records. | [Main application](firmware/Application/STM32N6570-DK/Src/main.c) · [Camera pipeline](firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c) · [Region events](firmware/Application/STM32N6570-DK/Inc/project_region_event.h) · [UART experiment](docs/publication_supplement_20261113/uart_it/source_snapshot/README.md) |

### Detection accuracy after quantization and deployment

Once the first firmware could draw detections, the question was whether quantization or deployment changed them. Each image was run through the floating-point model on the computer (FP32), the quantized model on the computer (INT8), and that same quantized model on the board. The first pair isolates quantization and the second checks board deployment. All three used the same 256 × 256 RGB pixels encoded for each input type, and the same host postprocessor produced the boxes and masks.

Four fixed images checked the raw outputs, boxes and masks. The scoring set contained **50 images with 59 visible person annotations**, with people present in 25 images and absent from 25. Person boxes and annotations were matched one to one with a minimum intersection over union (IoU) of 0.5. Precision measures how many reported people were correct. Recall measures how many of the 59 annotated people were found.

| Execution target | True positives | False positives | Misses | Person precision | Person recall |
|---|---:|---:|---:|---:|---:|
| Host floating-point model (FP32) | 41 | 8 | 18 | 83.7% | 69.5% |
| Host quantized model (INT8) | 41 | 6 | 18 | 87.2% | 69.5% |
| STM32N6 quantized model (INT8) | **40** | **6** | **19** | **87.0%** | **67.8%** |

**Both host models found 41 people. Quantization reduced false positives from 8 to 6. The board found 40 people, with 6 false positives.** Comparing predictions between the host and board INT8 runs yielded 45 matched person boxes. Mean IoU was **0.961 for boxes** and **0.959 for their masks**. [Fixed-image test method](docs/a2_validation_20260918/README.md) · [Per-image matching and scores](docs/a2_validation_20260918/regression50/evaluation.json)

### Measure a full detection cycle on the original firmware

The next question required the live camera. How long did it take before the LCD received another set of boxes and masks? The original firmware waited for a camera frame before running inference and postprocessing. Drawing and serial output also took time in that same update cycle. The board timed **1,000 complete detection cycles per scene** with and without a person present. Both runs set the camera background to **30 frames/s**. Only detection cycles were recorded, so an independent preview rate is unavailable for these runs.

| Baseline on the board | No person | One person |
|---|---:|---:|
| Wait for a camera frame (ms/update) | 39.000 | **50.636** |
| Model inference (ms/update) | 49.055 | **49.056** |
| Segmentation postprocessing (ms/update) | 0.456 | 2.813 |
| Serial results, events and timing logs (ms/update) | 7.091 | 13.942 |
| Drawing and display submission (ms/update) | 3.027 | 6.260 |
| **Complete detection cycle (ms/update)** | **99.539** | **123.971** |
| **Detection updates/s** | **10.046** | **8.066** |

With one person in view, a full update took **123.971 ms**. Waiting for a frame took **50.636 ms** and model inference took **49.056 ms**. Together they took **99.692 ms**, or **80.4%** of the cycle. A target of 25 overlay updates/s allows **40 ms** per update. Even if all capture waiting overlapped other work, inference alone would exceed that budget. Both the capture sequence and the model therefore needed changes. [Original firmware stage timings](docs/a3_performance_20260918/pipeline/baselines.json)

One of the fixed images was also used to time 58 execution blocks in the compiled model. The two longest-running blocks accounted for **56.71%** of total block time. [Fixed-image and execution-block measurements](docs/a3_performance_20260918/README.md)

#### Memory allocation, rebuild and stability checks on the original firmware (stages 7–8)

| Stage | Work | Code and records |
| --- | --- | --- |
| **7. Check detections, timing and memory allocation** | Compare three sets of model outputs on fixed images. Time full camera cycles and individual execution blocks, then reduce available NPU RAM and compare allocation, inference time and outputs. | [Model output checks](docs/a2_validation_20260918/README.md) · [Stage timings](docs/a3_performance_20260918/README.md) · [Memory comparison](docs/a4_memory_20260918/README.md) |
| **8. Rebuild the firmware and verify board operation** | Pin the sources, patches and dependencies, run a clean build and verify flash readback. Board tests cover three cold boots, region entry/exit, a 30-minute stability retest, simulated capture timeout and production firmware restoration. | [Source and rebuild records](docs/a1_reproducible_20260918/README.md) · [Stability and fault tests](docs/a5_acceptance_20260919/README.md) · [Delivery index](docs/a5_acceptance_20260919/DELIVERY.md) |

### Change the model and camera pipeline to address the bottlenecks

- **Reduce inference time.** The release uses the same ONNX graph and pretrained weights. It disables the GPU-specific export optimization (`optimization_for_gpu_delegate=False`) during conversion to SavedModel, then repeats quantization with the same four calibration images and recompiles. This removes 264 multiplication nodes across 66 activations, reducing the graph’s multiplication count from 332 to 68. [Graph comparison](docs/performance-update/README.md#模型結果)
- **Keep the camera capturing during inference.** An extra 192 KiB buffer first allowed a new snapshot to start after the previous image was copied to the model input. The next version alternated two hardware capture buffers. Starting directly in continuous mode had timed out on the first frame, so the firmware takes one snapshot before enabling double buffering and retries the copy if the buffer switches mid-copy. [Capture and first-frame handling](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_hw_capture.h)
- **Reduce drawing and logging per update.** The renderer groups adjacent mask cells into horizontal runs and clears only the areas previously drawn on each foreground buffer. Timing is summarized every 1,000 updates, while person entry and exit events still go out immediately. [Overlay code](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_overlay_damage.h)

A stationary person had triggered false exits, so the region test now uses the bottom center of the person box after clipping it to the visible image. For person boxes under 64 pixels in visible height within the 256 × 256 input, the score threshold drops from 0.25 to 0.20. Other classes retain their original threshold. [Region logic](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_region_event.h) · [Small-person threshold](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_person_score.h)

### Retest detection quality and update speed on the release

Both floating-point export settings were checked on the original 50 images. The detection tensor and mask prototypes matched element for element on every image. With the same fixed image on the same board, inference took **48.844 ms** on the old quantized model and **31.517 ms** on the release model. A separate host test scored all 80 classes on 5,000 COCO validation images. The release achieved **74.25% precision** and **35.06% recall** overall. [Floating-point output comparison](docs/performance-update/README.md#模型結果) · [Same-board fixed-image test](docs/performance-update/README.md#三個模型在同一塊開發板的比較) · [Scores by class](docs/performance-update/evidence/coco5000-by-class.csv)

With the camera back in the loop, background frames and overlay updates were counted separately. The first double-buffer version and the release with frame selection, region fixes and a small-person score rule were tested separately.

| Board test | Camera background (frames/s) | Detection overlay (updates/s) |
| --- | --- | --- |
| First hardware double-buffer version, one person, 1,000 updates | 30.11 measured | 26.529 |
| Release, one person at the original position, 1,000 updates | 30.11 measured | 25.284 |
| Release, bottle, cup, person and table in view, 3,000 updates | 30.13 measured | 22.449 |
| Release, 30.1-minute run, 47,000 updates | Set to 30, no concurrent background count | **26.003** average, **27.671** in the fastest 1,000-update window |

[Single-person firmware measurements](docs/performance-update/README.md#單人韌體演進) · [Mixed-scene serial log](docs/performance-update/evidence/mixed-scene.log) · [Release endurance records](docs/performance-update/host-results.json)

#### Version-by-version changes, region fixes and test records (stages 9.1–9.6)

| Stage | Work | Code and records |
| --- | --- | --- |
| **9.1. Re-export and quantize the same model** | Disable the GPU-delegate optimization when converting the same ONNX graph. Recalibrate on the same four images and compile the ST per-channel quantized model for the NPU. The graph has 264 fewer multiplications across 66 activations. | [Conversion script](scripts/compare_segmentation_exports.py) · [Graph and floating-point output comparison](docs/performance-update/README.md#模型結果) |
| **9.2. Overlap capture and inference, reduce drawing and logging** | Add a 192 KiB capture buffer. Request the next snapshot as soon as the completed one is copied to the model input. Draw mask cells in horizontal runs and summarize timing every 1,000 updates while reporting region events immediately. | [Capture flow and buffer layout](docs/performance-update/README.md#先前重疊快照版本的實作與編譯) |
| **9.3. Recover the first frame, double-buffer capture and update the overlay locally** | Starting directly in continuous mode timed out at frame zero. The firmware now takes one snapshot before starting hardware double buffering, retries copies across a buffer switch, and can resume snapshots after a capture fault. Each overlay page clears its own previously drawn regions. | [Capture and recovery](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_hw_capture.h) · [Overlay updates](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_overlay_damage.h) |
| **9.4. Prefer recent frames and fix false region exits** | Wait briefly when the next frame is almost ready. Single-person capture-to-display-submission latency at the 95th percentile fell from 66 to 58 ms. Use the person box’s horizontal center and clip its bottom edge to the image. Occupancy held through 1,000 stationary updates. | [Region logic](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_region_event.h) · [Board records](docs/performance-update/host-results.json) |
| **9.5. Apply a lower score threshold to small person boxes** | A person box with visible height under 64 pixels in the 256 × 256 input gets a 0.20 threshold. Other people and all other classes use 0.25. Check misses and false positives on labeled images, then verify operation at the original position and at a distance. | [Score rule](firmware/small_person_1/Application/STM32N6570-DK/Inc/project_person_score.h) · [Threshold comparison](docs/performance-update/README.md#單人場景與持續運作) |
| **9.6. Validate the release and compare it with ST on the same board** | Run the same fixed inputs and two single-person windows per model. Measure 47,000 continuous and 3,000 mixed-scene updates on the release. Score all 80 classes on 5,000 COCO validation images on the host. | [Same-board comparison](docs/performance-update/README.md#三個模型在同一塊開發板的比較) · [Mixed-scene serial log](docs/performance-update/evidence/mixed-scene.log) · [Per-class scores](docs/performance-update/evidence/coco5000-by-class.csv) |

## Camera, inference and display

The release (`small_person_1`) streams new camera frames to the background layer while the foreground receives fresh boxes and masks after each detection. **In 30.1 minutes it submitted 47,000 overlays, averaging 26.003 updates/s and reaching 27.671 updates/s in the fastest complete 1,000-update window.** Preview frame counts come from the camera’s background path. The LCD panel’s scan refresh rate is a separate measurement. [All 47 windows](docs/performance-update/host-results.json) · [Background frame counter](firmware/small_person_1/Application/STM32N6570-DK/Src/app_camerapipeline.c)

- **The camera keeps capturing during inference.** Hardware alternates between two capture buffers. The processor copies a completed frame into the NPU input and retries if the buffer switches during the copy. The first hardware double-buffer version recorded **30.11 preview frames/s and 26.529 detection updates/s** in the same single-person window. [Measurements by firmware version](docs/performance-update/README.md#單人韌體演進)
- **The model takes less time per image.** Re-exporting removed four multiplication nodes at each of 66 SiLU activations. Fixed-input inference on the same board fell from **48.844 ms** on the previous model to **31.517 ms** on the release. [Same-board model comparison](docs/performance-update/README.md#三個模型在同一塊開發板的比較)
- **The overlay redraws only affected areas.** The application combines adjacent mask cells into horizontal runs and clears previously drawn areas on each overlay page. With a bottle, cup, person and table in view, the same 133.639 seconds yielded **4,027 background frames (30.13 frames/s)** and **3,000 detection overlays (22.449 updates/s)**. [Serial record from that scene](docs/performance-update/evidence/mixed-scene.log)

## Comparison with ST's reference YOLOv8n-seg model

All three quantized files share the architecture, 256 × 256 input and 80-class INT8 specification. Their hashes identify the individual artifacts. Each ran on the same STM32N6570-DK with the same clocks, camera application, postprocessing and display policy. Inference is the mean of 30 synchronous calls after two warmups on a fixed image. Live overlay throughput uses two single-person windows of 1,000 updates per model.

| Measurement | Previous project model | Current project model | ST reference model |
|---|---:|---:|---:|
| On-board inference (ms) | 48.844 | **31.517** | 31.719 |
| Camera background preview setting (frames/s) | 30 | 30 | 30 |
| Same-run camera capture cadence (estimated from inference-path frame IDs, frames/s) | ≈30.1 | ≈30.1 | ≈30.1 |
| Background preview counter (separate single-person run, frames/s) | No independent record | **30.11** | No independent record |
| On-board single-person detection overlay (updates/s) | 17.223 | **25.112** | 25.110 |
| Host precision, 5,000 images and 80 classes | 75.30% | **74.25%** | 71.70% |
| Host recall, 5,000 images and 80 classes | 34.56% | **35.06%** | 35.54% |
| Host mean mask IoU over matched detections | 0.7545 | **0.7550** | 0.7505 |

The three same-board runs retain inference-path frame IDs, which give an estimate of camera capture cadence. The background preview has its own frame counter. In a separate single-person run it counted 1,191 frames in 39.551 seconds on the current model. [How the two rates are measured](docs/performance-update/README.md#相機背景與辨識疊圖的計時方式)

The host evaluation counted 31,652 individually annotated objects visible after the center crop at the deployed score thresholds. The current model found 150 fewer objects than ST and produced 591 fewer false positives. A separate 3,000-update mixed-scene run on the current firmware delivered 30.13 preview frames/s and 22.449 overlay updates/s. It averaged 31.503 ms for inference, 5.390 ms for postprocessing and 4.431 ms for drawing and display submission. Mask IoU averages only detections matched to a same-class ground-truth box. The ST on-board comparison covers the fixed input and single-person scene. All three models use the project's score thresholds of 0.25 generally and 0.20 for small people. ST's deployment example sets the general threshold to 0.50. [ST quantized model](https://github.com/stm32-hotspot/ultralytics/blob/be7d885c94ed8fafe00f03776e5f9e5fcde61dd1/examples/YOLOv8-STEdgeAI/stedgeai_models/segmentation/yolov8n_256_quant_pc_ii_seg_coco-st.tflite) · [ST deployment example](https://github.com/STMicroelectronics/stm32ai-modelzoo-services/blob/a07f68a173bb42169e0dea9dbe0ae3a73f9e35a3/instance_segmentation/config_file_examples/deployment_n6_yolov8n_seg_config.yaml) · [Per-class results](docs/performance-update/evidence/coco5000-by-class.csv) · [Test conditions](docs/performance-update/README.md)

[Demonstration firmware source](firmware/small_person_1/) · [Rebuild and flash](docs/performance-update/README.md#重建展示韌體)

## Tensor Interfaces and Postprocessing Adaptation

| Interface | Shape / representation | Integration work |
| --- | --- | --- |
| SavedModel input | `1×256×256×3`, FLOAT32 | Check RGB order, image size and floating-point preprocessing |
| ST TFLite input | `1×256×256×3`, INT8; scale approximately `1/255`, zero point `−128` | Verify pixel scaling and signed quantized representation |
| Generated N6 input | UINT8, NHWC | Configure the generated entry point for camera RGB888 input |
| Detection data | `1×116×1344` | Map 4 box coordinates + 80 class scores + 32 mask coefficients |
| Mask prototypes | `1×64×64×32` | Match prototype dimensions and quantization metadata to mask reconstruction |

The actual TFLite output list places mask prototypes before detection data. The corrected generator identifies the roles from tensor dimensions instead of assuming an output index. It checks INT8 types, the class/coefficient relationship, square prototypes and the upstream wrapper's size-order constraint before generating the header. The model's outputs remain in their original order.

Stages 1–8 integrated ST's non-maximum suppression and mask reconstruction and corrected the output mapping. Stage 9 adds the small-person score rule before suppression and keeps the original confidence for each retained box. [Deployed postprocessor](firmware/small_person_1/Middlewares/stm32-vision-models-postprocessing/lib_vision_models_pp/Src/iseg_pp_yolov8.c)

## Engineering Corrections in the Deployment Path

| Integration issue | Project change | Source |
| --- | --- | --- |
| Detection and prototype outputs need the correct metadata | Infer tensor roles, map scales/zero points, validate dimensions, and check the generated header | [Generator](tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py) · [Header checks](scripts/check_n6_seg_header.py) |
| Local code generation must receive the intended configuration | Pass the Neural-ART profile, memory-pool and UINT8/INT8/NHWC settings with correct argument quoting | [Model Zoo generation code](tools/model_zoo_overrides/common/benchmarking/common_benchmark.py) |
| Generated code and runtime dependencies must match | Align the runtime headers and `NetworkRuntime1201_CM55_GCC.a`, including ModelZoo link settings | [Build configuration](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) · [Dependency record](patches/a1_source_20260918/dependencies.json) |
| Model commands and postprocessing buffers need defined placement | Configure `.flash_blob` for command data and `.psram_bss` for postprocessing workspace; inspect linker sections | [Build settings](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) · [Linker layout](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld) |
| The generated application image needs the correct boot format | Correct the packaging options `-of 0x80000000` and `-align`, then deploy the resulting image | [Image alignment patch](patches/instance_segmentation_signing_alignment.patch) |

The local generation script produces model code and allocation reports. Runtime measurements come from the later board tests. The image-packaging change concerns header and alignment handling.

## Baseline application and communication

The baseline firmware uses a **bare-metal main loop with camera interrupt callbacks**. It combines continuous display capture, a snapshot for model input, buffer/cache maintenance, synchronous inference, ST segmentation postprocessing, region-state updates, UART output and display updates.

| Function | Implementation |
| --- | --- |
| Camera and inference | Coordinate capture completion and the model input buffer, run inference, and update boxes and masks on the LCD |
| Structured UART | Publish `FRAME`, `DET` and `END` records with a shared frame sequence, class, confidence, box coordinates and nonzero mask-pixel counts |
| Person-region events | Use the person box's bottom-center point; require three consecutive occupied frames for `ENTER` and five empty frames for `EXIT` |
| Region display | Draw the configured region and display occupancy, transition progress or invalid state |
| Failure handling | Check result validity and a 2,000 ms capture timeout; publish `INVALID` / `ERROR`, clear stale boxes and stop publishing detections until a manual reset |
| Timing instrumentation | Record capture, input preparation, inference, postprocessing, region logic, UART, display, cache maintenance, full cycles and logging overhead |

The UART `mask_pixels` field is a nonzero count from a 64 × 64 mask, not transmission of the full mask. The archived interrupt-driven UART experiment implements a ring queue, complete-line submission, reserved capacity for important messages and transfer statistics. Its deployment and restoration history is retained; the original production firmware uses blocking UART transmission, and no measured speedup is claimed for the historical experiment.

## Source, Rebuild and Delivery Map

| Entry point | Purpose |
| --- | --- |
| [Demonstration firmware](firmware/small_person_1/) | Stage 9 camera, display, region decisions and postprocessing, including source hashes and the rebuild entry point |
| [Earlier main.c](firmware/Application/STM32N6570-DK/Src/main.c) | Earlier application flow, UART records, timing and failure handling |
| [app_camerapipeline.c](firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c) | Camera capture and completion handling |
| [project_region_event.h](firmware/Application/STM32N6570-DK/Inc/project_region_event.h) | Person-region state transitions and invalid-state handling |
| [app_config.h](firmware/Application/STM32N6570-DK/Inc/app_config.h) | Application and postprocessing configuration |
| [Operational scripts](scripts/) and [configurations](configs/) | Model checks, PC comparisons, local generation and deployment entry points |
| [Model Zoo modifications](tools/model_zoo_overrides/) | Output mapping and local code-generation adaptations |
| [Pinned source patches](patches/a1_source_20260918/) | Upstream revisions, modifications, new files and binary dependencies |
| [Historical implementation archive](docs/publication_supplement_20261113/README.md) | UART experiments, detailed model analysis, generation logs and long-run serial logs |
| [Public source map](docs/PUBLIC_SOURCE_MAP.md) | Mapping from the original project to the published source copies |
| [Firmware delivery index](docs/a5_acceptance_20260919/DELIVERY.md) | Production image identifiers, component locations and flash addresses |

The `firmware/` directory contains the core application source copies. Building uses the pinned official application, SDK and dependencies described in the [source and rebuild report](docs/a1_reproducible_20260918/README.md). Full models, raw tensors, SDK/runtime binaries and flashable images are traced through their original locations and hashes; this repository is not a complete offline build bundle. The original temporary terminal programs have not all been preserved as a complete rerunnable test suite.

## Upstream Sources and Related Work

The pretrained model, drivers, runtime and core segmentation postprocessing retain their upstream origins. This project implements the conversion workflow, Model Zoo adaptations, deployment fixes, application integration, communication, region events and verification procedures.

- [ST Model Zoo](https://github.com/STMicroelectronics/stm32ai-modelzoo-services)
- [ST STM32N6 Instance Segmentation application](https://github.com/STMicroelectronics/STM32N6-GettingStarted-InstanceSegmentation)
- [Archived licenses](licenses/) and [source/modification map](docs/PUBLIC_SOURCE_MAP.md)

The follow-up [STM32N6 Voice-Guided Object Finder](https://github.com/fan-gu-hao/stm32n6-voice-object-finder) extends this development experience with audio capture, custom keyword spotting, INT8 deployment and FreeRTOS coordination of two models. Each project retains its own model versions and measured results.

## Original A1–A5 verification and experiments

| Stage | Work and results | Report |
| --- | --- | --- |
| **A1 — Source freeze and rebuild** | Restore and hash-check 100 modified/new source files and three binary dependencies; clean-build the production project, verify model command data and flash readback, and confirm operation after power cycling | [A1](docs/a1_reproducible_20260918/README.md) |
| **A2 — Model correctness and regression** | Four-image tensor/backend/postprocessing analysis, followed by 50 fixed images with 59 person annotations; N6 person precision **0.870**, recall **0.678**; matched PC INT8/N6 person boxes and masks have mean IoU **0.961 / 0.959** | [A2](docs/a2_validation_20260918/README.md) |
| **A3 — Pipeline and model profiling** | Analyze 1,000 full cycles per scene; detection processing including logging delivers **8.066–10.046 updates/s**. The camera preview was set to 30 frames/s. This run did not retain a preview frame count. Check output equality across **35 inferences** and measure **58 execution blocks**; the two largest account for **56.71%** of profiled block time. General-mode mean inference over 30 runs, excluding warmup, is **48.6066 ms** | [A3](docs/a3_performance_20260918/README.md) |
| **A4 — Controlled memory allocation** | Reduce the npuRAM6 allocation limit from **448 to 320 KiB**; compiler-reported physical RAM pool usage falls by **162.5625 KiB**; both outputs for 50 images remain byte-for-byte identical to the original N6 baseline | [A4](docs/a4_memory_20260918/README.md) |
| **A5 — Board operation and failure handling** | Complete three cold boots, three controlled entry/exit trials, a fresh-boot 30-minute stability retest, simulated capture timeout and production firmware restoration | [A5](docs/a5_acceptance_20260919/README.md) |

### How to Read These Results

- **A1:** The clean build ran in the existing development environment. The isolated restoration directory was checked for matching sources and dependencies but was not built. Automated setup and a full build on a fresh computer remain unverified.
- **A2:** The regression set contains 25 images with people and 25 without. PC INT8 precision/recall is 0.872/0.695, compared with N6's 0.870/0.678. These fixed-threshold results are not standard COCO mAP. Fixed inputs use a central square crop, bilinear resizing and RGB; common PC postprocessing does not establish pixel equivalence with the camera path or the application C postprocessing.
- **A3:** Model execution and full camera-cycle timing have different boundaries. The latter includes capture, postprocessing, display and logging; the model timing includes hardware, hybrid and software execution blocks.
- **A4:** A/B mean inference times are 48.6079/48.5992 ms. The approximately 0.02% difference is not a demonstrated speedup. RAM figures describe compiler allocation, not whole-board peak runtime memory. Configuration B remains an experiment; the production camera firmware retains the original configuration. Byte equality is relative to the original N6 outputs, not PC INT8 outputs.
- **A5:** The first long run's sequence discontinuity and failed check are retained, with its cause still undetermined. The fresh-boot retest passed. The capture-timeout test uses software fault injection to check invalid-state indication, stale-box removal and stopped result publication; production firmware was restored afterward.

## Technical focus

Edge Computing · MCU-Class AI · Embedded AI · STM32N6570-DK · Cortex-M55 · Neural-ART NPU · YOLOv8n-seg · PyTorch · ONNX · onnx2tf · TensorFlow SavedModel · TFLite · Per-channel INT8 quantization · ST Model Zoo adaptation · C firmware · Camera / LCD · UART · Linker sections · External memory · Flash boot
