// Hexa (Columns-style) puzzle game with shapes and colors
#include "hexa_game.h"
#include "menu.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include <math.h>

static const char *TAG = "HEXA";

// Game board dimensions
#define BOARD_COLS 6
#define BOARD_ROWS 13
#define CELL_SIZE 38

// Shape and color definitions
#define NUM_SHAPES 4
#define NUM_COLORS 3
#define NUM_TYPES (NUM_SHAPES * NUM_COLORS)  // 12 combinations

typedef enum {
    SHAPE_TRIANGLE = 0,
    SHAPE_SQUARE,
    SHAPE_PENTAGON,
    SHAPE_HEXAGON
} ShapeType;

typedef enum {
    COLOR_RED = 0,
    COLOR_BLUE,
    COLOR_GREEN
} ColorType;

// Game state
typedef struct {
    int type;  // 0=empty, 1-12=shape+color combinations
} Cell;

// PSRAM-allocated game state
static Cell board[BOARD_ROWS][BOARD_COLS] EXT_RAM_NOINIT_ATTR;

// Falling piece (3 blocks vertically)
static struct {
    int x;
    int y;
    int blocks[3];  // Each block is a shape+color combination (1-12)
} current_piece;

// Game state variables
static int score = 0;
static int level = 1;
static bool game_over = false;

// UI objects
static lv_obj_t *screen_obj;
static lv_obj_t *canvas;
static lv_obj_t *score_label;
static lv_obj_t *level_label;
static lv_timer_t *game_timer;

// Canvas buffer (PSRAM)
static lv_color_t canvas_buf[BOARD_ROWS * CELL_SIZE * BOARD_COLS * CELL_SIZE] EXT_RAM_NOINIT_ATTR;

// Color palette
static const lv_color_t colors[NUM_COLORS] = {
    {.full = 0xF800},  // Red
    {.full = 0x001F},  // Blue
    {.full = 0x07E0},  // Green
};

// Helper functions to encode/decode type
static inline int encode_type(int shape, int color) {
    return shape * NUM_COLORS + color + 1;  // 1-12
}

static inline int get_shape(int type) {
    if (type == 0) return -1;
    return (type - 1) / NUM_COLORS;
}

static inline int get_color(int type) {
    if (type == 0) return -1;
    return (type - 1) % NUM_COLORS;
}

// Forward declarations
static void init_board(void);
static void spawn_piece(void);
static bool can_move(int x, int y);
static void lock_piece(void);
static void check_matches(void);
static void apply_gravity(void);
static void draw_game(void);
static void draw_cell(int x, int y, int type);
static void draw_shape(int cx, int cy, int size, ShapeType shape, lv_color_t color);
static void game_loop(lv_timer_t *timer);
static void on_btn_left(lv_event_t *e);
static void on_btn_right(lv_event_t *e);
static void on_btn_rotate(lv_event_t *e);
static void on_btn_down(lv_event_t *e);
static void on_btn_drop(lv_event_t *e);
static void on_btn_menu(lv_event_t *e);
static void game_over_screen(void);
static void restart_cb(lv_event_t *e);

// Initialize empty board
static void init_board(void)
{
    for (int r = 0; r < BOARD_ROWS; r++) {
        for (int c = 0; c < BOARD_COLS; c++) {
            board[r][c].type = 0;
        }
    }
    score = 0;
    level = 1;
    game_over = false;
}

// Spawn new piece
static void spawn_piece(void)
{
    current_piece.x = BOARD_COLS / 2;
    current_piece.y = -2;

    // Random 3 blocks (shape+color combinations)
    for (int i = 0; i < 3; i++) {
        int shape = esp_random() % NUM_SHAPES;
        int color = esp_random() % NUM_COLORS;
        current_piece.blocks[i] = encode_type(shape, color);
    }

    // Check if blocked
    if (!can_move(current_piece.x, 0)) {
        game_over = true;
        if (game_timer) {
            lv_timer_del(game_timer);
            game_timer = NULL;
        }
        game_over_screen();
    }
}

// Check if piece can move
static bool can_move(int x, int y)
{
    if (x < 0 || x >= BOARD_COLS) return false;

    for (int i = 0; i < 3; i++) {
        int by = y + i;
        if (by < 0) continue;
        if (by >= BOARD_ROWS) return false;
        if (board[by][x].type != 0) return false;
    }
    return true;
}

// Lock piece to board
static void lock_piece(void)
{
    for (int i = 0; i < 3; i++) {
        int by = current_piece.y + i;
        if (by < 0) {
            game_over = true;
            return;
        }
        board[by][current_piece.x].type = current_piece.blocks[i];
    }

    check_matches();
    spawn_piece();
}

// Check matches: same shape AND same color
static void check_matches(void)
{
    bool matched[BOARD_ROWS][BOARD_COLS] = {0};
    int match_count = 0;

    // Horizontal matches
    for (int r = 0; r < BOARD_ROWS; r++) {
        for (int c = 0; c < BOARD_COLS - 2; c++) {
            int type = board[r][c].type;
            if (type != 0 &&
                board[r][c+1].type == type &&
                board[r][c+2].type == type) {
                matched[r][c] = matched[r][c+1] = matched[r][c+2] = true;
            }
        }
    }

    // Vertical matches
    for (int r = 0; r < BOARD_ROWS - 2; r++) {
        for (int c = 0; c < BOARD_COLS; c++) {
            int type = board[r][c].type;
            if (type != 0 &&
                board[r+1][c].type == type &&
                board[r+2][c].type == type) {
                matched[r][c] = matched[r+1][c] = matched[r+2][c] = true;
            }
        }
    }

    // Diagonal down-right
    for (int r = 0; r < BOARD_ROWS - 2; r++) {
        for (int c = 0; c < BOARD_COLS - 2; c++) {
            int type = board[r][c].type;
            if (type != 0 &&
                board[r+1][c+1].type == type &&
                board[r+2][c+2].type == type) {
                matched[r][c] = matched[r+1][c+1] = matched[r+2][c+2] = true;
            }
        }
    }

    // Diagonal down-left
    for (int r = 0; r < BOARD_ROWS - 2; r++) {
        for (int c = 2; c < BOARD_COLS; c++) {
            int type = board[r][c].type;
            if (type != 0 &&
                board[r+1][c-1].type == type &&
                board[r+2][c-2].type == type) {
                matched[r][c] = matched[r+1][c-1] = matched[r+2][c-2] = true;
            }
        }
    }

    // Count and clear
    for (int r = 0; r < BOARD_ROWS; r++) {
        for (int c = 0; c < BOARD_COLS; c++) {
            if (matched[r][c]) {
                board[r][c].type = 0;
                match_count++;
            }
        }
    }

    if (match_count > 0) {
        score += match_count * 10 * level;
        lv_label_set_text_fmt(score_label, "Score: %d", score);
        apply_gravity();
        check_matches();  // Chain reactions
    }
}

// Apply gravity
static void apply_gravity(void)
{
    for (int c = 0; c < BOARD_COLS; c++) {
        for (int r = BOARD_ROWS - 1; r >= 0; r--) {
            if (board[r][c].type == 0) {
                for (int nr = r - 1; nr >= 0; nr--) {
                    if (board[nr][c].type != 0) {
                        board[r][c].type = board[nr][c].type;
                        board[nr][c].type = 0;
                        break;
                    }
                }
            }
        }
    }
}

// Draw shape on canvas
static void draw_shape(int cx, int cy, int size, ShapeType shape, lv_color_t color)
{
    lv_point_t points[7];
    int num_points = 0;

    // Calculate polygon points
    switch (shape) {
        case SHAPE_TRIANGLE:  // 3 sides
            num_points = 3;
            points[0].x = cx; points[0].y = cy - size/2;
            points[1].x = cx - size/2; points[1].y = cy + size/2;
            points[2].x = cx + size/2; points[2].y = cy + size/2;
            break;

        case SHAPE_SQUARE:  // 4 sides
            num_points = 4;
            points[0].x = cx - size/2; points[0].y = cy - size/2;
            points[1].x = cx + size/2; points[1].y = cy - size/2;
            points[2].x = cx + size/2; points[2].y = cy + size/2;
            points[3].x = cx - size/2; points[3].y = cy + size/2;
            break;

        case SHAPE_PENTAGON:  // 5 sides
            num_points = 5;
            for (int i = 0; i < 5; i++) {
                float angle = -M_PI / 2 + i * 2 * M_PI / 5;
                points[i].x = cx + (int)(size/2 * cosf(angle));
                points[i].y = cy + (int)(size/2 * sinf(angle));
            }
            break;

        case SHAPE_HEXAGON:  // 6 sides
            num_points = 6;
            for (int i = 0; i < 6; i++) {
                float angle = i * 2 * M_PI / 6;
                points[i].x = cx + (int)(size/2 * cosf(angle));
                points[i].y = cy + (int)(size/2 * sinf(angle));
            }
            break;
    }

    // Draw shadow (offset polygon with darker color)
    lv_draw_rect_dsc_t shadow_dsc;
    lv_draw_rect_dsc_init(&shadow_dsc);
    shadow_dsc.bg_color = lv_color_hex(0x000000);
    shadow_dsc.bg_opa = LV_OPA_40;
    shadow_dsc.border_width = 0;

    lv_point_t shadow_points[7];
    for (int i = 0; i < num_points; i++) {
        shadow_points[i].x = points[i].x + 2;  // Shadow offset
        shadow_points[i].y = points[i].y + 2;
    }
    lv_canvas_draw_polygon(canvas, shadow_points, num_points, &shadow_dsc);

    // Draw filled polygon
    lv_draw_rect_dsc_t poly_dsc;
    lv_draw_rect_dsc_init(&poly_dsc);
    poly_dsc.bg_color = color;
    poly_dsc.bg_opa = LV_OPA_80;  // All shapes semi-transparent
    poly_dsc.border_color = color;
    poly_dsc.border_width = 3;
    poly_dsc.border_opa = LV_OPA_COVER;  // Solid border

    lv_canvas_draw_polygon(canvas, points, num_points, &poly_dsc);
}

// Draw cell with shape and color
static void draw_cell(int x, int y, int type)
{
    // Draw cell grid border (always, even if empty)
    lv_draw_rect_dsc_t grid_dsc;
    lv_draw_rect_dsc_init(&grid_dsc);
    grid_dsc.bg_opa = LV_OPA_TRANSP;  // Transparent background
    grid_dsc.border_width = 1;
    grid_dsc.border_color = lv_color_hex(0xFFFFFF);  // White border
    grid_dsc.border_opa = LV_OPA_COVER;  // 100% opaque
    grid_dsc.radius = 0;

    lv_canvas_draw_rect(canvas, x * CELL_SIZE, y * CELL_SIZE,
                        CELL_SIZE, CELL_SIZE, &grid_dsc);

    if (type == 0) return;

    int shape = get_shape(type);
    int color_idx = get_color(type);

    int cx = x * CELL_SIZE + CELL_SIZE / 2;
    int cy = y * CELL_SIZE + CELL_SIZE / 2;

    // Draw background circle
    lv_draw_rect_dsc_t bg_dsc;
    lv_draw_rect_dsc_init(&bg_dsc);
    bg_dsc.bg_color = colors[color_idx];
    bg_dsc.bg_opa = LV_OPA_20;
    bg_dsc.radius = CELL_SIZE / 2;
    bg_dsc.border_width = 0;

    lv_canvas_draw_rect(canvas, x * CELL_SIZE + 2, y * CELL_SIZE + 2,
                        CELL_SIZE - 4, CELL_SIZE - 4, &bg_dsc);

    // Draw shape
    draw_shape(cx, cy, CELL_SIZE - 12, (ShapeType)shape, colors[color_idx]);
}

// Draw entire game
static void draw_game(void)
{
    lv_canvas_fill_bg(canvas, lv_color_hex(0x1A1A40), LV_OPA_COVER);

    // Grid lines
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = lv_color_hex(0x2A2A50);
    line_dsc.width = 1;

    lv_point_t points[2];
    for (int c = 0; c <= BOARD_COLS; c++) {
        points[0].x = c * CELL_SIZE; points[0].y = 0;
        points[1].x = c * CELL_SIZE; points[1].y = BOARD_ROWS * CELL_SIZE;
        lv_canvas_draw_line(canvas, points, 2, &line_dsc);
    }
    for (int r = 0; r <= BOARD_ROWS; r++) {
        points[0].x = 0; points[0].y = r * CELL_SIZE;
        points[1].x = BOARD_COLS * CELL_SIZE; points[1].y = r * CELL_SIZE;
        lv_canvas_draw_line(canvas, points, 2, &line_dsc);
    }

    // Draw board
    for (int r = 0; r < BOARD_ROWS; r++) {
        for (int c = 0; c < BOARD_COLS; c++) {
            if (board[r][c].type != 0) {
                draw_cell(c, r, board[r][c].type);
            }
        }
    }

    // Draw falling piece
    if (!game_over) {
        for (int i = 0; i < 3; i++) {
            int by = current_piece.y + i;
            if (by >= 0 && by < BOARD_ROWS) {
                draw_cell(current_piece.x, by, current_piece.blocks[i]);

                // Draw white border around falling block
                lv_draw_rect_dsc_t border_dsc;
                lv_draw_rect_dsc_init(&border_dsc);
                border_dsc.bg_opa = LV_OPA_TRANSP;  // Transparent background
                border_dsc.border_width = 3;
                border_dsc.border_color = lv_color_hex(0xFFFFFF);  // White
                border_dsc.border_opa = LV_OPA_COVER;  // 100% opaque
                border_dsc.radius = 0;

                lv_canvas_draw_rect(canvas, current_piece.x * CELL_SIZE, by * CELL_SIZE,
                                    CELL_SIZE, CELL_SIZE, &border_dsc);
            }
        }
    }
}

// Game loop
static void game_loop(lv_timer_t *timer)
{
    if (game_over) return;

    if (can_move(current_piece.x, current_piece.y + 1)) {
        current_piece.y++;
    } else {
        lock_piece();
    }
    draw_game();
}

// Button callbacks
static void on_btn_left(lv_event_t *e)
{
    if (game_over) return;
    if (can_move(current_piece.x - 1, current_piece.y)) {
        current_piece.x--;
        draw_game();
    }
}

static void on_btn_right(lv_event_t *e)
{
    if (game_over) return;
    if (can_move(current_piece.x + 1, current_piece.y)) {
        current_piece.x++;
        draw_game();
    }
}

static void on_btn_rotate(lv_event_t *e)
{
    if (game_over) return;
    int temp = current_piece.blocks[2];
    current_piece.blocks[2] = current_piece.blocks[1];
    current_piece.blocks[1] = current_piece.blocks[0];
    current_piece.blocks[0] = temp;
    draw_game();
}

static void on_btn_down(lv_event_t *e)
{
    if (game_over) return;
    if (can_move(current_piece.x, current_piece.y + 1)) {
        current_piece.y++;
        score += 1;
        lv_label_set_text_fmt(score_label, "Score: %d", score);
        draw_game();
    }
}

static void on_btn_drop(lv_event_t *e)
{
    if (game_over) return;
    while (can_move(current_piece.x, current_piece.y + 1)) {
        current_piece.y++;
        score += 1;
    }
    lv_label_set_text_fmt(score_label, "Score: %d", score);
    lock_piece();
    draw_game();
}

static void on_btn_menu(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        // Stop game timer
        if (game_timer) {
            lv_timer_del(game_timer);
            game_timer = NULL;
        }

        // Save screen object reference
        lv_obj_t *old_screen = screen_obj;
        screen_obj = NULL;

        // Start menu first (creates new screen)
        menu_start();

        // Then delete old screen
        if (old_screen) {
            lv_obj_del(old_screen);
        }
    }
}

// Game over screen
static void game_over_screen(void)
{
    ESP_LOGI(TAG, "Game Over - Score: %d", score);

    lv_obj_t *disp_obj = lv_disp_get_scr_act(lv_disp_get_default());
    lv_coord_t disp_w = lv_obj_get_width(disp_obj);
    lv_coord_t disp_h = lv_obj_get_height(disp_obj);

    lv_obj_t *over = lv_obj_create(screen_obj);
    lv_obj_set_size(over, disp_w * 0.8, disp_h * 0.35);
    lv_obj_center(over);
    lv_obj_set_style_bg_color(over, lv_color_hex(0x2C2C54), 0);
    lv_obj_set_style_bg_opa(over, LV_OPA_90, 0);
    lv_obj_set_style_radius(over, 20, 0);
    lv_obj_set_style_border_width(over, 3, 0);
    lv_obj_set_style_border_color(over, lv_color_hex(0xF368E0), 0);

    lv_obj_t *title = lv_label_create(over);
    lv_label_set_text(title, "GAME OVER!");
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF6B6B), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    lv_obj_t *score_txt = lv_label_create(over);
    lv_label_set_text_fmt(score_txt, "Final Score: %d", score);
    lv_obj_set_style_text_color(score_txt, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(score_txt, &lv_font_montserrat_20, 0);
    lv_obj_align(score_txt, LV_ALIGN_CENTER, 0, -10);

    // Restart button
    lv_obj_t *restart_btn = lv_btn_create(over);
    lv_obj_set_size(restart_btn, 140, 50);
    lv_obj_align(restart_btn, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_set_style_bg_color(restart_btn, lv_color_hex(0x4ECCA3), 0);
    lv_obj_set_style_radius(restart_btn, 10, 0);
    lv_obj_add_event_cb(restart_btn, restart_cb, LV_EVENT_CLICKED, over);

    lv_obj_t *restart_lbl = lv_label_create(restart_btn);
    lv_label_set_text(restart_lbl, "Restart");
    lv_obj_set_style_text_font(restart_lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(restart_lbl);

    // Menu button
    lv_obj_t *menu_btn = lv_btn_create(over);
    lv_obj_set_size(menu_btn, 140, 50);
    lv_obj_align(menu_btn, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_set_style_bg_color(menu_btn, lv_color_hex(0x9D84B7), 0);
    lv_obj_set_style_radius(menu_btn, 10, 0);
    lv_obj_add_event_cb(menu_btn, on_btn_menu, LV_EVENT_CLICKED, NULL);

    lv_obj_t *menu_lbl = lv_label_create(menu_btn);
    lv_label_set_text(menu_lbl, "Menu");
    lv_obj_set_style_text_font(menu_lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(menu_lbl);
}

// Restart callback
static void restart_cb(lv_event_t *e)
{
    lv_obj_t *over = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_del(over);

    init_board();
    spawn_piece();
    draw_game();

    lv_label_set_text_fmt(score_label, "Score: %d", score);
    lv_label_set_text_fmt(level_label, "Lv: %d", level);

    game_timer = lv_timer_create(game_loop, 1000, NULL);
}

// Main game start
void hexa_game_start(void)
{
    ESP_LOGI(TAG, "Starting Shape Hexa game");

    screen_obj = lv_obj_create(NULL);
    lv_scr_load(screen_obj);
    lv_obj_set_style_bg_color(screen_obj, lv_color_hex(0x1A1A40), 0);

    lv_obj_t *disp_obj = lv_disp_get_scr_act(lv_disp_get_default());
    lv_coord_t disp_w = lv_obj_get_width(disp_obj);
    lv_coord_t disp_h = lv_obj_get_height(disp_obj);

    // Title
    lv_obj_t *title = lv_label_create(screen_obj);
    lv_label_set_text(title, "SHAPE MATCH");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF368E0), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 5);

    // Score
    score_label = lv_label_create(screen_obj);
    lv_label_set_text_fmt(score_label, "Score: %d", score);
    lv_obj_set_style_text_font(score_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(score_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(score_label, LV_ALIGN_TOP_LEFT, 10, 30);

    // Level
    level_label = lv_label_create(screen_obj);
    lv_label_set_text_fmt(level_label, "Lv: %d", level);
    lv_obj_set_style_text_font(level_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(level_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(level_label, LV_ALIGN_TOP_RIGHT, -10, 30);

    // Board container with neon glow effect
    lv_obj_t *board_container = lv_obj_create(screen_obj);
    lv_obj_set_size(board_container, BOARD_COLS * CELL_SIZE + 20, BOARD_ROWS * CELL_SIZE + 20);
    lv_obj_set_style_bg_color(board_container, lv_color_hex(0x0A0A20), 0);
    lv_obj_set_style_bg_opa(board_container, LV_OPA_80, 0);

    // Neon border with glow
    lv_obj_set_style_border_width(board_container, 6, 0);
    lv_obj_set_style_border_color(board_container, lv_color_hex(0x00FF88), 0);  // Neon green
    lv_obj_set_style_border_opa(board_container, LV_OPA_50, 0);  // 50% transparency

    // Outer glow effect
    lv_obj_set_style_shadow_width(board_container, 20, 0);
    lv_obj_set_style_shadow_color(board_container, lv_color_hex(0x00FF88), 0);
    lv_obj_set_style_shadow_opa(board_container, LV_OPA_40, 0);
    lv_obj_set_style_shadow_spread(board_container, 3, 0);

    lv_obj_set_style_radius(board_container, 12, 0);
    lv_obj_set_style_pad_all(board_container, 10, 0);
    lv_obj_align(board_container, LV_ALIGN_CENTER, 0, 0);

    // Canvas
    canvas = lv_canvas_create(board_container);
    lv_canvas_set_buffer(canvas, canvas_buf, BOARD_COLS * CELL_SIZE,
                         BOARD_ROWS * CELL_SIZE, LV_IMG_CF_TRUE_COLOR);
    lv_obj_center(canvas);

    // Buttons
    int btn_size = 55;
    int btn_y = disp_h - btn_size - 10;
    int total_width = disp_w - 20;
    int btn_spacing = (total_width - btn_size * 6) / 5;
    int start_x = 10;

    const struct {
        const char *symbol;
        lv_color_t color;
        void (*callback)(lv_event_t *);
    } buttons[] = {
        {LV_SYMBOL_LEFT, lv_color_hex(0x4ECCA3), on_btn_left},
        {LV_SYMBOL_DOWN, lv_color_hex(0x4ECCA3), on_btn_down},
        {LV_SYMBOL_REFRESH, lv_color_hex(0xFFE66D), on_btn_rotate},
        {LV_SYMBOL_RIGHT, lv_color_hex(0x4ECCA3), on_btn_right},
        {LV_SYMBOL_DOWNLOAD, lv_color_hex(0xFF6B6B), on_btn_drop},
        {LV_SYMBOL_HOME, lv_color_hex(0x9D84B7), on_btn_menu},
    };

    for (int i = 0; i < 6; i++) {
        lv_obj_t *btn = lv_btn_create(screen_obj);
        lv_obj_set_size(btn, btn_size, btn_size);
        lv_obj_set_pos(btn, start_x + i * (btn_size + btn_spacing), btn_y);
        lv_obj_set_style_radius(btn, btn_size / 2, 0);
        lv_obj_set_style_bg_color(btn, buttons[i].color, 0);
        lv_obj_set_style_shadow_width(btn, 8, 0);
        lv_obj_set_style_shadow_color(btn, lv_color_hex(0x000000), 0);
        lv_obj_set_style_shadow_opa(btn, LV_OPA_50, 0);
        lv_obj_add_event_cb(btn, buttons[i].callback, LV_EVENT_CLICKED, NULL);

        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, buttons[i].symbol);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
        lv_obj_center(label);
    }

    init_board();
    spawn_piece();
    draw_game();

    game_timer = lv_timer_create(game_loop, 1000, NULL);
    ESP_LOGI(TAG, "Shape Hexa game started");
}
