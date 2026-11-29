# 公開來源索引

此目錄整理 STM32N6 實例分割與區域事件專案的重點來源。
firmware 保留應用程式的相對路徑；完整建置仍需固定版本的上游工程與相依套件。
來源固定與重建證據見 a1_reproducible_20260918。

目前的展示韌體（`small_person_1`）在既有流程之後加入階段 9。其取像、疊圖與後處理程式保留上游的相對路徑，準備工具可將 11 份實測來源套回 A1 基底。[展示版程式索引](../firmware/small_person_1/README.md) · [重建方式與三模型對照](performance-update/README.md)

下表列出早期整合的路徑，原開發專案提交為 `25c86c920a6dd0ddf881014a163c9f456e845a27`。可在[引入重疊取像前的公開版本](https://github.com/fan-gu-hao/stm32n6-instance-segmentation/tree/aabce8fe749da63fe6b19d4a2542c48cc9f3e77a/firmware)查閱該版韌體。

| 可閱讀檔案 | 原專案位置 |
| --- | --- |
| [firmware/Application/STM32N6570-DK/Src/main.c](../firmware/Application/STM32N6570-DK/Src/main.c) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/Src/main.c` |
| [firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c](../firmware/Application/STM32N6570-DK/Src/app_camerapipeline.c) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/Src/app_camerapipeline.c` |
| [firmware/Application/STM32N6570-DK/Inc/project_region_event.h](../firmware/Application/STM32N6570-DK/Inc/project_region_event.h) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/Inc/project_region_event.h` |
| [firmware/Application/STM32N6570-DK/Inc/app_config.h](../firmware/Application/STM32N6570-DK/Inc/app_config.h) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/Inc/app_config.h` |
| [firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld](../firmware/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/STM32CubeIDE/STM32N657xx.ld` |
| [firmware/Application/STM32N6570-DK/STM32CubeIDE/.project](../firmware/Application/STM32N6570-DK/STM32CubeIDE/.project) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/STM32CubeIDE/.project` |
| [firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject](../firmware/Application/STM32N6570-DK/STM32CubeIDE/.cproject) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/Application/STM32N6570-DK/STM32CubeIDE/.cproject` |
| [tools/model_zoo_overrides/common/benchmarking/common_benchmark.py](../tools/model_zoo_overrides/common/benchmarking/common_benchmark.py) | `stm32ai-modelzoo-services/common/benchmarking/common_benchmark.py` |
| [tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py](../tools/model_zoo_overrides/instance_segmentation/tf/src/utils/gen_h_file.py) | `stm32ai-modelzoo-services/instance_segmentation/tf/src/utils/gen_h_file.py` |
| [licenses/model_zoo/LICENSE.md](../licenses/model_zoo/LICENSE.md) | `stm32ai-modelzoo-services/LICENSE.md` |
| [licenses/stm32n6_application/LICENSE.md](../licenses/stm32n6_application/LICENSE.md) | `stm32ai-modelzoo-services/application_code/instance_segmentation/STM32N6/LICENSE.md` |
