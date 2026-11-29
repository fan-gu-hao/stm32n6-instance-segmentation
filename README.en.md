# STM32N6 MCU-Class Edge AI: NPU-Accelerated Real-Time Instance Segmentation

[繁體中文](README.md) | **English**

The STM32N6570-DK boots from external flash, captures camera frames, identifies 80 COCO object classes and draws an individual mask for each detection. The demonstration firmware (`small_person_1`) runs a 256 × 256 YOLOv8n-seg model on the Neural-ART NPU. **It delivers 25.112 detection updates/s in a single-person scene and 22.449 updates/s with a bottle, cup, person and table in view.**

![Bounding boxes and instance masks for a person, laptop, cup and bottle on the STM32N6570-DK](assets/demo/stm32n6-instance-segmentation.jpg)

### Camera, inference and display

In the original single-person run, sequential capture with per-frame diagnostics delivered 7.60 updates/s. Overlapping capture and inference brought this to 20.10 updates/s. The current release adds hardware double buffering and partial overlay updates. [Firmware versions and test conditions](docs/performance-update/README.md#單人韌體演進)

- Hardware double buffering lets the camera capture the next frame while the processor works. The application copies a completed frame to the NPU input and retries a copy that crosses a buffer switch. Frame numbers and timestamps follow the image through the decision and display stages.
- Disabling the GPU-delegate optimization during export from the same ONNX graph removes 264 multiplication nodes at 66 activation sites. After ST per-channel quantization and compilation, fixed-input inference takes 31.517 ms on the board, down from 48.844 ms.
- The display combines adjacent mask cells into horizontal runs and clears previously drawn regions. Occupancy uses the bottom center of the visible person box. Region events are reported immediately and timing is summarized every 1,000 updates. [Implementation and measurements](docs/performance-update/README.md)

## Comparison with ST's reference YOLOv8n-seg model

All three quantized files share the architecture, 256 × 256 input and 80-class INT8 specification. Their hashes identify the individual artifacts. Each ran on the same STM32N6570-DK with the same clocks, camera application, postprocessing and display policy. Inference is the mean of 30 synchronous calls after two warmups on a fixed image. Live throughput uses two 1,000-update windows per model.

| Measurement | Previous project model | Current project model | ST reference model |
|---|---:|---:|---:|
| On-board inference (ms) | 48.844 | **31.517** | 31.719 |
| On-board single-person updates/s | 17.223 | **25.112** | 25.110 |
| Host precision, 5,000 images and 80 classes | 75.30% | **74.25%** | 71.70% |
| Host recall, 5,000 images and 80 classes | 34.56% | **35.06%** | 35.54% |
| Host mean mask IoU over matched detections | 0.7545 | **0.7550** | 0.7505 |

The host evaluation counted 31,652 individually annotated objects visible after the center crop at the deployed score thresholds. The current model found 150 fewer objects than ST and produced 591 fewer false positives. A separate 3,000-update mixed-scene run on the current firmware averaged 31.503 ms for inference, 5.390 ms for postprocessing and 4.431 ms for drawing and display submission. Mask IoU averages only detections matched to a same-class ground-truth box. The ST on-board comparison covers the fixed input and single-person scene. All three models use the project's score thresholds of 0.25 generally and 0.20 for small people. ST's deployment example sets the general threshold to 0.50. [ST quantized model](https://github.com/stm32-hotspot/ultralytics/blob/be7d885c94ed8fafe00f03776e5f9e5fcde61dd1/examples/YOLOv8-STEdgeAI/stedgeai_models/segmentation/yolov8n_256_quant_pc_ii_seg_coco-st.tflite) · [ST deployment example](https://github.com/STMicroelectronics/stm32ai-modelzoo-services/blob/a07f68a173bb42169e0dea9dbe0ae3a73f9e35a3/instance_segmentation/config_file_examples/deployment_n6_yolov8n_seg_config.yaml) · [Per-class results](docs/performance-update/evidence/coco5000-by-class.csv) · [Test conditions](docs/performance-update/README.md)

[Demonstration firmware source](firmware/small_person_1/) · [Rebuild and flash](docs/performance-update/README.md#重建展示韌體)

## Project Goal and Deliverables

The model processes **256 × 256 RGB input** for **80-class instance segmentation**, and the board displays object classes, bounding boxes and individual masks. It publishes structured results over UART and detects people entering or leaving a defined region. Camera capture, inference, postprocessing and display run on the board.

The deliverables include application source, Model Zoo adaptation patches, model and deployment configurations, operational scripts, pinned versions, and records of correctness, performance, memory allocation, rebuilds and board operation.

## Development and board validation

Stages 1–8 establish the system and the A1–A5 baselines. Stage 9 builds on that work with the demonstration firmware and the same-board ST comparison. [Development and code index](docs/WORK_IMPLEMENTATION_INDEX.md)

| Stage | Work | Code and records |
| --- | --- | --- |
| **1. Development platform, tools and upstream sources** | Prepare Ubuntu, STM32N6570-DK, camera, LCD and ST-LINK; distinguish power, debugging, serial communication and boot modes; pin development tools, both Python environments and upstream revisions. | [Tool versions](results/checkpoints/2026-09-09/source_versions.json) · [Environments](requirements/) · [Source map](docs/PUBLIC_SOURCE_MAP.md) |
| **2. Original model export and ST INT8 quantization** | Establish YOLOv8n-seg image/webcam baselines, then complete **PyTorch → first ONNX → SavedModel → ST per-channel INT8 TFLite**. Calibrate with four COCO8-seg images; check 256 × 256 input, 80 classes, tensor shapes and quantization parameters; compare original, floating-point and quantized models. | [PC baseline](docs/pc_baseline.md) · [Export log](results/checkpoints/2026-09-09/logs/03_export_seg.log) · [Quantization settings](configs/yolov8n_seg_int8_int8.yaml) · [Quantization log](results/checkpoints/2026-09-09/logs/04_st_quantization_seg.log) · [Model comparison](scripts/check_seg_models_pc.sh) |
| **3. Postprocessing adaptation and deployment checks** | Modify the Model Zoo generator to identify detection/prototype roles from shapes and map scales/zero points correctly; check 80 classes, 1,344 candidates, 32 coefficients and 64 × 64 prototypes while integrating upstream NMS and mask reconstruction. | [Modified generator](tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py) · [Header checker](scripts/check_n6_seg_header.py) |
| **4. Neural-ART compilation and NPU code generation** | Correct generation arguments and memory-pool handling, using UINT8/NHWC for camera input. Complete **ST INT8 TFLite → ST internal ONNX / quantization metadata → Neural-ART → model code, weights and execution command data**, preserving scheduling and memory reports. | [Generation adaptation](tools/model_zoo_overrides/common/benchmarking/common_benchmark.py) · [Generation script](scripts/n6_benchmark_local.sh) · [Neural-ART profile](configs/n6_neuralart_baseline.json) |
| **5. Runtime, memory placement and firmware flashing** | Align Cortex-M55 runtime headers/libraries, place model commands and postprocessing workspaces, correct image headers/alignment, and flash the bootloader, application, weights and command data for standalone boot. | [Build configuration](firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) · [Linker script](firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld) · [Image patch](patches/instance_segmentation_signing_alignment.patch) · [Deployment script](scripts/deploy_n6_seg.sh) |
| **6. Camera, UART and person-region events** | Integrate capture, cache maintenance, inference, segmentation display, structured UART and person entry/exit events; add timing and failure handling, and retain the historical interrupt-driven UART experiment and restoration records. | [Main application](firmware/Application/STM32N6570-DK/Src/main.c) · [Camera pipeline](firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c) · [Region events](firmware/Application/STM32N6570-DK/Inc/project_region_event.h) · [UART experiment](docs/publication_supplement_20261113/uart_it/source_snapshot/README.md) |
| **7. A2–A4: Correctness, performance and memory validation** | **A2:** four fixed inputs, three model-output sets and a 50-image regression; **A3:** camera-stage timing, repeated inference and execution-block bottleneck analysis; **A4:** reduce available NPU RAM and compare allocation, execution time and output equality. | [A2 correctness](docs/a2_validation_20260918/README.md) · [A3 performance](docs/a3_performance_20260918/README.md) · [A4 memory](docs/a4_memory_20260918/README.md) |
| **8. A1 and A5: Source rebuild and board acceptance** | **A1:** pin sources, patches and dependencies, verify restoration, clean-build in the existing environment and check flash readback; **A5:** three cold boots, controlled entry/exit, a 30-minute stability retest, simulated capture timeout and production firmware restoration, retaining failed-run records and the delivery index. | [A1 rebuild](docs/a1_reproducible_20260918/README.md) · [A5 acceptance](docs/a5_acceptance_20260919/README.md) · [Delivery index](docs/a5_acceptance_20260919/DELIVERY.md) |
| **9. Demonstration firmware and same-board reference comparison** | Re-export the model, integrate double-buffered capture, partial overlay updates and clipped person-box decisions. Verify fixed-input inference, live throughput, a 30-minute run and all-class host detection over 5,000 images. | [Stage 9 implementation and results](docs/performance-update/README.md) |

## Model Conversion and Deployment Route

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

The first ONNX stage bridges the original PyTorch model to TensorFlow. The second is an internal compilation representation created by ST Edge AI after ST quantization. The exporter-produced INT8 file and the ST-quantized deployment file are preserved separately.

The recorded export toolchain uses Ultralytics 8.3.157, ONNX 1.16.1, opset 19, onnxslim 0.1.96, onnx2tf 1.26.3 and TensorFlow 2.18.0. The N6 build records identify ST Edge AI 4.0.1, STM32CubeIDE 2.2.0, GCC 14.3.1 and STM32CubeProgrammer 2.23.0.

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

The UART `mask_pixels` field is a nonzero count from a 64 × 64 mask, not transmission of the full mask. The archived interrupt-driven UART experiment implements a ring queue, complete-line submission, reserved capacity for important messages and transfer statistics. Its deployment and restoration history is retained; the production A1 firmware uses blocking UART transmission, and no measured speedup is claimed for the historical experiment.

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

The `firmware/` directory contains the core application source copies. Building uses the pinned official application, SDK and dependencies described in [A1](docs/a1_reproducible_20260918/README.md). Full models, raw tensors, SDK/runtime binaries and flashable images are traced through their original locations and hashes; this repository is not a complete offline build bundle. The original temporary terminal programs have not all been preserved as a complete rerunnable test suite.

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
| **A3 — Pipeline and model profiling** | Analyze 1,000 full cycles per scene; camera processing including logs is **8.066–10.046 frames/s**. Check output equality across **35 inferences** and measure **58 execution blocks**; the two largest account for **56.71%** of profiled block time. General-mode mean inference over 30 runs, excluding warmup, is **48.6066 ms** | [A3](docs/a3_performance_20260918/README.md) |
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
