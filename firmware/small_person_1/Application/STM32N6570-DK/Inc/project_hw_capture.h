#if PROJECT_OVERLAP_CAPTURE && !PROJECT_FRAME_DIAGNOSTICS
extern volatile uint32_t cameraPreviewFrames;
static uint32_t copyRetries;
static uint8_t secondSlot[sizeof(dcmipp_out_nn)]
    __attribute__((section(".psram_bss"), aligned(32)));

enum CaptureMode { FIRST_SHOT, HW_DOUBLE, SAFE_SHOTS };
static enum CaptureMode captureMode;
static uint32_t usedSeq, freshCredit, freshWaitMs;

static void RestoreShots(DCMIPP_HandleTypeDef *dc, const char *reason)
{
  printf("CAMERA_FALLBACK,%s,preview=%lu,nn=%lu,last_addr=%08lx,hal=%08lx\r\n",
         reason, (unsigned long)cameraPreviewFrames, (unsigned long)cameraFrameSeq,
         (unsigned long)dc->Instance->P2STM0AR, (unsigned long)dc->ErrorCode);
  fflush(stdout);
  if (HAL_DCMIPP_CSI_PIPE_Stop(dc, DCMIPP_PIPE2, DCMIPP_VIRTUAL_CHANNEL0) != HAL_OK)
    Region_Fault("CAMERA_STOP");
  __HAL_DCMIPP_CLEAR_FLAG(dc, DCMIPP_FLAG_PIPE2_FRAME | DCMIPP_FLAG_PIPE2_OVR);
  usedSeq = cameraFrameSeq;
  captureMode = SAFE_SHOTS;
  StartNNSnapshot();
}

static void ReadNewFrame(uint32_t length, uint32_t pitch, uint32_t *seq,
                         uint32_t *done, uint32_t *copyStart)
{
  DCMIPP_HandleTypeDef *dc = CMW_CAMERA_GetDCMIPPHandle();
  const uint32_t faults = HAL_DCMIPP_ERROR_PIPE2_OVR | HAL_DCMIPP_ERROR_AXI_TRANSFER;
  const uint32_t pending = DCMIPP_FLAG_PIPE2_FRAME | DCMIPP_FLAG_PIPE2_OVR | DCMIPP_FLAG_AXI_TRANSFER_ERROR;
  uint32_t budget = freshCredit + 2U;
  if (budget > 10U) budget = 10U;
  int tried = 0;
  uint32_t since = HAL_GetTick();
  if (captureMode == FIRST_SHOT) StartNNSnapshot();
  for (;;)
  {
    int stream = captureMode == HW_DOUBLE;
    int failed = (dc->ErrorCode & faults) != 0;
    if ((stream && failed) || HAL_GetTick() - since >= REGION_CAPTURE_TIMEOUT_MS)
    {
      if (!stream) Region_Fault("SNAPSHOT_TIMEOUT");
      RestoreShots(dc, failed ? "DCMIPP_ERROR" : "NO_FRESH_FRAME");
      since = HAL_GetTick();
      continue;
    }

    uint32_t n = cameraFrameSeq;
    if (n == usedSeq) continue;
    uint32_t tick = cameraFrameTick;
    uint8_t *src = stream ? (uint8_t *)(uintptr_t)dc->Instance->P2STM0AR : dcmipp_out_nn;
    if (src != dcmipp_out_nn && src != secondSlot) continue;
    if (stream && (!(dc->Instance->P2CPPCR & DCMIPP_P2CPPCR_DBM) ||
                   __HAL_DCMIPP_GET_FLAG(dc, pending) || cameraFrameSeq != n)) continue;

    uint32_t now = HAL_GetTick();
    if (stream && !tried && now - tick >= 33U - budget) {
      tried = 1;
      while (cameraFrameSeq == n && !(dc->ErrorCode & faults) &&
             HAL_GetTick() - now < budget) {}
      uint32_t spent = HAL_GetTick() - now;
      freshWaitMs += spent;
      budget -= spent < budget ? spent : budget;
      continue;
    }
    freshCredit = budget;
    *copyStart = now;
    SCB_InvalidateDCache_by_Addr(src, sizeof(dcmipp_out_nn));
#if DCMIPP_NN_NEEDS_CROP
    img_crop(src, nn_in, pitch, STAI_NETWORK_IN_1_WIDTH,
             STAI_NETWORK_IN_1_HEIGHT, STAI_NETWORK_IN_1_CHANNEL);
#else
    (void)pitch;
    memcpy(nn_in, src, length);
#endif
    __DSB();
    if (stream && (dc->Instance->P2STM0AR != (uintptr_t)src ||
        __HAL_DCMIPP_GET_FLAG(dc, pending) || cameraFrameSeq != n ||
        (dc->ErrorCode & faults)))
    {
      ++copyRetries;
      continue;
    }
    *seq = usedSeq = n;
    *done = tick;
    break;
  }

  if (captureMode == FIRST_SHOT)
  {
    SCB_InvalidateDCache_by_Addr(secondSlot, sizeof(secondSlot));
    if (HAL_DCMIPP_PIPE_SetCaptureMode(dc, DCMIPP_PIPE2, DCMIPP_MODE_CONTINUOUS) == HAL_OK &&
        CMW_CAMERA_DoubleBufferStart(DCMIPP_PIPE2, dcmipp_out_nn, secondSlot,
                                     CMW_MODE_CONTINUOUS) == CMW_ERROR_NONE)
    {
      captureMode = HW_DOUBLE;
      puts("CAMERA_MODE,hw_double");
    }
    else RestoreShots(dc, "START");
  }
  else if (captureMode == SAFE_SHOTS) StartNNSnapshot();
  SCB_CleanInvalidateDCache_by_Addr(nn_in, length);
}
#endif
