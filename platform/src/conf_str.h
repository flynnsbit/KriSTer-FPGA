/*
 * conf_str.h - Upstream MiSTer CONF_STR dynamic OSD parser & 64-bit status manager.
 *
 * Supports standard MiSTer CONF_STR tokens separated by ';':
 *   - First token: Core name (e.g. "DIRTFOX")
 *   - O[a:b],Label,Opt0,Opt1,...  : multi-bit option field in 64-bit status word
 *   - O[n],Label,Off,On           : single-bit option field (also hex bit index O[A:B])
 *   - T[n],Label                  : momentary toggle bit in status word
 *   - F,ext,Label / S,ext,Label   : ROM/disk file mount entry
 *   - DIP                         : DIP switch submenu marker
 *   - P1,Title / P1O...           : page/submenu declaration & page-scoped items
 *   - -                           : visual separator
 */
#ifndef KV260_CONF_STR_H
#define KV260_CONF_STR_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define CONF_MAX_ITEMS   64
#define CONF_MAX_OPTS    12
#define CONF_MAX_PAGES   10
#define CONF_LABEL_LEN   48
#define CONF_OPT_LEN     28

typedef enum {
    CONF_ITEM_SEP = 0,
    CONF_ITEM_OPTION,
    CONF_ITEM_TOGGLE,
    CONF_ITEM_FILE,
    CONF_ITEM_DIP,
    CONF_ITEM_PAGE
} conf_item_kind_t;

typedef struct {
    conf_item_kind_t kind;
    int              page;        /* 0 = root menu, 1..9 = submenu P1..P9 */
    int              target_page; /* for CONF_ITEM_PAGE */
    int              bit_lo;      /* lowest bit in 64-bit status word */
    int              bit_hi;      /* highest bit in 64-bit status word */
    char             label[CONF_LABEL_LEN];
    char             ext[24];     /* for CONF_ITEM_FILE */
    int              num_opts;
    char             opts[CONF_MAX_OPTS][CONF_OPT_LEN];
} conf_item_t;

typedef struct {
    char        core_name[32];
    int         num_items;
    conf_item_t items[CONF_MAX_ITEMS];
    uint64_t    status;
} conf_str_t;

int      conf_str_parse(conf_str_t *cs, const char *str);
uint32_t conf_str_get_opt(const conf_str_t *cs, const conf_item_t *it);
void     conf_str_set_opt(conf_str_t *cs, const conf_item_t *it, uint32_t val);
uint32_t conf_str_cycle_opt(conf_str_t *cs, const conf_item_t *it, int dir);
void     conf_str_pulse_toggle(conf_str_t *cs, const conf_item_t *it, bool high);
int      conf_str_save_cfg(const conf_str_t *cs, const char *path);
int      conf_str_load_cfg(conf_str_t *cs, const char *path);

#endif /* KV260_CONF_STR_H */
