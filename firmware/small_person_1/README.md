# STM32N6570-DK 展示韌體

階段 9 保存在單人與多物件場景實測過的展示版（`small_person_1`）。建置時由準備程式還原 A1 的固定 ST 基底，核對檔案雜湊，再把本目錄內 11 份變更放到基底的對應位置。單人、長時間、多物件與 ST 同板對照的條件及結果收錄於[階段 9 實作與重建指令](../../docs/performance-update/README.md)。

| 工作 | 原始碼 |
|---|---|
| 從取像到實例分割、人物區域事件及顯示提交 | [主程式](Application/STM32N6570-DK/Src/main.c) |
| 相機影格中斷、硬體雙緩衝與複製跨幀重試 | [相機管線](Application/STM32N6570-DK/Src/app_camerapipeline.c) · [雙緩衝取像](Application/STM32N6570-DK/Inc/project_hw_capture.h) |
| 記錄各疊圖緩衝頁須清除的區域 | [疊圖更新](Application/STM32N6570-DK/Inc/project_overlay_damage.h) |
| 人物框可見範圍、區域進出與小人物分數規則 | [區域判定](Application/STM32N6570-DK/Inc/project_region_event.h) · [分數規則](Application/STM32N6570-DK/Inc/project_person_score.h) · [分割後處理](Middlewares/stm32-vision-models-postprocessing/lib_vision_models_pp/Src/iseg_pp_yolov8.c) |
| 建置組態與來源校驗 | [STM32CubeIDE 組態](Application/STM32N6570-DK/STM32CubeIDE/.cproject) · [11 份來源的 SHA-256 清單](source-sha256.json) |
