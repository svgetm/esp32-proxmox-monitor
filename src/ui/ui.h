#pragma once

typedef enum {
    UI_DASHBOARD,
    UI_CPU,
    UI_STORAGE,
    UI_GUESTS,
    UI_NETWORK,
    UI_DEVICE,
    UI_PAGE_COUNT,
} ui_page_t;

const char *ui_page_name(ui_page_t page);
ui_page_t ui_next_page(ui_page_t page);
ui_page_t ui_prev_page(ui_page_t page);
const char *ui_keyboard_group(unsigned layout, unsigned key);
