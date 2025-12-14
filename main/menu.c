// Main menu implementation
#include "menu.h"
#include "game.h"
#include "hexa_game.h"
#include "lvgl.h"

static lv_obj_t *menu_screen;

static void tetris_btn_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        lv_scr_load(lv_layer_top());  // Clear screen
        game_start();
    }
}

static void hexa_btn_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        lv_scr_load(lv_layer_top());  // Clear screen
        hexa_game_start();
    }
}

void menu_start(void)
{
    // Create new screen
    menu_screen = lv_obj_create(NULL);
    lv_scr_load(menu_screen);

    // Background color - dark gradient
    lv_obj_set_style_bg_color(menu_screen, lv_color_hex(0x1a1a2e), 0);
    lv_obj_set_style_bg_grad_color(menu_screen, lv_color_hex(0x16213e), 0);
    lv_obj_set_style_bg_grad_dir(menu_screen, LV_GRAD_DIR_VER, 0);

    // Title label
    lv_obj_t *title = lv_label_create(menu_screen);
    lv_label_set_text(title, "GAME SELECT");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_44, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 80);

    // Get display dimensions
    lv_obj_t *disp_obj = lv_disp_get_scr_act(lv_disp_get_default());
    lv_coord_t disp_w = lv_obj_get_width(disp_obj);
    lv_coord_t disp_h = lv_obj_get_height(disp_obj);

    int btn_width = disp_w - 80;
    int btn_height = 100;
    int btn_spacing = 30;
    int start_y = (disp_h - btn_height * 2 - btn_spacing) / 2;

    // Tetris button
    lv_obj_t *tetris_btn = lv_btn_create(menu_screen);
    lv_obj_set_size(tetris_btn, btn_width, btn_height);
    lv_obj_align(tetris_btn, LV_ALIGN_TOP_MID, 0, start_y);
    lv_obj_set_style_bg_color(tetris_btn, lv_color_hex(0x0f3460), 0);
    lv_obj_set_style_bg_grad_color(tetris_btn, lv_color_hex(0x16537e), 0);
    lv_obj_set_style_bg_grad_dir(tetris_btn, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_shadow_width(tetris_btn, 20, 0);
    lv_obj_set_style_shadow_color(tetris_btn, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(tetris_btn, LV_OPA_50, 0);
    lv_obj_set_style_border_width(tetris_btn, 3, 0);
    lv_obj_set_style_border_color(tetris_btn, lv_color_hex(0x3282b8), 0);
    lv_obj_add_event_cb(tetris_btn, tetris_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *tetris_label = lv_label_create(tetris_btn);
    lv_label_set_text(tetris_label, "TETRIS");
    lv_obj_set_style_text_font(tetris_label, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(tetris_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(tetris_label);

    // Hexa button
    lv_obj_t *hexa_btn = lv_btn_create(menu_screen);
    lv_obj_set_size(hexa_btn, btn_width, btn_height);
    lv_obj_align(hexa_btn, LV_ALIGN_TOP_MID, 0, start_y + btn_height + btn_spacing);
    lv_obj_set_style_bg_color(hexa_btn, lv_color_hex(0x533483), 0);
    lv_obj_set_style_bg_grad_color(hexa_btn, lv_color_hex(0x7b2cbf), 0);
    lv_obj_set_style_bg_grad_dir(hexa_btn, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_shadow_width(hexa_btn, 20, 0);
    lv_obj_set_style_shadow_color(hexa_btn, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(hexa_btn, LV_OPA_50, 0);
    lv_obj_set_style_border_width(hexa_btn, 3, 0);
    lv_obj_set_style_border_color(hexa_btn, lv_color_hex(0x9d4edd), 0);
    lv_obj_add_event_cb(hexa_btn, hexa_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *hexa_label = lv_label_create(hexa_btn);
    lv_label_set_text(hexa_label, "HEXA PUZZLE");
    lv_obj_set_style_text_font(hexa_label, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(hexa_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(hexa_label);

    // Footer text
    lv_obj_t *footer = lv_label_create(menu_screen);
    lv_label_set_text(footer, "Select a game to play");
    lv_obj_set_style_text_font(footer, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(footer, lv_color_hex(0x888888), 0);
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -40);
}
