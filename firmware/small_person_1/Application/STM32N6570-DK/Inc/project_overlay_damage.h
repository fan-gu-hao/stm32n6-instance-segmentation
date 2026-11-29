#ifndef PROJECT_OVERLAY_DAMAGE_H
#define PROJECT_OVERLAY_DAMAGE_H

#include <string.h>

/* Each 16-line band keeps a half-open horizontal span. Empty bands have end=0.
 * Damage follows the physical framebuffer through every LTDC page flip. */
enum { OVERLAY_BAND = 16, OVERLAY_BANDS = (LCD_FG_HEIGHT + OVERLAY_BAND - 1) / OVERLAY_BAND };
typedef struct { uint16_t left, end; } OverlaySpan;
typedef struct { OverlaySpan band[OVERLAY_BANDS]; } OverlayDamage;
_Static_assert(LCD_FG_WIDTH % 16 == 0 && LCD_FG_WIDTH <= UINT16_MAX, "ARGB4444 cache-line pitch");
static OverlayDamage overlay_saved[2], overlay_dma, overlay_cpu;
static uint8_t overlay_used[2], overlay_cpu_started;

static void Overlay_Extend(OverlaySpan *s, uint32_t left, uint32_t end)
{
  if (s->end == 0 || left < s->left) s->left = left;
  if (end > s->end) s->end = end;
}

static void Overlay_Mark(OverlayDamage *d, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
  for (uint32_t i = y / OVERLAY_BAND; i <= (y + h - 1U) / OVERLAY_BAND; ++i)
    Overlay_Extend(&d->band[i], x, x + w);
}

static void Overlay_Union(OverlayDamage *dst, const OverlayDamage *src)
{
  for (unsigned i = 0; i < OVERLAY_BANDS; ++i)
    if (src->band[i].end)
      Overlay_Extend(&dst->band[i], src->band[i].left, src->band[i].end);
}

static uint32_t Overlay_Bottom(unsigned band_end)
{
  uint32_t y = band_end * OVERLAY_BAND;
  return y < LCD_FG_HEIGHT ? y : LCD_FG_HEIGHT;
}

/* A cache line holds 16 pixels. Both buffer bases, the row pitch and the
 * rounded endpoints are aligned; a neighbouring buffer is never touched. */
static void Overlay_Cache(const OverlayDamage *d, int clean)
{
  if (!(SCB->CCR & SCB_CCR_DC_Msk)) return;
  uint8_t *buf = lcd_fg_buffer[lcd_fg_buffer_rd_idx];
  for (unsigned i = 0; i < OVERLAY_BANDS; ++i) {
    if (!d->band[i].end) continue;
    unsigned x = d->band[i].left & ~15U, end = (d->band[i].end + 15U) & ~15U;
    unsigned y = i * OVERLAY_BAND, bottom = Overlay_Bottom(i + 1);
    unsigned lines = (x == 0 && end == LCD_FG_WIDTH) ? bottom - y : 1;
    for (; y < bottom; y += lines) {
      uint8_t *p = buf + 2U * (y * LCD_FG_WIDTH + x);
      int32_t size = 2U * (end - x) * lines;
      if (clean) SCB_CleanDCache_by_Addr(p, size);
      else SCB_InvalidateDCache_by_Addr(p, size);
    }
  }
}

static void Overlay_Begin(void)
{
  OverlayDamage *old = &overlay_saved[lcd_fg_buffer_rd_idx];
  if (!overlay_used[lcd_fg_buffer_rd_idx]) {
    /* This page is entirely discarded. Drop any dirty lines left by startup
     * before DMA starts overwriting its external RAM. */
    if (SCB->CCR & SCB_CCR_DC_Msk)
      SCB_InvalidateDCache_by_Addr(lcd_fg_buffer[lcd_fg_buffer_rd_idx], LCD_FG_FRAMEBUFFER_SIZE);
    Overlay_Mark(old, 0, 0, LCD_FG_WIDTH, LCD_FG_HEIGHT);
    overlay_used[lcd_fg_buffer_rd_idx] = 1;
  }
  /* Coalesce identical neighbouring bands into a single DMA2D fill. */
  for (unsigned i = 0; i < OVERLAY_BANDS;) {
    OverlaySpan s = old->band[i];
    unsigned next = i + 1;
    while (next < OVERLAY_BANDS && old->band[next].left == s.left && old->band[next].end == s.end)
      ++next;
    if (s.end) BSP_LCD_FillRect(0, s.left, i * OVERLAY_BAND, s.end - s.left,
                                Overlay_Bottom(next) - i * OVERLAY_BAND, 0);
    i = next;
  }
  memset(&overlay_dma, 0, sizeof overlay_dma);
  memset(&overlay_cpu, 0, sizeof overlay_cpu);
  overlay_cpu_started = 0;
}

static uint32_t Overlay_Clip(uint32_t pos, uint32_t count, uint32_t limit)
{
  if (pos >= limit) return 0;
  return count > limit - pos ? limit - pos : count;
}

/* All DMA writes precede all CPU writes. Invalidating after the last DMA2D
 * transfer preserves new mask pixels on cache lines partly covered by text. */
static int32_t Overlay_RGB(uint32_t instance, uint32_t x, uint32_t y, uint8_t *src,
                            uint32_t w, uint32_t h)
{
  (void)instance;
  uint32_t stride = w * 2U;
  w = Overlay_Clip(x, w, LCD_FG_WIDTH);
  h = Overlay_Clip(y, h, LCD_FG_HEIGHT);
  if (!w || !h) return 0;
  if (!overlay_cpu_started) {
    OverlayDamage *old = &overlay_saved[lcd_fg_buffer_rd_idx];
    Overlay_Union(old, &overlay_dma);
    Overlay_Cache(old, 0);
    overlay_cpu_started = 1;
  }
  Overlay_Mark(&overlay_cpu, x, y, w, h);
  uint8_t *p = lcd_fg_buffer[lcd_fg_buffer_rd_idx] + 2U * (y * LCD_FG_WIDTH + x);
  for (uint32_t row = 0; row < h; ++row)
    memcpy(p + row * (2U * LCD_FG_WIDTH), src + row * stride, w * 2U);
  return 0;
}

static int32_t Overlay_Fill(uint32_t instance, uint32_t x, uint32_t y, uint32_t w,
                            uint32_t h, uint32_t color)
{
  w = Overlay_Clip(x, w, LCD_FG_WIDTH);
  h = Overlay_Clip(y, h, LCD_FG_HEIGHT);
  if (!w || !h) return 0;
  if (!overlay_cpu_started) {
    Overlay_Mark(&overlay_dma, x, y, w, h);
    return BSP_LCD_FillRect(instance, x, y, w, h, color);
  }
  Overlay_Mark(&overlay_cpu, x, y, w, h);
  /* LCD utilities have already converted the solid color to ARGB4444. */
  for (uint32_t row = 0; row < h; ++row) {
    uint16_t pixel = (uint16_t)color;
    uint8_t *p = lcd_fg_buffer[lcd_fg_buffer_rd_idx] + 2U * ((y + row) * LCD_FG_WIDTH + x);
    for (uint32_t col = 0; col < w; ++col) memcpy(p + 2U * col, &pixel, sizeof pixel);
  }
  return 0;
}

static int32_t Overlay_HLine(uint32_t n, uint32_t x, uint32_t y, uint32_t w, uint32_t color)
{ return Overlay_Fill(n, x, y, w, 1, color); }

static int32_t Overlay_VLine(uint32_t n, uint32_t x, uint32_t y, uint32_t h, uint32_t color)
{ return Overlay_Fill(n, x, y, 1, h, color); }

static void Overlay_Install(void)
{
  LCD_UTILS_Drv_t drv = LCD_Driver;
  drv.FillRect = Overlay_Fill;
  drv.DrawHLine = Overlay_HLine;
  drv.DrawVLine = Overlay_VLine;
  drv.FillRGBRect = Overlay_RGB;
  UTIL_LCD_SetFuncDriver(&drv); /* The pinned LCD utility copies the table. */
}

static void Overlay_Finish(void)
{
  Overlay_Cache(&overlay_cpu, 1);
  Overlay_Union(&overlay_dma, &overlay_cpu);
  overlay_saved[lcd_fg_buffer_rd_idx] = overlay_dma;
  __DSB();
}
#endif
