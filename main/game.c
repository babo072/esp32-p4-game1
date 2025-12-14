// Tetris Game for LVGL (9:16 portrait mode)
// Modern, clean design with smooth animations

#include "game.h"
#include "menu.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_attr.h"
#include <stdlib.h>
#include <time.h>
#include <string.h>

static const char *TAG = "TETRIS";

// Game configuration - optimized for memory
#define BOARD_WIDTH 10
#define BOARD_HEIGHT 18
#define BLOCK_SIZE 20

// Tetromino shapes [piece][rotation][row][col] - 4 rotations for each piece
static const int tetrominos[7][4][4][4] = {
    // I piece
    {
        {{0,0,0,0}, {1,1,1,1}, {0,0,0,0}, {0,0,0,0}},
        {{0,0,1,0}, {0,0,1,0}, {0,0,1,0}, {0,0,1,0}},
        {{0,0,0,0}, {0,0,0,0}, {1,1,1,1}, {0,0,0,0}},
        {{0,1,0,0}, {0,1,0,0}, {0,1,0,0}, {0,1,0,0}}
    },
    // O piece (same for all rotations)
    {
        {{0,1,1,0}, {0,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,1,0}, {0,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,1,0}, {0,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,1,0}, {0,1,1,0}, {0,0,0,0}, {0,0,0,0}}
    },
    // T piece
    {
        {{0,1,0,0}, {1,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,0,0}, {0,1,1,0}, {0,1,0,0}, {0,0,0,0}},
        {{0,0,0,0}, {1,1,1,0}, {0,1,0,0}, {0,0,0,0}},
        {{0,1,0,0}, {1,1,0,0}, {0,1,0,0}, {0,0,0,0}}
    },
    // S piece
    {
        {{0,1,1,0}, {1,1,0,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,0,0}, {0,1,1,0}, {0,0,1,0}, {0,0,0,0}},
        {{0,0,0,0}, {0,1,1,0}, {1,1,0,0}, {0,0,0,0}},
        {{1,0,0,0}, {1,1,0,0}, {0,1,0,0}, {0,0,0,0}}
    },
    // Z piece
    {
        {{1,1,0,0}, {0,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,0,1,0}, {0,1,1,0}, {0,1,0,0}, {0,0,0,0}},
        {{0,0,0,0}, {1,1,0,0}, {0,1,1,0}, {0,0,0,0}},
        {{0,1,0,0}, {1,1,0,0}, {1,0,0,0}, {0,0,0,0}}
    },
    // J piece
    {
        {{1,0,0,0}, {1,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,1,0}, {0,1,0,0}, {0,1,0,0}, {0,0,0,0}},
        {{0,0,0,0}, {1,1,1,0}, {0,0,1,0}, {0,0,0,0}},
        {{0,1,0,0}, {0,1,0,0}, {1,1,0,0}, {0,0,0,0}}
    },
    // L piece
    {
        {{0,0,1,0}, {1,1,1,0}, {0,0,0,0}, {0,0,0,0}},
        {{0,1,0,0}, {0,1,0,0}, {0,1,1,0}, {0,0,0,0}},
        {{0,0,0,0}, {1,1,1,0}, {1,0,0,0}, {0,0,0,0}},
        {{1,1,0,0}, {0,1,0,0}, {0,1,0,0}, {0,0,0,0}}
    }
};

// Tetromino colors (vibrant modern palette) - RGB565 format
static const lv_color_t tetro_colors[7] = {
    {.full = 0x06FF},  // Cyan - I
    {.full = 0xFFE0},  // Yellow - O
    {.full = 0xA25F},  // Purple - T
    {.full = 0x57EA},  // Green - S
    {.full = 0xF9A6},  // Red - Z
    {.full = 0x4B7F},  // Blue - J
    {.full = 0xFC60}   // Orange - L
};

// Game state
typedef struct {
    int shape;
    int rotation;
    int x;
    int y;
    lv_color_t color;
} piece_t;

// Use PSRAM for large board array
static EXT_RAM_NOINIT_ATTR int board[BOARD_HEIGHT][BOARD_WIDTH];
static piece_t current_piece;
static piece_t next_piece;
static int score = 0;
static int lines_cleared = 0;
static int level = 1;
static bool game_over_flag = false;

// UI objects
static lv_obj_t *screen_obj;
static lv_obj_t *board_canvas;
static lv_obj_t *next_canvas;
static lv_obj_t *score_label;
static lv_obj_t *lines_label;
static lv_obj_t *level_label;
static lv_timer_t *game_timer;

static int disp_w, disp_h;
static int board_offset_x, board_offset_y;

// Canvas buffers - use PSRAM to avoid DIRAM overflow
#define CANVAS_WIDTH (BOARD_WIDTH * BLOCK_SIZE)
#define CANVAS_HEIGHT (BOARD_HEIGHT * BLOCK_SIZE)
static EXT_RAM_NOINIT_ATTR lv_color_t board_buf[CANVAS_WIDTH * CANVAS_HEIGHT];
static EXT_RAM_NOINIT_ATTR lv_color_t next_buf[4 * BLOCK_SIZE * 4 * BLOCK_SIZE];

// Forward declarations
static void game_tick(lv_timer_t *timer);
static void draw_board(void);
static void draw_next_piece(void);
static bool check_collision(piece_t *piece);
static void lock_piece(void);
static void clear_lines(void);
static void spawn_piece(void);
static void rotate_piece(void);
static void move_piece(int dx);
static void drop_piece(void);
static void game_over(void);

// Initialize random piece
static void init_piece(piece_t *piece)
{
    piece->shape = rand() % 7;
    piece->rotation = 0;
    piece->x = BOARD_WIDTH / 2 - 2;
    piece->y = 0;
    piece->color = tetro_colors[piece->shape];
}

// Check if piece collides with board or boundaries
static bool check_collision(piece_t *piece)
{
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            if (tetrominos[piece->shape][piece->rotation][row][col]) {
                int board_x = piece->x + col;
                int board_y = piece->y + row;

                // Check boundaries
                if (board_x < 0 || board_x >= BOARD_WIDTH ||
                    board_y >= BOARD_HEIGHT) {
                    return true;
                }

                // Check collision with placed blocks
                if (board_y >= 0 && board[board_y][board_x]) {
                    return true;
                }
            }
        }
    }
    return false;
}

// Lock current piece to board
static void lock_piece(void)
{
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            if (tetrominos[current_piece.shape][current_piece.rotation][row][col]) {
                int board_x = current_piece.x + col;
                int board_y = current_piece.y + row;
                if (board_y >= 0 && board_y < BOARD_HEIGHT &&
                    board_x >= 0 && board_x < BOARD_WIDTH) {
                    board[board_y][board_x] = current_piece.shape + 1;
                }
            }
        }
    }
}

// Clear completed lines
static void clear_lines(void)
{
    int lines = 0;
    for (int row = BOARD_HEIGHT - 1; row >= 0; row--) {
        bool full = true;
        for (int col = 0; col < BOARD_WIDTH; col++) {
            if (board[row][col] == 0) {
                full = false;
                break;
            }
        }

        if (full) {
            lines++;
            // Move all rows above down
            for (int r = row; r > 0; r--) {
                for (int c = 0; c < BOARD_WIDTH; c++) {
                    board[r][c] = board[r-1][c];
                }
            }
            // Clear top row
            for (int c = 0; c < BOARD_WIDTH; c++) {
                board[0][c] = 0;
            }
            row++; // Recheck this row
        }
    }

    if (lines > 0) {
        lines_cleared += lines;
        // Scoring: 100, 300, 500, 800 for 1,2,3,4 lines
        int points[] = {0, 100, 300, 500, 800};
        score += points[lines] * level;

        // Level up every 10 lines
        level = 1 + lines_cleared / 10;

        lv_label_set_text_fmt(score_label, "Score: %d", score);
        lv_label_set_text_fmt(lines_label, "Lines: %d", lines_cleared);
        lv_label_set_text_fmt(level_label, "Level: %d", level);
    }
}

// Spawn new piece
static void spawn_piece(void)
{
    current_piece = next_piece;
    init_piece(&next_piece);
    draw_next_piece();  // Update next piece preview

    if (check_collision(&current_piece)) {
        game_over();
    }
}

// Rotate piece clockwise with wall kick
static void rotate_piece(void)
{
    // O piece doesn't need rotation (all rotations are identical)
    if (current_piece.shape == 1) return;

    int next_rot = (current_piece.rotation + 1) % 4;

    // Try rotation with wall kick: try center, left, right positions
    for (int kick = 0; kick < 3; kick++) {
        piece_t test = current_piece;
        test.rotation = next_rot;

        // Wall kick offsets: 0, -1, +1
        int offset = (kick == 1) ? -1 : (kick == 2) ? 1 : 0;
        test.x += offset;

        // Check if rotated position is valid
        if (!check_collision(&test)) {
            current_piece.rotation = next_rot;
            current_piece.x = test.x;
            return;
        }
    }
}

// Move piece horizontally
static void move_piece(int dx)
{
    piece_t test = current_piece;
    test.x += dx;

    if (!check_collision(&test)) {
        current_piece.x = test.x;
    }
}

// Drop piece instantly
static void drop_piece(void)
{
    while (!check_collision(&current_piece)) {
        current_piece.y++;
    }
    current_piece.y--;
    lock_piece();
    clear_lines();
    spawn_piece();
}

// Draw the game board
static void draw_board(void)
{
    if (!board_canvas) return;

    lv_draw_rect_dsc_t rect_dsc;
    lv_draw_rect_dsc_init(&rect_dsc);
    rect_dsc.radius = 2;

    lv_canvas_fill_bg(board_canvas, lv_color_hex(0x1A1A2E), LV_OPA_COVER);

    // Draw placed blocks
    for (int row = 0; row < BOARD_HEIGHT; row++) {
        for (int col = 0; col < BOARD_WIDTH; col++) {
            if (board[row][col] > 0) {
                rect_dsc.bg_color = tetro_colors[board[row][col] - 1];
                lv_canvas_draw_rect(board_canvas,
                    col * BLOCK_SIZE, row * BLOCK_SIZE,
                    BLOCK_SIZE - 1, BLOCK_SIZE - 1, &rect_dsc);
            }
        }
    }

    // Draw current piece
    if (!game_over_flag) {
        rect_dsc.bg_color = current_piece.color;
        for (int row = 0; row < 4; row++) {
            for (int col = 0; col < 4; col++) {
                if (tetrominos[current_piece.shape][current_piece.rotation][row][col]) {
                    int draw_x = (current_piece.x + col) * BLOCK_SIZE;
                    int draw_y = (current_piece.y + row) * BLOCK_SIZE;
                    if (draw_y >= 0) {
                        lv_canvas_draw_rect(board_canvas,
                            draw_x, draw_y,
                            BLOCK_SIZE - 1, BLOCK_SIZE - 1, &rect_dsc);
                    }
                }
            }
        }
    }

    // Draw grid lines
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = lv_color_hex(0x2D2D44);
    line_dsc.width = 1;

    lv_point_t points[2];
    for (int i = 0; i <= BOARD_WIDTH; i++) {
        points[0].x = i * BLOCK_SIZE;
        points[0].y = 0;
        points[1].x = i * BLOCK_SIZE;
        points[1].y = BOARD_HEIGHT * BLOCK_SIZE;
        lv_canvas_draw_line(board_canvas, points, 2, &line_dsc);
    }

    for (int i = 0; i <= BOARD_HEIGHT; i++) {
        points[0].x = 0;
        points[0].y = i * BLOCK_SIZE;
        points[1].x = BOARD_WIDTH * BLOCK_SIZE;
        points[1].y = i * BLOCK_SIZE;
        lv_canvas_draw_line(board_canvas, points, 2, &line_dsc);
    }
}

// Draw next piece preview
static void draw_next_piece(void)
{
    if (!next_canvas) return;

    lv_draw_rect_dsc_t rect_dsc;
    lv_draw_rect_dsc_init(&rect_dsc);
    rect_dsc.radius = 2;

    lv_canvas_fill_bg(next_canvas, lv_color_hex(0x1A1A2E), LV_OPA_COVER);

    rect_dsc.bg_color = next_piece.color;
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            if (tetrominos[next_piece.shape][next_piece.rotation][row][col]) {
                lv_canvas_draw_rect(next_canvas,
                    col * BLOCK_SIZE, row * BLOCK_SIZE,
                    BLOCK_SIZE - 1, BLOCK_SIZE - 1, &rect_dsc);
            }
        }
    }
}

// Game tick - piece falls down
static void game_tick(lv_timer_t *timer)
{
    (void)timer;

    if (game_over_flag) return;

    piece_t test = current_piece;
    test.y++;

    if (check_collision(&test)) {
        lock_piece();
        clear_lines();
        spawn_piece();
    } else {
        current_piece.y++;
    }

    draw_board();
}

// Control button callbacks
static void on_btn_left(lv_event_t *e)
{
    (void)e;
    if (!game_over_flag) {
        move_piece(-1);
        draw_board();
    }
}

static void on_btn_right(lv_event_t *e)
{
    (void)e;
    if (!game_over_flag) {
        move_piece(1);
        draw_board();
    }
}

static void on_btn_rotate(lv_event_t *e)
{
    (void)e;
    if (!game_over_flag) {
        rotate_piece();
        draw_board();
    }
}

static void on_btn_drop(lv_event_t *e)
{
    (void)e;
    if (!game_over_flag) {
        drop_piece();
        draw_board();
    }
}

static void on_btn_down(lv_event_t *e)
{
    (void)e;
    if (!game_over_flag) {
        piece_t test = current_piece;
        test.y++;
        if (!check_collision(&test)) {
            current_piece.y++;
            score += 1;
            lv_label_set_text_fmt(score_label, "Score: %d", score);
            draw_board();
        }
    }
}

// Menu callback - return to main menu
static void on_btn_menu(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        // Stop game timer if still running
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

// Restart callback
static void restart_cb(lv_event_t *e)
{
    lv_obj_t *over = (lv_obj_t *)lv_event_get_user_data(e);
    if (over) lv_obj_del(over);

    // Reset game state
    memset(board, 0, sizeof(board));
    score = 0;
    lines_cleared = 0;
    level = 1;
    game_over_flag = false;

    init_piece(&current_piece);
    init_piece(&next_piece);

    lv_label_set_text(score_label, "Score: 0");
    lv_label_set_text(lines_label, "Lines: 0");
    lv_label_set_text(level_label, "Level: 1");

    draw_board();
    draw_next_piece();

    // Restart timer with level-based speed
    int speed = 500 - (level - 1) * 30;
    if (speed < 100) speed = 100;
    game_timer = lv_timer_create(game_tick, speed, NULL);
}

// Game over screen
static void game_over(void)
{
    ESP_LOGI(TAG, "Game Over - Score: %d, Lines: %d", score, lines_cleared);
    game_over_flag = true;
    lv_timer_del(game_timer);
    game_timer = NULL;

    lv_obj_t *over = lv_obj_create(screen_obj);
    lv_obj_set_size(over, disp_w * 0.85, disp_h * 0.35);
    lv_obj_center(over);
    lv_obj_set_style_bg_color(over, lv_color_hex(0x16213E), 0);
    lv_obj_set_style_bg_opa(over, LV_OPA_90, 0);
    lv_obj_set_style_radius(over, 16, 0);
    lv_obj_set_style_border_width(over, 2, 0);
    lv_obj_set_style_border_color(over, lv_color_hex(0x4ECCA3), 0);

    lv_obj_t *title = lv_label_create(over);
    lv_label_set_text(title, "GAME OVER");
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF6B6B), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    lv_obj_t *stats = lv_label_create(over);
    lv_label_set_text_fmt(stats, "Score: %d\nLines: %d\nLevel: %d",
                          score, lines_cleared, level);
    lv_obj_set_style_text_color(stats, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_align(stats, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(stats);

    // Restart button
    lv_obj_t *restart_btn = lv_btn_create(over);
    lv_obj_set_size(restart_btn, 140, 48);
    lv_obj_align(restart_btn, LV_ALIGN_BOTTOM_LEFT, 20, -16);
    lv_obj_set_style_bg_color(restart_btn, lv_color_hex(0x4ECCA3), 0);
    lv_obj_set_style_radius(restart_btn, 24, 0);

    lv_obj_t *restart_txt = lv_label_create(restart_btn);
    lv_label_set_text(restart_txt, "RESTART");
    lv_obj_set_style_text_color(restart_txt, lv_color_hex(0x0F3460), 0);
    lv_obj_center(restart_txt);

    lv_obj_add_event_cb(restart_btn, restart_cb, LV_EVENT_CLICKED, over);

    // Menu button
    lv_obj_t *menu_btn = lv_btn_create(over);
    lv_obj_set_size(menu_btn, 140, 48);
    lv_obj_align(menu_btn, LV_ALIGN_BOTTOM_RIGHT, -20, -16);
    lv_obj_set_style_bg_color(menu_btn, lv_color_hex(0x9D84B7), 0);
    lv_obj_set_style_radius(menu_btn, 24, 0);

    lv_obj_t *menu_txt = lv_label_create(menu_btn);
    lv_label_set_text(menu_txt, "MENU");
    lv_obj_set_style_text_color(menu_txt, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(menu_txt);

    lv_obj_add_event_cb(menu_btn, on_btn_menu, LV_EVENT_CLICKED, NULL);
}

// Start game
void game_start(void)
{
    ESP_LOGI(TAG, "Starting Tetris");

    disp_w = lv_disp_get_hor_res(NULL);
    disp_h = lv_disp_get_ver_res(NULL);
    srand((unsigned)time(NULL));

    // Create screen
    screen_obj = lv_obj_create(NULL);
    lv_disp_load_scr(screen_obj);
    lv_obj_set_style_bg_color(screen_obj, lv_color_hex(0x0F3460), 0);

    // Calculate board position (centered)
    board_offset_x = (disp_w - CANVAS_WIDTH) / 2;
    board_offset_y = 60;

    // Create board canvas with pre-allocated buffer
    board_canvas = lv_canvas_create(screen_obj);
    lv_canvas_set_buffer(board_canvas, board_buf,
                         CANVAS_WIDTH, CANVAS_HEIGHT,
                         LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(board_canvas, board_offset_x, board_offset_y);
    lv_obj_set_style_border_width(board_canvas, 3, 0);
    lv_obj_set_style_border_color(board_canvas, lv_color_hex(0x4ECCA3), 0);

    // Title
    lv_obj_t *title = lv_label_create(screen_obj);
    lv_label_set_text(title, "TETRIS");
    lv_obj_set_style_text_color(title, lv_color_hex(0x4ECCA3), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    // Menu button (top left)
    lv_obj_t *menu_btn = lv_btn_create(screen_obj);
    lv_obj_set_size(menu_btn, 70, 40);
    lv_obj_set_pos(menu_btn, 10, 10);
    lv_obj_set_style_bg_color(menu_btn, lv_color_hex(0xFF6B6B), 0);
    lv_obj_set_style_radius(menu_btn, 8, 0);
    lv_obj_t *menu_lbl = lv_label_create(menu_btn);
    lv_label_set_text(menu_lbl, "MENU");
    lv_obj_set_style_text_font(menu_lbl, &lv_font_montserrat_14, 0);
    lv_obj_center(menu_lbl);
    lv_obj_add_event_cb(menu_btn, on_btn_menu, LV_EVENT_CLICKED, NULL);

    // Score labels (right side)
    int label_x = board_offset_x + CANVAS_WIDTH + 20;

    score_label = lv_label_create(screen_obj);
    lv_label_set_text(score_label, "Score: 0");
    lv_obj_set_style_text_color(score_label, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(score_label, label_x, board_offset_y);

    lines_label = lv_label_create(screen_obj);
    lv_label_set_text(lines_label, "Lines: 0");
    lv_obj_set_style_text_color(lines_label, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(lines_label, label_x, board_offset_y + 30);

    level_label = lv_label_create(screen_obj);
    lv_label_set_text(level_label, "Level: 1");
    lv_obj_set_style_text_color(level_label, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(level_label, label_x, board_offset_y + 60);

    // Next piece preview
    lv_obj_t *next_label = lv_label_create(screen_obj);
    lv_label_set_text(next_label, "Next:");
    lv_obj_set_style_text_color(next_label, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(next_label, label_x, board_offset_y + 100);

    // Create next piece canvas with pre-allocated buffer
    next_canvas = lv_canvas_create(screen_obj);
    lv_canvas_set_buffer(next_canvas, next_buf,
                         4 * BLOCK_SIZE, 4 * BLOCK_SIZE,
                         LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(next_canvas, label_x, board_offset_y + 130);
    lv_obj_set_style_border_width(next_canvas, 2, 0);
    lv_obj_set_style_border_color(next_canvas, lv_color_hex(0x4ECCA3), 0);

    // Control buttons (bottom) - 5 buttons evenly spaced
    int btn_size = 60;
    int btn_y = disp_h - btn_size - 20;
    int total_width = disp_w - 40;  // 20px margin on each side
    int btn_spacing = (total_width - btn_size * 5) / 4;  // Space between buttons
    int start_x = 20;  // Left margin

    // Left button
    lv_obj_t *btn_left = lv_btn_create(screen_obj);
    lv_obj_set_size(btn_left, btn_size, btn_size);
    lv_obj_set_pos(btn_left, start_x, btn_y);
    lv_obj_set_style_radius(btn_left, btn_size/2, 0);
    lv_obj_set_style_bg_color(btn_left, lv_color_hex(0x1A1A2E), 0);
    lv_obj_t *lbl_left = lv_label_create(btn_left);
    lv_label_set_text(lbl_left, LV_SYMBOL_LEFT);
    lv_obj_center(lbl_left);
    lv_obj_add_event_cb(btn_left, on_btn_left, LV_EVENT_CLICKED, NULL);

    // Down button
    lv_obj_t *btn_down = lv_btn_create(screen_obj);
    lv_obj_set_size(btn_down, btn_size, btn_size);
    lv_obj_set_pos(btn_down, start_x + (btn_size + btn_spacing), btn_y);
    lv_obj_set_style_radius(btn_down, btn_size/2, 0);
    lv_obj_set_style_bg_color(btn_down, lv_color_hex(0x1A1A2E), 0);
    lv_obj_t *lbl_down = lv_label_create(btn_down);
    lv_label_set_text(lbl_down, LV_SYMBOL_DOWN);
    lv_obj_center(lbl_down);
    lv_obj_add_event_cb(btn_down, on_btn_down, LV_EVENT_CLICKED, NULL);

    // Rotate button (center)
    lv_obj_t *btn_rotate = lv_btn_create(screen_obj);
    lv_obj_set_size(btn_rotate, btn_size, btn_size);
    lv_obj_set_pos(btn_rotate, start_x + (btn_size + btn_spacing) * 2, btn_y);
    lv_obj_set_style_radius(btn_rotate, btn_size/2, 0);
    lv_obj_set_style_bg_color(btn_rotate, lv_color_hex(0x4ECCA3), 0);
    lv_obj_t *lbl_rotate = lv_label_create(btn_rotate);
    lv_label_set_text(lbl_rotate, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_color(lbl_rotate, lv_color_hex(0x0F3460), 0);
    lv_obj_center(lbl_rotate);
    lv_obj_add_event_cb(btn_rotate, on_btn_rotate, LV_EVENT_CLICKED, NULL);

    // Right button
    lv_obj_t *btn_right = lv_btn_create(screen_obj);
    lv_obj_set_size(btn_right, btn_size, btn_size);
    lv_obj_set_pos(btn_right, start_x + (btn_size + btn_spacing) * 3, btn_y);
    lv_obj_set_style_radius(btn_right, btn_size/2, 0);
    lv_obj_set_style_bg_color(btn_right, lv_color_hex(0x1A1A2E), 0);
    lv_obj_t *lbl_right = lv_label_create(btn_right);
    lv_label_set_text(lbl_right, LV_SYMBOL_RIGHT);
    lv_obj_center(lbl_right);
    lv_obj_add_event_cb(btn_right, on_btn_right, LV_EVENT_CLICKED, NULL);

    // Drop button
    lv_obj_t *btn_drop = lv_btn_create(screen_obj);
    lv_obj_set_size(btn_drop, btn_size, btn_size);
    lv_obj_set_pos(btn_drop, start_x + (btn_size + btn_spacing) * 4, btn_y);
    lv_obj_set_style_radius(btn_drop, btn_size/2, 0);
    lv_obj_set_style_bg_color(btn_drop, lv_color_hex(0xFF6B6B), 0);
    lv_obj_t *lbl_drop = lv_label_create(btn_drop);
    lv_label_set_text(lbl_drop, LV_SYMBOL_DOWNLOAD);
    lv_obj_center(lbl_drop);
    lv_obj_add_event_cb(btn_drop, on_btn_drop, LV_EVENT_CLICKED, NULL);

    // Initialize game
    memset(board, 0, sizeof(board));
    init_piece(&current_piece);
    init_piece(&next_piece);

    draw_board();
    draw_next_piece();

    // Start game timer
    game_timer = lv_timer_create(game_tick, 500, NULL);
}
