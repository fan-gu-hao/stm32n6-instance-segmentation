 /**
 ******************************************************************************
 * @file    main.c
 * @author  GPM Application Team
 *
 ******************************************************************************
 * @attention
 *
 * Copyright (c) 2023 STMicroelectronics.
 * All rights reserved.
 *
 * This software is licensed under terms that can be found in the LICENSE file
 * in the root directory of this software component.
 * If no LICENSE file comes with this software, it is provided AS-IS.
 *
 ******************************************************************************
 */
#include <string.h>
#include <unistd.h>

#include "cmw_camera.h"
#include "stm32n6570_discovery_bus.h"
#include "stm32n6570_discovery_lcd.h"
#include "stm32n6570_discovery_xspi.h"
#include "stm32n6570_discovery.h"
#include "stm32_lcd.h"
#include "app_fuseprogramming.h"
#include "stm32_lcd_ex.h"
#include "app_postprocess.h"
#include "stai.h"
#include "stai_network.h"
#include "app_camerapipeline.h"
#include "main.h"
#include <stdio.h>
#include "app_config.h"
#include "project_perf_config.h"
#if !PROJECT_FRAME_DIAGNOSTICS
#include "project_person_score.h"
#include "project_perf_window.h"
#endif
#include "crop_img.h"
#include "stlogo.h"

CLASSES_TABLE;

#define LCD_FG_WIDTH  SCREEN_WIDTH
#define LCD_FG_HEIGHT SCREEN_HEIGHT
#define LCD_FG_FRAMEBUFFER_SIZE  (LCD_FG_WIDTH * LCD_FG_HEIGHT * 2)

#ifndef APP_GIT_SHA1_STRING
#define APP_GIT_SHA1_STRING "dev"
#endif
#ifndef APP_VERSION_STRING
#define APP_VERSION_STRING "unversioned"
#endif


typedef struct
{
  uint32_t X0;
  uint32_t Y0;
  uint32_t XSize;
  uint32_t YSize;
} Rectangle_TypeDef;

/* Lcd Background area */
Rectangle_TypeDef lcd_bg_area = {
#if ASPECT_RATIO_MODE == ASPECT_RATIO_CROP || ASPECT_RATIO_MODE == ASPECT_RATIO_FIT
  .X0 = (LCD_FG_WIDTH - LCD_FG_HEIGHT) / 2,
#else
  .X0 = 0,
#endif
  .Y0 = 0,
  .XSize = 0,
  .YSize = 0,
};

/* Lcd Foreground area */
Rectangle_TypeDef lcd_fg_area = {
  .X0 = 0,
  .Y0 = 0,
  .XSize = LCD_FG_WIDTH,
  .YSize = LCD_FG_HEIGHT,
};

#define NUMBER_COLORS 10
const uint32_t colors[NUMBER_COLORS] = {
    UTIL_LCD_COLOR_GREEN,
    UTIL_LCD_COLOR_RED,
    UTIL_LCD_COLOR_CYAN,
    UTIL_LCD_COLOR_MAGENTA,
    UTIL_LCD_COLOR_YELLOW,
    UTIL_LCD_COLOR_GRAY,
    UTIL_LCD_COLOR_BLACK,
    UTIL_LCD_COLOR_BROWN,
    UTIL_LCD_COLOR_BLUE,
    UTIL_LCD_COLOR_ORANGE
};

#if POSTPROCESS_TYPE == POSTPROCESS_ISEG_YOLO_V8_UI
  iseg_yolov8_pp_static_param_t pp_params;
#else
  #error "PostProcessing type not supported"
#endif

UART_HandleTypeDef huart1;
volatile int32_t cameraFrameReceived;
volatile uint32_t cameraFrameTick = 0;
volatile uint32_t cameraFrameSeq = 0;
stai_ptr nn_in;
BSP_LCD_LayerConfig_t LayerConfig = {0};
iseg_pp_out_t pp_output;

/* PROJECT_UART_INFERENCE_RESULT */
static uint32_t uart_frame_seq = 0;

#define NN_PIXEL_ROW_BYTES (STAI_NETWORK_IN_1_WIDTH * STAI_NETWORK_IN_1_CHANNEL)
#define NN_CAMERA_PITCH     ((NN_PIXEL_ROW_BYTES + 15U) & ~15U)
#define DCMIPP_NN_NEEDS_CROP (NN_CAMERA_PITCH != NN_PIXEL_ROW_BYTES)

#if PROJECT_OVERLAP_CAPTURE || DCMIPP_NN_NEEDS_CROP
/* Round both ends to cache-line boundaries so invalidation only affects this slot. */
#define NN_CAMERA_BYTES (NN_CAMERA_PITCH * STAI_NETWORK_IN_1_HEIGHT)
#if PROJECT_OVERLAP_CAPTURE
__attribute__((section(".psram_bss")))
#endif
__attribute__((aligned(32)))
static uint8_t dcmipp_out_nn[(NN_CAMERA_BYTES + 31U) & ~31U];
#endif

/* model */
STAI_NETWORK_CONTEXT_DECLARE(network_context, STAI_NETWORK_CONTEXT_SIZE)
/* Lcd Background Buffer */
__attribute__ ((section (".psram_bss")))
__attribute__ ((aligned (32)))
static uint8_t lcd_bg_buffer[800 * 480 * 2];
/* Lcd Foreground Buffer */
__attribute__ ((section (".psram_bss")))
__attribute__ ((aligned (32)))
static uint8_t lcd_fg_buffer[2][LCD_FG_WIDTH * LCD_FG_HEIGHT * 2];
static int lcd_fg_buffer_rd_idx;

static void SystemClock_Config(void);
static void CONSOLE_Config(void);
static void NPURam_enable(void);
static void NPUCache_config(void);
static void Display_NetworkOutput(iseg_pp_out_t *p_postprocess, uint32_t inference_ms);
#if PROJECT_FRAME_DIAGNOSTICS
static void UART_SendInferenceResult(iseg_pp_out_t *p_postprocess, uint32_t inference_ms, uint32_t frame_id);
#endif
static void LCD_init(void);
static void Security_Config(void);
static void set_clk_sleep_mode(void);
static void IAC_Config(void);
static void Display_WelcomeScreen(void);
static void Hardware_init(void);
static void NeuralNetwork_init(uint32_t *nn_in_length, stai_ptr *nn_out, stai_size *number_output, int32_t nn_out_len[]);


/**
  * @brief  Main program
  * @param  None
  * @retval None
  */
#include "project_region_event.h"

/* Only one PIPE2 snapshot is outstanding. The frame IRQ publishes its timestamp
 * and sequence before cameraFrameReceived. No new request is issued until the
 * previous image has been consumed, so that metadata stays with the image. */
static uint32_t StartNNSnapshot(void)
{
  uint32_t request_tick = HAL_GetTick();
#if PROJECT_OVERLAP_CAPTURE || DCMIPP_NN_NEEDS_CROP
  if (CMW_CAMERA_Start(DCMIPP_PIPE2, dcmipp_out_nn, CMW_MODE_SNAPSHOT) != CMW_ERROR_NONE)
    Region_Fault("SNAPSHOT_START");
#else
  CameraPipeline_NNPipe_Start(nn_in, CMW_MODE_SNAPSHOT);
#endif
  return request_tick;
}

#include "project_hw_capture.h"

int main(void)
{
  Hardware_init();

  /*** NN Init ****************************************************************/
  uint32_t nn_in_len = 0;
  stai_size number_output = 0;
  stai_ptr nn_out[STAI_NETWORK_OUT_NUM] = {0};
  int32_t nn_out_len[STAI_NETWORK_OUT_NUM] = {0};

  NeuralNetwork_init(&nn_in_len, nn_out, &number_output, nn_out_len);

  /*** Post Processing Init ***************************************************/
  stai_network_info info;
  int ret;

  ret = stai_network_get_info(network_context, &info);
  assert(ret == STAI_SUCCESS);
  app_postprocess_init(&pp_params, &info);

  /*** Camera Init ************************************************************/
  uint32_t pitch_nn = 0;
  CameraPipeline_Init(&lcd_bg_area.XSize, &lcd_bg_area.YSize, &pitch_nn);

  LCD_init();
  if (pitch_nn != NN_CAMERA_PITCH ||
      nn_in_len != NN_PIXEL_ROW_BYTES * STAI_NETWORK_IN_1_HEIGHT)
  {
    Region_Fault("INPUT_LAYOUT");
  }
#if PROJECT_OVERLAP_CAPTURE || DCMIPP_NN_NEEDS_CROP
  /* PIPE2 is the slot's sole writer from here on; discard any startup/cache
   * contents before the first DMA. CPU reads after EOF can only create clean lines. */
  SCB_InvalidateDCache_by_Addr(dcmipp_out_nn, sizeof(dcmipp_out_nn));
#endif

  /* Start LCD Display camera pipe stream */
  CameraPipeline_DisplayPipe_Start(lcd_bg_buffer, CMW_MODE_CONTINUOUS);

  /*** App header *************************************************************/
  printf("========================================\n");
  printf("STM32N6-GettingStarted-InstanceSegmentation %s (%s)\n", APP_VERSION_STRING, APP_GIT_SHA1_STRING);
  printf("Build date & time: %s %s\n", __DATE__, __TIME__);
#if defined(__GNUC__)
  printf("Compiler: GCC %d.%d.%d\n", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#elif defined(__ICCARM__)
  printf("Compiler: IAR EWARM %d.%d.%d\n", __VER__ / 1000000, (__VER__ / 1000) % 1000 ,__VER__ % 1000);
#else
  printf("Compiler: Unknown\n");
#endif
  printf("HAL: %lu.%lu.%lu\n", __STM32N6xx_HAL_VERSION_MAIN, __STM32N6xx_HAL_VERSION_SUB1, __STM32N6xx_HAL_VERSION_SUB2);
  printf("STEdgeAI Tools: %d.%d.%d\n", STAI_TOOLS_VERSION_MAJOR, STAI_TOOLS_VERSION_MINOR, STAI_TOOLS_VERSION_MICRO);
  printf("NN model: %s\n", STAI_NETWORK_ORIGIN_MODEL_NAME);
  printf("========================================\n");

  /*** App Loop: PROJECT_A3_PROFILE_V1 ***************************************/
#if PROJECT_FRAME_DIAGNOSTICS
  uint32_t prev_start = 0, prev_log_ms = 0, have_prev = 0;
#endif
  uint32_t first_display_end = 0, have_display = 0, warmup = 1;

  printf("PERF_CONFIG,overlap=%d,frame_diagnostics=%d\r\n",
         PROJECT_OVERLAP_CAPTURE, PROJECT_FRAME_DIAGNOSTICS);

#if PROJECT_OVERLAP_CAPTURE
#if !PROJECT_FRAME_DIAGNOSTICS
  puts("PIPELINE,revision=small_person_1");
#else
  puts("PIPELINE,continuous=0,dirty_overlay=1");
#endif
#endif
  printf("REGION_CONFIG,%u,%u,%u,%u,%u,%u\r\n",
      REGION_X_MIN, REGION_X_MAX, REGION_Y_MIN, REGION_Y_MAX,
      REGION_ENTER_FRAMES, REGION_EXIT_FRAMES);
#if PROJECT_FRAME_DIAGNOSTICS
  printf("PROFILE_HEADER,frame,capture_seq,det,isp_ms,capture_ms,input_ms,inference_ms,post_ms,region_ms,uart_ms,display_ms,cache_ms,result_ms,region_result_ms,work_ms,prev_cycle_ms,prev_log_ms,warmup\r\n");
#else
  printf("PERF_HEADER,first_frame,last_frame,first_seq,last_seq,samples,elapsed_ms,"
         "update_p95_ms,decision_age_p95_ms,decision_age_max_ms,display_age_p95_ms,display_age_max_ms,"
         "isp_total_ms,wait_total_ms,prep_total_ms,inference_total_ms,post_total_ms,uart_total_ms,draw_total_ms\r\n");
#endif
  fflush(stdout);

#if PROJECT_OVERLAP_CAPTURE && PROJECT_FRAME_DIAGNOSTICS
  uint32_t capture_start = 0;
  uint8_t need_first_snapshot = 1;
#endif
  while (1)
  {
    const uint32_t loop_start = HAL_GetTick();
#if PROJECT_FRAME_DIAGNOSTICS
    const uint32_t prev_cycle_ms = have_prev ? loop_start - prev_start : 0;
    prev_start = loop_start;
    have_prev = 1;
#endif

    CameraPipeline_IspUpdate();
    const uint32_t wait_start = HAL_GetTick();
    const uint32_t isp_ms = wait_start - loop_start;
#if PROJECT_OVERLAP_CAPTURE && !PROJECT_FRAME_DIAGNOSTICS
    uint32_t capture_seq, capture_done, input_start, ts[2];
    ReadNewFrame(nn_in_len, pitch_nn, &capture_seq, &capture_done, &input_start);
    const uint32_t capture_wait_ms = input_start - wait_start;
#else
#if PROJECT_OVERLAP_CAPTURE
    if (need_first_snapshot)
    {
      capture_start = StartNNSnapshot();
      need_first_snapshot = 0;
    }
#else
    const uint32_t capture_start = StartNNSnapshot();
#endif

    while (cameraFrameReceived == 0)
    {
      if (HAL_GetTick() - capture_start >= REGION_CAPTURE_TIMEOUT_MS &&
          cameraFrameReceived == 0)
        Region_Fault("CAPTURE_TIMEOUT");
    }
    const uint32_t capture_done = cameraFrameTick;
    const uint32_t capture_seq = cameraFrameSeq;
    cameraFrameReceived = 0;
    if (capture_done - capture_start >= REGION_CAPTURE_TIMEOUT_MS)
      Region_Fault("CAPTURE_TIMEOUT");
#if PROJECT_FRAME_DIAGNOSTICS && !PROJECT_OVERLAP_CAPTURE
    /* Preserve the A3 PROFILE boundary at the camera IRQ for its baseline. */
    const uint32_t input_start = capture_done;
    const uint32_t capture_wait_ms = capture_done - wait_start;
#else
    const uint32_t input_start = HAL_GetTick();
    const uint32_t capture_wait_ms = input_start - wait_start;
#endif

    uint32_t ts[2] = { 0 };
#if PROJECT_OVERLAP_CAPTURE || DCMIPP_NN_NEEDS_CROP
    SCB_InvalidateDCache_by_Addr(dcmipp_out_nn, sizeof(dcmipp_out_nn));
#if DCMIPP_NN_NEEDS_CROP
    img_crop(dcmipp_out_nn, nn_in, pitch_nn, STAI_NETWORK_IN_1_WIDTH,
             STAI_NETWORK_IN_1_HEIGHT, STAI_NETWORK_IN_1_CHANNEL);
#else
    memcpy(nn_in, dcmipp_out_nn, nn_in_len);
#endif
#if PROJECT_OVERLAP_CAPTURE
    /* 確定相機暫存區已讀完，先啟動下一張快照。 */
    __DSB();
    capture_start = StartNNSnapshot();
#endif
    SCB_CleanInvalidateDCache_by_Addr(nn_in, nn_in_len);
#endif

#endif
    ts[0] = HAL_GetTick();
    ret = stai_network_run(network_context, STAI_MODE_SYNC);
    if (ret != 0) Region_Fault("NETWORK_ERROR");
    assert(ret == 0);
    ts[1] = HAL_GetTick();

    ret = app_postprocess_run((void **)nn_out, number_output,
                             &pp_output, &pp_params);
    if (ret != 0) Region_Fault("POSTPROCESS_ERROR");
    assert(ret == 0);
    const uint32_t post_end = HAL_GetTick();
    const char *region_event = Region_Update(&pp_output);
    if (!project_region.valid) Region_Fault("POSTPROCESS_DATA");
    const uint32_t region_end = HAL_GetTick();

    /* 與既有 FRAME、DET、END 使用相同的影格編號。 */
    const uint32_t frame_id = uart_frame_seq++;
#if PROJECT_FRAME_DIAGNOSTICS
    UART_SendInferenceResult(&pp_output, ts[1] - ts[0], frame_id);
#endif
    if (region_event)
      printf("EVENT,%lu,%s,%lu\r\n", (unsigned long)frame_id, region_event,
             (unsigned long)project_region.people);
    if (PROJECT_FRAME_DIAGNOSTICS || region_event)
      fflush(stdout);
    const uint32_t uart_end = HAL_GetTick();

    Display_NetworkOutput(&pp_output, ts[1] - ts[0]);
    const uint32_t display_end = HAL_GetTick();

    if (!have_display)
    {
      first_display_end = display_end;
#if PROJECT_OVERLAP_CAPTURE && !PROJECT_FRAME_DIAGNOSTICS
      printf("FIRST_RESULT,objects=%lu,roi_people=%lu,inference_ms=%lu\r\n",
             (unsigned long)pp_output.nb_detect, (unsigned long)project_region.people,
             (unsigned long)(ts[1] - ts[0]));
      fflush(stdout);
#endif
      have_display = 1;
    }

    /* 保留既有模型輸出緩衝區的快取維護。 */
    for (int i = 0; i < number_output; i++)
    {
      void *tmp = nn_out[i];
      SCB_InvalidateDCache_by_Addr(tmp, nn_out_len[i]);
    }
    const uint32_t work_end = HAL_GetTick();

    /* 排除開場畫面影響，且至少將前 30 幀標記為暖機。 */
    if (warmup && work_end - first_display_end >= 5000U && frame_id >= 30U)
      warmup = 0;

#if PROJECT_FRAME_DIAGNOSTICS
    const uint32_t log_start = HAL_GetTick();
    printf("PROFILE,%lu,%lu,%ld,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\r\n",
           (unsigned long)(frame_id),
           (unsigned long)(capture_seq),
           (long)(pp_output.nb_detect),
           (unsigned long)isp_ms,
           (unsigned long)capture_wait_ms,
           (unsigned long)(ts[0] - input_start),
           (unsigned long)(ts[1] - ts[0]),
           (unsigned long)(post_end - ts[1]),
           (unsigned long)(region_end - post_end),
           (unsigned long)(uart_end - region_end),
           (unsigned long)(display_end - uart_end),
           (unsigned long)(work_end - display_end),
           (unsigned long)(post_end - capture_done),
           (unsigned long)(region_end - capture_done),
           (unsigned long)(work_end - loop_start),
           (unsigned long)(prev_cycle_ms),
           (unsigned long)(prev_log_ms),
           (unsigned long)(warmup));
    fflush(stdout);

    /* 本列輸出完成後才能知道耗時，因此留到下一列回報。 */
    prev_log_ms = HAL_GetTick() - log_start;
#else
    if (!warmup)
    {
      const ProjectPerfSample sample = {
        .small_boxes = small_boxes_this_frame,
        .frame = frame_id, .seq = capture_seq, .capture_done = capture_done,
        .decision = region_end, .display = display_end,
        .isp_ms = isp_ms, .wait_ms = capture_wait_ms, .prep_ms = ts[0] - input_start,
        .inference_ms = ts[1] - ts[0], .post_ms = post_end - ts[1],
        .uart_ms = uart_end - region_end, .draw_ms = display_end - uart_end
      };
#if PROJECT_OVERLAP_CAPTURE
      static uint32_t k, preview0, retries0;
      if (k++ == 0) { preview0 = cameraPreviewFrames; retries0 = copyRetries; }
      static struct {
        uint32_t visible, raw, clipped, occupied, exits, wait0, age[PERF_TAIL];
      } regionStats;
      if (k == 1U) regionStats.wait0 = freshWaitMs;
      else {
        regionStats.visible += project_region.visible;
        regionStats.raw += project_region.raw;
        regionStats.clipped += project_region.clipped;
        regionStats.occupied += project_region.occupied;
        regionStats.exits += region_event && strcmp(region_event, "EXIT") == 0;
        ProjectPerf_AddDuration(regionStats.age, input_start - capture_done);
      }
      if (k == PERF_SAMPLES + 1U)
      {
        printf("ROI_WINDOW,%lu,%lu,%lu,%lu,%lu,%lu,%lu\r\n",
               (unsigned long)regionStats.visible, (unsigned long)regionStats.raw,
               (unsigned long)regionStats.clipped, (unsigned long)regionStats.occupied,
               (unsigned long)regionStats.exits, (unsigned long)regionStats.age[0],
               (unsigned long)(freshWaitMs - regionStats.wait0));
        memset(&regionStats, 0, sizeof(regionStats));
        printf("CAMERA_WINDOW,%lu,%lu\r\n", (unsigned long)(cameraPreviewFrames - preview0),
               (unsigned long)(copyRetries - retries0));
        k = 0;
      }
#endif
      ProjectPerf_Record(&sample);
    }
#endif
  }
}


static void Hardware_init(void)
{
  /* Power on ICACHE */
  MEMSYSCTL->MSCR |= MEMSYSCTL_MSCR_ICACTIVE_Msk;

  /* Set back system and CPU clock source to HSI */
  __HAL_RCC_CPUCLK_CONFIG(RCC_CPUCLKSOURCE_HSI);
  __HAL_RCC_SYSCLK_CONFIG(RCC_SYSCLKSOURCE_HSI);

  HAL_Init();

  SCB_EnableICache();

#if defined(USE_DCACHE)
  /* Power on DCACHE */
  MEMSYSCTL->MSCR |= MEMSYSCTL_MSCR_DCACTIVE_Msk;
  SCB_EnableDCache();
#endif

  SystemClock_Config();

  CONSOLE_Config();

  NPURam_enable();

  Fuse_Programming();

  NPUCache_config();

  /*** External RAM and NOR Flash *********************************************/
  BSP_XSPI_RAM_Init(0);
  BSP_XSPI_RAM_EnableMemoryMappedMode(0);

  BSP_XSPI_NOR_Init_t NOR_Init;
  NOR_Init.InterfaceMode = BSP_XSPI_NOR_OPI_MODE;
  NOR_Init.TransferRate = BSP_XSPI_NOR_DTR_TRANSFER;
  BSP_XSPI_NOR_Init(0, &NOR_Init);
  BSP_XSPI_NOR_EnableMemoryMappedMode(0);

  /* Set all required IPs as secure privileged */
  Security_Config();

  IAC_Config();
  set_clk_sleep_mode();

}

static void NeuralNetwork_init(uint32_t *nn_in_length, stai_ptr *nn_out, stai_size *number_output, int32_t nn_out_len[])
{
  stai_network_info info;
  int ret;

  /* initialize runtime */
  ret = stai_runtime_init();
  assert(ret == STAI_SUCCESS);
  /* init model instance */
  ret = stai_network_init(network_context);
  assert(ret == STAI_SUCCESS);

  ret = stai_network_get_info(network_context, &info);
  assert(ret == STAI_SUCCESS);
  assert(info.n_inputs == 1);
  *number_output = STAI_NETWORK_OUT_NUM;

  /* Get the input buffer size & address */
  *nn_in_length = info.inputs[0].size_bytes;
  ret = stai_network_get_inputs(network_context, &nn_in, (stai_size *)&info.n_inputs);
  assert(ret == STAI_SUCCESS);

  /* Get the output buffers size & address */
  ret = stai_network_get_outputs(network_context, nn_out, number_output);
  assert(ret == STAI_SUCCESS);
  for (int i = 0; i < *number_output; i++)
  {
    nn_out_len[i] = info.outputs[i].size_bytes;
  }
}

static void NPURam_enable(void)
{
  __HAL_RCC_NPU_CLK_ENABLE();
  __HAL_RCC_NPU_FORCE_RESET();
  __HAL_RCC_NPU_RELEASE_RESET();

  /* Enable NPU RAMs (4x448KB) */
  __HAL_RCC_AXISRAM3_MEM_CLK_ENABLE();
  __HAL_RCC_AXISRAM4_MEM_CLK_ENABLE();
  __HAL_RCC_AXISRAM5_MEM_CLK_ENABLE();
  __HAL_RCC_AXISRAM6_MEM_CLK_ENABLE();
  __HAL_RCC_RAMCFG_CLK_ENABLE();
  RAMCFG_HandleTypeDef hramcfg = {0};
  hramcfg.Instance =  RAMCFG_SRAM3_AXI;
  HAL_RAMCFG_EnableAXISRAM(&hramcfg);
  hramcfg.Instance =  RAMCFG_SRAM4_AXI;
  HAL_RAMCFG_EnableAXISRAM(&hramcfg);
  hramcfg.Instance =  RAMCFG_SRAM5_AXI;
  HAL_RAMCFG_EnableAXISRAM(&hramcfg);
  hramcfg.Instance =  RAMCFG_SRAM6_AXI;
  HAL_RAMCFG_EnableAXISRAM(&hramcfg);
}

static void set_clk_sleep_mode(void)
{
  /*** Enable sleep mode support during NPU inference *************************/
  /* Configure peripheral clocks to remain active during sleep mode */
  /* Keep all IP's enabled during WFE so they can wake up CPU. Fine tune
   * this if you want to save maximum power
   */
  __HAL_RCC_XSPI1_CLK_SLEEP_ENABLE();    /* For display frame buffer */
  __HAL_RCC_XSPI2_CLK_SLEEP_ENABLE();    /* For NN weights */
  __HAL_RCC_NPU_CLK_SLEEP_ENABLE();      /* For NN inference */
  __HAL_RCC_CACHEAXI_CLK_SLEEP_ENABLE(); /* For NN inference */
  __HAL_RCC_LTDC_CLK_SLEEP_ENABLE();     /* For display */
  __HAL_RCC_DMA2D_CLK_SLEEP_ENABLE();    /* For display */
  __HAL_RCC_DCMIPP_CLK_SLEEP_ENABLE();   /* For camera configuration retention */
  __HAL_RCC_CSI_CLK_SLEEP_ENABLE();      /* For camera configuration retention */

  __HAL_RCC_FLEXRAM_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM1_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM2_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM3_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM4_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM5_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM6_MEM_CLK_SLEEP_ENABLE();
  __HAL_RCC_AXISRAM6_MEM_CLK_SLEEP_ENABLE();

}

static void NPUCache_config(void)
{
  npu_cache_enable();
}

static void Security_Config(void)
{
  __HAL_RCC_RIFSC_CLK_ENABLE();
  RIMC_MasterConfig_t RIMC_master = {0};
  RIMC_master.MasterCID = RIF_CID_1;
  RIMC_master.SecPriv = RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV;
  HAL_RIF_RIMC_ConfigMasterAttributes(RIF_MASTER_INDEX_NPU, &RIMC_master);
  HAL_RIF_RIMC_ConfigMasterAttributes(RIF_MASTER_INDEX_DMA2D, &RIMC_master);
  HAL_RIF_RIMC_ConfigMasterAttributes(RIF_MASTER_INDEX_DCMIPP, &RIMC_master);
  HAL_RIF_RIMC_ConfigMasterAttributes(RIF_MASTER_INDEX_LTDC1 , &RIMC_master);
  HAL_RIF_RIMC_ConfigMasterAttributes(RIF_MASTER_INDEX_LTDC2 , &RIMC_master);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_NPU , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_DMA2D , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_CSI    , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_DCMIPP , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_LTDC   , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_LTDCL1 , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
  HAL_RIF_RISC_SetSlaveSecureAttributes(RIF_RISC_PERIPH_INDEX_LTDCL2 , RIF_ATTRIBUTE_SEC | RIF_ATTRIBUTE_PRIV);
}

static void IAC_Config(void)
{
/* Configure IAC to trap illegal access events */
  __HAL_RCC_IAC_CLK_ENABLE();
  __HAL_RCC_IAC_FORCE_RESET();
  __HAL_RCC_IAC_RELEASE_RESET();
}

void IAC_IRQHandler(void)
{
  while (1)
  {
  }
}

/**
* @brief Display Neural Network output classification results as well as other performances informations
*
* @param p_postprocess pointer to postprocessing output
* @param inference_ms inference time in ms
*/

/*
 * PROJECT_UART_INFERENCE_RESULT
 *
 * UART protocol:
 *
 * FRAME,<frame_id>,<inference_ms>,<detection_count>
 * DET,<index>,<class_id>,<conf_x1000>,<xc_x10000>,<yc_x10000>,
 *     <w_x10000>,<h_x10000>,<mask_pixels>
 * END,<frame_id>
 *
 * Floating-point values are converted to fixed-point integers so that
 * printf("%f") is not required.
 */
#if PROJECT_FRAME_DIAGNOSTICS
static void UART_SendInferenceResult(iseg_pp_out_t *p_postprocess,
                                     uint32_t inference_ms, uint32_t frame_id)
{
  iseg_pp_outBuffer_t *rois = p_postprocess->pOutBuff;
  int32_t nb_detect = p_postprocess->nb_detect;

  printf("FRAME,%lu,%lu,%ld\r\n",
         (unsigned long)frame_id,
         (unsigned long)inference_ms,
         (long)nb_detect);

  for (int32_t i = 0; i < nb_detect; i++)
  {
    uint32_t conf_milli =
        (uint32_t)(rois[i].conf * 1000.0f + 0.5f);

    uint32_t xc_1e4 =
        (uint32_t)(rois[i].x_center * 10000.0f + 0.5f);

    uint32_t yc_1e4 =
        (uint32_t)(rois[i].y_center * 10000.0f + 0.5f);

    uint32_t w_1e4 =
        (uint32_t)(rois[i].width * 10000.0f + 0.5f);

    uint32_t h_1e4 =
        (uint32_t)(rois[i].height * 10000.0f + 0.5f);

    uint32_t mask_pixels = 0;

    for (uint32_t p = 0;
         p < (AI_YOLOV8_SEG_PP_MASK_SIZE *
              AI_YOLOV8_SEG_PP_MASK_SIZE);
         p++)
    {
      if (rois[i].pMask[p] != 0)
      {
        mask_pixels++;
      }
    }

    printf("DET,%ld,%ld,%lu,%lu,%lu,%lu,%lu,%lu\r\n",
           (long)i,
           (long)rois[i].class_index,
           (unsigned long)conf_milli,
           (unsigned long)xc_1e4,
           (unsigned long)yc_1e4,
           (unsigned long)w_1e4,
           (unsigned long)h_1e4,
           (unsigned long)mask_pixels);
  }

  printf("END,%lu\r\n",
         (unsigned long)frame_id);
}
#endif


#if PROJECT_OVERLAP_CAPTURE
#include "project_overlay_damage.h"
#endif

static void Display_NetworkOutput(iseg_pp_out_t *p_postprocess, uint32_t inference_ms)
{
  uint8_t score_ok[AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT];
  if (!p_postprocess || (uint32_t)p_postprocess->nb_detect > AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT ||
      (p_postprocess->nb_detect && !p_postprocess->pOutBuff)) return;
  for (int i = 0; i < p_postprocess->nb_detect; ++i)
    score_ok[i] = ProjectKeepBox(&p_postprocess->pOutBuff[i], AI_YOLOV8_SEG_PP_CONF_THRESHOLD);

  iseg_pp_outBuffer_t *rois = p_postprocess->pOutBuff;
  uint32_t nb_rois = p_postprocess->nb_detect;
  uint32_t x0[AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT];
  uint32_t y0[AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT];
  uint32_t width[AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT];
  uint32_t height[AI_YOLOV8_SEG_PP_MAX_BOXES_LIMIT];
  int ret;

#if PROJECT_OVERLAP_CAPTURE
  /* VBR clears in hardware when the previous swap is visible. */
  uint32_t start = HAL_GetTick();
  while (LTDC_LAYER(&hlcd_ltdc, LTDC_LAYER_2)->RCR & LTDC_LxRCR_VBR) {
    if (HAL_GetTick() - start >= 100U) {
      printf("ERROR,%lu,LTDC_RELOAD_TIMEOUT\r\n", (unsigned long)uart_frame_seq);
      fflush(stdout);
      for (;;) __WFI();
    }
  }
#endif
  ret = HAL_LTDC_SetAddress_NoReload(&hlcd_ltdc, (uint32_t) lcd_fg_buffer[lcd_fg_buffer_rd_idx], LTDC_LAYER_2);
  assert(ret == HAL_OK);

  /* Draw post processing result */
#if PROJECT_OVERLAP_CAPTURE
  Overlay_Begin();
#else
  UTIL_LCD_FillRect(lcd_fg_area.X0, lcd_fg_area.Y0, lcd_fg_area.XSize, lcd_fg_area.YSize, 0x00000000); /* Clear previous boxes */
#endif
  for (int32_t i = 0; i < nb_rois; i++)
  {
    VisibleBox v;
    if (rois[i].class_index < 0 || rois[i].class_index >= AI_YOLOV8_SEG_PP_NB_CLASSES ||
        !VisibleBounds(&rois[i], &v)) {
      x0[i] = y0[i] = width[i] = height[i] = 0;
      continue;
    }
    uint32_t left = (uint32_t)(v.left * lcd_bg_area.XSize);
    uint32_t top = (uint32_t)(v.top * lcd_bg_area.YSize);
    x0[i] = lcd_bg_area.X0 + left;
    y0[i] = lcd_bg_area.Y0 + top;
    width[i] = (uint32_t)ceilf(v.right * lcd_bg_area.XSize) - left;
    height[i] = (uint32_t)ceilf(v.bottom * lcd_bg_area.YSize) - top;
    /* Display mask bounded by the corresponding box */
#if PROJECT_OVERLAP_CAPTURE
    if (!(score_ok[i])) continue;
    const uint32_t mask_size = AI_YOLOV8_SEG_PP_MASK_SIZE;
    const uint32_t image_w = lcd_bg_area.XSize, image_h = lcd_bg_area.YSize;
    const uint32_t color = colors[rois[i].class_index % NUMBER_COLORS] & 0x40ffffff;
    for (uint32_t y = 0; y < mask_size; ++y)
    {
      const uint32_t top = lcd_bg_area.Y0 + y * image_h / mask_size;
      if (top >= y0[i] + height[i]) break;
      if (lcd_bg_area.Y0 + (y + 1) * image_h / mask_size < y0[i]) continue;
      const uint8_t *row = rois[i].pMask + y * mask_size;
      for (uint32_t x = 0; x < mask_size; ++x)
      {
        const uint32_t left = lcd_bg_area.X0 + x * image_w / mask_size;
        if (left >= x0[i] + width[i]) break;
        if (!row[x] || lcd_bg_area.X0 + (x + 1) * image_w / mask_size < x0[i]) continue;
        /* 相鄰格的填色範圍相接或重疊，保留原本最後一格的右邊界。 */
        while (x + 1 < mask_size && row[x + 1] &&
               lcd_bg_area.X0 + (x + 1) * image_w / mask_size < x0[i] + width[i])
          ++x;
        const uint32_t last = lcd_bg_area.X0 + x * image_w / mask_size;
        UTIL_LCD_FillRect(left, top, last - left + image_w / mask_size + 1,
                          image_h / mask_size + 1, color);
      }
    }
#else
    for (int x = 0; x < AI_YOLOV8_SEG_PP_MASK_SIZE; x++)
      for (int y = 0; y < AI_YOLOV8_SEG_PP_MASK_SIZE; y++)
        if ((rois[i].pMask[y * AI_YOLOV8_SEG_PP_MASK_SIZE + x]) && (score_ok[i]) &&
            (lcd_bg_area.X0 + x * lcd_bg_area.XSize / AI_YOLOV8_SEG_PP_MASK_SIZE < x0[i] + width[i]) &&
            (lcd_bg_area.Y0 + y * lcd_bg_area.YSize / AI_YOLOV8_SEG_PP_MASK_SIZE < y0[i] + height[i]) &&
            (x0[i] < lcd_bg_area.X0 + (x + 1) * lcd_bg_area.XSize / AI_YOLOV8_SEG_PP_MASK_SIZE + 1) &&
            (y0[i] < lcd_bg_area.Y0 + (y + 1) * lcd_bg_area.YSize / AI_YOLOV8_SEG_PP_MASK_SIZE + 1))
          UTIL_LCD_FillRect((uint32_t) lcd_bg_area.X0 + x * lcd_bg_area.XSize / AI_YOLOV8_SEG_PP_MASK_SIZE,
                            (uint32_t) lcd_bg_area.Y0 + y * lcd_bg_area.YSize / AI_YOLOV8_SEG_PP_MASK_SIZE,
                            (uint32_t) lcd_bg_area.XSize / AI_YOLOV8_SEG_PP_MASK_SIZE + 1,
                            (uint32_t) lcd_bg_area.YSize / AI_YOLOV8_SEG_PP_MASK_SIZE + 1,
                            colors[rois[i].class_index % NUMBER_COLORS] & 0x40ffffff);
#endif
  }
  for (int32_t i = 0; i < nb_rois; i++)
   if (width[i] && height[i] && score_ok[i])
   {
     /* Display boxes */
      UTIL_LCD_DrawRect(x0[i], y0[i], width[i], height[i], colors[rois[i].class_index % NUMBER_COLORS]);
      UTIL_LCDEx_PrintfAt(x0[i], y0[i], LEFT_MODE, classes_table[rois[i].class_index]);
    }

  UTIL_LCD_SetBackColor(0x40000000);
  UTIL_LCDEx_PrintfAt(0, LINE(2), CENTER_MODE, "Objects %u", nb_rois);
  UTIL_LCDEx_PrintfAt(0, LINE(20), CENTER_MODE, "Inference: %ums", inference_ms);
  UTIL_LCD_SetBackColor(0);

  Display_WelcomeScreen();
  Region_Draw();

#if PROJECT_OVERLAP_CAPTURE
  Overlay_Finish();
#else
  SCB_CleanDCache_by_Addr(lcd_fg_buffer[lcd_fg_buffer_rd_idx], LCD_FG_FRAMEBUFFER_SIZE);
#endif
  ret = HAL_LTDC_ReloadLayer(&hlcd_ltdc, LTDC_RELOAD_VERTICAL_BLANKING, LTDC_LAYER_2);
  assert(ret == HAL_OK);
  lcd_fg_buffer_rd_idx = 1 - lcd_fg_buffer_rd_idx;
}

static void LCD_init(void)
{
  BSP_LCD_Init(0, LCD_ORIENTATION_LANDSCAPE);

  /* Preview layer Init */
  LayerConfig.X0          = lcd_bg_area.X0;
  LayerConfig.Y0          = lcd_bg_area.Y0;
  LayerConfig.X1          = lcd_bg_area.X0 + lcd_bg_area.XSize;
  LayerConfig.Y1          = lcd_bg_area.Y0 + lcd_bg_area.YSize;
  LayerConfig.PixelFormat = LCD_PIXEL_FORMAT_RGB565;
  LayerConfig.Address     = (uint32_t) lcd_bg_buffer;

  BSP_LCD_ConfigLayer(0, LTDC_LAYER_1, &LayerConfig);

  LayerConfig.X0 = lcd_fg_area.X0;
  LayerConfig.Y0 = lcd_fg_area.Y0;
  LayerConfig.X1 = lcd_fg_area.X0 + lcd_fg_area.XSize;
  LayerConfig.Y1 = lcd_fg_area.Y0 + lcd_fg_area.YSize;
  LayerConfig.PixelFormat = LCD_PIXEL_FORMAT_ARGB4444;
  LayerConfig.Address = (uint32_t) lcd_fg_buffer; /* External XSPI1 PSRAM */

  BSP_LCD_ConfigLayer(0, LTDC_LAYER_2, &LayerConfig);
#if PROJECT_OVERLAP_CAPTURE
  Overlay_Install();
  UTIL_LCD_SetLayer(LTDC_LAYER_2);
  if (SCB->CCR & SCB_CCR_DC_Msk)
    SCB_InvalidateDCache_by_Addr(lcd_fg_buffer[0], LCD_FG_FRAMEBUFFER_SIZE);
  BSP_LCD_FillRect(0, 0, 0, LCD_FG_WIDTH, LCD_FG_HEIGHT, 0);
  lcd_fg_buffer_rd_idx = 1; /* Buffer 0 is already being scanned. */
#else
  UTIL_LCD_SetFuncDriver(&LCD_Driver);
  UTIL_LCD_SetLayer(LTDC_LAYER_2);
  UTIL_LCD_Clear(0x00000000);
#endif
  UTIL_LCD_SetFont(&Font20);
  UTIL_LCD_SetTextColor(UTIL_LCD_COLOR_WHITE);
}

/**
 * @brief Displays a Welcome screen
 */
static void Display_WelcomeScreen(void)
{
  static uint32_t t0 = 0;
  if (t0 == 0)
    t0 = HAL_GetTick();

  if (HAL_GetTick() - t0 < 4000)
  {
    /* Draw logo */
    UTIL_LCD_FillRGBRect(300, 100, (uint8_t *) stlogo, 200, 107);

    /* Display welcome message */
    UTIL_LCD_SetBackColor(0x40000000);
    UTIL_LCDEx_PrintfAt(0, LINE(16), CENTER_MODE, "Instance Segmentation");
    UTIL_LCDEx_PrintfAt(0, LINE(17), CENTER_MODE, WELCOME_MSG_1);
    UTIL_LCDEx_PrintfAt(0, LINE(18), CENTER_MODE, WELCOME_MSG_2);
    UTIL_LCD_SetBackColor(0);
  }
}

/**
  * @brief  DCMIPP Clock Config for DCMIPP.
  * @param  hdcmipp  DCMIPP Handle
  *         Being __weak it can be overwritten by the application
  * @retval HAL_status
  */
HAL_StatusTypeDef MX_DCMIPP_ClockConfig(DCMIPP_HandleTypeDef *hdcmipp)
{
  RCC_PeriphCLKInitTypeDef RCC_PeriphCLKInitStruct = {0};
  HAL_StatusTypeDef ret = HAL_OK;

  RCC_PeriphCLKInitStruct.PeriphClockSelection = RCC_PERIPHCLK_DCMIPP;
  RCC_PeriphCLKInitStruct.DcmippClockSelection = RCC_DCMIPPCLKSOURCE_IC17;
  RCC_PeriphCLKInitStruct.ICSelection[RCC_IC17].ClockSelection = RCC_ICCLKSOURCE_PLL2;
  RCC_PeriphCLKInitStruct.ICSelection[RCC_IC17].ClockDivider = 3;
  ret = HAL_RCCEx_PeriphCLKConfig(&RCC_PeriphCLKInitStruct);
  if (ret)
  {
    return ret;
  }

  RCC_PeriphCLKInitStruct.PeriphClockSelection = RCC_PERIPHCLK_CSI;
  RCC_PeriphCLKInitStruct.ICSelection[RCC_IC18].ClockSelection = RCC_ICCLKSOURCE_PLL1;
  RCC_PeriphCLKInitStruct.ICSelection[RCC_IC18].ClockDivider = 40;
  ret = HAL_RCCEx_PeriphCLKConfig(&RCC_PeriphCLKInitStruct);
  if (ret)
  {
    return ret;
  }

  return ret;
}

static void SystemClock_Config(void)
{
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_PeriphCLKInitTypeDef RCC_PeriphCLKInitStruct = {0};

  /* Ensure VDDCORE=0.9V before increasing the system frequency */
  BSP_SMPS_Init(SMPS_VOLTAGE_OVERDRIVE);

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_NONE;

  /* PLL1 = 64 x 25 / 2 = 800MHz */
  RCC_OscInitStruct.PLL1.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL1.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL1.PLLM = 2;
  RCC_OscInitStruct.PLL1.PLLN = 25;
  RCC_OscInitStruct.PLL1.PLLFractional = 0;
  RCC_OscInitStruct.PLL1.PLLP1 = 1;
  RCC_OscInitStruct.PLL1.PLLP2 = 1;

  /* PLL2 = 64 x 125 / 8 = 1000MHz */
  RCC_OscInitStruct.PLL2.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL2.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL2.PLLM = 8;
  RCC_OscInitStruct.PLL2.PLLFractional = 0;
  RCC_OscInitStruct.PLL2.PLLN = 125;
  RCC_OscInitStruct.PLL2.PLLP1 = 1;
  RCC_OscInitStruct.PLL2.PLLP2 = 1;

  /* PLL3 = (64 x 225 / 8) / (1 * 2) = 900MHz */
  RCC_OscInitStruct.PLL3.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL3.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL3.PLLM = 8;
  RCC_OscInitStruct.PLL3.PLLN = 225;
  RCC_OscInitStruct.PLL3.PLLFractional = 0;
  RCC_OscInitStruct.PLL3.PLLP1 = 1;
  RCC_OscInitStruct.PLL3.PLLP2 = 2;

  /* PLL4 = (64 x 225 / 8) / (6 * 6) = 50 MHz */
  RCC_OscInitStruct.PLL4.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL4.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL4.PLLM = 8;
  RCC_OscInitStruct.PLL4.PLLFractional = 0;
  RCC_OscInitStruct.PLL4.PLLN = 225;
  RCC_OscInitStruct.PLL4.PLLP1 = 6;
  RCC_OscInitStruct.PLL4.PLLP2 = 6;

  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    while(1);
  }

  RCC_ClkInitStruct.ClockType = (RCC_CLOCKTYPE_CPUCLK | RCC_CLOCKTYPE_SYSCLK |
                                 RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 |
                                 RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK4 |
                                 RCC_CLOCKTYPE_PCLK5);

  /* CPU CLock (sysa_ck) = ic1_ck = PLL1 output/ic1_divider = 800 MHz */
  RCC_ClkInitStruct.CPUCLKSource = RCC_CPUCLKSOURCE_IC1;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_IC2_IC6_IC11;
  RCC_ClkInitStruct.IC1Selection.ClockSelection = RCC_ICCLKSOURCE_PLL1;
  RCC_ClkInitStruct.IC1Selection.ClockDivider = 1;

  /* AXI Clock (sysb_ck) = ic2_ck = PLL1 output/ic2_divider = 400 MHz */
  RCC_ClkInitStruct.IC2Selection.ClockSelection = RCC_ICCLKSOURCE_PLL1;
  RCC_ClkInitStruct.IC2Selection.ClockDivider = 2;

  /* NPU Clock (sysc_ck) = ic6_ck = PLL2 output/ic6_divider = 1000 MHz */
  RCC_ClkInitStruct.IC6Selection.ClockSelection = RCC_ICCLKSOURCE_PLL2;
  RCC_ClkInitStruct.IC6Selection.ClockDivider = 1;

  /* AXISRAM3/4/5/6 Clock (sysd_ck) = ic11_ck = PLL3 output/ic11_divider = 900 MHz */
  RCC_ClkInitStruct.IC11Selection.ClockSelection = RCC_ICCLKSOURCE_PLL3;
  RCC_ClkInitStruct.IC11Selection.ClockDivider = 1;

  /* HCLK = sysb_ck / HCLK divider = 200 MHz */
  RCC_ClkInitStruct.AHBCLKDivider = RCC_HCLK_DIV2;

  /* PCLKx = HCLK / PCLKx divider = 200 MHz */
  RCC_ClkInitStruct.APB1CLKDivider = RCC_APB1_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_APB2_DIV1;
  RCC_ClkInitStruct.APB4CLKDivider = RCC_APB4_DIV1;
  RCC_ClkInitStruct.APB5CLKDivider = RCC_APB5_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct) != HAL_OK)
  {
    while(1);
  }

  RCC_PeriphCLKInitStruct.PeriphClockSelection = 0;

  /* XSPI1 kernel clock (ck_ker_xspi1) = HCLK = 200MHz */
  RCC_PeriphCLKInitStruct.PeriphClockSelection |= RCC_PERIPHCLK_XSPI1;
  RCC_PeriphCLKInitStruct.Xspi1ClockSelection = RCC_XSPI1CLKSOURCE_HCLK;

  /* XSPI2 kernel clock (ck_ker_xspi1) = HCLK =  200MHz */
  RCC_PeriphCLKInitStruct.PeriphClockSelection |= RCC_PERIPHCLK_XSPI2;
  RCC_PeriphCLKInitStruct.Xspi2ClockSelection = RCC_XSPI2CLKSOURCE_HCLK;

  if (HAL_RCCEx_PeriphCLKConfig(&RCC_PeriphCLKInitStruct) != HAL_OK)
  {
    while (1);
  }
}

static void CONSOLE_Config()
{
  GPIO_InitTypeDef gpio_init;

  __HAL_RCC_USART1_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();

 /* DISCO & NUCLEO USART1 (PE5/PE6) */
  gpio_init.Mode      = GPIO_MODE_AF_PP;
  gpio_init.Pull      = GPIO_PULLUP;
  gpio_init.Speed     = GPIO_SPEED_FREQ_HIGH;
  gpio_init.Pin       = GPIO_PIN_5 | GPIO_PIN_6;
  gpio_init.Alternate = GPIO_AF7_USART1;
  HAL_GPIO_Init(GPIOE, &gpio_init);

  huart1.Instance          = USART1;
  huart1.Init.BaudRate     = 115200;
  huart1.Init.Mode         = UART_MODE_TX_RX;
  huart1.Init.Parity       = UART_PARITY_NONE;
  huart1.Init.WordLength   = UART_WORDLENGTH_8B;
  huart1.Init.StopBits     = UART_STOPBITS_1;
  huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_8;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    while (1);
  }
}

int _write(int file, char *ptr, int len)
{
  HAL_StatusTypeDef status;

  if ((file != STDOUT_FILENO) && (file != STDERR_FILENO)) {
      errno = EBADF;
      return -1;
  }

  status = HAL_UART_Transmit(&huart1, (uint8_t*)ptr, len, ~0);

  return (status == HAL_OK ? len : 0);
}

void npu_cache_enable_clocks_and_reset(void)
{
  __HAL_RCC_CACHEAXIRAM_MEM_CLK_ENABLE();
  __HAL_RCC_CACHEAXI_CLK_ENABLE();
  __HAL_RCC_CACHEAXI_FORCE_RESET();
  __HAL_RCC_CACHEAXI_RELEASE_RESET();
}

void npu_cache_disable_clocks_and_reset(void)
{
  __HAL_RCC_CACHEAXIRAM_MEM_CLK_DISABLE();
  __HAL_RCC_CACHEAXI_CLK_DISABLE();
  __HAL_RCC_CACHEAXI_FORCE_RESET();
}

#ifdef  USE_FULL_ASSERT

/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t* file, uint32_t line)
{
  UNUSED(file);
  UNUSED(line);
  __BKPT(0);
  while (1)
  {
  }
}

#endif
