#ifndef PROJECT_PERSON_SCORE_H
#define PROJECT_PERSON_SCORE_H
#include "iseg_pp_output_if.h"
#define PROJECT_SMALL_SCORE 0.20f
int ProjectKeepBox(const iseg_pp_outBuffer_t *b, float cutoff);

static inline int ProjectSmallHeight(float y, float h)
{
    float top = y - 0.5f * h, bottom = y + 0.5f * h;
    if (top < 0.0f) top = 0.0f;
    if (bottom > 1.0f) bottom = 1.0f;
    return bottom > top && bottom - top < 64.0f / 256.0f;
}

/* 找出還原後分數嚴格大於門檻的第一個有號整數值。 */
static inline int ProjectFirstScore(float cutoff, int zero, float scale)
{
    int lo = -128, hi = 128;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if ((mid - zero) * scale > cutoff) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}
#endif
