/*
 "Tubes" look for the 800x480 displays.

 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "sdkconfig.h"
#include "esp_err.h"
#include "esp_log.h"
#include "lvgl.h"
#include "ui.h"
#include "actions.h"
#include "control.h"
#include "usb/usb_host.h"
#include "usb_comms.h"
#include "tonex_params.h"
#include "nvs.h"
#include "src/extra/libs/sjpg/tjpgd.h"
#include "ui_tubes.h"

static const char *TAG = "app_ui_tubes";

LV_FONT_DECLARE(ui_font_tubes_22);
LV_FONT_DECLARE(ui_font_tubes_26);
LV_FONT_DECLARE(ui_font_tubes_34);
LV_FONT_DECLARE(ui_font_tubes_46);
LV_FONT_DECLARE(ui_font_tubes_52);
LV_FONT_DECLARE(ui_font_tubes_64);
LV_FONT_DECLARE(ui_font_tubes_82);

// pictures, embedded by CMakeLists.txt
#define EMBEDDED(name)  extern const uint8_t name##_start[] asm("_binary_" #name "_jpg_start"); \
                        extern const uint8_t name##_end[] asm("_binary_" #name "_jpg_end")
EMBEDDED(five_off);
EMBEDDED(five_on);
EMBEDDED(amp_off);
EMBEDDED(amp_on);
EMBEDDED(bar_off);
EMBEDDED(bar_on);

// layout
#define SCREEN_W            800
#define SCREEN_H            480
#define SIDE_BTN_W          92
#define SCENE_Y             150
#define SCENE_H             254
#define SHELF_Y             376     // where the amp picture stands
#define TOP_LINE_H          46
#define TUNER_ZOOM          160     // of 256
#define NAME_W              612
#define NAME_CENTER_Y       82
#define TILES_H             76
#define KEYBOARD_H          290
#define HEADER_H            56
#define COL_W               160
#define BAR_Y               120     // tube picture on the effect pages
#define BAR_H               220
#define BAR_ROD_X1          73      // the glowing rod, inside the tube picture
#define BAR_ROD_X2          87
#define BAR_ROD_BOTTOM      182.0f
#define BAR_ROD_STEP        15.8f
#define BAR_HALO_FADE       70
#define NUM_ROWS            5
#define NUM_TILES           8
#define NUM_FOOTER_BTNS     3
#define GLOW_BLOCKS         8
#define NUM_STATUS          3
#define MAX_DOTS            6

// colours
#define COL_BLACK           lv_color_hex(0x000000)
#define COL_WHITE           lv_color_hex(0xF5EFE8)
#define COL_PANEL           lv_color_hex(0x1C1B1D)
#define COL_PRESSED         lv_color_hex(0x4A4440)
#define COL_TEXT_DIM        lv_color_hex(0xC6BDB3)
#define COL_TEXT_OFF        lv_color_hex(0x8E877F)
#define COL_BAR_OFF         lv_color_hex(0x2E2B29)
#define COL_GLOW            lv_color_hex(0xFF9A56)
#define COL_DARK_TEXT       lv_color_hex(0x241004)

// timing
#define SEND_DELAY_MS       200     // wait for button presses to settle before sending to the pedal
#define SYNC_PERIOD_MS      250     // how often to check for values changed elsewhere (MIDI, web, footswitch)
#define HOLD_MS             800     // ignore the stored value for this long after sending a new one
#define GLOW_PERIOD_MS      50      // how often the glow is updated
#define GLOW_DIP_MS         180     // the tubes go dark, then warm up, when the preset changes
#define GLOW_WARM_MS        1100
#define GLOW_MAX            32
#define SLIDE_MS            320     // the preset name slides in
#define SLIDE_DISTANCE      60
#define FILL_PERIOD_MS      33
#define STEP_REPEATS        3       // when a button is held, a 1 to 10 control moves on every 3rd repeat
#define FAST_REPEATS        8       // when a button is held for this many repeats, unit controls speed up

// settings kept by this screen
#define NVS_NAMESPACE       "ui_tubes"
#define NVS_SCENE           "scene"

#define STEP_TOLERANCE      0.05f   // closer than this to a step counts as being on it
#define PARAM_NONE          0xFFFF

typedef enum
{
    ROW_LINEAR,         // range split in 10 even steps, shown 0 to 10
    ROW_LIST,           // steps come from a table
    ROW_UNIT,           // real units, with a fixed amount per press
    ROW_SELECT          // choice from a list of names
} RowKind;

typedef struct
{
    const char* name;
    RowKind kind;
    uint16_t param;
    const float* list;              // ROW_LIST
    uint8_t list_count;
    uint8_t list_first;             // number shown for the first entry
    float unit_step;                // ROW_UNIT
    const char* unit;
    uint8_t decimals;
    uint8_t show_middle;            // label the middle step
    const char* const* options;     // ROW_SELECT
    uint8_t option_count;
} RowDef;

typedef struct
{
    uint16_t param;
    uint8_t is_choice;      // a choice between two texts, rather than on and off
    const char* text_on;
    const char* text_off;
} FooterDef;

typedef struct
{
    lv_obj_t* cont;
    lv_obj_t* name;
    lv_obj_t* down;
    lv_obj_t* up;
    lv_obj_t* bar;
    lv_obj_t* choice;
    lv_obj_t* number;
    lv_obj_t* sub;
    RowDef def;
    float fill;             // 0 to 10
    float shown_fill;       // moves towards fill
    uint8_t in_use;
    uint8_t repeats;
} RowWidget;

typedef struct
{
    lv_obj_t* btn;
    lv_obj_t* label;
    FooterDef def;
} FooterWidget;

typedef struct
{
    lv_obj_t* btn;
    lv_obj_t* name;
    lv_obj_t* bar;
} TileWidget;

typedef enum
{
    TILE_GATE,
    TILE_COMP,
    TILE_AMP,
    TILE_CAB,
    TILE_EQ,
    TILE_MOD,
    TILE_DELAY,
    TILE_REVERB
} TileId;

typedef struct
{
    const char* name;
    uint8_t page;
    uint16_t enable_param;
} TileDef;

static const TileDef tile_defs[NUM_TILES] =
{
    {"Gate",   TUBES_PAGE_GATE,   TONEX_PARAM_NOISE_GATE_ENABLE},
    {"Comp",   TUBES_PAGE_COMP,   TONEX_PARAM_COMP_ENABLE},
    {"Amp",    TUBES_PAGE_AMP,    TONEX_PARAM_MODEL_AMP_ENABLE},
    {"Cab",    TUBES_PAGE_AMP,    TONEX_PARAM_CABINET_TYPE},
    {"EQ",     TUBES_PAGE_EQ,     PARAM_NONE},
    {"Mod",    TUBES_PAGE_MOD,    TONEX_PARAM_MODULATION_ENABLE},
    {"Delay",  TUBES_PAGE_DELAY,  TONEX_PARAM_DELAY_ENABLE},
    {"Reverb", TUBES_PAGE_REVERB, TONEX_PARAM_REVERB_ENABLE},
};

static const char* const page_names[TUBES_PAGE_LAST] = {"Gate", "Comp", "Amp", "EQ", "Mod", "Delay", "Reverb", "Global"};

static const char* const mod_names[] = {"Chorus", "Tremolo", "Phaser", "Flanger", "Rotary"};
static const char* const delay_names[] = {"Digital", "Tape"};
static const char* const reverb_names[] = {"Spring 1", "Spring 2", "Spring 3", "Spring 4", "Room", "Plate"};
static const char* const cab_names[] = {"Tone Model", "VIR", "Off"};
static const char* const off_on_names[] = {"Off", "On"};
static const char* const time_names[] = {"1/32", "1/32 D", "1/32 T", "1/16", "1/16 D", "1/16 T", "1/8", "1/8 D", "1/8 T",
                                         "1/4", "1/4 D", "1/4 T", "1/2", "1/2 D", "1/2 T", "1/1", "1/1 D", "1/1 T"};

// Step tables. Spaced by ear rather than evenly. Each includes the parameter's default value.
static const float steps_mid_freq[] = {150, 220, 330, 500, 750, 1100, 1600, 2300, 3400, 5000};
static const float steps_mid_q[] = {0.2f, 0.3f, 0.4f, 0.5f, 0.7f, 1.0f, 1.4f, 1.8f, 2.4f, 3.0f};
static const float steps_gate_threshold[] = {-100, -90, -80, -75, -70, -64, -58, -50, -40, -25, 0};
static const float steps_gate_release[] = {5, 10, 20, 35, 60, 100, 160, 250, 350, 500};
static const float steps_comp_threshold[] = {-40, -35, -30, -25, -20, -17, -14, -11, -8, -4, 0};
static const float steps_comp_gain[] = {-30, -24, -18, -15, -12, -9, -6, -3, 0, 5, 10};
static const float steps_comp_attack[] = {1, 3, 6, 10, 14, 20, 27, 35, 43, 51};
static const float steps_mod_rate[] = {0.1f, 0.3f, 0.5f, 0.8f, 1.2f, 2.0f, 3.0f, 5.0f, 7.0f, 10.0f};
static const float steps_predelay[] = {0, 10, 20, 35, 50, 75, 100, 150, 250, 350, 500};

#define COUNT(a)    ((uint8_t)(sizeof(a) / sizeof((a)[0])))

typedef enum
{
    SCENE_AMP,              // amp picture, with tubes on both sides
    SCENE_TUBES             // tubes only
} SceneId;

typedef struct
{
    lv_coord_t w;
    lv_coord_t h;
    uint16_t* off;          // RGB565, unlit
    uint16_t* on;           // RGB565, lit
} GlowPicture;

// main screen
static TileWidget tiles[NUM_TILES];
static lv_obj_t* side_btns[2];
static lv_obj_t* preset_number_label;
static lv_obj_t* no_pedal_label;
static lv_obj_t* status_labels[NUM_STATUS];
static lv_obj_t* edit_panel;
static lv_obj_t* scene;
static GlowPicture scene_picture = {.w = SCREEN_W, .h = SCENE_H};
static GlowPicture bar_picture = {.w = COL_W, .h = BAR_H};
static lv_area_t glow_areas[GLOW_BLOCKS];       // parts of the scene that change with the glow
static uint8_t glow_area_count = 0;
static uint8_t scene_id = SCENE_AMP;
static uint8_t saved_scene_id = SCENE_AMP;
static uint8_t glow_level = 0;
static uint32_t preset_change_tick;
static uint8_t preset_changed = 0;
static int preset_number = 0;
static uint8_t edit_mode = 0;

// effect pages
static lv_obj_t* page_screen;
static lv_obj_t* page_title;
static RowWidget rows[NUM_ROWS];
static FooterWidget footer[NUM_FOOTER_BTNS];
static uint8_t current_page = TUBES_PAGE_EQ;

// exact value entry
static lv_obj_t* entry_panel;
static lv_obj_t* entry_title;
static lv_obj_t* entry_text;
static uint16_t entry_param = PARAM_NONE;

// Local copy of the parameters, so the screen follows button presses straight away
static float values[TONEX_GLOBAL_LAST];
static float value_min[TONEX_GLOBAL_LAST];
static float value_max[TONEX_GLOBAL_LAST];
static uint32_t hold_start[TONEX_GLOBAL_LAST];
static uint8_t hold_active[TONEX_GLOBAL_LAST];
static uint16_t pending_param = PARAM_NONE;
static lv_timer_t* send_timer;

static lv_timer_t* fill_timer;

static void refresh_widgets(void);

/****************************************************************************
* NAME:        
* DESCRIPTION: Basic object with no theme decoration
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static lv_obj_t* make_box(lv_obj_t* parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h)
{
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, const char* text)
{
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t* make_button(lv_obj_t* parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, lv_color_t color)
{
    lv_obj_t* btn = make_box(parent, x, y, w, h);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_color(btn, COL_PRESSED, LV_STATE_PRESSED);
    return btn;
}

static void set_hidden(lv_obj_t* obj, uint8_t hidden)
{
    // only touch the object when needed, to avoid redraws
    if (hidden && !lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
    {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
    else if (!hidden && lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
    {
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_text(lv_obj_t* label, const char* text)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
    {
        lv_label_set_text(label, text);
    }
}

static void set_bg(lv_obj_t* obj, lv_color_t color)
{
    if (lv_obj_get_style_bg_color(obj, LV_PART_MAIN).full != color.full)
    {
        lv_obj_set_style_bg_color(obj, color, 0);
    }
}

static void set_text_color(lv_obj_t* obj, lv_color_t color)
{
    if (lv_obj_get_style_text_color(obj, LV_PART_MAIN).full != color.full)
    {
        lv_obj_set_style_text_color(obj, color, 0);
    }
}

// A swipe that ends on a button must not press it as well
static uint8_t was_swipe(void)
{
    lv_indev_t* indev = lv_indev_get_act();
    return (indev != NULL) && (lv_indev_get_gesture_dir(indev) != LV_DIR_NONE);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Decode an embedded JPEG to RGB565
* PARAMETERS:  
* RETURN:      
* NOTES:       Dithered, as the dark fades would show bands in 16 bit colour
*****************************************************************************/
typedef struct
{
    const uint8_t* data;
    size_t remaining;
    uint16_t* dest;
    lv_coord_t w;
    lv_coord_t h;
} JpegContext;

static size_t jpeg_input(JDEC* jd, uint8_t* buffer, size_t len)
{
    JpegContext* ctx = (JpegContext*)jd->device;

    if (len > ctx->remaining)
    {
        len = ctx->remaining;
    }
    if (buffer != NULL)
    {
        memcpy(buffer, ctx->data, len);
    }
    ctx->data += len;
    ctx->remaining -= len;
    return len;
}

static int jpeg_output(JDEC* jd, void* bitmap, JRECT* rect)
{
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    JpegContext* ctx = (JpegContext*)jd->device;
    const uint8_t* src = (const uint8_t*)bitmap;

    for (int y = rect->top; y <= rect->bottom; y++)
    {
        for (int x = rect->left; x <= rect->right; x++, src += 3)
        {
            if ((x < ctx->w) && (y < ctx->h))
            {
                uint8_t dither = bayer[y & 3][x & 3];
                uint16_t red = LV_MIN(src[0] + (dither >> 1), 255) >> 3;
                uint16_t green = LV_MIN(src[1] + (dither >> 2), 255) >> 2;
                uint16_t blue = LV_MIN(src[2] + (dither >> 1), 255) >> 3;
                ctx->dest[(y * ctx->w) + x] = (red << 11) | (green << 5) | blue;
            }
        }
    }
    return 1;
}

static void decode_jpeg(uint16_t* dest, lv_coord_t w, lv_coord_t h, const uint8_t* start, const uint8_t* end)
{
    const size_t work_size = 4096;
    JpegContext ctx = {.data = start, .remaining = end - start, .dest = dest, .w = w, .h = h};
    JDEC decoder;
    void* work = malloc(work_size);

    if (work == NULL)
    {
        ESP_LOGE(TAG, "No memory to decode picture");
        return;
    }

    JRESULT res = jd_prepare(&decoder, jpeg_input, work, work_size, &ctx);
    if (res == JDR_OK)
    {
        res = jd_decomp(&decoder, jpeg_output, 0);
    }
    if (res != JDR_OK)
    {
        ESP_LOGE(TAG, "Picture decode failed: %d", (int)res);
    }
    free(work);
}

static void load_picture(GlowPicture* picture, const uint8_t* off_start, const uint8_t* off_end, const uint8_t* on_start, const uint8_t* on_end)
{
    if (picture->off == NULL)
    {
        // both halves in one block. Large, so this comes from PSRAM
        size_t pixels = (size_t)picture->w * picture->h;
        picture->off = calloc(pixels * 2, sizeof(uint16_t));

        if (picture->off == NULL)
        {
            // everything still works, on a plain black background
            ESP_LOGE(TAG, "No memory for picture");
            return;
        }
        picture->on = picture->off + pixels;
    }

    decode_jpeg(picture->off, picture->w, picture->h, off_start, off_end);
    decode_jpeg(picture->on, picture->w, picture->h, on_start, on_end);
}

// Only the parts of the scene that light up are redrawn as the glow changes
static uint8_t pixels_differ(uint16_t a, uint16_t b)
{
    return (abs((a >> 11) - (b >> 11)) > 1) || (abs(((a >> 5) & 63) - ((b >> 5) & 63)) > 2) || (abs((a & 31) - (b & 31)) > 1);
}

static void find_glow_areas(void)
{
    const lv_coord_t block_w = SCREEN_W / GLOW_BLOCKS;
    lv_area_t* area = NULL;

    glow_area_count = 0;

    if (scene_picture.off == NULL)
    {
        return;
    }

    for (uint8_t block = 0; block < GLOW_BLOCKS; block++)
    {
        lv_coord_t top = SCENE_H;
        lv_coord_t bottom = -1;

        for (lv_coord_t y = 0; y < SCENE_H; y++)
        {
            for (lv_coord_t x = block * block_w; x < ((block + 1) * block_w); x++)
            {
                size_t i = ((size_t)y * SCREEN_W) + x;

                if (pixels_differ(scene_picture.off[i], scene_picture.on[i]))
                {
                    top = LV_MIN(top, y);
                    bottom = y;
                    break;
                }
            }
        }

        if (bottom < 0)
        {
            area = NULL;
        }
        else if (area == NULL)
        {
            area = &glow_areas[glow_area_count++];
            lv_area_set(area, block * block_w, top, ((block + 1) * block_w) - 1, bottom);
        }
        else
        {
            // next to the last one, so extend that
            area->x2 += block_w;
            area->y1 = LV_MIN(area->y1, top);
            area->y2 = LV_MAX(area->y2, bottom);
        }
    }
}

static void load_scene(void)
{
    if (scene_id == SCENE_AMP)
    {
        load_picture(&scene_picture, amp_off_start, amp_off_end, amp_on_start, amp_on_end);
    }
    else
    {
        load_picture(&scene_picture, five_off_start, five_off_end, five_on_start, five_on_end);
    }
    find_glow_areas();
}

// A cooler filament is redder, so each colour follows the glow level in its own way
static uint8_t red_level[GLOW_MAX + 1];
static uint8_t green_level[GLOW_MAX + 1];
static uint8_t blue_level[GLOW_MAX + 1];

static void init_glow_levels(void)
{
    for (uint8_t i = 0; i <= GLOW_MAX; i++)
    {
        float level = (float)i / GLOW_MAX;
        red_level[i] = (uint8_t)lroundf(powf(level, 0.7f) * GLOW_MAX);
        green_level[i] = (uint8_t)lroundf(powf(level, 1.3f) * GLOW_MAX);
        blue_level[i] = (uint8_t)lroundf(powf(level, 1.6f) * GLOW_MAX);
    }
}

static void mix_row(uint16_t* dest, const uint16_t* off, const uint16_t* on, int count, uint8_t level)
{
    if (level == 0)
    {
        memcpy(dest, off, count * sizeof(uint16_t));
    }
    else if (level >= GLOW_MAX)
    {
        memcpy(dest, on, count * sizeof(uint16_t));
    }
    else
    {
        int red = red_level[level];
        int green = green_level[level];
        int blue = blue_level[level];

        for (int i = 0; i < count; i++)
        {
            // worked out in place, without moving each colour down to bit 0
            int a = off[i];
            int b = on[i];
            int r = (a & 0xF800) + ((((b & 0xF800) - (a & 0xF800)) * red) / GLOW_MAX);
            int g = (a & 0x07E0) + ((((b & 0x07E0) - (a & 0x07E0)) * green) / GLOW_MAX);
            int c = (a & 0x001F) + ((((b & 0x001F) - (a & 0x001F)) * blue) / GLOW_MAX);
            dest[i] = (r & 0xF800) | (g & 0x07E0) | c;
        }
    }
}

// Finds the part of a picture to draw. Returns 0 if there is nothing to do
static uint8_t get_draw_area(lv_event_t* e, const GlowPicture* picture, lv_area_t* coords, lv_area_t* area, uint16_t** dest, lv_coord_t* dest_stride)
{
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);

    lv_obj_get_coords(lv_event_get_current_target(e), coords);
    if ((picture->off == NULL) || !_lv_area_intersect(area, coords, draw_ctx->clip_area))
    {
        return 0;
    }

    *dest_stride = lv_area_get_width(draw_ctx->buf_area);
    *dest = (uint16_t*)draw_ctx->buf + ((area->y1 - draw_ctx->buf_area->y1) * *dest_stride) + (area->x1 - draw_ctx->buf_area->x1);
    return 1;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Values
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static uint8_t is_on(uint16_t param)
{
    return values[param] != 0.0f;
}

static uint8_t get_index(uint16_t param, uint8_t count)
{
    int index = (int)lroundf(values[param]);
    return (index < 0) ? 0 : ((index >= count) ? (count - 1) : index);
}

static void send_pending(void)
{
    lv_timer_pause(send_timer);

    if (pending_param != PARAM_NONE)
    {
        uint16_t param = pending_param;

        pending_param = PARAM_NONE;
        hold_start[param] = lv_tick_get();
        usb_modify_parameter(param, values[param]);
    }
}

static void send_timer_cb(lv_timer_t* timer)
{
    send_pending();
}

static void set_value(uint16_t param, float value, uint8_t immediate)
{
    if (value < value_min[param])
    {
        value = value_min[param];
    }
    else if (value > value_max[param])
    {
        value = value_max[param];
    }

    if ((pending_param != PARAM_NONE) && (pending_param != param))
    {
        send_pending();
    }

    values[param] = value;
    hold_active[param] = 1;
    hold_start[param] = lv_tick_get();
    pending_param = param;

    if (immediate)
    {
        send_pending();
    }
    else
    {
        lv_timer_reset(send_timer);
        lv_timer_resume(send_timer);
    }

    refresh_widgets();
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Copy the stored parameters to the local copy
* PARAMETERS:  
* RETURN:      1 if anything changed
* NOTES:       
*****************************************************************************/
static uint8_t sync_values(void)
{
    tModellerParameter* param_ptr;
    uint8_t changed = 0;

    if (tonex_params_get_locked_access(&param_ptr) != ESP_OK)
    {
        return 0;
    }

    for (uint16_t param = 0; param < TONEX_GLOBAL_LAST; param++)
    {
        value_min[param] = param_ptr[param].Min;
        value_max[param] = param_ptr[param].Max;

        if (param == pending_param)
        {
            continue;
        }

        if (hold_active[param])
        {
            // just changed here. Give the pedal time to process it
            if (lv_tick_elaps(hold_start[param]) < HOLD_MS)
            {
                continue;
            }
            hold_active[param] = 0;
        }

        if (values[param] != param_ptr[param].Value)
        {
            values[param] = param_ptr[param].Value;
            changed = 1;
        }
    }

    tonex_params_release_locked_access();
    return changed;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Row definitions
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static RowDef row_linear(const char* name, uint16_t param, const char* unit, uint8_t show_middle)
{
    return (RowDef){.name = name, .kind = ROW_LINEAR, .param = param, .unit = unit, .show_middle = show_middle};
}

static RowDef row_list(const char* name, uint16_t param, const float* list, uint8_t count, const char* unit, uint8_t decimals)
{
    // tables with 11 entries run 0 to 10, tables with 10 entries run 1 to 10
    return (RowDef){.name = name, .kind = ROW_LIST, .param = param, .list = list, .list_count = count,
                    .list_first = 11 - count, .unit = unit, .decimals = decimals};
}

static RowDef row_unit(const char* name, uint16_t param, float step, const char* unit, uint8_t decimals)
{
    return (RowDef){.name = name, .kind = ROW_UNIT, .param = param, .unit_step = step, .unit = unit, .decimals = decimals};
}

static RowDef row_select(const char* name, uint16_t param, const char* const* options, uint8_t count)
{
    return (RowDef){.name = name, .kind = ROW_SELECT, .param = param, .options = options, .option_count = count};
}

static uint8_t get_rows(uint8_t page, RowDef* r)
{
    uint8_t n = 0;

    switch (page)
    {
        case TUBES_PAGE_GATE:
        {
            r[n++] = row_list("Threshold", TONEX_PARAM_NOISE_GATE_THRESHOLD, steps_gate_threshold, COUNT(steps_gate_threshold), "dB", 0);
            r[n++] = row_list("Release", TONEX_PARAM_NOISE_GATE_RELEASE, steps_gate_release, COUNT(steps_gate_release), "ms", 0);
            r[n++] = row_linear("Depth", TONEX_PARAM_NOISE_GATE_DEPTH, "dB", 0);
        } break;

        case TUBES_PAGE_COMP:
        {
            r[n++] = row_list("Threshold", TONEX_PARAM_COMP_THRESHOLD, steps_comp_threshold, COUNT(steps_comp_threshold), "dB", 0);
            r[n++] = row_list("Attack", TONEX_PARAM_COMP_ATTACK, steps_comp_attack, COUNT(steps_comp_attack), "ms", 0);
            r[n++] = row_list("Gain", TONEX_PARAM_COMP_MAKE_UP, steps_comp_gain, COUNT(steps_comp_gain), "dB", 0);
        } break;

        case TUBES_PAGE_AMP:
        {
            r[n++] = row_linear("Gain", TONEX_PARAM_MODEL_GAIN, NULL, 0);
            r[n++] = row_linear("Volume", TONEX_PARAM_MODEL_VOLUME, NULL, 0);
            r[n++] = row_linear("Presence", TONEX_PARAM_MODEL_PRESENCE, NULL, 0);
            r[n++] = row_linear("Depth", TONEX_PARAM_MODEL_DEPTH, NULL, 0);
            r[n++] = row_select("Cab", TONEX_PARAM_CABINET_TYPE, cab_names, COUNT(cab_names));
        } break;

        case TUBES_PAGE_EQ:
        {
            r[n++] = row_linear("Bass", TONEX_PARAM_EQ_BASS, NULL, 1);
            r[n++] = row_linear("Mid", TONEX_PARAM_EQ_MID, NULL, 1);
            r[n++] = row_list("Mid Freq", TONEX_PARAM_EQ_MID_FREQ, steps_mid_freq, COUNT(steps_mid_freq), "Hz", 0);
            r[n++] = row_list("Mid Q", TONEX_PARAM_EQ_MIDQ, steps_mid_q, COUNT(steps_mid_q), "", 1);
            r[n++] = row_linear("Treble", TONEX_PARAM_EQ_TREBLE, NULL, 1);
        } break;

        case TUBES_PAGE_MOD:
        {
            uint8_t model = get_index(TONEX_PARAM_MODULATION_MODEL, COUNT(mod_names));
            uint16_t base = TONEX_PARAM_MODULATION_CHORUS_SYNC;

            r[n++] = row_select("Type", TONEX_PARAM_MODULATION_MODEL, mod_names, COUNT(mod_names));

            switch (model)
            {
                case TONEX_MODULATION_TREMOLO:  base = TONEX_PARAM_MODULATION_TREMOLO_SYNC;   break;
                case TONEX_MODULATION_PHASER:   base = TONEX_PARAM_MODULATION_PHASER_SYNC;    break;
                case TONEX_MODULATION_FLANGER:  base = TONEX_PARAM_MODULATION_FLANGER_SYNC;   break;
                case TONEX_MODULATION_ROTARY:   base = TONEX_PARAM_MODULATION_ROTARY_SYNC;    break;
                default:                                                                      break;
            }

            // each model has its parameters in the order: sync, time division, rate, ...
            if (is_on(base))
            {
                r[n++] = row_select((model == TONEX_MODULATION_ROTARY) ? "Speed" : "Rate", base + 1, time_names, COUNT(time_names));
            }
            else if (model == TONEX_MODULATION_ROTARY)
            {
                r[n++] = row_linear("Speed", TONEX_PARAM_MODULATION_ROTARY_SPEED, "rpm", 0);
            }
            else
            {
                r[n++] = row_list("Rate", base + 2, steps_mod_rate, COUNT(steps_mod_rate), "Hz", 1);
            }

            switch (model)
            {
                case TONEX_MODULATION_CHORUS:
                {
                    r[n++] = row_linear("Depth", TONEX_PARAM_MODULATION_CHORUS_DEPTH, "%", 0);
                    r[n++] = row_linear("Level", TONEX_PARAM_MODULATION_CHORUS_LEVEL, NULL, 0);
                } break;

                case TONEX_MODULATION_TREMOLO:
                {
                    r[n++] = row_linear("Shape", TONEX_PARAM_MODULATION_TREMOLO_SHAPE, NULL, 0);
                    r[n++] = row_linear("Spread", TONEX_PARAM_MODULATION_TREMOLO_SPREAD, "%", 0);
                    r[n++] = row_linear("Level", TONEX_PARAM_MODULATION_TREMOLO_LEVEL, NULL, 0);
                } break;

                case TONEX_MODULATION_PHASER:
                {
                    r[n++] = row_linear("Depth", TONEX_PARAM_MODULATION_PHASER_DEPTH, "%", 0);
                    r[n++] = row_linear("Level", TONEX_PARAM_MODULATION_PHASER_LEVEL, NULL, 0);
                } break;

                case TONEX_MODULATION_FLANGER:
                {
                    r[n++] = row_linear("Depth", TONEX_PARAM_MODULATION_FLANGER_DEPTH, "%", 0);
                    r[n++] = row_linear("Feedback", TONEX_PARAM_MODULATION_FLANGER_FEEDBACK, "%", 0);
                    r[n++] = row_linear("Level", TONEX_PARAM_MODULATION_FLANGER_LEVEL, NULL, 0);
                } break;

                case TONEX_MODULATION_ROTARY:
                {
                    r[n++] = row_linear("Radius", TONEX_PARAM_MODULATION_ROTARY_RADIUS, "mm", 0);
                    r[n++] = row_linear("Spread", TONEX_PARAM_MODULATION_ROTARY_SPREAD, "%", 0);
                    r[n++] = row_linear("Level", TONEX_PARAM_MODULATION_ROTARY_LEVEL, NULL, 0);
                } break;
            }
        } break;

        case TUBES_PAGE_DELAY:
        {
            uint8_t tape = get_index(TONEX_PARAM_DELAY_MODEL, COUNT(delay_names)) == TONEX_DELAY_TAPE;

            r[n++] = row_select("Type", TONEX_PARAM_DELAY_MODEL, delay_names, COUNT(delay_names));

            if (is_on(tape ? TONEX_PARAM_DELAY_TAPE_SYNC : TONEX_PARAM_DELAY_DIGITAL_SYNC))
            {
                r[n++] = row_select("Time", tape ? TONEX_PARAM_DELAY_TAPE_TS : TONEX_PARAM_DELAY_DIGITAL_TS, time_names, COUNT(time_names));
            }
            else
            {
                r[n++] = row_unit("Time", tape ? TONEX_PARAM_DELAY_TAPE_TIME : TONEX_PARAM_DELAY_DIGITAL_TIME, 10, "ms", 0);
            }

            r[n++] = row_linear("Feedback", tape ? TONEX_PARAM_DELAY_TAPE_FEEDBACK : TONEX_PARAM_DELAY_DIGITAL_FEEDBACK, "%", 0);
            r[n++] = row_linear("Mix", tape ? TONEX_PARAM_DELAY_TAPE_MIX : TONEX_PARAM_DELAY_DIGITAL_MIX, "%", 0);
            r[n++] = row_select("Ping Pong", tape ? TONEX_PARAM_DELAY_TAPE_MODE : TONEX_PARAM_DELAY_DIGITAL_MODE, off_on_names, COUNT(off_on_names));
        } break;

        case TUBES_PAGE_REVERB:
        {
            // each model has the same 4 parameters, in the order: time, pre-delay, color, mix
            uint16_t base = TONEX_PARAM_REVERB_SPRING1_TIME + (4 * get_index(TONEX_PARAM_REVERB_MODEL, COUNT(reverb_names)));

            r[n++] = row_select("Type", TONEX_PARAM_REVERB_MODEL, reverb_names, COUNT(reverb_names));
            r[n++] = row_linear("Mix", base + 3, "%", 0);
            r[n++] = row_linear("Time", base, NULL, 0);
            r[n++] = row_list("Pre-Delay", base + 1, steps_predelay, COUNT(steps_predelay), "ms", 0);
            r[n++] = row_linear("Color", base + 2, NULL, 1);
        } break;

        case TUBES_PAGE_GLOBAL:
        {
            r[n++] = row_unit("Tempo", TONEX_GLOBAL_BPM, 1, "BPM", 0);
            r[n++] = row_unit("Input Trim", TONEX_GLOBAL_INPUT_TRIM, 0.5f, "dB", 1);
            r[n++] = row_unit("Tuning Ref", TONEX_GLOBAL_TUNING_REFERENCE, 1, "Hz", 0);
            r[n++] = row_unit("Volume", TONEX_GLOBAL_MASTER_VOLUME, 1, "dB", 0);
        } break;
    }

    return n;
}

static uint8_t get_footer(uint8_t page, FooterDef* f)
{
    uint8_t n = 0;

    switch (page)
    {
        case TUBES_PAGE_GATE:
        {
            f[n++] = (FooterDef){TONEX_PARAM_NOISE_GATE_ENABLE, 0, "Gate on", "Gate off"};
            f[n++] = (FooterDef){TONEX_PARAM_NOISE_GATE_POST, 1, "After amp", "Before amp"};
        } break;

        case TUBES_PAGE_COMP:
        {
            f[n++] = (FooterDef){TONEX_PARAM_COMP_ENABLE, 0, "Comp on", "Comp off"};
            f[n++] = (FooterDef){TONEX_PARAM_COMP_POST, 1, "After amp", "Before amp"};
        } break;

        case TUBES_PAGE_AMP:
        {
            f[n++] = (FooterDef){TONEX_PARAM_MODEL_AMP_ENABLE, 0, "Amp on", "Amp off"};
        } break;

        case TUBES_PAGE_EQ:
        {
            f[n++] = (FooterDef){TONEX_PARAM_EQ_POST, 1, "After amp", "Before amp"};
        } break;

        case TUBES_PAGE_MOD:
        {
            static const uint16_t sync_params[] = {TONEX_PARAM_MODULATION_CHORUS_SYNC, TONEX_PARAM_MODULATION_TREMOLO_SYNC,
                                                   TONEX_PARAM_MODULATION_PHASER_SYNC, TONEX_PARAM_MODULATION_FLANGER_SYNC,
                                                   TONEX_PARAM_MODULATION_ROTARY_SYNC};

            f[n++] = (FooterDef){TONEX_PARAM_MODULATION_ENABLE, 0, "Mod on", "Mod off"};
            f[n++] = (FooterDef){TONEX_PARAM_MODULATION_POST, 1, "After amp", "Before amp"};
            f[n++] = (FooterDef){sync_params[get_index(TONEX_PARAM_MODULATION_MODEL, COUNT(mod_names))], 0, "Tempo sync", "Tempo sync"};
        } break;

        case TUBES_PAGE_DELAY:
        {
            uint8_t tape = get_index(TONEX_PARAM_DELAY_MODEL, COUNT(delay_names)) == TONEX_DELAY_TAPE;

            f[n++] = (FooterDef){TONEX_PARAM_DELAY_ENABLE, 0, "Delay on", "Delay off"};
            f[n++] = (FooterDef){TONEX_PARAM_DELAY_POST, 1, "After amp", "Before amp"};
            f[n++] = (FooterDef){tape ? TONEX_PARAM_DELAY_TAPE_SYNC : TONEX_PARAM_DELAY_DIGITAL_SYNC, 0, "Tempo sync", "Tempo sync"};
        } break;

        case TUBES_PAGE_REVERB:
        {
            // reverb is always after the amp. The setting is its order relative to modulation and delay
            f[n++] = (FooterDef){TONEX_PARAM_REVERB_ENABLE, 0, "Reverb on", "Reverb off"};
            f[n++] = (FooterDef){TONEX_PARAM_REVERB_POSITION, 1, "Last", "Before delay"};
        } break;

        case TUBES_PAGE_GLOBAL:
        {
            f[n++] = (FooterDef){TONEX_GLOBAL_CABSIM_BYPASS, 0, "Cab bypass", "Cab bypass"};
            f[n++] = (FooterDef){TONEX_GLOBAL_TEMPO_SOURCE, 0, "Tempo source", "Tempo source"};
            f[n++] = (FooterDef){TONEX_GLOBAL_DIRECT_MONITOR, 0, "Direct monitor", "Direct monitor"};
        } break;
    }

    return n;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Convert between values and the steps shown on screen
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static float value_to_step(const RowDef* def)
{
    float value = values[def->param];
    float step;

    if (def->kind == ROW_LIST)
    {
        uint8_t last = def->list_count - 1;
        step = last;

        if (value <= def->list[0])
        {
            step = 0;
        }
        else
        {
            for (uint8_t i = 0; i < last; i++)
            {
                if (value < def->list[i + 1])
                {
                    step = i + ((value - def->list[i]) / (def->list[i + 1] - def->list[i]));
                    break;
                }
            }
        }

        step += def->list_first;
    }
    else
    {
        float min = value_min[def->param];
        float max = value_max[def->param];
        step = (max > min) ? (((value - min) / (max - min)) * 10.0f) : 0.0f;
        step = (step < 0.0f) ? 0.0f : ((step > 10.0f) ? 10.0f : step);
    }

    // snap to the step if so close that the difference would not be shown
    if (fabsf(step - roundf(step)) < STEP_TOLERANCE)
    {
        step = roundf(step);
    }

    return step;
}

static float step_to_value(const RowDef* def, int step)
{
    if (def->kind == ROW_LIST)
    {
        return def->list[step - def->list_first];
    }

    float min = value_min[def->param];
    float max = value_max[def->param];
    return min + ((max - min) * step / 10.0f);
}

static int min_step(const RowDef* def)
{
    return (def->kind == ROW_LIST) ? def->list_first : 0;
}

static void change_row(RowWidget* row, int dir, uint8_t repeat)
{
    const RowDef* def = &row->def;

    if (!row->in_use)
    {
        return;
    }

    row->repeats = repeat ? (row->repeats + (row->repeats < 0xFF)) : 0;

    switch (def->kind)
    {
        case ROW_SELECT:
        {
            if (!repeat)
            {
                int index = get_index(def->param, def->option_count) + dir;
                index = (index + def->option_count) % def->option_count;
                set_value(def->param, index, 0);
            }
        } break;

        case ROW_UNIT:
        {
            float amount = def->unit_step * ((row->repeats > FAST_REPEATS) ? 5 : 1);

            // move to the next multiple of the step size
            float position = values[def->param] / amount;
            position = (dir > 0) ? floorf(position + 1.0f + 0.001f) : ceilf(position - 1.0f - 0.001f);
            set_value(def->param, position * amount, 0);
        } break;

        case ROW_LINEAR:    // fallthrough
        case ROW_LIST:
        {
            if (!repeat || ((row->repeats % STEP_REPEATS) == 0))
            {
                float step = value_to_step(def);
                int target = (dir > 0) ? ((int)floorf(step) + 1) : ((int)ceilf(step) - 1);

                if ((target >= min_step(def)) && (target <= 10))
                {
                    set_value(def->param, step_to_value(def, target), 0);
                }
            }
        } break;
    }
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Event handlers for the effect pages
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static void row_button_event(lv_event_t* e)
{
    RowWidget* row = (RowWidget*)lv_event_get_user_data(e);
    int dir = (lv_event_get_current_target(e) == row->up) ? 1 : -1;
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_SHORT_CLICKED)
    {
        change_row(row, dir, 0);
    }
    else if (code == LV_EVENT_LONG_PRESSED)
    {
        row->repeats = 0;
    }
    else if (code == LV_EVENT_LONG_PRESSED_REPEAT)
    {
        change_row(row, dir, 1);
    }
}

static uint8_t page_is_on(void)
{
    switch (current_page)
    {
        case TUBES_PAGE_GATE:    return is_on(TONEX_PARAM_NOISE_GATE_ENABLE);
        case TUBES_PAGE_COMP:    return is_on(TONEX_PARAM_COMP_ENABLE);
        case TUBES_PAGE_AMP:     return is_on(TONEX_PARAM_MODEL_AMP_ENABLE);
        case TUBES_PAGE_MOD:     return is_on(TONEX_PARAM_MODULATION_ENABLE);
        case TUBES_PAGE_DELAY:   return is_on(TONEX_PARAM_DELAY_ENABLE);
        case TUBES_PAGE_REVERB:  return is_on(TONEX_PARAM_REVERB_ENABLE);
        default:                 return 1;
    }
}

static void bar_draw_event(lv_event_t* e)
{
    RowWidget* row = (RowWidget*)lv_event_get_user_data(e);
    const RowDef* def = &row->def;
    lv_area_t coords;

    if (def->kind == ROW_SELECT)
    {
        // no tube. A short list gets one dot for each choice
        if (def->option_count <= MAX_DOTS)
        {
            lv_draw_rect_dsc_t dsc;
            uint8_t index = get_index(def->param, def->option_count);

            lv_obj_get_coords(row->bar, &coords);
            lv_draw_rect_dsc_init(&dsc);
            dsc.radius = LV_RADIUS_CIRCLE;

            for (uint8_t i = 0; i < def->option_count; i++)
            {
                lv_area_t dot;
                dot.x1 = coords.x1 + (COL_W / 2) - ((def->option_count * 20) / 2) + (i * 20) + 5;
                dot.x2 = dot.x1 + 9;
                dot.y1 = coords.y1 + 128;
                dot.y2 = dot.y1 + 9;
                dsc.bg_color = (i == index) ? COL_GLOW : COL_BAR_OFF;
                lv_draw_rect(lv_event_get_draw_ctx(e), &dsc, &dot);
            }
        }
        return;
    }

    lv_area_t area;
    uint16_t* dest;
    lv_coord_t stride;

    if (!get_draw_area(e, &bar_picture, &coords, &area, &dest, &stride))
    {
        return;
    }

    // the rod is lit up to the value, with a softer glow around it. Dimmed while the effect is off
    float strength = page_is_on() ? 1.0f : 0.35f;
    int rod_top = (int)lroundf(BAR_ROD_BOTTOM - (BAR_ROD_STEP * row->shown_fill));
    float halo = strength * LV_MIN(row->shown_fill, 1.0f);
    int count = lv_area_get_width(&area);
    int x1 = area.x1 - coords.x1;
    int rod_x1 = LV_CLAMP(0, BAR_ROD_X1 - x1, count);
    int rod_x2 = LV_CLAMP(0, BAR_ROD_X2 - x1, count);

    for (int y = area.y1 - coords.y1; y <= (area.y2 - coords.y1); y++)
    {
        const uint16_t* off = bar_picture.off + (y * COL_W) + x1;
        const uint16_t* on = bar_picture.on + (y * COL_W) + x1;
        int into = LV_CLAMP(0, y - rod_top, BAR_HALO_FADE);
        uint8_t halo_level = (uint8_t)lroundf(halo * GLOW_MAX * into / BAR_HALO_FADE);
        uint8_t rod_level = ((y >= rod_top) && (row->shown_fill > 0.0f)) ? (uint8_t)lroundf(strength * GLOW_MAX) : 0;

        mix_row(dest, off, on, rod_x1, halo_level);
        mix_row(dest + rod_x1, off + rod_x1, on + rod_x1, rod_x2 - rod_x1, rod_level);
        mix_row(dest + rod_x2, off + rod_x2, on + rod_x2, count - rod_x2, halo_level);
        dest += stride;
    }
}

// Move the tubes towards their new level
static void fill_timer_cb(lv_timer_t* timer)
{
    uint8_t busy = 0;

    for (uint8_t i = 0; i < NUM_ROWS; i++)
    {
        RowWidget* row = &rows[i];

        if (row->in_use && (row->shown_fill != row->fill))
        {
            float diff = row->fill - row->shown_fill;
            row->shown_fill = (fabsf(diff) < 0.06f) ? row->fill : (row->shown_fill + (diff * 0.35f));
            lv_obj_invalidate(row->bar);
            busy = 1;
        }
    }

    if (!busy)
    {
        lv_timer_pause(fill_timer);
    }
}

static void page_step_event(lv_event_t* e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    ui_tubes_open_page((current_page + TUBES_PAGE_LAST + step) % TUBES_PAGE_LAST);
}

static void footer_event(lv_event_t* e)
{
    FooterWidget* widget = (FooterWidget*)lv_event_get_user_data(e);

    set_value(widget->def.param, is_on(widget->def.param) ? 0 : 1, 1);
}

static void done_event(lv_event_t* e)
{
    // make sure the last change goes out before the preset is saved
    send_pending();
    action_close_settings_page(e);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Exact value entry. Tap a number to type any value
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static void format_value(char* dest, size_t len, float value, uint8_t decimals)
{
    // values are small, so this always fits. A failure shows nothing
    int written = snprintf(dest, len, "%.*f", decimals, value);

    if ((written < 0) || (written >= (int)len))
    {
        dest[0] = 0;
    }
    else if (strtof(dest, NULL) == 0.0f)
    {
        // avoid "-0"
        snprintf(dest, len, (decimals == 0) ? "0" : "0.0");
    }
}

static void value_event(lv_event_t* e)
{
    RowWidget* row = (RowWidget*)lv_event_get_user_data(e);
    char text[64];
    char min[16];
    char max[16];

    if (!row->in_use || (row->def.kind == ROW_SELECT))
    {
        return;
    }

    entry_param = row->def.param;
    snprintf(min, sizeof(min), "%g", value_min[entry_param]);
    snprintf(max, sizeof(max), "%g", value_max[entry_param]);
    snprintf(text, sizeof(text), "%s: %s to %s %s", row->def.name, min, max, (row->def.unit != NULL) ? row->def.unit : "");
    lv_label_set_text(entry_title, text);

    snprintf(text, sizeof(text), "%g", roundf(values[entry_param] * 10.0f) / 10.0f);
    lv_textarea_set_text(entry_text, text);
    set_hidden(entry_panel, 0);
}

static void entry_event(lv_event_t* e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if ((code != LV_EVENT_READY) && (code != LV_EVENT_CANCEL))
    {
        return;
    }

    const char* text = lv_textarea_get_text(entry_text);
    char* end;
    float value = strtof(text, &end);

    set_hidden(entry_panel, 1);

    if ((code == LV_EVENT_READY) && (entry_param != PARAM_NONE) && (end != text))
    {
        set_value(entry_param, value, 1);
    }

    entry_param = PARAM_NONE;
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Update the effect page widgets from the local values
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static void refresh_row(RowWidget* row)
{
    const RowDef* def = &row->def;
    float value = values[def->param];
    char number[16] = "";
    char sub[24] = "";
    uint8_t at_min = 0;
    uint8_t at_max = 0;
    float fill = 0;

    set_text(row->name, def->name);
    set_hidden(row->choice, def->kind != ROW_SELECT);
    set_text(lv_obj_get_child(row->down, 0), (def->kind == ROW_SELECT) ? LV_SYMBOL_LEFT : LV_SYMBOL_DOWN);
    set_text(lv_obj_get_child(row->up, 0), (def->kind == ROW_SELECT) ? LV_SYMBOL_RIGHT : LV_SYMBOL_UP);

    switch (def->kind)
    {
        case ROW_SELECT:
        {
            uint8_t index = get_index(def->param, def->option_count);

            set_text(row->choice, def->options[index]);
            fill = index;
        } break;

        case ROW_UNIT:
        {
            float min = value_min[def->param];
            float max = value_max[def->param];

            format_value(number, sizeof(number), value, (value == roundf(value)) ? 0 : ((def->decimals > 0) ? def->decimals : 1));
            snprintf(sub, sizeof(sub), "%s", def->unit);
            fill = (max > min) ? (((value - min) / (max - min)) * 10.0f) : 0.0f;
            at_min = value <= min;
            at_max = value >= max;
        } break;

        case ROW_LINEAR:    // fallthrough
        case ROW_LIST:
        {
            float step = value_to_step(def);

            fill = step;
            at_min = step <= min_step(def);
            at_max = step >= 10.0f;
            format_value(number, sizeof(number), step, (step == roundf(step)) ? 0 : 1);

            if (def->show_middle && (step == 5.0f))
            {
                snprintf(sub, sizeof(sub), "middle");
            }
            else if (def->unit != NULL)
            {
                char text[10];

                if ((strcmp(def->unit, "Hz") == 0) && (value >= 1000.0f))
                {
                    snprintf(sub, sizeof(sub), "%g kHz", roundf(value / 100.0f) / 10.0f);
                }
                else
                {
                    format_value(text, sizeof(text), value, def->decimals);
                    snprintf(sub, sizeof(sub), "%s%s%s", text, ((def->unit[0] == 0) || (def->unit[0] == '%')) ? "" : " ", def->unit);
                }
            }
        } break;
    }

    set_text(row->number, number);
    set_text(row->sub, sub);

    if (fill != row->fill)
    {
        row->fill = fill;

        if (def->kind == ROW_SELECT)
        {
            // only the dots, no movement
            row->shown_fill = fill;
            lv_obj_invalidate(row->bar);
        }
        else
        {
            lv_timer_resume(fill_timer);
        }
    }

    lv_obj_t* down_icon = lv_obj_get_child(row->down, 0);
    lv_obj_t* up_icon = lv_obj_get_child(row->up, 0);
    set_text_color(down_icon, at_min ? COL_PRESSED : COL_WHITE);
    set_text_color(up_icon, at_max ? COL_PRESSED : COL_WHITE);
}

static void refresh_pages(void)
{
    RowDef row_defs[NUM_ROWS];
    FooterDef footer_defs[NUM_FOOTER_BTNS];
    uint8_t row_count = get_rows(current_page, row_defs);
    uint8_t footer_count = get_footer(current_page, footer_defs);
    uint8_t page_on = page_is_on();
    static uint8_t last_page_on = 0;

    set_text(page_title, page_names[current_page]);

    for (uint8_t i = 0; i < NUM_ROWS; i++)
    {
        rows[i].in_use = i < row_count;
        set_hidden(rows[i].cont, !rows[i].in_use);

        if (rows[i].in_use)
        {
            lv_obj_set_x(rows[i].cont, ((SCREEN_W - (row_count * COL_W)) / 2) + (i * COL_W));

            if ((rows[i].def.param != row_defs[i].param) || (rows[i].def.kind != row_defs[i].kind))
            {
                // a different control, so fill from empty
                rows[i].fill = -1.0f;
                rows[i].shown_fill = 0.0f;
                lv_obj_invalidate(rows[i].bar);
            }
            else if (page_on != last_page_on)
            {
                lv_obj_invalidate(rows[i].bar);
            }

            rows[i].def = row_defs[i];
            refresh_row(&rows[i]);
        }
    }
    last_page_on = page_on;

    for (uint8_t i = 0; i < NUM_FOOTER_BTNS; i++)
    {
        set_hidden(footer[i].btn, i >= footer_count);

        if (i < footer_count)
        {
            footer[i].def = footer_defs[i];
            uint8_t on = is_on(footer_defs[i].param);
            uint8_t lit = on && !footer_defs[i].is_choice;

            set_text(footer[i].label, on ? footer_defs[i].text_on : footer_defs[i].text_off);
            set_bg(footer[i].btn, lit ? COL_GLOW : COL_PANEL);
            set_text_color(footer[i].label, lit ? COL_DARK_TEXT : COL_TEXT_DIM);
        }
    }
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Update the main screen tiles from the local values
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static uint8_t tile_is_on(uint8_t id)
{
    switch (id)
    {
        case TILE_EQ:   return 1;
        case TILE_CAB:  return get_index(TONEX_PARAM_CABINET_TYPE, COUNT(cab_names)) != TONEX_CABINET_DISABLED;
        default:        return is_on(tile_defs[id].enable_param);
    }
}

static void refresh_tiles(void)
{
    uint8_t order[NUM_TILES];
    uint8_t n = 0;
    uint8_t gate_post = is_on(TONEX_PARAM_NOISE_GATE_POST);
    uint8_t comp_post = is_on(TONEX_PARAM_COMP_POST);
    uint8_t eq_post = is_on(TONEX_PARAM_EQ_POST);
    uint8_t mod_post = is_on(TONEX_PARAM_MODULATION_POST);
    uint8_t delay_post = is_on(TONEX_PARAM_DELAY_POST);
    uint8_t reverb_last = is_on(TONEX_PARAM_REVERB_POSITION);

    // same order as the signal chain, matching tonex_update_icon_order()
    if (!gate_post)   order[n++] = TILE_GATE;
    if (!comp_post)   order[n++] = TILE_COMP;
    if (!mod_post)    order[n++] = TILE_MOD;
    if (!delay_post)  order[n++] = TILE_DELAY;
    if (!eq_post)     order[n++] = TILE_EQ;
    order[n++] = TILE_AMP;
    order[n++] = TILE_CAB;
    if (eq_post)      order[n++] = TILE_EQ;
    if (gate_post)    order[n++] = TILE_GATE;
    if (comp_post)    order[n++] = TILE_COMP;
    if (!reverb_last) order[n++] = TILE_REVERB;
    if (mod_post)     order[n++] = TILE_MOD;
    if (delay_post)   order[n++] = TILE_DELAY;
    if (reverb_last)  order[n++] = TILE_REVERB;

    for (uint8_t i = 0; i < NUM_TILES; i++)
    {
        uint8_t id = order[i];
        uint8_t on = tile_is_on(id);

        lv_obj_set_x(tiles[id].btn, i * (SCREEN_W / NUM_TILES));
        set_bg(tiles[id].bar, on ? COL_GLOW : COL_BAR_OFF);
        set_text_color(tiles[id].name, on ? COL_WHITE : COL_TEXT_OFF);
    }
}

static void refresh_widgets(void)
{
    refresh_tiles();
    refresh_pages();
}

static void sync_timer_cb(lv_timer_t* timer)
{
    static uint8_t first_run = 1;

    if (sync_values() || first_run)
    {
        if (first_run)
        {
            // decoding needs more stack than the start up task has
            first_run = 0;
            init_glow_levels();
            load_scene();
            load_picture(&bar_picture, bar_off_start, bar_off_end, bar_on_start, bar_on_end);
            lv_obj_invalidate(scene);
        }
        refresh_widgets();
    }
}

/****************************************************************************
* NAME:        
* DESCRIPTION: The glow of the main scene
* PARAMETERS:  
* RETURN:      
* NOTES:       Follows the gain, and beats with the tempo
*****************************************************************************/
static uint8_t get_glow(void)
{
    static uint32_t beat_start = 0;
    float glow = 0.15f;
    float bpm = values[TONEX_GLOBAL_BPM];

    if (is_on(TONEX_PARAM_MODEL_AMP_ENABLE))
    {
        glow = 0.5f + (0.05f * LV_CLAMP(0.0f, values[TONEX_PARAM_MODEL_GAIN], 10.0f));
    }

    if ((bpm >= 20.0f) && (control_get_config_item_int(CONFIG_ITEM_DISABLE_BPM_FLASHER) == 0))
    {
        uint32_t period = (uint32_t)(60000.0f / bpm);

        if (lv_tick_elaps(beat_start) >= (2 * period))
        {
            // was not running
            beat_start = lv_tick_get();
        }
        else if (lv_tick_elaps(beat_start) >= period)
        {
            beat_start += period;
        }

        // bright on the beat, then settles
        float left = 1.0f - ((float)lv_tick_elaps(beat_start) / period);
        glow *= 0.72f + (0.28f * left * left);
    }

    if (preset_changed)
    {
        uint32_t elapsed = lv_tick_elaps(preset_change_tick);

        if (elapsed < GLOW_DIP_MS)
        {
            glow *= 1.0f - ((float)elapsed / GLOW_DIP_MS);
        }
        else if (elapsed < (GLOW_DIP_MS + GLOW_WARM_MS))
        {
            float warm = (float)(elapsed - GLOW_DIP_MS) / GLOW_WARM_MS;
            glow *= warm * warm * (3.0f - (2.0f * warm));
        }
        else
        {
            preset_changed = 0;
        }
    }

    return (uint8_t)lroundf(glow * GLOW_MAX);
}

static void scene_draw_event(lv_event_t* e)
{
    lv_area_t coords;
    lv_area_t area;
    uint16_t* dest;
    lv_coord_t stride;

    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK)
    {
        // nothing below needs to be drawn
        lv_cover_check_info_t* info = lv_event_get_param(e);
        lv_obj_get_coords(scene, &coords);

        if ((info->res != LV_COVER_RES_MASKED) && (scene_picture.off != NULL) && _lv_area_is_in(info->area, &coords, 0))
        {
            info->res = LV_COVER_RES_COVER;
        }
        return;
    }

    if (!get_draw_area(e, &scene_picture, &coords, &area, &dest, &stride))
    {
        return;
    }

    for (lv_coord_t y = area.y1; y <= area.y2; y++)
    {
        size_t offset = ((size_t)(y - coords.y1) * SCREEN_W) + (area.x1 - coords.x1);
        mix_row(dest, scene_picture.off + offset, scene_picture.on + offset, lv_area_get_width(&area), glow_level);
        dest += stride;
    }
}

static void refresh_status(void)
{
    // the generated status pictures are not shown, but still hold the state
    lv_obj_t* const connected[NUM_STATUS] = {objects.ui_wi_fi_status_conn, objects.ui_bt_status_conn, objects.ui_hub_status_conn};
    const char* description = lv_textarea_get_text(objects.ui_preset_details_text_area);

    for (uint8_t i = 0; i < NUM_STATUS; i++)
    {
        set_hidden(status_labels[i], lv_obj_has_flag(connected[i], LV_OBJ_FLAG_HIDDEN));
    }
    set_hidden(no_pedal_label, !lv_obj_has_flag(objects.ui_usb_status_ok, LV_OBJ_FLAG_HIDDEN));

    set_hidden(objects.ui_preset_details_text_area, !edit_mode && ((description[0] == 0) || (strcmp(description, "Preset Description...") == 0)));
}

static void glow_timer_cb(lv_timer_t* timer)
{
    if (lv_scr_act() != objects.screen1)
    {
        return;
    }

    refresh_status();

    uint8_t level = get_glow();
    if (level != glow_level)
    {
        glow_level = level;

        for (uint8_t i = 0; i < glow_area_count; i++)
        {
            lv_area_t area = glow_areas[i];
            lv_area_move(&area, scene->coords.x1, scene->coords.y1);
            lv_obj_invalidate_area(scene, &area);
        }
    }
}

static void show_scene(uint8_t id)
{
    if (id != scene_id)
    {
        scene_id = id;
        load_scene();
        lv_obj_invalidate(scene);
    }
    set_hidden(objects.ui_skins, id != SCENE_AMP);
}

static void scene_event(lv_event_t* e)
{
    nvs_handle_t handle;

    if (edit_mode || was_swipe())
    {
        return;
    }

    saved_scene_id = (scene_id == SCENE_AMP) ? SCENE_TUBES : SCENE_AMP;
    show_scene(saved_scene_id);

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK)
    {
        if (nvs_set_u8(handle, NVS_SCENE, saved_scene_id) == ESP_OK)
        {
            nvs_commit(handle);
        }
        nvs_close(handle);
    }
}

static void load_saved_scene(void)
{
    nvs_handle_t handle;

    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK)
    {
        if ((nvs_get_u8(handle, NVS_SCENE, &saved_scene_id) != ESP_OK) || (saved_scene_id > SCENE_TUBES))
        {
            saved_scene_id = SCENE_AMP;
        }
        nvs_close(handle);
    }
    scene_id = saved_scene_id;
    set_hidden(objects.ui_skins, scene_id != SCENE_AMP);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Event handlers for the main screen
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
static void tile_event(lv_event_t* e)
{
    uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);

    if (was_swipe())
    {
        return;
    }

    if ((code == LV_EVENT_LONG_PRESSED) || ((code == LV_EVENT_SHORT_CLICKED) && (id == TILE_EQ)))
    {
        // the new screen must not see the release of this press
        lv_indev_wait_release(lv_indev_get_act());
        ui_tubes_open_page(tile_defs[id].page);
    }
    else if (code == LV_EVENT_SHORT_CLICKED)
    {
        if (id == TILE_CAB)
        {
            set_value(TONEX_PARAM_CABINET_TYPE, tile_is_on(id) ? TONEX_CABINET_DISABLED : TONEX_CABINET_TONE_MODEL, 1);
        }
        else
        {
            set_value(tile_defs[id].enable_param, tile_is_on(id) ? 0 : 1, 1);
        }
    }
}

static void side_button_event(lv_event_t* e)
{
    uint8_t next = lv_event_get_current_target(e) == side_btns[1];

    if (was_swipe())
    {
        return;
    }

    if (edit_mode)
    {
        next ? action_amp_skin_next(e) : action_amp_skin_previous(e);
    }
    else
    {
        next ? action_next_clicked(e) : action_previous_clicked(e);
    }
}

static void gear_event(lv_event_t* e)
{
    // handles all modeller types
    action_show_settings_page(e);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Restyle the generated main screen
* PARAMETERS:  
* RETURN:      
* NOTES:       The generated objects stay in use, so the code that updates them is unchanged
*****************************************************************************/
static void clear_panel(lv_obj_t* obj)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
}

static void place_row_container(lv_obj_t* cont, lv_coord_t gap)
{
    clear_panel(cont);
    lv_obj_set_size(cont, LV_SIZE_CONTENT, TOP_LINE_H);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cont, gap, 0);
}

static void style_header_label(lv_obj_t* label)
{
    lv_obj_set_width(label, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(label, &ui_font_tubes_26, 0);
    lv_obj_set_style_text_color(label, COL_TEXT_DIM, 0);
}

static void init_main_screen(void)
{
    lv_obj_t* parent = objects.ui_touch_gesture_container;

    lv_obj_set_style_bg_color(objects.screen1, COL_BLACK, 0);

    // the picture, behind everything else. Tap to change it
    scene = make_box(parent, 0, SCENE_Y, SCREEN_W, SCENE_H);
    lv_obj_add_flag(scene, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_to_index(scene, 0);
    lv_obj_add_event_cb(scene, scene_draw_event, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(scene, scene_draw_event, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(scene, scene_event, LV_EVENT_SHORT_CLICKED, NULL);

    // the amp or pedal stands on the shelf
    lv_obj_set_size(objects.ui_skins, 460, 143);
    lv_obj_set_pos(objects.ui_skins, (SCREEN_W - 460) / 2, SHELF_Y - 143);
    lv_obj_clear_flag(objects.ui_skins, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(objects.ui_skin_image, LV_ALIGN_BOTTOM_MID, 0, 0);

    // the logo, title and status pictures stay hidden, as does the flashing square: the tubes show the tempo
    set_hidden(objects.ui_top_panel, 1);

    // top line, left: preset number, bank, tempo
    lv_obj_t* info = make_box(parent, 24, 0, 460, TOP_LINE_H);
    place_row_container(info, 24);
    preset_number_label = make_label(info, &ui_font_tubes_26, COL_TEXT_DIM, "");

    lv_obj_set_parent(objects.ui_bank_container, info);
    place_row_container(objects.ui_bank_container, 8);
    style_header_label(objects.ui_bank_title_label);
    style_header_label(objects.ui_bank_value_label);

    lv_obj_set_parent(objects.ui_bpm_container, info);
    place_row_container(objects.ui_bpm_container, 8);
    lv_obj_move_to_index(objects.ui_bpm_value_label, 0);
    style_header_label(objects.ui_bpm_title_label);
    style_header_label(objects.ui_bpm_value_label);
    lv_obj_set_parent(objects.ui_bpm_indicator, objects.ui_top_panel);

    // top line, right: tuner (Tonex One Plus only), connections, settings
    lv_obj_t* status = make_box(parent, SCREEN_W - SIDE_BTN_W - 300, 0, 300, TOP_LINE_H);
    place_row_container(status, 16);
    lv_obj_set_width(status, 300);
    lv_obj_set_flex_align(status, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_parent(objects.ui_tuner_button, status);
    lv_img_set_size_mode(objects.ui_tuner_button, LV_IMG_SIZE_MODE_REAL);
    lv_img_set_zoom(objects.ui_tuner_button, TUNER_ZOOM);
    lv_obj_set_ext_click_area(objects.ui_tuner_button, 12);
    no_pedal_label = make_label(status, &ui_font_tubes_26, COL_GLOW, "No pedal");

    static const char* const symbols[NUM_STATUS] = {LV_SYMBOL_WIFI, LV_SYMBOL_BLUETOOTH, LV_SYMBOL_USB};
    for (uint8_t i = 0; i < NUM_STATUS; i++)
    {
        status_labels[i] = make_label(status, &lv_font_montserrat_24, COL_TEXT_DIM, symbols[i]);
        set_hidden(status_labels[i], 1);
    }

    lv_obj_t* gear = make_button(parent, SCREEN_W - SIDE_BTN_W, 0, SIDE_BTN_W, TOP_LINE_H, COL_BLACK);
    lv_obj_center(make_label(gear, &lv_font_montserrat_30, COL_WHITE, LV_SYMBOL_SETTINGS));
    lv_obj_add_event_cb(gear, gear_event, LV_EVENT_CLICKED, NULL);

    // previous, preset name, next
    lv_obj_set_width(objects.ui_preset_heading_label, NAME_W);
    lv_obj_set_style_text_color(objects.ui_preset_heading_label, COL_WHITE, 0);
    lv_label_set_long_mode(objects.ui_preset_heading_label, LV_LABEL_LONG_DOT);

    for (uint8_t i = 0; i < 2; i++)
    {
        side_btns[i] = make_button(parent, (i == 0) ? 0 : (SCREEN_W - SIDE_BTN_W), TOP_LINE_H, SIDE_BTN_W, SCENE_Y - TOP_LINE_H, COL_BLACK);
        lv_obj_center(make_label(side_btns[i], &lv_font_montserrat_36, COL_WHITE, (i == 0) ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT));
        lv_obj_add_event_cb(side_btns[i], side_button_event, LV_EVENT_CLICKED, NULL);
    }

    lv_obj_t* description = objects.ui_preset_details_text_area;
    clear_panel(description);
    lv_obj_set_pos(description, (SCREEN_W - NAME_W) / 2, 118);
    lv_obj_set_size(description, NAME_W, 36);
    lv_textarea_set_one_line(description, true);
    lv_textarea_set_align(description, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_style_text_font(description, &ui_font_tubes_22, 0);
    lv_obj_set_style_text_color(description, COL_TEXT_DIM, 0);

    // bottom: one tile per effect. These live in the Tonex panel, so they are swapped out
    // with it when another type of modeller is connected
    lv_obj_t* panel = objects.ui_bottom_panel_tonex;
    clear_panel(panel);
    lv_obj_set_pos(panel, 0, SCREEN_H - TILES_H);
    lv_obj_set_size(panel, SCREEN_W, TILES_H);

    for (uint32_t i = 0; i < lv_obj_get_child_cnt(panel); i++)
    {
        set_hidden(lv_obj_get_child(panel, i), 1);
    }

    for (uint8_t i = 0; i < NUM_TILES; i++)
    {
        TileWidget* tile = &tiles[i];
        tile->btn = make_button(panel, i * (SCREEN_W / NUM_TILES), 0, SCREEN_W / NUM_TILES, TILES_H, COL_BLACK);
        tile->name = make_label(tile->btn, &ui_font_tubes_26, COL_TEXT_OFF, tile_defs[i].name);
        tile->bar = make_box(tile->btn, 0, 0, 52, 5);
        lv_obj_set_style_radius(tile->bar, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(tile->bar, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tile->bar, COL_BAR_OFF, 0);
        lv_obj_align(tile->name, LV_ALIGN_CENTER, 0, -6);
        lv_obj_align(tile->bar, LV_ALIGN_CENTER, 0, 22);
        lv_obj_add_event_cb(tile->btn, tile_event, LV_EVENT_SHORT_CLICKED, (void*)(uintptr_t)i);
        lv_obj_add_event_cb(tile->btn, tile_event, LV_EVENT_LONG_PRESSED, (void*)(uintptr_t)i);
    }

    // edit mode bar, covers the tiles
    edit_panel = make_box(parent, 0, SCREEN_H - TILES_H, SCREEN_W, TILES_H);
    lv_obj_add_flag(edit_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(edit_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(edit_panel, COL_PANEL, 0);
    lv_obj_align(make_label(edit_panel, &ui_font_tubes_26, COL_WHITE, "Arrows change the picture. Tap the text to edit it."), LV_ALIGN_LEFT_MID, 24, 0);
    lv_obj_t* save = make_button(edit_panel, SCREEN_W - 180, 0, 180, TILES_H, COL_GLOW);
    lv_obj_center(make_label(save, &ui_font_tubes_26, COL_DARK_TEXT, "Save"));
    lv_obj_add_event_cb(save, action_save_skin_edit, LV_EVENT_CLICKED, NULL);
    set_hidden(edit_panel, 1);

    // leave the description visible while typing
    lv_obj_set_size(objects.ui_entry_keyboard, SCREEN_W, KEYBOARD_H);
    lv_obj_align(objects.ui_entry_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);

    // these must stay on top
    lv_obj_move_foreground(objects.ui_debug_text_area);
    lv_obj_move_foreground(objects.ui_entry_keyboard);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: Create the effect pages
* PARAMETERS:  
* RETURN:      
* NOTES:       One set of widgets is shared by all pages
*****************************************************************************/
static void init_row(RowWidget* row)
{
    lv_obj_t* cont = make_box(page_screen, 0, HEADER_H, COL_W, SCREEN_H - HEADER_H);
    row->cont = cont;
    row->fill = -1;
    row->def.param = PARAM_NONE;

    row->bar = make_box(cont, 0, BAR_Y - HEADER_H, COL_W, BAR_H);
    lv_obj_add_event_cb(row->bar, bar_draw_event, LV_EVENT_DRAW_MAIN, row);

    row->choice = make_label(cont, &ui_font_tubes_34, COL_WHITE, "");
    lv_obj_set_width(row->choice, COL_W);
    lv_obj_set_style_text_align(row->choice, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(row->choice, LV_ALIGN_BOTTOM_MID, 0, -244);

    // tap the number to type an exact value
    lv_obj_t* value = make_box(cont, 0, 0, COL_W, BAR_Y - HEADER_H + 40);
    lv_obj_add_flag(value, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(value, value_event, LV_EVENT_CLICKED, row);
    row->number = make_label(value, &ui_font_tubes_52, COL_WHITE, "");
    lv_obj_align(row->number, LV_ALIGN_CENTER, 0, -14);

    row->name = make_label(cont, &ui_font_tubes_26, COL_WHITE, "");
    lv_obj_align(row->name, LV_ALIGN_TOP_MID, 0, 282);
    row->sub = make_label(cont, &ui_font_tubes_22, COL_TEXT_DIM, "");
    lv_obj_align(row->sub, LV_ALIGN_TOP_MID, 0, 314);

    row->down = make_button(cont, 8, 352, 70, 64, COL_PANEL);
    row->up = make_button(cont, 82, 352, 70, 64, COL_PANEL);

    lv_obj_t* btns[2] = {row->down, row->up};
    for (uint8_t i = 0; i < 2; i++)
    {
        lv_obj_set_style_radius(btns[i], 10, 0);
        lv_obj_center(make_label(btns[i], &lv_font_montserrat_30, COL_WHITE, ""));
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_SHORT_CLICKED, row);
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_LONG_PRESSED, row);
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_LONG_PRESSED_REPEAT, row);
    }
}

static void init_pages(void)
{
    page_screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(page_screen);
    lv_obj_set_size(page_screen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_opa(page_screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(page_screen, COL_BLACK, 0);
    lv_obj_clear_flag(page_screen, LV_OBJ_FLAG_SCROLLABLE);

    for (uint8_t i = 0; i < NUM_ROWS; i++)
    {
        init_row(&rows[i]);
    }

    // header: done, page, options
    lv_obj_t* done = make_button(page_screen, 0, 0, 108, HEADER_H, COL_BLACK);
    lv_obj_center(make_label(done, &ui_font_tubes_26, COL_GLOW, "Done"));
    lv_obj_add_event_cb(done, done_event, LV_EVENT_CLICKED, NULL);

    lv_obj_t* previous = make_button(page_screen, 108, 0, 60, HEADER_H, COL_BLACK);
    lv_obj_center(make_label(previous, &lv_font_montserrat_30, COL_WHITE, LV_SYMBOL_LEFT));
    lv_obj_add_event_cb(previous, page_step_event, LV_EVENT_CLICKED, (void*)(intptr_t)-1);

    lv_obj_t* title = make_box(page_screen, 168, 0, 110, HEADER_H);
    page_title = make_label(title, &ui_font_tubes_34, COL_WHITE, "");
    lv_obj_center(page_title);

    lv_obj_t* next = make_button(page_screen, 278, 0, 60, HEADER_H, COL_BLACK);
    lv_obj_center(make_label(next, &lv_font_montserrat_30, COL_WHITE, LV_SYMBOL_RIGHT));
    lv_obj_add_event_cb(next, page_step_event, LV_EVENT_CLICKED, (void*)(intptr_t)1);

    lv_obj_t* options = make_box(page_screen, 338, 0, SCREEN_W - 338 - 8, HEADER_H);
    lv_obj_set_flex_flow(options, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(options, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(options, 4, 0);

    for (uint8_t i = 0; i < NUM_FOOTER_BTNS; i++)
    {
        footer[i].btn = make_button(options, 0, 0, LV_SIZE_CONTENT, 46, COL_PANEL);
        lv_obj_set_style_radius(footer[i].btn, 10, 0);
        lv_obj_set_style_pad_hor(footer[i].btn, 9, 0);
        footer[i].label = make_label(footer[i].btn, &ui_font_tubes_22, COL_TEXT_DIM, "");
        lv_obj_align(footer[i].label, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_event_cb(footer[i].btn, footer_event, LV_EVENT_CLICKED, &footer[i]);
    }

    // exact value entry
    entry_panel = make_box(page_screen, 0, 0, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(entry_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(entry_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(entry_panel, COL_BLACK, 0);

    entry_title = make_label(entry_panel, &ui_font_tubes_26, COL_WHITE, "");
    lv_obj_set_pos(entry_title, 24, 30);

    entry_text = lv_textarea_create(entry_panel);
    lv_textarea_set_one_line(entry_text, true);
    lv_textarea_set_max_length(entry_text, 8);
    lv_textarea_set_accepted_chars(entry_text, "0123456789.-+");
    lv_obj_set_pos(entry_text, 500, 12);
    lv_obj_set_width(entry_text, 276);
    lv_obj_set_style_text_font(entry_text, &ui_font_tubes_46, 0);

    lv_obj_t* keyboard = lv_keyboard_create(entry_panel);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_NUMBER);
    lv_keyboard_set_textarea(keyboard, entry_text);
    lv_obj_set_size(keyboard, SCREEN_W, 380);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(keyboard, &lv_font_montserrat_30, 0);
    lv_obj_add_event_cb(keyboard, entry_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, entry_event, LV_EVENT_CANCEL, NULL);
    set_hidden(entry_panel, 1);
}

/****************************************************************************
* NAME:        
* DESCRIPTION: 
* PARAMETERS:  
* RETURN:      
* NOTES:       
*****************************************************************************/
void ui_tubes_init(void)
{
    ESP_LOGI(TAG, "Init");

    send_timer = lv_timer_create(send_timer_cb, SEND_DELAY_MS, NULL);
    lv_timer_pause(send_timer);

    fill_timer = lv_timer_create(fill_timer_cb, FILL_PERIOD_MS, NULL);

    init_main_screen();
    load_saved_scene();
    init_pages();
    ui_tubes_set_preset_text("");

    // this runs in the start up task, which has a small stack. The first refresh is
    // left to the display task, before it draws anything
    lv_timer_create(glow_timer_cb, GLOW_PERIOD_MS, NULL);
    lv_timer_ready(lv_timer_create(sync_timer_cb, SYNC_PERIOD_MS, NULL));
}

void ui_tubes_refresh(void)
{
    if (sync_values())
    {
        refresh_widgets();
    }
}

void ui_tubes_show_pages(void)
{
    refresh_pages();
    lv_scr_load_anim(page_screen, LV_SCR_LOAD_ANIM_FADE_IN, 0, 0, false);
}

void ui_tubes_open_page(uint8_t page)
{
    if (page >= TUBES_PAGE_LAST)
    {
        return;
    }

    if ((page != current_page) || (lv_scr_act() != page_screen))
    {
        current_page = page;

        // the tubes light up from empty
        for (uint8_t i = 0; i < NUM_ROWS; i++)
        {
            rows[i].def.param = PARAM_NONE;
        }
    }

    refresh_pages();

    if (lv_scr_act() != page_screen)
    {
        ui_tubes_show_pages();
    }
}

static void slide_cb(void* obj, int32_t value)
{
    lv_obj_set_style_translate_x(obj, value, 0);
}

static void slide_name(int dir)
{
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, objects.ui_preset_heading_label);
    lv_anim_set_exec_cb(&anim, slide_cb);
    lv_anim_set_time(&anim, SLIDE_MS);
    lv_anim_set_values(&anim, dir * SLIDE_DISTANCE, 0);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

void ui_tubes_set_preset_text(const char* text)
{
    static const lv_font_t* const fonts[] = {&ui_font_tubes_82, &ui_font_tubes_64, &ui_font_tubes_46};
    char number[24];
    const char* name = text;
    const char* separator = strstr(text, ": ");
    lv_obj_t* label = objects.ui_preset_heading_label;

    // split "<number>: <name>"
    if (separator != NULL)
    {
        int new_number = atoi(text);

        snprintf(number, sizeof(number), "Preset %d", new_number);
        name = separator + 2;
        lv_label_set_text(preset_number_label, number);

        if (new_number != preset_number)
        {
            // the name slides in from the side of the button pressed, and the tubes go dark and warm up
            slide_name((new_number > preset_number) ? 1 : -1);
            preset_number = new_number;
            preset_changed = 1;
            preset_change_tick = lv_tick_get();
        }
    }
    set_hidden(preset_number_label, lv_label_get_text(preset_number_label)[0] == 0);

    // use the largest font that fits. Only the smallest has accented letters
    uint8_t plain = 1;
    for (const char* c = name; *c != 0; c++)
    {
        plain &= ((uint8_t)*c < 0x80);
    }

    const lv_font_t* font = fonts[COUNT(fonts) - 1];
    for (uint8_t i = 0; plain && (i < COUNT(fonts)); i++)
    {
        lv_point_t size;
        lv_txt_get_size(&size, name, fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

        if (size.x <= (NAME_W - 4))
        {
            font = fonts[i];
            break;
        }
    }

    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_height(label, font->line_height);
    lv_label_set_text(label, name);
    lv_obj_set_pos(label, (SCREEN_W - NAME_W) / 2, NAME_CENTER_Y - (font->line_height / 2));
}

void ui_tubes_set_edit_mode(uint8_t enable)
{
    edit_mode = enable;

    // the side buttons change the picture instead of the preset
    set_hidden(objects.ui_left_arrow, 1);
    set_hidden(objects.ui_right_arrow, 1);
    set_hidden(objects.ui_ok_tick, 1);
    set_hidden(edit_panel, !enable);

    // the picture must be visible to change it
    show_scene(enable ? SCENE_AMP : saved_scene_id);

    for (uint8_t i = 0; i < 2; i++)
    {
        lv_obj_set_style_text_color(lv_obj_get_child(side_btns[i], 0), enable ? COL_GLOW : COL_WHITE, 0);
    }
}
