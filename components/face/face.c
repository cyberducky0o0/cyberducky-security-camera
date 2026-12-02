#include "face.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gc9a01.h"
#include "settings.h"

#define CENTER_X    120
#define EYE_LEFT_X  70
#define EYE_RIGHT_X 170
#define EYE_Y       92
#define EYE_HALF_W  27
#define EYE_HALF_H  27
#define EYE_CORNER  11
#define EYE_MIN_HALF_H 4 /* a closed eye stays a thin bar, like a wink */
#define LOOK_X      28
#define LOOK_Y      18
#define BLINK_MS    180
#define ATTENTION_HOLD_MS 1500
/* Movement centroids rarely leave the middle of the frame, so scale them up to use the full eye range. */
#define ATTENTION_GAIN 4.0f
#define REACTION_MS    120   /* a short delay before the eyes react, like a real reflex */
#define BREATH_MS      4200
#define BREATH_PX      2.0f

/* Everything is drawn on PIX x PIX "LED pixels"; the last row of every block stays dark (scanlines). */
#define PIX         4

/* The smile is the lower half of an ellipse with a flat top; the open mouth is a full ellipse. */
#define SMILE_TOP   152
#define SMILE_RX    34
#define SMILE_RY    20
#define MOUTH_Y     168

typedef struct {
    int eye_dx, eye_dy;     /* how far the eyes have moved from their resting place */
    int eye_hw_l, eye_hw_r; /* half width of each eye (they differ a little when looking sideways) */
    int eye_hh;             /* current half size of an eye */
    int mouth_dx;           /* the mouth drifts a little with the gaze */
    int mouth_rx, mouth_ry; /* 0 = draw the smile instead of an open mouth */
    uint16_t glow, core;    /* edge and centre colours of every lit pixel */
} face_frame_t;

static const uint8_t EYE_COLORS[SETTINGS_EYE_COLORS][3] = {
    {40, 110, 255}, {40, 220, 90}, {255, 170, 20}, {255, 50, 50}, {170, 80, 255}, {20, 230, 240},
};

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static float s_look_x, s_look_y, s_target_x, s_target_y;
static uint32_t s_next_look_ms, s_next_blink_ms, s_blink_start_ms;
static bool s_blinking;
static float s_mouth_open;
static uint32_t s_attention_until_ms;
static float s_attention_x, s_attention_y;
static float s_vel_x, s_vel_y;
static bool s_was_attending;
static uint32_t s_react_at_ms, s_next_micro_ms;
static float s_startle;
static float s_micro_x, s_micro_y;

void face_set_attention(bool active, float x, float y)
{
    if (active) {
        s_attention_x = x;
        s_attention_y = y;
        s_attention_until_ms = now_ms() + ATTENTION_HOLD_MS;
    }
}

static int rand_range(int lo, int hi)
{
    return lo + (int)(esp_random() % (uint32_t)(hi - lo + 1));
}

static float clampf(float v)
{
    return v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v);
}

/* Eyes are driven by a slightly under-damped spring, so a jump overshoots and settles like a real saccade. */
static void spring(float *pos, float *vel, float target, float stiffness, float damping)
{
    *vel = (*vel + (target - *pos) * stiffness) * damping;
    *pos += *vel;
}

static float update_animation(void)
{
    const uint32_t now = now_ms();
    const bool attending = now < s_attention_until_ms;

    if (attending && !s_was_attending) {
        s_react_at_ms = now + REACTION_MS;
        s_startle = 1.0f;
    }
    s_was_attending = attending;

    bool big_jump = false;
    if (attending) {
        if (now >= s_react_at_ms) {
            /* The camera image is mirrored relative to the face (checked on the device), so x is not inverted. */
            const float nx = clampf(s_attention_x * ATTENTION_GAIN) * LOOK_X;
            const float ny = clampf(s_attention_y * ATTENTION_GAIN) * LOOK_Y;
            big_jump = fabsf(nx - s_target_x) > LOOK_X * 0.9f;
            s_target_x = nx;
            s_target_y = ny;
        }
        s_next_look_ms = s_attention_until_ms + 600;
    } else if (now >= s_next_look_ms) {
        const uint32_t pick = esp_random() % 10;
        float nx, ny;
        if (pick < 2) {
            nx = ny = 0; /* back to looking straight ahead */
        } else if (pick < 6) {
            nx = s_target_x + rand_range(-LOOK_X / 3, LOOK_X / 3); /* a small glance */
            ny = s_target_y + rand_range(-LOOK_Y / 3, LOOK_Y / 3);
        } else {
            nx = rand_range(-LOOK_X, LOOK_X);
            ny = rand_range(-LOOK_Y, LOOK_Y);
        }
        nx = nx < -LOOK_X ? -LOOK_X : (nx > LOOK_X ? LOOK_X : nx);
        ny = ny < -LOOK_Y ? -LOOK_Y : (ny > LOOK_Y ? LOOK_Y : ny);
        big_jump = fabsf(nx - s_target_x) > LOOK_X * 0.9f;
        s_target_x = nx;
        s_target_y = ny;
        s_next_look_ms = now + rand_range(700, 3500);
    }

    /* Tiny involuntary eye jitter makes a held gaze look alive instead of frozen. */
    if (now >= s_next_micro_ms) {
        s_micro_x = rand_range(-2, 2);
        s_micro_y = rand_range(-1, 1);
        s_next_micro_ms = now + rand_range(150, 600);
    }

    if (attending) {
        spring(&s_look_x, &s_vel_x, s_target_x + s_micro_x, 0.30f, 0.62f);
        spring(&s_look_y, &s_vel_y, s_target_y + s_micro_y, 0.30f, 0.62f);
    } else {
        spring(&s_look_x, &s_vel_x, s_target_x + s_micro_x, 0.45f, 0.55f);
        spring(&s_look_y, &s_vel_y, s_target_y + s_micro_y, 0.45f, 0.55f);
    }
    s_mouth_open += ((attending ? 1.0f : 0.0f) - s_mouth_open) * 0.2f;
    s_startle *= 0.85f;

    float open = 1.0f;
    /* A big eye movement is often accompanied by a blink. */
    if (!s_blinking && big_jump && esp_random() % 10 < 4) {
        s_next_blink_ms = now;
    }
    if (!s_blinking && now >= s_next_blink_ms) {
        s_blinking = true;
        s_blink_start_ms = now;
    }
    if (s_blinking) {
        const float t = (float)(now - s_blink_start_ms) / BLINK_MS;
        if (t >= 1.0f) {
            s_blinking = false;
            /* One blink in five is a quick double blink. */
            s_next_blink_ms = now + (esp_random() % 5 == 0 ? 150 : rand_range(2000, 6000));
        } else if (t < 0.35f) {
            open = 1.0f - t / 0.35f; /* the lid closes fast ... */
        } else {
            open = (t - 0.35f) / 0.65f; /* ... and opens more slowly */
        }
    }
    return open;
}

static bool in_round_rect(int dx, int dy, int hw, int hh, int r)
{
    dx = abs(dx);
    dy = abs(dy);
    if (dx > hw || dy > hh) {
        return false;
    }
    const int cx = dx - (hw - r);
    const int cy = dy - (hh - r);
    return cx <= 0 || cy <= 0 || cx * cx + cy * cy <= r * r;
}

static bool in_ellipse(int dx, int dy, int rx, int ry)
{
    if (rx <= 0 || ry <= 0) {
        return false;
    }
    return dx * dx * ry * ry + dy * dy * rx * rx <= rx * rx * ry * ry;
}

static void fill_pixel(uint16_t *row, int bx, uint16_t color)
{
    for (int i = 0; i < PIX; i++) {
        const int x = bx * PIX + i;
        if (x >= 0 && x < GC9A01_WIDTH) {
            row[x] = color;
        }
    }
}

static void render_eye_row(uint16_t *row, int yc, int eye_x, int hw, const face_frame_t *f)
{
    const int cx = eye_x + f->eye_dx;
    const int cy = EYE_Y + f->eye_dy;
    const int dy = yc - cy;
    if (abs(dy) > f->eye_hh) {
        return;
    }
    const int r = f->eye_hh < EYE_CORNER ? f->eye_hh : EYE_CORNER;
    const bool thin = f->eye_hh <= PIX + 2;

    for (int bx = (cx - hw) / PIX; bx <= (cx + hw) / PIX; bx++) {
        const int dx = bx * PIX + PIX / 2 - cx;
        if (!in_round_rect(dx, dy, hw, f->eye_hh, r)) {
            continue;
        }
        /* One lit pixel in from the edge is brighter, so the outline looks like a glow. */
        const bool core = thin || in_round_rect(dx, dy, hw - PIX, f->eye_hh - PIX, r > 2 ? r - 2 : r);
        fill_pixel(row, bx, core ? f->core : f->glow);
    }
}

static void render_mouth_row(uint16_t *row, int yc, const face_frame_t *f)
{
    int rx, ry, dy;
    bool lower_only;
    if (f->mouth_rx > 0) {
        rx = f->mouth_rx;
        ry = f->mouth_ry;
        dy = yc - MOUTH_Y;
        lower_only = false;
    } else {
        rx = SMILE_RX;
        ry = SMILE_RY;
        dy = yc - SMILE_TOP;
        lower_only = true;
    }
    if (abs(dy) > ry || (lower_only && dy < 0)) {
        return;
    }
    const int mx = CENTER_X + f->mouth_dx;
    for (int bx = (mx - rx) / PIX; bx <= (mx + rx) / PIX; bx++) {
        const int dx = bx * PIX + PIX / 2 - mx;
        if (!in_ellipse(dx, dy, rx, ry)) {
            continue;
        }
        const bool core = in_ellipse(dx, dy, rx - PIX, ry - PIX) || ry <= PIX + 2;
        fill_pixel(row, bx, core ? f->core : f->glow);
    }
}

static void render_rows(int y0, int lines, uint16_t *dst, void *arg)
{
    const face_frame_t *f = arg;

    for (int r = 0; r < lines; r++) {
        const int y = y0 + r;
        uint16_t *row = dst + r * GC9A01_WIDTH;
        memset(row, 0, GC9A01_WIDTH * sizeof(uint16_t));

        if (y % PIX == PIX - 1) {
            continue; /* scanline gap */
        }
        const int yc = (y / PIX) * PIX + PIX / 2;
        render_eye_row(row, yc, EYE_LEFT_X, f->eye_hw_l, f);
        render_eye_row(row, yc, EYE_RIGHT_X, f->eye_hw_r, f);
        render_mouth_row(row, yc, f);
    }
}

void face_draw_frame(uint8_t color_index)
{
    if (color_index >= SETTINGS_EYE_COLORS) {
        color_index = 0;
    }
    const uint8_t *c = EYE_COLORS[color_index];
    const float open = update_animation();

    /* Surprise and the brief startle make the eyes a little bigger. */
    const float grow = 1.0f + 0.25f * s_mouth_open + 0.15f * s_startle;
    /* Eyes narrow slightly while they move fast. */
    const float speed = fabsf(s_vel_x) + fabsf(s_vel_y);
    const float squash = 1.0f - (speed > 8.0f ? 0.12f : speed * 0.015f);
    int hh = (int)(EYE_HALF_H * grow * open * squash);
    if (hh < EYE_MIN_HALF_H) {
        hh = EYE_MIN_HALF_H;
    }
    /* Looking sideways, the eye on the far side looks a little narrower (perspective). */
    const float gx = s_look_x / LOOK_X;
    const int hw = (int)(EYE_HALF_W * grow);
    const float breath = BREATH_PX * sinf(2.0f * (float)M_PI * (float)(now_ms() % BREATH_MS) / BREATH_MS);
    face_frame_t f = {
        .eye_dx = (int)s_look_x,
        .eye_dy = (int)(s_look_y + breath),
        .eye_hw_l = (int)(hw * (1.0f + 0.10f * gx)),
        .eye_hw_r = (int)(hw * (1.0f - 0.10f * gx)),
        .eye_hh = hh,
        .mouth_dx = (int)(s_look_x * 0.35f),
        .glow = gc9a01_color(c[0] * 6 / 10, c[1] * 6 / 10, c[2] * 6 / 10),
        /* The centre is the colour pushed towards white, like a lit LED. */
        .core = gc9a01_color((c[0] + 510) / 3, (c[1] + 510) / 3, (c[2] + 510) / 3),
    };
    if (s_mouth_open > 0.15f) {
        f.mouth_rx = 10 + (int)(12 * s_mouth_open);
        f.mouth_ry = 6 + (int)(16 * s_mouth_open);
    }

    gc9a01_draw_rows(render_rows, &f);
}
