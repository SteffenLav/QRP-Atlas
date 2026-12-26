/* The settings drawer's card look (operator, 2026-12-26: "keep as close as
 * possible to the render proposal"). The section builders in ui.c stay as they
 * are; these functions restyle what they built. */
#pragma once
#include <stdbool.h>
#include "lvgl.h"

#define DRAWER_CARD_W 363

/* Turn a section container into a card. `title` adds a gold heading (NULL: the
 * section's own first label is the heading). `open` turns a lone button into
 * heading + green "Open". `star_cb` gets `id` as user data. */
void drawer_card_apply(lv_obj_t *sec, const char *title, bool open,
                       lv_event_cb_t star_cb, int id);
void drawer_card_set_star(lv_obj_t *sec, bool on);
/* The Favourites page draws no star: every card there is one. */
void drawer_card_show_star(lv_obj_t *sec, bool show);
/* Pills follow their hidden dropdown: selection, visibility, option list. */
void drawer_card_sync(lv_obj_t *sec);
