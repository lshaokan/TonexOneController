/*
 "Stage" look for the 800x480 displays.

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
#include "ui_stage.h"

static const char *TAG = "app_ui_stage";

LV_FONT_DECLARE(ui_font_stage_26);
LV_FONT_DECLARE(ui_font_stage_30);
LV_FONT_DECLARE(ui_font_stage_48);
LV_FONT_DECLARE(ui_font_stage_64);
LV_FONT_DECLARE(ui_font_stage_96);

// layout
#define SCREEN_W            800
#define SCREEN_H            480
#define HEADER_H            72
#define TILES_H             108
#define SIDE_BTN_W          92
#define TAB_H               60
#define FOOTER_H            68
#define ROW_H               68
#define NUM_ROWS            5
#define NUM_TILES           8
#define NUM_FOOTER_BTNS     4
#define BAR_SEGMENTS        10
#define BAR_GAP             4

// colours
#define COL_BLACK           lv_color_hex(0x000000)
#define COL_WHITE           lv_color_hex(0xFFFFFF)
#define COL_PANEL           lv_color_hex(0x15181B)
#define COL_TILE_OFF        lv_color_hex(0x1C2024)
#define COL_BUTTON          lv_color_hex(0x262C31)
#define COL_PRESSED         lv_color_hex(0x46505A)
#define COL_TEXT_DIM        lv_color_hex(0xB9C3CA)
#define COL_DARK_TEXT       lv_color_hex(0x0A0A0A)
#define COL_EDIT            lv_color_hex(0x39B6FF)

// timing
#define SEND_DELAY_MS       200     // wait for button presses to settle before sending to the pedal
#define SYNC_PERIOD_MS      250     // how often to check for values changed elsewhere (MIDI, web, footswitch)
#define HOLD_MS             800     // ignore the stored value for this long after sending a new one
#define STEP_REPEATS        3       // when a button is held, a 1 to 10 control moves on every 3rd repeat
#define FAST_REPEATS        8       // when a button is held for this many repeats, unit controls speed up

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
    int8_t value;           // -1: toggle. Otherwise the value set by this button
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
    lv_obj_t* value_cont;
    lv_obj_t* number;
    lv_obj_t* sub;
    RowDef def;
    float fill;             // 0 to 10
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
    lv_obj_t* state;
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
    uint32_t color;
    uint8_t page;
    uint16_t enable_param;
} TileDef;

static const TileDef tile_defs[NUM_TILES] =
{
    {"Gate",   0xA78BFF, STAGE_PAGE_GATE,   TONEX_PARAM_NOISE_GATE_ENABLE},
    {"Comp",   0xFFD23F, STAGE_PAGE_COMP,   TONEX_PARAM_COMP_ENABLE},
    {"Amp",    0xFF6A4D, STAGE_PAGE_AMP,    TONEX_PARAM_MODEL_AMP_ENABLE},
    {"Cab",    0xFFA033, STAGE_PAGE_AMP,    TONEX_PARAM_CABINET_TYPE},
    {"EQ",     0x39B6FF, STAGE_PAGE_EQ,     PARAM_NONE},
    {"Mod",    0xFF8AD1, STAGE_PAGE_MOD,    TONEX_PARAM_MODULATION_ENABLE},
    {"Delay",  0x3FD9B4, STAGE_PAGE_DELAY,  TONEX_PARAM_DELAY_ENABLE},
    {"Reverb", 0x8FB4FF, STAGE_PAGE_REVERB, TONEX_PARAM_REVERB_ENABLE},
};

static const char* const page_names[STAGE_PAGE_LAST] = {"Gate", "Comp", "Amp", "EQ", "Mod", "Delay", "Reverb", "Global"};
static const uint32_t page_colors[STAGE_PAGE_LAST] = {0xA78BFF, 0xFFD23F, 0xFF6A4D, 0x39B6FF, 0xFF8AD1, 0x3FD9B4, 0x8FB4FF, 0xD5DCE1};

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

// main screen
static TileWidget tiles[NUM_TILES];
static lv_obj_t* side_btns[2];
static lv_obj_t* preset_number_label;
static lv_obj_t* edit_panel;
static uint8_t edit_mode = 0;

// effect pages
static lv_obj_t* page_screen;
static lv_obj_t* tab_btns[STAGE_PAGE_LAST];
static RowWidget rows[NUM_ROWS];
static FooterWidget footer[NUM_FOOTER_BTNS];
static uint8_t current_page = STAGE_PAGE_EQ;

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
        case STAGE_PAGE_GATE:
        {
            r[n++] = row_list("Threshold", TONEX_PARAM_NOISE_GATE_THRESHOLD, steps_gate_threshold, COUNT(steps_gate_threshold), "dB", 0);
            r[n++] = row_list("Release", TONEX_PARAM_NOISE_GATE_RELEASE, steps_gate_release, COUNT(steps_gate_release), "ms", 0);
            r[n++] = row_linear("Depth", TONEX_PARAM_NOISE_GATE_DEPTH, "dB", 0);
        } break;

        case STAGE_PAGE_COMP:
        {
            r[n++] = row_list("Threshold", TONEX_PARAM_COMP_THRESHOLD, steps_comp_threshold, COUNT(steps_comp_threshold), "dB", 0);
            r[n++] = row_list("Attack", TONEX_PARAM_COMP_ATTACK, steps_comp_attack, COUNT(steps_comp_attack), "ms", 0);
            r[n++] = row_list("Gain", TONEX_PARAM_COMP_MAKE_UP, steps_comp_gain, COUNT(steps_comp_gain), "dB", 0);
        } break;

        case STAGE_PAGE_AMP:
        {
            r[n++] = row_linear("Gain", TONEX_PARAM_MODEL_GAIN, NULL, 0);
            r[n++] = row_linear("Volume", TONEX_PARAM_MODEL_VOLUME, NULL, 0);
            r[n++] = row_linear("Presence", TONEX_PARAM_MODEL_PRESENCE, NULL, 0);
            r[n++] = row_linear("Depth", TONEX_PARAM_MODEL_DEPTH, NULL, 0);
            r[n++] = row_select("Cab", TONEX_PARAM_CABINET_TYPE, cab_names, COUNT(cab_names));
        } break;

        case STAGE_PAGE_EQ:
        {
            r[n++] = row_linear("Bass", TONEX_PARAM_EQ_BASS, NULL, 1);
            r[n++] = row_linear("Mid", TONEX_PARAM_EQ_MID, NULL, 1);
            r[n++] = row_list("Mid Freq", TONEX_PARAM_EQ_MID_FREQ, steps_mid_freq, COUNT(steps_mid_freq), "Hz", 0);
            r[n++] = row_list("Mid Q", TONEX_PARAM_EQ_MIDQ, steps_mid_q, COUNT(steps_mid_q), "", 1);
            r[n++] = row_linear("Treble", TONEX_PARAM_EQ_TREBLE, NULL, 1);
        } break;

        case STAGE_PAGE_MOD:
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

        case STAGE_PAGE_DELAY:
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

        case STAGE_PAGE_REVERB:
        {
            // each model has the same 4 parameters, in the order: time, pre-delay, color, mix
            uint16_t base = TONEX_PARAM_REVERB_SPRING1_TIME + (4 * get_index(TONEX_PARAM_REVERB_MODEL, COUNT(reverb_names)));

            r[n++] = row_select("Type", TONEX_PARAM_REVERB_MODEL, reverb_names, COUNT(reverb_names));
            r[n++] = row_linear("Mix", base + 3, "%", 0);
            r[n++] = row_linear("Time", base, NULL, 0);
            r[n++] = row_list("Pre-Delay", base + 1, steps_predelay, COUNT(steps_predelay), "ms", 0);
            r[n++] = row_linear("Color", base + 2, NULL, 1);
        } break;

        case STAGE_PAGE_GLOBAL:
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

    #define FOOTER_POSITION(p)  f[n++] = (FooterDef){p, 0, "Before amp", "Before amp"};  f[n++] = (FooterDef){p, 1, "After amp", "After amp"}

    switch (page)
    {
        case STAGE_PAGE_GATE:
        {
            f[n++] = (FooterDef){TONEX_PARAM_NOISE_GATE_ENABLE, -1, "Gate on", "Gate off"};
            FOOTER_POSITION(TONEX_PARAM_NOISE_GATE_POST);
        } break;

        case STAGE_PAGE_COMP:
        {
            f[n++] = (FooterDef){TONEX_PARAM_COMP_ENABLE, -1, "Comp on", "Comp off"};
            FOOTER_POSITION(TONEX_PARAM_COMP_POST);
        } break;

        case STAGE_PAGE_AMP:
        {
            f[n++] = (FooterDef){TONEX_PARAM_MODEL_AMP_ENABLE, -1, "Amp on", "Amp off"};
        } break;

        case STAGE_PAGE_EQ:
        {
            FOOTER_POSITION(TONEX_PARAM_EQ_POST);
        } break;

        case STAGE_PAGE_MOD:
        {
            static const uint16_t sync_params[] = {TONEX_PARAM_MODULATION_CHORUS_SYNC, TONEX_PARAM_MODULATION_TREMOLO_SYNC,
                                                   TONEX_PARAM_MODULATION_PHASER_SYNC, TONEX_PARAM_MODULATION_FLANGER_SYNC,
                                                   TONEX_PARAM_MODULATION_ROTARY_SYNC};

            f[n++] = (FooterDef){TONEX_PARAM_MODULATION_ENABLE, -1, "Mod on", "Mod off"};
            FOOTER_POSITION(TONEX_PARAM_MODULATION_POST);
            f[n++] = (FooterDef){sync_params[get_index(TONEX_PARAM_MODULATION_MODEL, COUNT(mod_names))], -1, "Tempo sync", "Tempo sync"};
        } break;

        case STAGE_PAGE_DELAY:
        {
            uint8_t tape = get_index(TONEX_PARAM_DELAY_MODEL, COUNT(delay_names)) == TONEX_DELAY_TAPE;

            f[n++] = (FooterDef){TONEX_PARAM_DELAY_ENABLE, -1, "Delay on", "Delay off"};
            FOOTER_POSITION(TONEX_PARAM_DELAY_POST);
            f[n++] = (FooterDef){tape ? TONEX_PARAM_DELAY_TAPE_SYNC : TONEX_PARAM_DELAY_DIGITAL_SYNC, -1, "Tempo sync", "Tempo sync"};
        } break;

        case STAGE_PAGE_REVERB:
        {
            // reverb is always after the amp. The setting is its order relative to modulation and delay
            f[n++] = (FooterDef){TONEX_PARAM_REVERB_ENABLE, -1, "Reverb on", "Reverb off"};
            f[n++] = (FooterDef){TONEX_PARAM_REVERB_POSITION, 0, "Before delay", "Before delay"};
            f[n++] = (FooterDef){TONEX_PARAM_REVERB_POSITION, 1, "Last", "Last"};
        } break;

        case STAGE_PAGE_GLOBAL:
        {
            f[n++] = (FooterDef){TONEX_GLOBAL_CABSIM_BYPASS, -1, "Cab bypass", "Cab bypass"};
            f[n++] = (FooterDef){TONEX_GLOBAL_TEMPO_SOURCE, -1, "Tempo source", "Tempo source"};
            f[n++] = (FooterDef){TONEX_GLOBAL_DIRECT_MONITOR, -1, "Direct monitor", "Direct monitor"};
        } break;
    }

    #undef FOOTER_POSITION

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

static void bar_draw_event(lv_event_t* e)
{
    RowWidget* row = (RowWidget*)lv_event_get_user_data(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    lv_area_t area;
    lv_draw_rect_dsc_t dsc;
    lv_color_t accent = lv_color_hex(page_colors[current_page]);

    lv_obj_get_coords(row->bar, &area);
    lv_draw_rect_dsc_init(&dsc);

    // stepped controls show 10 blocks, unit controls show one solid bar
    uint8_t segments = (row->def.kind == ROW_UNIT) ? 1 : BAR_SEGMENTS;
    float per_segment = (float)BAR_SEGMENTS / segments;
    lv_coord_t width = lv_area_get_width(&area) + BAR_GAP;

    for (uint8_t i = 0; i < segments; i++)
    {
        lv_area_t seg = area;
        seg.x1 = area.x1 + (width * i) / segments;
        seg.x2 = area.x1 + (width * (i + 1)) / segments - BAR_GAP - 1;

        dsc.bg_color = COL_BUTTON;
        lv_draw_rect(draw_ctx, &dsc, &seg);

        float part = (row->fill / per_segment) - i;
        part = (part < 0.0f) ? 0.0f : ((part > 1.0f) ? 1.0f : part);
        lv_coord_t fill_width = (lv_coord_t)lroundf(lv_area_get_width(&seg) * part);

        if (fill_width > 0)
        {
            seg.x2 = seg.x1 + fill_width - 1;
            dsc.bg_color = accent;
            lv_draw_rect(draw_ctx, &dsc, &seg);
        }
    }
}

static void tab_event(lv_event_t* e)
{
    ui_stage_open_page((uint8_t)(uintptr_t)lv_event_get_user_data(e));
}

static void footer_event(lv_event_t* e)
{
    FooterWidget* widget = (FooterWidget*)lv_event_get_user_data(e);

    if (widget->def.value < 0)
    {
        set_value(widget->def.param, is_on(widget->def.param) ? 0 : 1, 1);
    }
    else
    {
        set_value(widget->def.param, widget->def.value, 1);
    }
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
    set_hidden(row->bar, def->kind == ROW_SELECT);
    set_hidden(row->choice, def->kind != ROW_SELECT);

    switch (def->kind)
    {
        case ROW_SELECT:
        {
            set_text(row->choice, def->options[get_index(def->param, def->option_count)]);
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
        lv_obj_invalidate(row->bar);
    }

    lv_obj_t* down_icon = lv_obj_get_child(row->down, 0);
    lv_obj_t* up_icon = lv_obj_get_child(row->up, 0);
    set_text_color(down_icon, at_min ? lv_color_hex(0x59626A) : COL_WHITE);
    set_text_color(up_icon, at_max ? lv_color_hex(0x59626A) : COL_WHITE);
}

static void refresh_pages(void)
{
    RowDef row_defs[NUM_ROWS];
    FooterDef footer_defs[NUM_FOOTER_BTNS];
    uint8_t row_count = get_rows(current_page, row_defs);
    uint8_t footer_count = get_footer(current_page, footer_defs);
    lv_color_t accent = lv_color_hex(page_colors[current_page]);

    for (uint8_t i = 0; i < STAGE_PAGE_LAST; i++)
    {
        set_bg(tab_btns[i], (i == current_page) ? accent : COL_PANEL);
        set_text_color(lv_obj_get_child(tab_btns[i], 0), (i == current_page) ? COL_DARK_TEXT : COL_TEXT_DIM);
    }

    for (uint8_t i = 0; i < NUM_ROWS; i++)
    {
        rows[i].in_use = i < row_count;
        set_hidden(rows[i].cont, !rows[i].in_use);

        if (rows[i].in_use)
        {
            rows[i].def = row_defs[i];
            refresh_row(&rows[i]);
        }
    }

    for (uint8_t i = 0; i < NUM_FOOTER_BTNS; i++)
    {
        set_hidden(footer[i].btn, i >= footer_count);

        if (i < footer_count)
        {
            footer[i].def = footer_defs[i];
            uint8_t on = is_on(footer_defs[i].param);
            uint8_t active = (footer_defs[i].value < 0) ? on : (on == footer_defs[i].value);

            set_text(footer[i].label, active ? footer_defs[i].text_on : footer_defs[i].text_off);
            set_bg(footer[i].btn, active ? accent : COL_BUTTON);
            set_text_color(footer[i].label, active ? COL_DARK_TEXT : COL_TEXT_DIM);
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
        const char* state = on ? "On" : "Off";

        if (id == TILE_EQ)
        {
            state = "Open";
        }
        else if (on && (id == TILE_MOD))
        {
            state = mod_names[get_index(TONEX_PARAM_MODULATION_MODEL, COUNT(mod_names))];
        }
        else if (on && (id == TILE_DELAY))
        {
            state = delay_names[get_index(TONEX_PARAM_DELAY_MODEL, COUNT(delay_names))];
        }
        else if (on && (id == TILE_REVERB))
        {
            state = reverb_names[get_index(TONEX_PARAM_REVERB_MODEL, COUNT(reverb_names))];
        }

        lv_obj_set_x(tiles[id].btn, i * (SCREEN_W / NUM_TILES));
        set_bg(tiles[id].btn, on ? lv_color_hex(tile_defs[id].color) : COL_TILE_OFF);
        set_text(tiles[id].state, state);
        set_text_color(tiles[id].name, on ? COL_DARK_TEXT : COL_TEXT_DIM);
        set_text_color(tiles[id].state, on ? COL_DARK_TEXT : COL_TEXT_DIM);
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
        first_run = 0;
        refresh_widgets();
    }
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
        ui_stage_open_page(tile_defs[id].page);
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
    lv_obj_set_size(cont, LV_SIZE_CONTENT, HEADER_H);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cont, gap, 0);
}

static void style_header_label(lv_obj_t* label)
{
    lv_obj_set_width(label, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(label, &ui_font_stage_30, 0);
    lv_obj_set_style_text_color(label, COL_WHITE, 0);
}

static void init_main_screen(void)
{
    lv_obj_t* parent = objects.ui_touch_gesture_container;

    lv_obj_set_style_bg_color(objects.screen1, COL_BLACK, 0);

    // header, left: preset number, bank, tempo
    clear_panel(objects.ui_top_panel);
    lv_obj_set_size(objects.ui_top_panel, SCREEN_W, HEADER_H);
    set_hidden(objects.ui_ik_logo, 1);
    set_hidden(objects.ui_project_heading_label, 1);

    lv_obj_t* info = make_box(parent, 24, 0, 480, HEADER_H);
    place_row_container(info, 26);
    preset_number_label = make_label(info, &ui_font_stage_30, COL_WHITE, "");

    lv_obj_set_parent(objects.ui_bank_container, info);
    place_row_container(objects.ui_bank_container, 8);
    style_header_label(objects.ui_bank_title_label);
    style_header_label(objects.ui_bank_value_label);

    lv_obj_set_parent(objects.ui_bpm_container, info);
    place_row_container(objects.ui_bpm_container, 8);
    lv_obj_move_to_index(objects.ui_bpm_value_label, 0);
    style_header_label(objects.ui_bpm_title_label);
    style_header_label(objects.ui_bpm_value_label);
    lv_obj_set_size(objects.ui_bpm_indicator, 18, 18);
    lv_obj_set_style_radius(objects.ui_bpm_indicator, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(objects.ui_bpm_indicator, 0, 0);
    lv_obj_set_style_bg_grad_dir(objects.ui_bpm_indicator, LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_bg_color(objects.ui_bpm_indicator, COL_WHITE, 0);

    // header, right: connection status and settings
    lv_obj_set_pos(objects.ui_hub_status_disconn, 510, 13);
    lv_obj_set_pos(objects.ui_hub_status_conn, 510, 13);
    lv_obj_set_pos(objects.ui_wi_fi_status_disconn, 552, 13);
    lv_obj_set_pos(objects.ui_wi_fi_status_conn, 552, 13);
    lv_obj_set_pos(objects.ui_bt_status_disconn, 610, 13);
    lv_obj_set_pos(objects.ui_bt_status_conn, 610, 13);
    lv_obj_set_pos(objects.ui_usb_status_fail, 640, 13);
    lv_obj_set_pos(objects.ui_usb_status_ok, 640, 13);

    lv_obj_t* gear = make_button(parent, SCREEN_W - SIDE_BTN_W, 0, SIDE_BTN_W, HEADER_H, COL_BLACK);
    lv_obj_center(make_label(gear, &lv_font_montserrat_36, COL_WHITE, LV_SYMBOL_SETTINGS));
    lv_obj_add_event_cb(gear, gear_event, LV_EVENT_CLICKED, NULL);

    // middle: previous, preset, next
    for (uint8_t i = 0; i < 2; i++)
    {
        side_btns[i] = make_button(parent, (i == 0) ? 0 : (SCREEN_W - SIDE_BTN_W), HEADER_H, SIDE_BTN_W, 300, COL_PANEL);
        lv_obj_center(make_label(side_btns[i], &lv_font_montserrat_48, COL_WHITE, (i == 0) ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT));
        lv_obj_add_event_cb(side_btns[i], side_button_event, LV_EVENT_CLICKED, NULL);
    }

    lv_obj_set_size(objects.ui_preset_heading_label, 600, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(objects.ui_preset_heading_label, COL_WHITE, 0);
    lv_label_set_long_mode(objects.ui_preset_heading_label, LV_LABEL_LONG_DOT);
    lv_obj_align(objects.ui_preset_heading_label, LV_ALIGN_CENTER, 0, 126 - (SCREEN_H / 2));

    lv_obj_set_pos(objects.ui_skins, 170, 182);
    lv_obj_set_size(objects.ui_skins, 460, 143);
    lv_obj_set_pos(objects.ui_skin_image, 0, 0);

    lv_obj_t* description = objects.ui_preset_details_text_area;
    clear_panel(description);
    lv_obj_set_pos(description, 100, 326);
    lv_obj_set_size(description, 600, 42);
    lv_textarea_set_one_line(description, true);
    lv_textarea_set_align(description, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_style_text_font(description, &ui_font_stage_30, 0);
    lv_obj_set_style_text_color(description, COL_TEXT_DIM, 0);

    lv_obj_set_pos(objects.ui_tuner_button, 628, 295);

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
        tile->btn = make_button(panel, i * (SCREEN_W / NUM_TILES), 8, (SCREEN_W / NUM_TILES) - 4, TILES_H - 8, COL_TILE_OFF);
        tile->name = make_label(tile->btn, &ui_font_stage_30, COL_TEXT_DIM, tile_defs[i].name);
        tile->state = make_label(tile->btn, &ui_font_stage_26, COL_TEXT_DIM, "");
        lv_obj_align(tile->name, LV_ALIGN_CENTER, 0, -16);
        lv_obj_align(tile->state, LV_ALIGN_CENTER, 0, 18);
        lv_obj_add_event_cb(tile->btn, tile_event, LV_EVENT_SHORT_CLICKED, (void*)(uintptr_t)i);
        lv_obj_add_event_cb(tile->btn, tile_event, LV_EVENT_LONG_PRESSED, (void*)(uintptr_t)i);
    }

    // edit mode bar, covers the tiles
    edit_panel = make_box(parent, 0, SCREEN_H - TILES_H, SCREEN_W, TILES_H);
    lv_obj_add_flag(edit_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(edit_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(edit_panel, COL_PANEL, 0);
    lv_obj_align(make_label(edit_panel, &ui_font_stage_30, COL_WHITE, "Arrows change the picture. Tap the text to edit it."), LV_ALIGN_LEFT_MID, 24, 0);
    lv_obj_t* save = make_button(edit_panel, SCREEN_W - 180, 0, 180, TILES_H, COL_WHITE);
    lv_obj_center(make_label(save, &ui_font_stage_30, COL_BLACK, "Save"));
    lv_obj_add_event_cb(save, action_save_skin_edit, LV_EVENT_CLICKED, NULL);
    set_hidden(edit_panel, 1);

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
static void init_row(RowWidget* row, uint8_t index)
{
    lv_obj_t* cont = make_box(page_screen, 0, TAB_H + 6 + (index * ROW_H), SCREEN_W, ROW_H);
    row->cont = cont;
    row->fill = -1;

    row->name = make_label(cont, &ui_font_stage_30, COL_WHITE, "");
    lv_obj_align(row->name, LV_ALIGN_LEFT_MID, 20, 0);

    row->down = make_button(cont, 142, 4, SIDE_BTN_W, ROW_H - 8, COL_BUTTON);
    row->up = make_button(cont, 548, 4, SIDE_BTN_W, ROW_H - 8, COL_BUTTON);
    lv_obj_set_style_radius(row->down, 6, 0);
    lv_obj_set_style_radius(row->up, 6, 0);
    lv_obj_center(make_label(row->down, &lv_font_montserrat_36, COL_WHITE, LV_SYMBOL_LEFT));
    lv_obj_center(make_label(row->up, &lv_font_montserrat_36, COL_WHITE, LV_SYMBOL_RIGHT));

    lv_obj_t* btns[2] = {row->down, row->up};
    for (uint8_t i = 0; i < 2; i++)
    {
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_SHORT_CLICKED, row);
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_LONG_PRESSED, row);
        lv_obj_add_event_cb(btns[i], row_button_event, LV_EVENT_LONG_PRESSED_REPEAT, row);
    }

    row->bar = make_box(cont, 248, 17, 286, ROW_H - 34);
    lv_obj_add_event_cb(row->bar, bar_draw_event, LV_EVENT_DRAW_MAIN, row);

    row->choice = make_label(cont, &ui_font_stage_48, COL_WHITE, "");
    lv_obj_set_width(row->choice, 300);
    lv_obj_set_style_text_align(row->choice, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(row->choice, LV_ALIGN_LEFT_MID, 241, 0);

    // tap the number to type an exact value
    row->value_cont = make_box(cont, 644, 0, SCREEN_W - 644, ROW_H);
    lv_obj_add_flag(row->value_cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row->value_cont, value_event, LV_EVENT_CLICKED, row);
    row->number = make_label(row->value_cont, &ui_font_stage_48, COL_WHITE, "");
    row->sub = make_label(row->value_cont, &ui_font_stage_26, COL_TEXT_DIM, "");
    lv_obj_set_flex_flow(row->value_cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row->value_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(row->value_cont, 8, 0);
    lv_obj_set_style_pad_column(row->value_cont, 8, 0);
    lv_obj_set_style_pad_top(row->sub, 10, 0);
}

static void init_pages(void)
{
    page_screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(page_screen);
    lv_obj_set_size(page_screen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_opa(page_screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(page_screen, COL_BLACK, 0);
    lv_obj_clear_flag(page_screen, LV_OBJ_FLAG_SCROLLABLE);

    for (uint8_t i = 0; i < STAGE_PAGE_LAST; i++)
    {
        tab_btns[i] = make_button(page_screen, i * (SCREEN_W / STAGE_PAGE_LAST), 0, (SCREEN_W / STAGE_PAGE_LAST) - 2, TAB_H, COL_PANEL);
        lv_obj_center(make_label(tab_btns[i], &ui_font_stage_30, COL_TEXT_DIM, page_names[i]));
        lv_obj_add_event_cb(tab_btns[i], tab_event, LV_EVENT_CLICKED, (void*)(uintptr_t)i);
    }

    for (uint8_t i = 0; i < NUM_ROWS; i++)
    {
        init_row(&rows[i], i);
    }

    // footer
    lv_obj_t* bar = make_box(page_screen, 0, SCREEN_H - FOOTER_H, SCREEN_W, FOOTER_H);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, COL_PANEL, 0);

    lv_obj_t* options = make_box(bar, 0, 0, 636, FOOTER_H);
    lv_obj_set_flex_flow(options, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(options, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(options, 12, 0);
    lv_obj_set_style_pad_column(options, 6, 0);

    for (uint8_t i = 0; i < NUM_FOOTER_BTNS; i++)
    {
        footer[i].btn = make_button(options, 0, 0, LV_SIZE_CONTENT, FOOTER_H - 12, COL_BUTTON);
        lv_obj_set_style_radius(footer[i].btn, 6, 0);
        lv_obj_set_style_pad_hor(footer[i].btn, 18, 0);
        footer[i].label = make_label(footer[i].btn, &ui_font_stage_30, COL_TEXT_DIM, "");
        lv_obj_align(footer[i].label, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_event_cb(footer[i].btn, footer_event, LV_EVENT_CLICKED, &footer[i]);
    }

    lv_obj_t* done = make_button(bar, SCREEN_W - 160, 0, 160, FOOTER_H, COL_WHITE);
    lv_obj_center(make_label(done, &ui_font_stage_30, COL_BLACK, "Done"));
    lv_obj_add_event_cb(done, done_event, LV_EVENT_CLICKED, NULL);

    // exact value entry
    entry_panel = make_box(page_screen, 0, 0, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(entry_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(entry_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(entry_panel, COL_BLACK, 0);

    entry_title = make_label(entry_panel, &ui_font_stage_30, COL_WHITE, "");
    lv_obj_set_pos(entry_title, 24, 30);

    entry_text = lv_textarea_create(entry_panel);
    lv_textarea_set_one_line(entry_text, true);
    lv_textarea_set_max_length(entry_text, 8);
    lv_textarea_set_accepted_chars(entry_text, "0123456789.-+");
    lv_obj_set_pos(entry_text, 500, 12);
    lv_obj_set_width(entry_text, 276);
    lv_obj_set_style_text_font(entry_text, &ui_font_stage_48, 0);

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
void ui_stage_init(void)
{
    ESP_LOGI(TAG, "Init");

    send_timer = lv_timer_create(send_timer_cb, SEND_DELAY_MS, NULL);
    lv_timer_pause(send_timer);

    init_main_screen();
    init_pages();
    ui_stage_set_preset_text("");

    // this runs in the start up task, which has a small stack. The first refresh is
    // left to the display task, before it draws anything
    lv_timer_ready(lv_timer_create(sync_timer_cb, SYNC_PERIOD_MS, NULL));
}

void ui_stage_refresh(void)
{
    if (sync_values())
    {
        refresh_widgets();
    }
}

void ui_stage_show_pages(void)
{
    refresh_pages();
    lv_scr_load_anim(page_screen, LV_SCR_LOAD_ANIM_FADE_IN, 0, 0, false);
}

void ui_stage_open_page(uint8_t page)
{
    if (page >= STAGE_PAGE_LAST)
    {
        return;
    }

    if (page != current_page)
    {
        current_page = page;

        // the bars are drawn in the page colour
        for (uint8_t i = 0; i < NUM_ROWS; i++)
        {
            lv_obj_invalidate(rows[i].bar);
        }
    }

    refresh_pages();

    if (lv_scr_act() != page_screen)
    {
        ui_stage_show_pages();
    }
}

void ui_stage_set_preset_text(const char* text)
{
    static const lv_font_t* const fonts[] = {&ui_font_stage_96, &ui_font_stage_64, &ui_font_stage_48};
    char number[24];
    const char* name = text;
    const char* separator = strstr(text, ": ");
    lv_obj_t* label = objects.ui_preset_heading_label;

    // split "<number>: <name>"
    if (separator != NULL)
    {
        snprintf(number, sizeof(number), "Preset %d", atoi(text));
        name = separator + 2;
        lv_label_set_text(preset_number_label, number);
    }
    set_hidden(preset_number_label, lv_label_get_text(preset_number_label)[0] == 0);

    // use the largest font that fits
    const lv_font_t* font = fonts[COUNT(fonts) - 1];
    for (uint8_t i = 0; i < COUNT(fonts); i++)
    {
        lv_point_t size;
        lv_txt_get_size(&size, name, fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

        if (size.x <= 596)
        {
            font = fonts[i];
            break;
        }
    }

    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_height(label, font->line_height);
    lv_label_set_text(label, name);
}

void ui_stage_set_edit_mode(uint8_t enable)
{
    edit_mode = enable;

    // the side buttons change the picture instead of the preset
    set_hidden(objects.ui_left_arrow, 1);
    set_hidden(objects.ui_right_arrow, 1);
    set_hidden(objects.ui_ok_tick, 1);
    set_hidden(edit_panel, !enable);

    for (uint8_t i = 0; i < 2; i++)
    {
        lv_obj_set_style_text_color(lv_obj_get_child(side_btns[i], 0), enable ? COL_EDIT : COL_WHITE, 0);
    }
}
