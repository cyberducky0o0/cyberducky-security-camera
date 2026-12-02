#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Advances the face animation (looking around, blinking, smiling) and draws one frame to the LCD. */
void face_draw_frame(uint8_t color_index);

/*
 * Tells the face where movement is (x, y in -1..1, as in motion_get). While active the eyes
 * follow it, the pupils widen and the mouth opens in surprise; it keeps looking for a moment
 * after the movement stops.
 */
void face_set_attention(bool active, float x, float y);
