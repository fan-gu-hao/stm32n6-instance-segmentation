/* Host test: compile with -I firmware/Application/STM32N6570-DK/Inc. */
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned int reports;
static char line[400];

static int record_printf(const char *format, ...)
{
  va_list args;
  va_start(args, format);
  int length = vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  assert(length > 0 && (size_t)length < sizeof(line));
  ++reports;
  return length;
}

#define printf record_printf
#include "project_perf_window.h"
#undef printf

static int compare_ms(const void *left, const void *right)
{
  uint32_t a = *(const uint32_t *)left, b = *(const uint32_t *)right;
  return a > b ? 1 : a < b ? -1 : 0;
}

int main(void)
{
  uint32_t ordered[PERF_SAMPLES], tail[PERF_TAIL] = {0};
  uint32_t state = 21;
  for (unsigned int i = 0; i < PERF_SAMPLES; ++i)
  {
    state = state * 1664525U + 1013904223U;
    ordered[i] = state >> (i % 7U);
    ProjectPerf_AddDuration(tail, ordered[i]);
  }
  qsort(ordered, PERF_SAMPLES, sizeof(*ordered), compare_ms);
  assert(memcmp(tail, ordered + PERF_P95_RANK - 1, sizeof(tail)) == 0);

  uint32_t display = UINT32_MAX - 10U;
  ProjectPerfSample sample = { .frame = 5, .seq = 6, .display = display,
    .isp_ms = 1, .wait_ms = 2, .prep_ms = 3, .inference_ms = 49,
    .post_ms = 5, .uart_ms = 0, .draw_ms = 3 };
  ProjectPerf_Record(&sample);
  for (unsigned int i = 0; i < PERF_SAMPLES; ++i)
  {
    display += i < 950 ? 67U : 300U;
    sample.frame++;
    sample.seq++;
    sample.display = display;
    sample.capture_done = display - 70U;
    sample.decision = display - 10U;
    ProjectPerf_Record(&sample);
    assert(reports == (i == PERF_SAMPLES - 1 ? 1U : 0U));
  }
  assert(strcmp(line, "PERF,6,1005,7,1006,1000,78650,67,60,60,70,70,"
                      "1000,2000,3000,49000,5000,0,3000\r\n") == 0);

  /* Exclude the summary write/re-seeding delay from the next timed window. */
  sample.display += 3000U;
  ProjectPerf_Record(&sample);
  for (unsigned int i = 0; i < PERF_SAMPLES; ++i)
  {
    sample.frame++;
    sample.seq++;
    sample.display += 255U;
    sample.capture_done = sample.display - 300U;
    sample.decision = sample.display - 25U;
    ProjectPerf_Record(&sample);
  }
  assert(reports == 2);
  assert(strcmp(line, "PERF,1006,2005,1007,2006,1000,255000,255,275,275,300,300,"
                      "1000,2000,3000,49000,5000,0,3000\r\n") == 0);
  return 0;
}
