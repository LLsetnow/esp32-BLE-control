#include "ui_internal.h"

static uint16_t *s_tex_cct   = NULL;
static uint16_t *s_tex_gm    = NULL;
static uint16_t *s_tex_hue   = NULL;
static uint16_t *s_tex_wheel = NULL;
static lv_image_dsc_t s_img_cct;
static lv_image_dsc_t s_img_gm;
static lv_image_dsc_t s_img_hue;
static lv_image_dsc_t s_img_wheel;

static inline uint16_t rgb888_to_rgb565_dither(float rf, float gf, float bf, int x, int y) {
    static const float bayer2x2[2][2] = {
        { -0.375f,  0.125f },
        {  0.375f, -0.125f },
    };
    float d = bayer2x2[y & 1][x & 1];
    int r = (int)(rf + d * 8.0f);
    int g = (int)(gf + d * 4.0f);
    int b = (int)(bf + d * 8.0f);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Bake crisp anti-aliased 10px rounded corners + 1px #2C313C border into an RGB565 texture
// (avoids LVGL 9.6 clip_corner top-strip layer issue and renders in a single fast blit)
static void bake_rounded_border(uint16_t *buf, int w, int h, float radius) {
    const float bg_r = 13.0f, bg_g = 14.0f, bg_b = 18.0f;    // #0D0E12
    const float bd_r = 44.0f, bd_g = 49.0f, bd_b = 60.0f;    // #2C313C
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = 0.0f, dy = 0.0f;
            if (x < radius) dx = radius - (float)x - 0.5f;
            else if (x >= w - radius) dx = (float)x + 0.5f - (w - radius);
            if (y < radius) dy = radius - (float)y - 0.5f;
            else if (y >= h - radius) dy = (float)y + 0.5f - (h - radius);

            float dist;
            if (dx > 0.0f && dy > 0.0f) {
                dist = sqrtf(dx * dx + dy * dy) - radius;
            } else {
                float ex = (x < w / 2) ? -(float)x - 0.5f : (float)(x - w) + 0.5f;
                float ey = (y < h / 2) ? -(float)y - 0.5f : (float)(y - h) + 0.5f;
                dist = (ex > ey) ? ex : ey;
            }

            if (dist >= 0.5f) {
                buf[y * w + x] = rgb888_to_rgb565_dither(bg_r, bg_g, bg_b, x, y);
            } else if (dist >= -1.1f) {
                // 1px border blended with background on outer edge
                float alpha = 0.5f - dist;
                if (alpha > 1.0f) alpha = 1.0f;
                if (alpha < 0.0f) alpha = 0.0f;
                float r = bg_r + alpha * (bd_r - bg_r);
                float g = bg_g + alpha * (bd_g - bg_g);
                float b = bg_b + alpha * (bd_b - bg_b);
                buf[y * w + x] = rgb888_to_rgb565_dither(r, g, b, x, y);
            }
        }
    }
}

void ui_update_cct_gradient(const amaran_profile_t *p) {
    static uint16_t min_k, max_k;
    if (!s_tex_cct || (min_k == p->min_k && max_k == p->max_k)) return;
    min_k = p->min_k;
    max_k = p->max_k;
    for (int x = 0; x < GRAD_W; ++x) {
        uint32_t rgb = cct_to_rgb24(min_k + x * (max_k - min_k) / (GRAD_W - 1));
        for (int y = 0; y < GRAD_H; ++y) {
            s_tex_cct[y * GRAD_W + x] = rgb888_to_rgb565_dither(
                rgb >> 16, (rgb >> 8) & 255, rgb & 255, x, y);
        }
    }
    bake_rounded_border(s_tex_cct, GRAD_W, GRAD_H, 10.0f);
}

void ui_init_gradient_textures(void) {
    if (s_tex_cct) return;

    s_tex_cct = heap_caps_malloc(GRAD_W * GRAD_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_tex_gm  = heap_caps_malloc(GRAD_W * GM_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_tex_hue = heap_caps_malloc(GRAD_W * GRAD_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (s_tex_cct) {
        s_img_cct.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_cct.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_cct.header.w = GRAD_W;
        s_img_cct.header.h = GRAD_H;
        s_img_cct.header.stride = GRAD_W * 2;
        s_img_cct.data_size = GRAD_W * GRAD_H * 2;
        s_img_cct.data = (const uint8_t *)s_tex_cct;
    }

    // 2. G/M gradient with 2x2 Bayer dithering: Magenta -> #1A1D24 -> Green + center hairline
    if (s_tex_gm) {
        for (int y = 0; y < GM_H; y++) {
            uint16_t *dst = s_tex_gm + y * GRAD_W;
            for (int x = 0; x < GRAD_W; x++) {
                float t = (float)x / (float)(GRAD_W - 1);
                float r, g, b;
                if (t < 0.5f) {
                    float k = t * 2.0f;
                    r = 112.0f + k * (26.0f - 112.0f);
                    g =  47.0f + k * (29.0f -  47.0f);
                    b = 128.0f + k * (36.0f - 128.0f);
                } else {
                    float k = (t - 0.5f) * 2.0f;
                    r = 26.0f + k * ( 30.0f - 26.0f);
                    g = 29.0f + k * (105.0f - 29.0f);
                    b = 36.0f + k * ( 61.0f - 36.0f);
                }
                if (x == GRAD_W / 2) {
                    r = 100.0f; g = 105.0f; b = 115.0f;
                }
                dst[x] = rgb888_to_rgb565_dither(r, g, b, x, y);
            }
        }
        bake_rounded_border(s_tex_gm, GRAD_W, GM_H, 10.0f);
        s_img_gm.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_gm.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_gm.header.w = GRAD_W;
        s_img_gm.header.h = GM_H;
        s_img_gm.header.stride = GRAD_W * 2;
        s_img_gm.data_size = GRAD_W * GM_H * 2;
        s_img_gm.data = (const uint8_t *)s_tex_gm;
    }

    // 3. Hue 0..360 full rainbow with 2x2 Bayer dithering
    if (s_tex_hue) {
        for (int y = 0; y < GRAD_H; y++) {
            uint16_t *dst = s_tex_hue + y * GRAD_W;
            for (int x = 0; x < GRAD_W; x++) {
                uint16_t deg = (uint16_t)((x * 360) / (GRAD_W - 1));
                uint32_t c = hsl_to_rgb24(deg, 100, 50);
                dst[x] = rgb888_to_rgb565_dither(
                    (float)((c >> 16) & 0xFF),
                    (float)((c >> 8) & 0xFF),
                    (float)(c & 0xFF),
                    x, y);
            }
        }
        bake_rounded_border(s_tex_hue, GRAD_W, GRAD_H, 10.0f);
        s_img_hue.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_hue.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_hue.header.w = GRAD_W;
        s_img_hue.header.h = GRAD_H;
        s_img_hue.header.stride = GRAD_W * 2;
        s_img_hue.data_size = GRAD_W * GRAD_H * 2;
        s_img_hue.data = (const uint8_t *)s_tex_hue;
    }

    // 4. Circular HSV Color Wheel (296x296, white center -> 100% rainbow rim, 2x2 Bayer dithered + AA edge + outer ring)
    s_tex_wheel = heap_caps_malloc(WHEEL_SIZE * WHEEL_SIZE * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_tex_wheel) {
        const float cx = (WHEEL_SIZE - 1) * 0.5f;
        const float cy = (WHEEL_SIZE - 1) * 0.5f;
        const float bg_r = 13.0f, bg_g = 14.0f, bg_b = 18.0f; // #0D0E12
        const float ring_r = 44.0f, ring_g = 49.0f, ring_b = 60.0f; // #2C313C
        const float outer_ring_rad = WHEEL_R + 10.0f;

        for (int y = 0; y < WHEEL_SIZE; y++) {
            uint16_t *dst = s_tex_wheel + y * WHEEL_SIZE;
            float dy = cy - (float)y; // +Y up: 0° right (Red), 60° top-right (Yellow), 120° top-left (Green)
            for (int x = 0; x < WHEEL_SIZE; x++) {
                float dx = (float)x - cx;
                float dist = sqrtf(dx * dx + dy * dy);
                if (dist <= WHEEL_R + 1.0f) {
                    float sat = dist / WHEEL_R;
                    if (sat > 1.0f) sat = 1.0f;
                    float ang = atan2f(dy, dx) * (180.0f / 3.14159265f);
                    if (ang < 0.0f) ang += 360.0f;
                    uint16_t h_deg = (uint16_t)lroundf(ang) % 360;
                    uint8_t s_pct = (uint8_t)lroundf(sat * 100.0f);
                    uint32_t c = hsv_to_rgb24(h_deg, s_pct, 100);
                    float cr = (float)((c >> 16) & 0xFF);
                    float cg = (float)((c >> 8) & 0xFF);
                    float cb = (float)(c & 0xFF);
                    if (dist > WHEEL_R - 1.0f) {
                        float a = (WHEEL_R + 1.0f - dist) * 0.5f;
                        if (a < 0.0f) a = 0.0f;
                        if (a > 1.0f) a = 1.0f;
                        cr = bg_r + a * (cr - bg_r);
                        cg = bg_g + a * (cg - bg_g);
                        cb = bg_b + a * (cb - bg_b);
                    }
                    dst[x] = rgb888_to_rgb565_dither(cr, cg, cb, x, y);
                } else {
                    float rd = fabsf(dist - outer_ring_rad);
                    if (rd < 1.2f) {
                        float a = 1.0f - (rd / 1.2f);
                        float cr = bg_r + a * (ring_r - bg_r);
                        float cg = bg_g + a * (ring_g - bg_g);
                        float cb = bg_b + a * (ring_b - bg_b);
                        dst[x] = rgb888_to_rgb565_dither(cr, cg, cb, x, y);
                    } else {
                        dst[x] = (uint16_t)(((0x0D & 0xF8) << 8) | ((0x0E & 0xFC) << 3) | (0x12 >> 3));
                    }
                }
            }
        }
        s_img_wheel.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_wheel.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_wheel.header.w = WHEEL_SIZE;
        s_img_wheel.header.h = WHEEL_SIZE;
        s_img_wheel.header.stride = WHEEL_SIZE * 2;
        s_img_wheel.data_size = WHEEL_SIZE * WHEEL_SIZE * 2;
        s_img_wheel.data = (const uint8_t *)s_tex_wheel;
    }
}

const lv_image_dsc_t *ui_cct_image(void) { return s_tex_cct ? &s_img_cct : NULL; }

const lv_image_dsc_t *ui_gm_image(void) { return s_tex_gm ? &s_img_gm : NULL; }

const lv_image_dsc_t *ui_hue_image(void) { return s_tex_hue ? &s_img_hue : NULL; }

const lv_image_dsc_t *ui_wheel_image(void) { return s_tex_wheel ? &s_img_wheel : NULL; }
