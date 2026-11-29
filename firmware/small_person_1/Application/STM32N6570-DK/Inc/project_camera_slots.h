#ifndef PROJECT_CAMERA_SLOTS_H
#define PROJECT_CAMERA_SLOTS_H

#include <stdint.h>

int ProjectCamera_Start(uint8_t *slot0, uint8_t *slot1);
/* One consumer: 1 = acquired, 0 = no fresh frame, -1 = capture fault. */
int ProjectCamera_Take(uint8_t **pixels, uint32_t *tick, uint32_t *seq);
void ProjectCamera_Release(void);

#endif
