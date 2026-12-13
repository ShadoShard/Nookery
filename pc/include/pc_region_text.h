/* PAL-style rewrites of the US dialogue and letter text (PAL regional settings). */
#ifndef PC_REGION_TEXT_H
#define PC_REGION_TEXT_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PC_REGION_TEXT_24H (1 << 0)     /* "9:00 p.m." -> "21:00", "{HOUR} {AMPM}" -> "{HOUR}:00" */
#define PC_REGION_TEXT_DATES (1 << 1)   /* "July 4th" -> "the 4th of July" */
#define PC_REGION_TEXT_NUMBERS (1 << 2) /* "1,000" -> "1.000" */
#define PC_REGION_TEXT_METRIC (1 << 3)  /* pounds, inches, feet, miles -> kg, cm, m, km */

typedef struct {
    /* Current text of a string control code (free/item strings, dates), or -1 when unknown. buf holds at least
     * 32 bytes. May be NULL. */
    int (*get_string)(int cont_code, u8* buf, int buf_size);
    int line_width; /* widest line that fits, in font pixels; US lines that are wider set the limit instead */
    /* How wide a line that ends a sentence may run into the window's margin instead of pushing its last words in
     * front of the next sentence, except on the last row of a page; 0 = never */
    int margin_width;
    int page_lines; /* lines per page, 0 = no limit */
} PCRegionTextLayout;

/* Rule groups enabled by the current settings; 0 when every PAL text option is off. */
int pc_region_text_flags(void);

/* Rewrites the text in place and returns its new length. Returns len unchanged when no rule applies or the
 * result would not fit the buffer. */
int pc_region_text_apply(u8* text, int len, int buf_size, int flags, const PCRegionTextLayout* layout);

#ifdef __cplusplus
}
#endif

#endif /* PC_REGION_TEXT_H */
