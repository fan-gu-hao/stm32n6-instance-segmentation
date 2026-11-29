#include "iseg_yolov8_pp_if.h"
#include <stdint.h>
#include <string.h>
int decode(int8_t *det, int8_t *proto, int dz, float ds, int pz, float ps,
           float *rows, uint8_t *masks)
{
    iseg_yolov8_pp_scratchBuffer_s8_t scratch[1344];
    int8_t coeff[1344][32];
    int32_t acc[32];
    iseg_pp_outBuffer_t objects[10];
    for (int i=0; i<1344; ++i) scratch[i].pMask=coeff[i];
    for (int i=0; i<10; ++i) objects[i].pMask=masks+i*4096;
    iseg_yolov8_pp_static_param_t p={
        .nb_classes=80, .nb_total_boxes=1344, .max_boxes_limit=10,
        .conf_threshold=0.25f, .iou_threshold=0.5f, .nb_masks=32, .size_masks=64,
        .raw_output_zero_point=dz, .raw_output_scale=ds,
        .mask_raw_output_zero_point=pz, .mask_raw_output_scale=ps,
        .pMask=acc, .pTmpBuff=scratch
    };
    iseg_yolov8_pp_in_centroid_t input={det,proto};
    iseg_pp_out_t output={objects,0};
    if (iseg_yolov8_pp_reset(&p) || iseg_yolov8_pp_process_int8(&input,&output,&p))
        return -1;
    for (int i=0; i<output.nb_detect; ++i) {
        iseg_pp_outBuffer_t *b=objects+i;
        float v[]={b->class_index,b->conf,b->x_center,b->y_center,b->width,b->height};
        memcpy(rows+6*i,v,sizeof(v));
    }
    return output.nb_detect;
}
