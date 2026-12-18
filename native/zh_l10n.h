#ifndef HK_ZH_L10N_H
#define HK_ZH_L10N_H
#include <stdint.h>
void ensure_cjk_font(void);
void *translated_string(const char *utf8);
void *tweak_translated_string(const char *utf8);
int is_tweak_header(const char *utf8);
int zh_l10n_font_ready(void);
void zh_l10n_reflow_tweak(void *text);
void *zh_l10n_replace_tmp(void *self, void *managed_str);
void *zh_l10n_seen_tmp_name(void);
void *zh_l10n_seen_tmp_desc(void);
extern __thread int g_tweak_refresh_depth;
extern void *g_area_title_tmp;
#endif
