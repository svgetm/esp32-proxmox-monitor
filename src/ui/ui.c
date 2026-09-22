#include "ui.h"

const char *ui_page_name(ui_page_t page)
{
    static const char *names[] = {"PVE", "SYSTEM", "STORAGE", "GUESTS", "NETWORK", "DEVICE"};
    return page < UI_PAGE_COUNT ? names[page] : "UNKNOWN";
}

ui_page_t ui_next_page(ui_page_t page)
{
    return (ui_page_t)((page + 1) % UI_PAGE_COUNT);
}

ui_page_t ui_prev_page(ui_page_t page)
{
    return (ui_page_t)((page + UI_PAGE_COUNT - 1) % UI_PAGE_COUNT);
}
