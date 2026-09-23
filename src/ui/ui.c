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

const char *ui_keyboard_group(unsigned layout, unsigned key)
{
    static const char *groups[4][10] = {
        {" ", ".,!?", "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz"},
        {" ", ".,!?", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"},
        {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"},
        {"_", ".,", "@", "#$", "%", "&", "*+", "-_", "=", "!?"}
    };
    if (layout >= 4 || key >= 10) return "";
    return groups[layout][key];
}
