#ifndef PROJECT_PERF_WINDOW_H
#define PROJECT_PERF_WINDOW_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
  PERF_SAMPLES = 1000,
  PERF_P95_RANK = (95 * PERF_SAMPLES + 99) / 100,
  PERF_TAIL = PERF_SAMPLES - PERF_P95_RANK + 1
};

typedef struct
{
  uint32_t frame, seq, capture_done, decision, display;
  uint32_t isp_ms, wait_ms, prep_ms, inference_ms, post_ms, uart_ms, draw_ms;
  uint32_t small_boxes;
} ProjectPerfSample;

/* Keep the longest 51 durations in ascending order. After 1000 samples the
   smallest of these is the exact nearest-rank P95, including stalls >255 ms. */
static void ProjectPerf_AddDuration(uint32_t tail[PERF_TAIL], uint32_t ms)
{
  if (ms <= tail[0]) return;
  unsigned int i = 0;
  while (i + 1 < PERF_TAIL && tail[i + 1] < ms)
  {
    tail[i] = tail[i + 1];
    ++i;
  }
  tail[i] = ms;
}

static void ProjectPerf_Record(const ProjectPerfSample *s)
{
  static struct
  {
    unsigned int seeded, count;
    uint32_t prev_display, start_display, first_frame, first_seq;
    uint32_t isp_ms, wait_ms, prep_ms, inference_ms, post_ms, uart_ms, draw_ms;
    uint32_t max_decision_age, max_display_age;
    uint32_t updates[PERF_TAIL];
    uint32_t decision_age[PERF_TAIL];
    uint32_t display_age[PERF_TAIL];
    uint32_t small_frames, small_boxes;
  } w;

  /* Seed with a completed update. Neither boot nor the previous summary write
     contributes to the timed intervals or ages in the next window. */
  if (!w.seeded)
  {
    w.start_display = w.prev_display = s->display;
    w.seeded = 1;
    return;
  }

  if (!w.count)
  {
    w.first_frame = s->frame;
    w.first_seq = s->seq;
  }
  const uint32_t decision_age = s->decision - s->capture_done;
  const uint32_t display_age = s->display - s->capture_done;
  ProjectPerf_AddDuration(w.updates, s->display - w.prev_display);
  ProjectPerf_AddDuration(w.decision_age, decision_age);
  ProjectPerf_AddDuration(w.display_age, display_age);
  if (decision_age > w.max_decision_age) w.max_decision_age = decision_age;
  if (display_age > w.max_display_age) w.max_display_age = display_age;
  w.prev_display = s->display;
  w.isp_ms += s->isp_ms;
  w.wait_ms += s->wait_ms;
  w.prep_ms += s->prep_ms;
  w.inference_ms += s->inference_ms;
  w.post_ms += s->post_ms;
  w.uart_ms += s->uart_ms;
  w.draw_ms += s->draw_ms;

  w.small_boxes += s->small_boxes;
  w.small_frames += s->small_boxes != 0;
  if (++w.count == PERF_SAMPLES)
  {
#ifdef PROJECT_PERSON_SCORE_H
    printf("SMALL_WINDOW,%lu,%lu\r\n", (unsigned long)w.small_frames, (unsigned long)w.small_boxes);
#endif
    printf("PERF,%lu,%lu,%lu,%lu,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\r\n",
           (unsigned long)w.first_frame, (unsigned long)s->frame,
           (unsigned long)w.first_seq, (unsigned long)s->seq, w.count,
           (unsigned long)(s->display - w.start_display),
           (unsigned long)w.updates[0], (unsigned long)w.decision_age[0],
           (unsigned long)w.max_decision_age, (unsigned long)w.display_age[0],
           (unsigned long)w.max_display_age, (unsigned long)w.isp_ms,
           (unsigned long)w.wait_ms, (unsigned long)w.prep_ms,
           (unsigned long)w.inference_ms, (unsigned long)w.post_ms,
           (unsigned long)w.uart_ms, (unsigned long)w.draw_ms);
    fflush(stdout);
    memset(&w, 0, sizeof(w));
  }
}

#endif
