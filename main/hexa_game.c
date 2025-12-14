// Fruit Match Game - Tetris-style falling blocks with fruit images
// Modern, colorful design with fruit symbols

#include "hexa_game.h"
#include "menu.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_attr.h"
#include <stdlib.h>
#include <time.h>
#include <string.h>

static const char *TAG = "FRUIT_MATCH";

// Game configuration
#define BOARD_WIDTH 8
#define BOARD_HEIGHT 14
#define CELL_SIZE 28

// Fruit types (using LVGL symbols and colors)
#define FRUIT_TYPES 6

typedef struct {
    const char *symbol;
    lv_color_t color;
    lv_color_t bg_color;
} FruitType;

// Fruit definitions with emoji-like symbols and colors
static const FruitType fruits[FRUIT_TYPES] = {
    {LV_SYMBOL_IMAGE, {.full = 0xF800}, {.full = 0xFCE0}},  // Red - Apple (Red symbol, light pink bg)
    {LV_SYMBOL_IMAGE, {.full = 0xFFE0}, {.full = 0xFFFC}},  // Yellow - Banana (Yellow symbol, light yellow bg)
    {LV_SYMBOL_IMAGE, {.full = 0xFC00}, {.full = 0xFFE0}},  // Orange - Orange (Orange symbol, light orange bg)
    {LV_SYMBOL_IMAGE, {.full = 0x07E0}, {.full = 0xBFE7}},  // Green - Grape (Green symbol, light green bg)
    {LV_SYMBOL_IMAGE, {.full = 0xA81F}, {.full = 0xF81F}},  // Purple - Plum (Purple symbol, light purple bg)
    {LV_SYMBOL_IMAGE, {.full = 0x001F}, {.full = 0x7BFF}},  // Blue - Berry (Blue symbol, light blue bg)
};

// Piece shapes (3 blocks each - simple for fruit matching)
static const int piece_shapes[][3][2] = {
    // Horizontal line
    {{0,0}, {0,1}, {0,2}},
    // Vertical line
    {{0,0}, {1,0}, {2,0}},
    // L-shape
    {{0,0}, {1,0}, {1,1}},
    // Reverse L
    {{0,1}, {1,0}, {1,1}},
    // T-shape
    {{0,0}, {0,1}, {1,1}},
};
#define PIECE_SHAPES_COUNT 5

typedef struct {
    int shape_id;
    int fruit_types[3];  // Each block can be different fruit
    int x, y;
} Piece;

// Game state - use PSRAM for large arrays
static EXT_RAM_NOINIT_ATTR int board[BOARD_HEIGHT][BOARD_WIDTH];  // 0 = empty, 1-6 = fruit type
static Piece current_piece;
static Piece next_piece;
static int score = 0;
static int level = 1;
static bool game_over_flag = false;

// UI objects
static lv_obj_t *screen_obj;
static lv_obj_t *board_canvas;
static lv_obj_t *next_canvas;
static lv_obj_t *score_label;
static lv_obj_t *level_label;
static lv_timer_t *game_timer;

static int disp_w, disp_h;
static int board_offset_x, board_offset_y;

// Canvas buffers - use PSRAM
#define CANVAS_WIDTH (BOARD_WIDTH * CELL_SIZE)
#define CANVAS_HEIGHT (BOARD_HEIGHT * CELL_SIZE)
static EXT_RAM_NOINIT_ATTR lv_color_t board_buf[CANVAS_WIDTH * CANVAS_HEIGHT];
static EXT_RAM_NOINIT_ATTR lv_color_t next_buf[3 * CELL_SIZE * 3 * CELL_SIZE];

// Forward declarations
static void game_tick(lv_timer_t *timer);
static void draw_board(void);
static void draw_next_piece(void);
static void init_piece(Piece *piece);
static bool check_collision(Piece *piece);
static void lock_piece(void);
static void check_matches(void);
static void spawn_piece(void);
static void rotate_piece(void);
static void move_piece(int dx);
static void drop_piece(void);
static void game_over(void);

// Initialize random piece
static void init_piece(Piece *piece)
{
    piece->shape_id = rand() % PIECE_SHAPES_COUNT;
    piece->x = BOARD_WIDTH / 2 - 1;
    piece->y = 0;

    // Assign random fruit types to each block
    for (int i = 0; i < 3; i++) {
        piece->fruit_types[i] = (rand() % FRUIT_TYPES) + 1;
    }
}

// Check collision
static bool check_collision(Piece *piece)
{
    for (int i = 0; i < 3; i++) {
        int block_x = piece->x + piece_shapes[piece->shape_id][i][1];
        int block_y = piece->y + piece_shapes[piece->shape_id][i][0];

        if (block_x < 0 || block_x >= BOARD_WIDTH || block_y >= BOARD_HEIGHT) {
            return true;
        }

        if (block_y >= 0 && board[block_y][block_x] != 0) {
            return true;
        }
    }
    return false;
}

// Lock piece to board
static void lock_piece(void)
{
    for (int i = 0; i < 3; i++) {
        int block_x = current_piece.x + piece_shapes[current_piece.shape_id][i][1];
        int block_y = current_piece.y + piece_shapes[current_piece.shape_id][i][0];

        if (block_y >= 0 && block_y < BOARD_HEIGHT && block_x >= 0 && block_x < BOARD_WIDTH) {
            board[block_y][block_x] = current_piece.fruit_types[i];
        }
    }
}

// Check and clear matching fruits (3 or more in a row/column)
static void check_matches(void)
{
    bool found_match = false;
    bool to_clear[BOARD_HEIGHT][BOARD_WIDTH] = {0};

    // Check horizontal matches
    for (int row = 0; row < BOARD_HEIGHT; row++) {
        for (int col = 0; col < BOARD_WIDTH - 2; col++) {
            if (board[row][col] != 0 &&
                board[row][col] == board[row][col+1] &&
                board[row][col] == board[row][col+2]) {
                to_clear[row][col] = to_clear[row][col+1] = to_clear[row][col+2] = true;
                found_match = true;
            }
        }
    }

    // Check vertical matches
    for (int col = 0; col < BOARD_WIDTH; col++) {
        for (int row = 0; row < BOARD_HEIGHT - 2; row++) {
            if (board[row][col] != 0 &&
                board[row][col] == board[row+1][col] &&
                board[row][col] == board[row+2][col]) {
                to_clear[row][col] = to_clear[row+1][col] = to_clear[row+2][col] = true;
                found_match = true;
            }
        }
    }

    // Clear matched cells and count score
    if (found_match) {
        int cleared = 0;
        for (int row = 0; row < BOARD_HEIGHT; row++) {
            for (int col = 0; col < BOARD_WIDTH; col++) {
                if (to_clear[row][col]) {
                    board[row][col] = 0;
                    cleared++;
                }
            }
        }

        score += cleared * 10 * level;
        lv_label_set_text_fmt(score_label, "Score: %d", score);

        // Drop floating blocks
        for (int col = 0; col < BOARD_WIDTH; col++) {
            int write_row = BOARD_HEIGHT - 1;
            for (int row = BOARD_HEIGHT - 1; row >= 0; row--) {
                if (board[row][col] != 0) {
                    if (row != write_row) {
                        board[write_row][col] = board[row][col];
                        board[row][col] = 0;
                    }
                    write_row--;
                }
            }
        }

        // Check for more matches after dropping
        check_matches();
    }
}

// Spawn new piece
static void spawn_piece(void)
{
    current_piece = next_piece;
    init_piece(&next_piece);
    draw_next_piece();

    if (check_collision(&current_piece)) {
        game_over();
    }
}

// Rotate piece (cycle through shape variations)
static void rotate_piece(void)
{
    Piece test = current_piece;
    test.shape_id = (test.shape_id + 1) % PIECE_SHAPES_COUNT;

    if (!check_collision(&test)) {
        current_piece.shape_id = test.shape_id;
        draw_board();
    }
}

// Move piece horizontally
static void move_piece(int dx)
{
    Piece test = current_piece;
    test.x += dx;

    if (!check_collision(&test)) {
        current_piece.x = test.x;
        draw_board();
    }
}

// Drop piece instantly
static void drop_piece(void)
{
    while (!check_collision(&current_piece)) {
        current_piece.y++;
        score += 2;
    }
    current_piece.y--;

    lock_piece();
    check_matches();
    spawn_piece();
    draw_board();
    lv_label_set_text_fmt(score_label, "Score: %d", score);
}

// Draw fruit cell with symbol
static void draw_fruit_cell(lv_obj_t *canvas, int x, int y, int fruit_type)
{
    if (fruit_type == 0) return;

    const FruitType *fruit = &fruits[fruit_type - 1];

    // Draw background
    lv_draw_rect_dsc_t rect_dsc;
    lv_draw_rect_dsc_init(&rect_dsc);
    rect_dsc.bg_color = fruit->bg_color;
    rect_dsc.bg_opa = LV_OPA_COVER;
    rect_dsc.radius = 6;
    rect_dsc.border_width = 2;
    rect_dsc.border_color = fruit->color;
    rect_dsc.border_opa = LV_OPA_70;

    lv_canvas_draw_rect(canvas, x + 1, y + 1, CELL_SIZE - 2, CELL_SIZE - 2, &rect_dsc);

    // Draw fruit symbol (centered)
    lv_draw_label_dsc_t label_dsc;
    lv_draw_label_dsc_init(&label_dsc);
    label_dsc.color = fruit->color;
    label_dsc.font = &lv_font_montserrat_20;
    label_dsc.align = LV_TEXT_ALIGN_CENTER;

    lv_canvas_draw_text(canvas, x + CELL_SIZE/2 - 10, y + CELL_SIZE/2 - 10,
                        CELL_SIZE, &label_dsc, fruit->symbol);
}

// Draw board
static void draw_board(void)
{
    // Clear canvas
    lv_canvas_fill_bg(board_canvas, lv_color_hex(0x2C2C54), LV_OPA_COVER);

    // Draw grid lines
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = lv_color_hex(0x474787);
    line_dsc.width = 1;

    // Vertical lines
    for (int col = 0; col <= BOARD_WIDTH; col++) {
        lv_point_t points[] = {{col * CELL_SIZE, 0}, {col * CELL_SIZE, CANVAS_HEIGHT}};
        lv_canvas_draw_line(board_canvas, points, 2, &line_dsc);
    }

    // Horizontal lines
    for (int row = 0; row <= BOARD_HEIGHT; row++) {
        lv_point_t points[] = {{0, row * CELL_SIZE}, {CANVAS_WIDTH, row * CELL_SIZE}};
        lv_canvas_draw_line(board_canvas, points, 2, &line_dsc);
    }

    // Draw locked fruits
    for (int row = 0; row < BOARD_HEIGHT; row++) {
        for (int col = 0; col < BOARD_WIDTH; col++) {
            if (board[row][col] != 0) {
                draw_fruit_cell(board_canvas, col * CELL_SIZE, row * CELL_SIZE, board[row][col]);
            }
        }
    }

    // Draw current piece
    if (!game_over_flag) {
        for (int i = 0; i < 3; i++) {
            int block_x = current_piece.x + piece_shapes[current_piece.shape_id][i][1];
            int block_y = current_piece.y + piece_shapes[current_piece.shape_id][i][0];

            if (block_y >= 0) {
                draw_fruit_cell(board_canvas, block_x * CELL_SIZE, block_y * CELL_SIZE,
                              current_piece.fruit_types[i]);
            }
        }
    }
}

// Draw next piece preview
static void draw_next_piece(void)
{
    lv_canvas_fill_bg(next_canvas, lv_color_hex(0x2C2C54), LV_OPA_COVER);

    for (int i = 0; i < 3; i++) {
        int block_x = piece_shapes[next_piece.shape_id][i][1];
        int block_y = piece_shapes[next_piece.shape_id][i][0];

        draw_fruit_cell(next_canvas, (block_x + 0) * CELL_SIZE, (block_y + 0) * CELL_SIZE,
                       next_piece.fruit_types[i]);
    }
}

// Game tick - move piece down
static void game_tick(lv_timer_t *timer)
{
    if (!game_over_flag) {
        Piece test = current_piece;
        test.y++;

        if (!check_collision(&test)) {
            current_piece.y++;
            draw_board();
        } else {
            lock_piece();
            check_matches();
            spawn_piece();
            draw_board();
        }
    }
}

// Button callbacks
static void on_btn_left(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        move_piece(-1);
    }
}

static void on_btn_right(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        move_piece(1);
    }
}

static void on_btn_rotate(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        rotate_piece();
    }
}

static void on_btn_down(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        Piece test = current_piece;
        test.y++;
        if (!check_collision(&test)) {
            current_piece.y++;
            score += 1;
            lv_label_set_text_fmt(score_label, "Score: %d", score);
            draw_board();
        }
    }
}

static void on_btn_drop(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        drop_piece();
    }
}

static void on_btn_menu(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_timer_del(game_timer);
        if (screen_obj) lv_obj_del(screen_obj);
        menu_start();
    }
}

// Restart callback
static void restart_cb(lv_event_t *e)
{
    lv_obj_t *over = (lv_obj_t *)lv_event_get_user_data(e);
    if (over) lv_obj_del(over);

    memset(board, 0, sizeof(board));
    score = 0;
    level = 1;
    game_over_flag = false;

    init_piece(&current_piece);
    init_piece(&next_piece);

    lv_label_set_text_fmt(score_label, "Score: %d", score);
    lv_label_set_text_fmt(level_label, "Level: %d", level);

    draw_next_piece();
    draw_board();

    game_timer = lv_timer_create(game_tick, 1000, NULL);
}

// Game over
static void game_over(void)
{
    ESP_LOGI(TAG, "Game Over - Score: %d", score);
    game_over_flag = true;
    lv_timer_del(game_timer);

    lv_obj_t *over = lv_obj_create(screen_obj);
    lv_obj_set_size(over, disp_w * 0.85, disp_h * 0.35);
    lv_obj_center(over);
    lv_obj_set_style_bg_color(over, lv_color_hex(0x2C2C54), 0);
    lv_obj_set_style_bg_opa(over, LV_OPA_95, 0);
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

    lv_obj_t *restart_btn = lv_btn_create(over);
    lv_obj_set_size(restart_btn, 150, 50);
    lv_obj_align(restart_btn, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_bg_color(restart_btn, lv_color_hex(0x4ECCA3), 0);
    lv_obj_set_style_radius(restart_btn, 10, 0);
    lv_obj_add_event_cb(restart_btn, restart_cb, LV_EVENT_CLICKED, over);

    lv_obj_t *restart_lbl = lv_label_create(restart_btn);
    lv_label_set_text(restart_lbl, "RESTART");
    lv_obj_set_style_text_font(restart_lbl, &lv_font_montserrat_18, 0);
    lv_obj_center(restart_lbl);
}

// Start Fruit Match game
void hexa_game_start(void)
{
    ESP_LOGI(TAG, "Starting Fruit Match game");

    // Get display dimensions
    lv_obj_t *disp_obj = lv_disp_get_scr_act(lv_disp_get_default());
    disp_w = lv_obj_get_width(disp_obj);
    disp_h = lv_obj_get_height(disp_obj);

    srand((unsigned)time(NULL));

    // Create screen
    screen_obj = lv_obj_create(NULL);
    lv_disp_load_scr(screen_obj);
    lv_obj_set_style_bg_color(screen_obj, lv_color_hex(0x1A1A40), 0);

    // Calculate board position
    board_offset_x = (disp_w - CANVAS_WIDTH) / 2;
    board_offset_y = 80;

    // Create board canvas
    board_canvas = lv_canvas_create(screen_obj);
    lv_canvas_set_buffer(board_canvas, board_buf, CANVAS_WIDTH, CANVAS_HEIGHT, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(board_canvas, board_offset_x, board_offset_y);
    lv_obj_set_style_border_width(board_canvas, 4, 0);
    lv_obj_set_style_border_color(board_canvas, lv_color_hex(0xF368E0), 0);
    lv_obj_set_style_radius(board_canvas, 8, 0);

    // Title
    lv_obj_t *title = lv_label_create(screen_obj);
    lv_label_set_text(title, "FRUIT MATCH");
    lv_obj_set_style_text_color(title, lv_color_hex(0xF368E0), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    // Menu button
    lv_obj_t *menu_btn = lv_btn_create(screen_obj);
    lv_obj_set_size(menu_btn, 80, 45);
    lv_obj_set_pos(menu_btn, 10, 10);
    lv_obj_set_style_bg_color(menu_btn, lv_color_hex(0xFF6B6B), 0);
    lv_obj_set_style_radius(menu_btn, 10, 0);
    lv_obj_t *menu_lbl = lv_label_create(menu_btn);
    lv_label_set_text(menu_lbl, "MENU");
    lv_obj_set_style_text_font(menu_lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(menu_lbl);
    lv_obj_add_event_cb(menu_btn, on_btn_menu, LV_EVENT_CLICKED, NULL);

    // Score and level labels
    int label_x = board_offset_x + CANVAS_WIDTH + 20;

    score_label = lv_label_create(screen_obj);
    lv_label_set_text(score_label, "Score: 0");
    lv_obj_set_style_text_color(score_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(score_label, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(score_label, label_x, board_offset_y);

    level_label = lv_label_create(screen_obj);
    lv_label_set_text(level_label, "Level: 1");
    lv_obj_set_style_text_color(level_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(level_label, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(level_label, label_x, board_offset_y + 40);

    // Next piece preview
    lv_obj_t *next_label = lv_label_create(screen_obj);
    lv_label_set_text(next_label, "Next:");
    lv_obj_set_style_text_color(next_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(next_label, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(next_label, label_x, board_offset_y + 90);

    next_canvas = lv_canvas_create(screen_obj);
    lv_canvas_set_buffer(next_canvas, next_buf, 3 * CELL_SIZE, 3 * CELL_SIZE, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(next_canvas, label_x, board_offset_y + 120);
    lv_obj_set_style_border_width(next_canvas, 2, 0);
    lv_obj_set_style_border_color(next_canvas, lv_color_hex(0xF368E0), 0);

    // Control buttons (bottom)
    int btn_size = 65;
    int btn_y = disp_h - btn_size - 15;
    int total_width = disp_w - 30;
    int btn_spacing = (total_width - btn_size * 5) / 4;
    int start_x = 15;

    const struct {
        const char *symbol;
        lv_color_t color;
        void (*callback)(lv_event_t *);
    } buttons[] = {
        {LV_SYMBOL_LEFT, {.full = 0x4ECCA3}, on_btn_left},
        {LV_SYMBOL_DOWN, {.full = 0x4ECCA3}, on_btn_down},
        {LV_SYMBOL_REFRESH, {.full = 0xFFE66D}, on_btn_rotate},
        {LV_SYMBOL_RIGHT, {.full = 0x4ECCA3}, on_btn_right},
        {LV_SYMBOL_DOWNLOAD, {.full = 0xFF6B6B}, on_btn_drop},
    };

    for (int i = 0; i < 5; i++) {
        lv_obj_t *btn = lv_btn_create(screen_obj);
        lv_obj_set_size(btn, btn_size, btn_size);
        lv_obj_set_pos(btn, start_x + i * (btn_size + btn_spacing), btn_y);
        lv_obj_set_style_radius(btn, btn_size / 2, 0);
        lv_obj_set_style_bg_color(btn, buttons[i].color, 0);
        lv_obj_set_style_shadow_width(btn, 8, 0);
        lv_obj_set_style_shadow_color(btn, lv_color_hex(0x000000), 0);
        lv_obj_set_style_shadow_opa(btn, LV_OPA_50, 0);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, buttons[i].symbol);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_24, 0);
        lv_obj_center(lbl);

        lv_obj_add_event_cb(btn, buttons[i].callback, LV_EVENT_CLICKED, NULL);
    }

    // Initialize game
    memset(board, 0, sizeof(board));
    score = 0;
    level = 1;
    game_over_flag = false;

    init_piece(&current_piece);
    init_piece(&next_piece);

    draw_next_piece();
    draw_board();

    // Start game timer
    game_timer = lv_timer_create(game_tick, 1000, NULL);

    ESP_LOGI(TAG, "Fruit Match game started");
}
