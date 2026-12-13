/* PAL-style rewrites of the US dialogue and letter text.
 *
 * The PAL English release uses the US script with regional formats: 24-hour times, "the 4th of July" dates,
 * "1.000" numbers and metric units. These rules apply those formats to the US text when it is loaded, so only the
 * US disc is needed. A line that grows too wide is re-wrapped within its page. As in the PAL release, a line that
 * ends a sentence may instead run into the window's margin, and when the words cannot fit, the line keeps its breaks
 * and runs a little wider.
 *
 * Letters, digits, the space and the punctuation used here have their ASCII codes in the game's character set, so the
 * rules use C strings and characters (the tilde is the exception: CHAR_TILDE). */
#include "pc_region_text.h"

#include "m_font.h"
#include "pc_settings.h"

#include <string.h>

#define RT_MAX_TOKENS 1700
#define RT_TOKEN_BYTES 48
#define RT_STRING_MAX 32
#define RT_UNKNOWN_STRING_WIDTH 64
#define RT_MAX_LINES 128

/* A character or control code that shows on screen, after the codes in front of it that don't (pauses, button
 * waits, colors, animations). Rules only look at the visible part; the hidden codes stay with their token. */
typedef struct {
    u8 b[RT_TOKEN_BYTES];
    u8 n;   /* bytes in b */
    u8 pre; /* bytes of hidden codes at the start of b */
    u8 mod; /* written by a rule */
} RtTok;

typedef struct {
    RtTok t[RT_MAX_TOKENS];
    int n;
    int overflow;
    int changed;
    u8 hidden[RT_TOKEN_BYTES]; /* hidden codes of dropped tokens, put before the next token written */
    int hidden_n;
} RtSeq;

static RtSeq s_seq[2];

static const char* const s_months[12] = { "January", "February", "March",     "April",   "May",      "June",
                                          "July",    "August",   "September", "October", "November", "December" };

static const char* const s_number_words[13] = { "zero",  "one",   "two",  "three", "four",   "five",  "six",
                                                "seven", "eight", "nine", "ten",   "eleven", "twelve" };

int pc_region_text_flags(void) {
    int flags = 0;

    if (g_pc_settings.pal_24h_clock) {
        flags |= PC_REGION_TEXT_24H;
    }
    if (g_pc_settings.pal_date_order) {
        flags |= PC_REGION_TEXT_DATES;
    }
    if (g_pc_settings.pal_number_format) {
        flags |= PC_REGION_TEXT_NUMBERS;
    }
    if (g_pc_settings.pal_metric_units) {
        flags |= PC_REGION_TEXT_METRIC;
    }
    return flags;
}

/* ---- Reading tokens -------------------------------------------------------------------------------------------- */

static int rt_ch(const RtSeq* s, int i) {
    if (i < 0 || i >= s->n || s->t[i].n - s->t[i].pre != 1) {
        return -1;
    }
    return s->t[i].b[s->t[i].pre];
}

static int rt_code(const RtSeq* s, int i) {
    if (i < 0 || i >= s->n || s->t[i].n - s->t[i].pre < 2 || s->t[i].b[s->t[i].pre] != CHAR_CONTROL_CODE) {
        return -1;
    }
    return s->t[i].b[s->t[i].pre + 1];
}

static int rt_is_digit(int c) {
    return c >= '0' && c <= '9';
}

static int rt_is_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int rt_is_upper(int c) {
    return c >= 'A' && c <= 'Z';
}

static int rt_lower(int c) {
    return rt_is_upper(c) ? c - 'A' + 'a' : c;
}

static int rt_is_ws(int c) {
    return c == CHAR_SPACE || c == CHAR_NEW_LINE;
}

static int rt_is_string_code(int code) {
    return code >= 0 && code < mFont_CONT_CODE_NUM && mFont_cont_attr_get(code) == mFont_CONT_ATTRIBUTE_STRING;
}

static int rt_is_page_end(int code) {
    return code == mFont_CONT_CODE_LAST || code == mFont_CONT_CODE_CONTINUE || code == mFont_CONT_CODE_CLEAR ||
           code == mFont_CONT_CODE_MSG_TIME_END;
}

static int rt_is_free_or_item(int code) {
    return (code >= mFont_CONT_CODE_PUT_STRING_FREE0 && code <= mFont_CONT_CODE_PUT_STRING_FREE9) ||
           (code >= mFont_CONT_CODE_PUT_STRING_ITEM0 && code <= mFont_CONT_CODE_PUT_STRING_ITEM4) ||
           (code >= mFont_CONT_CODE_PUT_STRING_FREE10 && code <= mFont_CONT_CODE_PUT_STRING_FREE19);
}

/* A word or number may start at i: the previous token is not part of one. */
static int rt_word_start(const RtSeq* s, int i) {
    int c = rt_ch(s, i - 1);

    if (c == '.' && rt_ch(s, i - 2) == '.') {
        return TRUE; /* "...1,400 Bells" */
    }
    return !(rt_is_alpha(c) || rt_is_digit(c) || c == '\'' || c == '.' || c == ',' || c == ':' || c == '-');
}

static int rt_word_end(const RtSeq* s, int i) {
    return !rt_is_alpha(rt_ch(s, i)) && !rt_is_digit(rt_ch(s, i));
}

/* Matches str at i (ignoring case when ci). Returns the index after the match, or -1. */
static int rt_match(const RtSeq* s, int i, const char* str, int ci) {
    for (; *str != '\0'; str++, i++) {
        int c = rt_ch(s, i);

        if (c < 0 || (ci ? rt_lower(c) != rt_lower((u8)*str) : c != (u8)*str)) {
            return -1;
        }
    }
    return i;
}

static int rt_match_word(const RtSeq* s, int i, const char* str, int ci) {
    int end = rt_match(s, i, str, ci);

    return end >= 0 && rt_word_end(s, end) ? end : -1;
}

static int rt_skip_ws(const RtSeq* s, int i) {
    return rt_is_ws(rt_ch(s, i)) ? i + 1 : i;
}

/* Matches " word word...", each word after one space or newline. Returns the index after it, or -1. */
static int rt_match_phrase(const RtSeq* s, int i, const char* phrase) {
    char word[16];

    while (*phrase != '\0') {
        int len = 0;

        while (*phrase != '\0' && *phrase != ' ' && len < (int)sizeof(word) - 1) {
            word[len++] = *phrase++;
        }
        word[len] = '\0';
        if (*phrase == ' ') {
            phrase++;
        }
        if (!rt_is_ws(rt_ch(s, i))) {
            return -1;
        }
        i = rt_match_word(s, i + 1, word, TRUE);
        if (i < 0) {
            return -1;
        }
    }
    return i;
}

static int rt_read_number(const RtSeq* s, int i, int max_digits, int* value) {
    int digits = 0;

    *value = 0;
    while (rt_is_digit(rt_ch(s, i)) && digits < max_digits) {
        *value = *value * 10 + rt_ch(s, i) - '0';
        i++;
        digits++;
    }
    return digits > 0 && !rt_is_digit(rt_ch(s, i)) ? i : -1;
}

static int rt_read_number_word(const RtSeq* s, int i, int* value) {
    int n;

    for (n = 1; n < (int)(sizeof(s_number_words) / sizeof(s_number_words[0])); n++) {
        int end = rt_match_word(s, i, s_number_words[n], TRUE);

        if (end >= 0) {
            *value = n;
            return end;
        }
    }
    return -1;
}

/* True when the line that holds i is a sign entry: indented, and starting with a time or a label ("Open: 7:00 a.m.",
 * "9:00 a.m. - 10:00 p.m."). */
static int rt_sign_line(const RtSeq* s, int i) {
    int indent = 0;

    while (i > 0 && rt_ch(s, i - 1) != CHAR_NEW_LINE && !rt_is_page_end(rt_code(s, i - 1))) {
        i--;
    }
    while (rt_ch(s, i) == CHAR_SPACE) {
        i++;
        indent++;
    }
    if (indent < 2) {
        return FALSE;
    }
    if (rt_is_digit(rt_ch(s, i))) {
        return TRUE;
    }
    while (rt_is_alpha(rt_ch(s, i))) {
        i++;
    }
    return rt_ch(s, i) == ':';
}

/* ---- Writing tokens -------------------------------------------------------------------------------------------- */

static void rt_put_tok(RtSeq* out, const RtTok* tok) {
    RtTok* dst;

    if (out->n >= RT_MAX_TOKENS || out->hidden_n + tok->n > RT_TOKEN_BYTES) {
        out->overflow = TRUE;
        return;
    }
    dst = &out->t[out->n++];
    memcpy(dst->b, out->hidden, out->hidden_n);
    memcpy(dst->b + out->hidden_n, tok->b, tok->n);
    dst->n = (u8)(out->hidden_n + tok->n);
    dst->pre = (u8)(out->hidden_n + tok->pre);
    dst->mod = tok->mod;
    out->hidden_n = 0;
}

/* Keeps the hidden codes of tokens that a rule drops; they go before the next token written. */
static void rt_hide(RtSeq* out, const RtSeq* in, int from, int to) {
    for (; from < to; from++) {
        const RtTok* tok = &in->t[from];

        if (out->hidden_n + tok->pre > RT_TOKEN_BYTES) {
            out->overflow = TRUE;
            return;
        }
        memcpy(out->hidden + out->hidden_n, tok->b, tok->pre);
        out->hidden_n += tok->pre;
    }
}

/* Takes back the last tokens written, keeping their hidden codes. */
static void rt_unput(RtSeq* out, int count) {
    rt_hide(out, out, out->n - count, out->n);
    out->n -= count;
}

/* Hidden codes left at the end of a pass become a token of their own. */
static void rt_flush_hidden(RtSeq* out) {
    if (out->hidden_n > 0) {
        if (out->n < RT_MAX_TOKENS) {
            RtTok* dst = &out->t[out->n++];

            memcpy(dst->b, out->hidden, out->hidden_n);
            dst->n = (u8)out->hidden_n;
            dst->pre = (u8)out->hidden_n;
            dst->mod = FALSE;
        } else {
            out->overflow = TRUE;
        }
        out->hidden_n = 0;
    }
}

static void rt_put_char(RtSeq* out, int c) {
    RtTok tok;

    tok.b[0] = (u8)c;
    tok.n = 1;
    tok.pre = 0;
    tok.mod = TRUE;
    rt_put_tok(out, &tok);
    out->changed = TRUE;
}

/* Copies a character token with its hidden codes, with c in place of its character. */
static void rt_put_replaced(RtSeq* out, const RtTok* tok, int c) {
    RtTok copy = *tok;

    copy.b[copy.pre] = (u8)c;
    copy.mod = TRUE;
    rt_put_tok(out, &copy);
    out->changed = TRUE;
}

static void rt_set_ch(RtSeq* s, int i, int c) {
    s->t[i].b[s->t[i].pre] = (u8)c;
    s->t[i].mod = TRUE;
}

static void rt_put_str(RtSeq* out, const char* str) {
    while (*str != '\0') {
        rt_put_char(out, (u8)*str++);
    }
}

static void rt_put_range(RtSeq* out, const RtSeq* in, int from, int to) {
    for (; from < to; from++) {
        rt_put_tok(out, &in->t[from]);
    }
}

/* Copies tokens and marks them as changed, for text that was moved. */
static void rt_put_moved(RtSeq* out, const RtSeq* in, int from, int to) {
    for (; from < to; from++) {
        RtTok tok = in->t[from];

        tok.mod = TRUE;
        rt_put_tok(out, &tok);
    }
    out->changed = TRUE;
}

static void rt_put_int(RtSeq* out, int value) {
    char buf[12];
    int len = 0;

    do {
        buf[len++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0 && len < (int)sizeof(buf));
    while (len > 0) {
        rt_put_char(out, buf[--len]);
    }
}

static void rt_put_time(RtSeq* out, int hour, int min) {
    rt_put_int(out, hour);
    rt_put_char(out, ':');
    rt_put_char(out, '0' + min / 10);
    rt_put_char(out, '0' + min % 10);
}

/* True when the next word written to out starts a sentence. */
static int rt_sentence_start(const RtSeq* out) {
    int ws = FALSE;
    int i;

    for (i = out->n - 1; i >= 0; i--) {
        int c = rt_ch(out, i);
        int code = rt_code(out, i);

        if (rt_is_ws(c)) {
            ws = TRUE;
        } else if (code >= 0) {
            if (rt_is_page_end(code)) {
                return TRUE;
            }
            if (rt_is_string_code(code)) {
                return FALSE;
            }
        } else if (c == '"' && !ws) {
            continue; /* an opening quote */
        } else if (c == '.' && rt_ch(out, i - 1) == '.') {
            return FALSE; /* "Your birthday is...\nthe 5th of May" */
        } else {
            return ws && (c == '.' || c == '!' || c == '?' || c == CHAR_TILDE);
        }
    }
    return TRUE;
}

/* True when the next token written to out starts a heading or dateline: an indented line, or a line that starts
 * the text or a page, or follows an empty line. */
static int rt_heading_start(const RtSeq* out) {
    int spaces = 0;
    int newlines = 0;
    int i;

    for (i = out->n - 1; i >= 0; i--) {
        int c = rt_ch(out, i);

        if (rt_is_page_end(rt_code(out, i))) {
            return TRUE;
        }
        if (c == CHAR_NEW_LINE) {
            if ((newlines == 0 && spaces >= 2) || ++newlines == 2) {
                return TRUE;
            }
        } else if (c == CHAR_SPACE) {
            spaces += newlines == 0;
        } else {
            return FALSE;
        }
    }
    return TRUE;
}

/* Index in out of the word just before the last space, when it equals word; otherwise -1. */
static int rt_prev_word(const RtSeq* out, const char* word) {
    int start = out->n - 1 - (int)strlen(word);

    if (start < 0 || !rt_is_ws(rt_ch(out, out->n - 1)) || !rt_word_start(out, start)) {
        return -1;
    }
    return rt_match(out, start, word, TRUE) == out->n - 1 ? start : -1;
}

/* ---- Strings behind control codes ------------------------------------------------------------------------------ */

static int rt_get_string(const PCRegionTextLayout* layout, int code, u8* buf) {
    int len = -1;

    if (layout->get_string != NULL) {
        len = layout->get_string(code, buf, RT_STRING_MAX);
    }
    if (len > RT_STRING_MAX) {
        len = RT_STRING_MAX;
    }
    while (len > 0 && buf[len - 1] == CHAR_SPACE) {
        len--;
    }
    return len;
}

static int rt_is_month_name(const u8* str, int len) {
    int m;

    for (m = 0; m < 12; m++) {
        if ((int)strlen(s_months[m]) == len && memcmp(str, s_months[m], len) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static int rt_is_ordinal(const u8* str, int len) {
    int digits = 0;

    while (digits < len && rt_is_digit(str[digits])) {
        digits++;
    }
    if (digits < 1 || digits > 2 || len != digits + 2) {
        return FALSE;
    }
    str += digits;
    return (str[0] == 's' && str[1] == 't') || (str[0] == 'n' && str[1] == 'd') || (str[0] == 'r' && str[1] == 'd') ||
           (str[0] == 't' && str[1] == 'h');
}

static int rt_code_is_month(const PCRegionTextLayout* layout, int code) {
    u8 buf[RT_STRING_MAX];
    int len;

    if (code == mFont_CONT_CODE_PUT_STRING_MONTH) {
        return TRUE;
    }
    if (!rt_is_free_or_item(code)) {
        return FALSE;
    }
    len = rt_get_string(layout, code, buf);
    return len > 0 && rt_is_month_name(buf, len);
}

static int rt_code_is_day(const PCRegionTextLayout* layout, int code) {
    u8 buf[RT_STRING_MAX];
    int len;

    if (code == mFont_CONT_CODE_PUT_STRING_DAY) {
        return TRUE;
    }
    if (!rt_is_free_or_item(code)) {
        return FALSE;
    }
    len = rt_get_string(layout, code, buf);
    return len > 0 && rt_is_ordinal(buf, len);
}

/* ---- 24-hour times --------------------------------------------------------------------------------------------- */

enum { RT_NO_SUFFIX, RT_AM, RT_PM };

/* Matches an optional space or newline and then "a.m.", "p.m.", "am" or "pm". */
static int rt_read_suffix(const RtSeq* s, int i, int* kind, int* periods) {
    static const char* const suffixes[] = { "a.m.", "p.m.", "am", "pm" };
    int n;

    i = rt_skip_ws(s, i);
    for (n = 0; n < 4; n++) {
        int end = rt_match(s, i, suffixes[n], TRUE);

        if (end >= 0 && !rt_is_alpha(rt_ch(s, end))) {
            *kind = (n % 2 == 0) ? RT_AM : RT_PM;
            *periods = n < 2;
            return end;
        }
    }
    return -1;
}

/* Phrases that only make sense with a 12-hour time; they are dropped after a converted time. */
static int rt_read_day_phrase(const RtSeq* s, int i, int* kind) {
    static const struct {
        const char* phrase;
        int kind;
    } phrases[] = {
        { "in the morning", RT_AM },
        { "in the afternoon", RT_PM },
        { "in the evening", RT_PM },
        { "at night", RT_PM },
    };
    int n;

    for (n = 0; n < (int)(sizeof(phrases) / sizeof(phrases[0])); n++) {
        int end = rt_match_phrase(s, i, phrases[n].phrase);

        if (end >= 0) {
            *kind = phrases[n].kind;
            return end;
        }
    }
    return -1;
}

static int rt_hour24(int hour, int kind) {
    if (kind == RT_AM) {
        return hour % 12;
    }
    if (kind == RT_PM) {
        return hour % 12 + 12;
    }
    return hour;
}

/* Reads "7", "7:30" or a number word ("seven") at i. */
static int rt_read_clock(const RtSeq* s, int i, int* hour, int* min, int* has_min, int* is_word) {
    int end;

    *min = 0;
    *has_min = FALSE;
    *is_word = FALSE;
    if (!rt_word_start(s, i)) {
        return -1;
    }
    end = rt_read_number(s, i, 2, hour);
    if (end >= 0) {
        if (rt_ch(s, end) == ':') {
            int min_end = rt_read_number(s, end + 1, 2, min);

            if (min_end != end + 3 || *min > 59) {
                return -1;
            }
            *has_min = TRUE;
            end = min_end;
        }
    } else {
        end = rt_read_number_word(s, i, hour);
        *is_word = TRUE;
    }
    return (end >= 0 && *hour >= 1 && *hour <= 12 && rt_word_end(s, end)) ? end : -1;
}

/* True when the text at i (just after a dropped "p.m.") starts a new sentence, so the suffix's period ended one.
 * At the end of a line that is only so when the page ends there too, and sign entries get no period. */
static int rt_sentence_follows(const RtSeq* s, int i) {
    if (rt_ch(s, i) == CHAR_SPACE) {
        i++;
        if (rt_is_upper(rt_ch(s, i))) {
            return TRUE;
        }
    }
    if (i < s->n && rt_ch(s, i) != CHAR_NEW_LINE && !rt_is_page_end(rt_code(s, i))) {
        return FALSE;
    }
    if (rt_sign_line(s, i)) {
        return FALSE;
    }
    while (rt_ch(s, i) == CHAR_NEW_LINE) {
        i++;
    }
    return i >= s->n || rt_is_page_end(rt_code(s, i));
}

/* Drops the suffix [from, after) of the time just written. The space before the suffix was copied last; a newline
 * there is kept so the lines stay as they were. Returns the index to continue reading from. */
static int rt_drop_suffix(RtSeq* out, const RtSeq* in, int from, int after, int periods) {
    int newline = FALSE;

    if (out->n > 0 && rt_is_ws(rt_ch(out, out->n - 1))) {
        newline = rt_ch(out, out->n - 1) == CHAR_NEW_LINE;
        rt_unput(out, 1);
    }
    rt_hide(out, in, from, after);
    if (periods && rt_sentence_follows(in, after)) {
        rt_put_char(out, '.');
    }
    if (newline) {
        rt_put_char(out, CHAR_NEW_LINE);
        if (rt_ch(in, after) == CHAR_SPACE) {
            rt_hide(out, in, after, after + 1);
            after++;
        }
    }
    out->changed = TRUE;
    return after;
}

/* "6:00 and 10:00 p.m.", "10 to 2 p.m.": the first time takes the suffix of the second. */
static int rt_range_suffix(const RtSeq* s, int i, int hour, int* kind) {
    static const char* const connectors[] = { "and", "to", "through", "until", "till", "-" };
    int n;

    for (n = 0; n < (int)(sizeof(connectors) / sizeof(connectors[0])); n++) {
        int j = rt_skip_ws(s, i);
        int end = connectors[n][0] == '-' ? rt_match(s, j, "-", FALSE) : rt_match_word(s, j, connectors[n], TRUE);

        if (end >= 0) {
            int hour2;
            int min2;
            int has_min2;
            int is_word2;
            int periods;
            int clock_end;

            j = rt_skip_ws(s, end);
            clock_end = rt_read_clock(s, j, &hour2, &min2, &has_min2, &is_word2);
            if (clock_end >= 0 && !is_word2 && rt_read_suffix(s, clock_end, kind, &periods) >= 0) {
                if (rt_hour24(hour, *kind) > rt_hour24(hour2, *kind)) {
                    *kind = (*kind == RT_PM) ? RT_AM : RT_PM;
                }
                return TRUE;
            }
        }
    }
    return FALSE;
}

static void rt_pass_time(const RtSeq* in, RtSeq* out) {
    int i = 0;

    while (i < in->n) {
        int code = rt_code(in, i);
        int hour;
        int min;
        int has_min;
        int is_word;
        int end;

        if (code == mFont_CONT_CODE_PUT_STRING_HOUR) {
            int kind;
            int periods;
            int next;

            rt_put_tok(out, &in->t[i]);
            i++;
            if (rt_ch(in, i) == ':') {
                continue; /* {HOUR}:{MIN} */
            }
            rt_put_str(out, ":00");
            next = rt_skip_ws(in, i);
            if (rt_code(in, next) == mFont_CONT_CODE_PUT_STRING_AM_PM) {
                rt_put_range(out, in, i, next);
                i = rt_drop_suffix(out, in, next, next + 1, TRUE);
            } else if ((next = rt_match_phrase(in, i, "o'clock")) >= 0) {
                rt_hide(out, in, i, next);
                i = next;
                if ((next = rt_read_day_phrase(in, i, &kind)) >= 0) {
                    rt_hide(out, in, i, next);
                    i = next;
                }
            } else if ((next = rt_read_suffix(in, i, &kind, &periods)) >= 0) {
                rt_put_range(out, in, i, rt_skip_ws(in, i));
                i = rt_drop_suffix(out, in, rt_skip_ws(in, i), next, periods);
            }
            continue;
        }
        if (code == mFont_CONT_CODE_PUT_STRING_AM_PM) {
            i = rt_drop_suffix(out, in, i, i + 1, TRUE);
            continue;
        }

        end = rt_read_clock(in, i, &hour, &min, &has_min, &is_word);
        if (end >= 0) {
            int kind = RT_NO_SUFFIX;
            int periods = FALSE;
            int suffix_end = rt_read_suffix(in, end, &kind, &periods);
            int oclock_end = -1;
            int phrase_end = -1;
            int convert = FALSE;

            if (suffix_end >= 0 && is_word && !periods) {
                suffix_end = -1; /* "Which one am I thinking of?" */
            }
            if (suffix_end >= 0) {
                convert = TRUE;
            } else {
                /* "4 o'clock", "9:00 at night", "six in the evening", "6 to 10 p.m." */
                oclock_end = rt_match_phrase(in, end, "o'clock");
                phrase_end = rt_read_day_phrase(in, oclock_end >= 0 ? oclock_end : end, &kind);
                convert = oclock_end >= 0 || phrase_end >= 0 || (!is_word && rt_range_suffix(in, end, hour, &kind));
            }

            if (convert) {
                rt_hide(out, in, i, end);
                rt_put_time(out, rt_hour24(hour, kind), min);
                if (suffix_end >= 0) {
                    int from = rt_skip_ws(in, end);

                    rt_put_range(out, in, end, from);
                    i = rt_drop_suffix(out, in, from, suffix_end, periods);
                    if ((phrase_end = rt_read_day_phrase(in, i, &kind)) >= 0) {
                        rt_hide(out, in, i, phrase_end);
                        i = phrase_end;
                    }
                } else if (phrase_end >= 0) {
                    rt_hide(out, in, end, phrase_end);
                    i = phrase_end;
                } else if (oclock_end >= 0) {
                    rt_hide(out, in, end, oclock_end);
                    i = oclock_end;
                } else {
                    i = end;
                }
                continue;
            }
            if (!is_word) {
                rt_put_range(out, in, i, end);
                i = end;
                continue;
            }
        }

        rt_put_tok(out, &in->t[i]);
        i++;
    }
}

/* ---- Day/month dates ------------------------------------------------------------------------------------------- */

static int rt_read_month(const RtSeq* s, int i) {
    int prev = rt_ch(s, i - 1);
    int m;

    if (rt_is_alpha(prev) || rt_is_digit(prev) || prev == '\'') {
        return -1;
    }
    for (m = 0; m < 12; m++) {
        int end = rt_match_word(s, i, s_months[m], FALSE);

        if (end >= 0) {
            return end;
        }
    }
    return -1;
}

/* "4th", "22nd" */
static int rt_read_ordinal(const RtSeq* s, int i) {
    int value;
    int end = rt_read_number(s, i, 2, &value);

    if (end < 0 || value < 1 || value > 31) {
        return -1;
    }
    if (rt_match(s, end, "st", FALSE) < 0 && rt_match(s, end, "nd", FALSE) < 0 && rt_match(s, end, "rd", FALSE) < 0 &&
        rt_match(s, end, "th", FALSE) < 0) {
        return -1;
    }
    return rt_word_end(s, end + 2) ? end + 2 : -1;
}

/* The days after a month: "4th", "5th, 6th and 7th", "5th-7th", "5th through 7th" or a day string code. */
static int rt_read_days(const RtSeq* s, int i, const PCRegionTextLayout* layout) {
    int end;

    if (rt_code_is_day(layout, rt_code(s, i))) {
        return i + 1;
    }
    end = rt_read_ordinal(s, i);
    if (end < 0) {
        return -1;
    }
    for (;;) {
        int j;
        int next;

        if (rt_ch(s, end) == ',' || rt_ch(s, end) == '-') {
            j = rt_skip_ws(s, end + 1);
        } else {
            int k = rt_skip_ws(s, end);
            int word_end;

            if ((word_end = rt_match_word(s, k, "and", FALSE)) < 0 &&
                (word_end = rt_match_word(s, k, "through", FALSE)) < 0 &&
                (word_end = rt_match_word(s, k, "to", FALSE)) < 0) {
                return end;
            }
            j = rt_skip_ws(s, word_end);
        }
        next = rt_read_ordinal(s, j);
        if (next < 0) {
            return end;
        }
        end = next;
    }
}

/* Writes the article before a day-first date. A date heading or dateline ("5th of May, 2003") gets none. */
static void rt_put_article(RtSeq* out, const RtSeq* in, int after) {
    int prev;
    int c = rt_ch(in, after);

    if (rt_prev_word(out, "the") >= 0) {
        return; /* "the July 4th Fireworks" */
    }
    if ((prev = rt_prev_word(out, "next")) >= 0) {
        /* "next May 5th" -> "on the 5th of May" */
        rt_unput(out, out->n - prev);
        rt_put_str(out, rt_sentence_start(out) ? "On " : "on ");
    } else if (rt_heading_start(out) &&
               (c == ',' || c == CHAR_NEW_LINE || after >= in->n || rt_is_page_end(rt_code(in, after)))) {
        return;
    }
    rt_put_str(out, rt_sentence_start(out) ? "The " : "the ");
}

static void rt_pass_dates(const RtSeq* in, RtSeq* out, const PCRegionTextLayout* layout) {
    int i = 0;

    while (i < in->n) {
        int m_end = rt_read_month(in, i);

        if (m_end < 0 && rt_code_is_month(layout, rt_code(in, i))) {
            m_end = i + 1;
        }
        if (m_end >= 0 && rt_is_ws(rt_ch(in, m_end))) {
            int d_end = rt_read_days(in, m_end + 1, layout);

            if (d_end >= 0) {
                /* "the <days> of <month>" */
                rt_put_article(out, in, d_end);
                rt_put_moved(out, in, m_end + 1, d_end);
                rt_put_str(out, " of ");
                rt_hide(out, in, m_end, m_end + 1);
                rt_put_moved(out, in, i, m_end);
                i = d_end;
                continue;
            }
        }
        rt_put_tok(out, &in->t[i]);
        i++;
    }
}

/* ---- Number format --------------------------------------------------------------------------------------------- */

static void rt_pass_numbers(const RtSeq* in, RtSeq* out) {
    int i = 0;

    while (i < in->n) {
        if (rt_is_digit(rt_ch(in, i)) && rt_word_start(in, i)) {
            int digits = 0;
            int groups = 0;
            int end = i;

            while (rt_is_digit(rt_ch(in, end))) {
                end++;
                digits++;
            }
            if (digits <= 3) {
                while (rt_ch(in, end) == ',' && rt_is_digit(rt_ch(in, end + 1)) && rt_is_digit(rt_ch(in, end + 2)) &&
                       rt_is_digit(rt_ch(in, end + 3)) && !rt_is_digit(rt_ch(in, end + 4))) {
                    end += 4;
                    groups++;
                }
            }
            if (groups > 0 && !rt_is_alpha(rt_ch(in, end))) {
                for (; i < end; i++) {
                    if (rt_ch(in, i) == ',') {
                        rt_put_replaced(out, &in->t[i], '.');
                    } else {
                        rt_put_tok(out, &in->t[i]);
                    }
                }
                continue;
            }
            rt_put_range(out, in, i, end);
            i = end;
            continue;
        }
        rt_put_tok(out, &in->t[i]);
        i++;
    }
}

/* ---- Metric units ---------------------------------------------------------------------------------------------- */

enum { RT_POUND, RT_INCH, RT_FOOT, RT_MILE, RT_UNIT_NUM };

static const struct {
    const char* plural;
    const char* singular;
    int metric_per_100; /* metric tenths per 100 US units: kg, cm, m, km */
    const char* metric_plural;
    const char* metric_singular;
} s_units[RT_UNIT_NUM] = {
    { "pounds", "pound", 454, "kg", "kg" },
    { "inches", "inch", 2540, "cm", "cm" },
    { "feet", "foot", 305, "m", "m" },
    { "miles", "mile", 1609, "km", "km" },
};

static int rt_read_unit(const RtSeq* s, int i, int* unit) {
    int u;

    for (u = 0; u < RT_UNIT_NUM; u++) {
        int end = rt_match_word(s, i, s_units[u].plural, TRUE);

        if (end < 0) {
            end = rt_match_word(s, i, s_units[u].singular, TRUE);
        }
        if (end >= 0) {
            *unit = u;
            return end;
        }
    }
    return -1;
}

/* Converts an amount to metric tenths, rounded to whole units from 2 up. */
static int rt_metric_tenths(int amount, int unit) {
    int tenths = (amount * s_units[unit].metric_per_100 + 50) / 100;

    if (tenths >= 20) {
        tenths = (tenths + 5) / 10 * 10;
    }
    return tenths > 0 ? tenths : 1;
}

static void rt_put_metric(RtSeq* out, int amount, int unit, int with_unit) {
    int tenths = rt_metric_tenths(amount, unit);

    rt_put_int(out, tenths / 10);
    if (tenths % 10 != 0) {
        rt_put_char(out, '.');
        rt_put_char(out, '0' + tenths % 10);
    }
    if (with_unit) {
        rt_put_char(out, ' ');
        rt_put_str(out, tenths == 10 ? s_units[unit].metric_singular : s_units[unit].metric_plural);
    }
}

/* "8 to 46 feet": the first amount has no unit of its own. */
static int rt_range_unit(const RtSeq* s, int i, int* unit) {
    int j = rt_skip_ws(s, i);
    int end = rt_match_word(s, j, "to", TRUE);
    int amount;

    if (end < 0) {
        return FALSE;
    }
    end = rt_read_number(s, rt_skip_ws(s, end), 4, &amount);
    return end >= 0 && rt_is_ws(rt_ch(s, end)) && rt_read_unit(s, end + 1, unit) >= 0;
}

/* The text already gives the metric amount itself ("30 feet in length. That's 9 meters!"). */
static int rt_states_metric(const RtSeq* s) {
    static const char* const names[] = { "meters", "centimeters", "kilometers", "kilograms" };
    int i;
    int n;

    for (i = 0; i < s->n; i++) {
        for (n = 0; n < (int)(sizeof(names) / sizeof(names[0])); n++) {
            if (rt_word_start(s, i) && rt_match_word(s, i, names[n], TRUE) >= 0) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

static void rt_pass_metric(const RtSeq* in, RtSeq* out) {
    int stated = rt_states_metric(in);
    int i = 0;

    while (i < in->n) {
        int amount = 0;
        int unit;
        int end = -1;
        int is_word = FALSE;
        int another = FALSE;

        if (rt_word_start(in, i)) {
            end = rt_read_number(in, i, 4, &amount);
            if (end < 0 && (end = rt_read_number_word(in, i, &amount)) >= 0) {
                is_word = TRUE;
            }
            if (end < 0 && (end = rt_match_word(in, i, "another", TRUE)) >= 0) {
                amount = 1;
                is_word = TRUE;
                another = TRUE;
            }
        }
        if (end >= 0) {
            int unit_end = rt_is_ws(rt_ch(in, end)) ? rt_read_unit(in, end + 1, &unit) : -1;

            /* "ten pounds", "6 inches", "another mile". Number words are left with feet and inches ("on her own
             * two feet"), and "another pound" is left to the wording rule below. Text that already gives the
             * metric amount keeps the US one, as in the PAL release. */
            if (unit_end >= 0 && !stated && (!is_word || unit == RT_POUND || unit == RT_MILE) &&
                (!another || unit != RT_POUND)) {
                if (another) {
                    rt_put_range(out, in, i, end + 1);
                    rt_hide(out, in, end + 1, unit_end);
                } else {
                    rt_hide(out, in, i, unit_end);
                }
                rt_put_metric(out, amount, unit, TRUE);
                i = unit_end;
                continue;
            }
            if (!is_word && !stated && rt_range_unit(in, end, &unit)) {
                rt_hide(out, in, i, end);
                rt_put_metric(out, amount, unit, FALSE);
                i = end;
                continue;
            }
            if (!is_word) {
                /* "8-incher": fish sizes are in cm with this option */
                int incher = rt_match_word(in, end, "-incher", TRUE);

                rt_put_range(out, in, i, end);
                if (incher >= 0) {
                    rt_hide(out, in, end, incher);
                    rt_put_str(out, "-cm fish");
                    i = incher;
                } else {
                    i = end;
                }
                continue;
            }
        }

        /* "{FREE3}-incher" */
        if (rt_is_string_code(rt_code(in, i)) && (end = rt_match_word(in, i + 1, "-incher", TRUE)) >= 0) {
            rt_put_tok(out, &in->t[i]);
            rt_hide(out, in, i + 1, end);
            rt_put_str(out, "-cm fish");
            i = end;
            continue;
        }

        /* Weights without an amount to convert keep their wording: "a few pounds", "another pound", "1.{ITEM2}
         * pounds" */
        if (rt_word_start(in, i) && (end = rt_read_unit(in, i, &unit)) >= 0 && unit == RT_POUND) {
            int counted =
                rt_is_ws(rt_ch(in, i - 1)) && (rt_is_digit(rt_ch(in, i - 2)) || rt_is_string_code(rt_code(in, i - 2)));

            rt_hide(out, in, i, end);
            if (counted) {
                rt_put_str(out, "kg");
            } else {
                rt_put_str(out, rt_is_upper(rt_ch(in, i)) ? "K" : "k");
                rt_put_str(out, rt_match_word(in, i, "pound", TRUE) >= 0 ? "ilogram" : "ilograms");
            }
            i = end;
            continue;
        }

        rt_put_tok(out, &in->t[i]);
        i++;
    }
}

/* ---- Layout ---------------------------------------------------------------------------------------------------- */

static int rt_code_width(int code, const PCRegionTextLayout* layout) {
    static const struct {
        int code;
        const char* sample;
    } samples[] = {
        { mFont_CONT_CODE_PUT_STRING_YEAR, "2030" },      { mFont_CONT_CODE_PUT_STRING_MONTH, "September" },
        { mFont_CONT_CODE_PUT_STRING_WEEK, "Wednesday" }, { mFont_CONT_CODE_PUT_STRING_DAY, "30th" },
        { mFont_CONT_CODE_PUT_STRING_HOUR, "23" },        { mFont_CONT_CODE_PUT_STRING_MIN, "00" },
        { mFont_CONT_CODE_PUT_STRING_SEC, "00" },         { mFont_CONT_CODE_PUT_STRING_AM_PM, "p.m." },
    };
    u8 buf[RT_STRING_MAX];
    int len;
    int n;

    if (!rt_is_string_code(code)) {
        return 0;
    }
    len = rt_get_string(layout, code, buf);
    if (len >= 0) {
        return mFont_GetStringWidth(buf, len, TRUE);
    }
    for (n = 0; n < (int)(sizeof(samples) / sizeof(samples[0])); n++) {
        if (samples[n].code == code) {
            return mFont_GetStringWidth((u8*)samples[n].sample, (int)strlen(samples[n].sample), TRUE);
        }
    }
    return RT_UNKNOWN_STRING_WIDTH;
}

/* Width of the hidden codes in front of a token: only the space code takes room. */
static int rt_hidden_width(const RtTok* tok) {
    int width = 0;
    int k = 0;

    while (k < tok->pre) {
        int size = mFont_CodeSize_get((u8*)&tok->b[k]);

        if (tok->b[k] == CHAR_CONTROL_CODE && tok->b[k + 1] == mFont_CONT_CODE_SPACE && size > 2) {
            width += tok->b[k + 2];
        }
        k += size > 0 ? size : 1;
    }
    return width;
}

static int rt_tok_width(const RtSeq* s, int i, const PCRegionTextLayout* layout) {
    int c = rt_ch(s, i);
    int width = rt_hidden_width(&s->t[i]);

    if (c >= 0) {
        return width + (c == CHAR_NEW_LINE ? 0 : mFont_GetCodeWidth((u8)c, TRUE));
    }
    return width + rt_code_width(rt_code(s, i), layout);
}

static int rt_line_end(const RtSeq* s, int i) {
    while (i < s->n && rt_ch(s, i) != CHAR_NEW_LINE && !rt_is_page_end(rt_code(s, i))) {
        i++;
    }
    return i;
}

static int rt_width(const RtSeq* s, int from, int to, const PCRegionTextLayout* layout) {
    int width = 0;

    for (; from < to; from++) {
        width += rt_tok_width(s, from, layout);
    }
    return width;
}

static int rt_has_mod(const RtSeq* s, int from, int to) {
    for (; from < to; from++) {
        if (s->t[from].mod) {
            return TRUE;
        }
    }
    return FALSE;
}

static int rt_lead_spaces(const RtSeq* s, int from, int to) {
    int lead = 0;

    while (from + lead < to && rt_ch(s, from + lead) == CHAR_SPACE) {
        lead++;
    }
    return lead;
}

/* Widths of the lines, in order. Returns the line count, or -1 when there are too many. */
static int rt_line_widths(const RtSeq* s, int* widths, const PCRegionTextLayout* layout) {
    int lines = 0;
    int i = 0;

    for (;;) {
        int end = rt_line_end(s, i);

        if (lines >= RT_MAX_LINES) {
            return -1;
        }
        widths[lines++] = rt_width(s, i, end, layout);
        if (end >= s->n) {
            return lines;
        }
        i = end + 1;
    }
}

static int rt_count_lines(const RtSeq* s) {
    int lines = 1;
    int i;

    for (i = 0; i < s->n; i++) {
        if (rt_ch(s, i) == CHAR_NEW_LINE || rt_is_page_end(rt_code(s, i))) {
            lines++;
        }
    }
    return lines;
}

/* Keeps indented lines centered on the same point after a rule changed their width. */
static void rt_recenter(const RtSeq* in, RtSeq* out, const int* old_widths, const PCRegionTextLayout* layout) {
    int space = mFont_GetCodeWidth(CHAR_SPACE, TRUE);
    int line = 0;
    int i = 0;

    for (;;) {
        int end = rt_line_end(in, i);
        int lead = rt_lead_spaces(in, i, end);

        if (lead >= 2 && space > 0 && rt_has_mod(in, i, end)) {
            int delta = rt_width(in, i, end, layout) - old_widths[line];
            int keep = lead - (delta + space) / (2 * space);

            if (keep < 0) {
                keep = 0;
            }
            rt_hide(out, in, i, i + lead);
            while (keep-- > 0) {
                rt_put_char(out, CHAR_SPACE);
            }
            i += lead;
        }
        rt_put_range(out, in, i, end < in->n ? end + 1 : end);
        if (end >= in->n) {
            return;
        }
        i = end + 1;
        line++;
    }
}

/* Lines shown on the page around i. Empty lines at the end of a page (the US text pads pages with them) don't
 * count. */
static int rt_page_lines(const RtSeq* s, int i) {
    int lines = 1;
    int pending = 0;

    while (i > 0 && !rt_is_page_end(rt_code(s, i - 1))) {
        i--;
    }
    for (; i < s->n && !rt_is_page_end(rt_code(s, i)); i++) {
        if (rt_ch(s, i) == CHAR_NEW_LINE) {
            pending++;
        } else {
            lines += pending;
            pending = 0;
        }
    }
    return lines;
}

/* Row of the line that starts at i on its page, counted from 0. */
static int rt_page_row(const RtSeq* s, int i) {
    int row = 0;

    while (i > 0 && !rt_is_page_end(rt_code(s, i - 1))) {
        i--;
        if (rt_ch(s, i) == CHAR_NEW_LINE) {
            row++;
        }
    }
    return row;
}

/* True when the line [i, end) ends with '.', '!' or '?' (an ellipsis doesn't end a sentence here). */
static int rt_ends_sentence(const RtSeq* s, int i, int end) {
    int c;

    while (end > i && rt_ch(s, end - 1) == CHAR_SPACE) {
        end--;
    }
    c = rt_ch(s, end - 1);
    if (end <= i || (c == '.' && rt_ch(s, end - 2) == '.')) {
        return FALSE;
    }
    return c == '.' || c == '!' || c == '?';
}

/* Removes the token at i; its hidden codes go to the token after it. */
static int rt_remove(RtSeq* s, int i) {
    RtTok* tok = &s->t[i];
    RtTok* next = &s->t[i + 1];

    if (i + 1 >= s->n || next->n + tok->pre > RT_TOKEN_BYTES) {
        return FALSE;
    }
    memmove(next->b + tok->pre, next->b, next->n);
    memcpy(next->b, tok->b, tok->pre);
    next->n += tok->pre;
    next->pre += tok->pre;
    memmove(tok, next, (s->n - i - 1) * sizeof(RtTok));
    s->n--;
    return TRUE;
}

/* Moves the first words of the line [i, end) to the end of the line before it, as many as fit there. Returns where
 * the line starts now. */
static int rt_pull_back(RtSeq* s, int i, int end, int limit, const PCRegionTextLayout* layout) {
    int prev = i - 1;
    int trailing;
    int width;
    int brk = -1;
    int j;

    if (prev < 1 || rt_ch(s, prev) != CHAR_NEW_LINE || rt_ch(s, i) == CHAR_SPACE) {
        return i;
    }
    while (prev > 0 && rt_ch(s, prev - 1) != CHAR_NEW_LINE && !rt_is_page_end(rt_code(s, prev - 1))) {
        prev--;
    }
    if (prev == i - 1 || rt_lead_spaces(s, prev, i - 1) >= 2) {
        return i; /* the line before is empty or indented */
    }
    trailing = rt_ch(s, i - 2) == CHAR_SPACE;
    width = rt_width(s, prev, i - 1, layout) + (trailing ? 0 : mFont_GetCodeWidth(CHAR_SPACE, TRUE));
    for (j = i; j < end; j++) {
        if (rt_ch(s, j) == CHAR_SPACE) {
            if (width > limit) {
                break;
            }
            brk = j;
        }
        width += rt_tok_width(s, j, layout);
    }
    if (brk < 0) {
        return i;
    }
    if (trailing) {
        if (!rt_remove(s, i - 1)) {
            return i;
        }
        brk--;
    } else {
        rt_set_ch(s, i - 1, CHAR_SPACE);
    }
    rt_set_ch(s, brk, CHAR_NEW_LINE);
    return brk + 1;
}

/* Moves the words of changed lines wider than limit to the next line, and with pull first to the line before. FALSE
 * when the text cannot fit its pages. */
static int rt_wrap(RtSeq* s, int limit, int pull, const PCRegionTextLayout* layout) {
    int i = 0;
    int guard = 0;

    while (i < s->n) {
        int end = rt_line_end(s, i);
        int brk = -1;
        int width = 0;
        int joins;
        int j;

        if (++guard > RT_MAX_TOKENS) {
            return FALSE;
        }
        if (!rt_has_mod(s, i, end) || rt_width(s, i, end, layout) <= limit) {
            i = end + 1;
            continue;
        }
        joins = end < s->n - 1 && rt_ch(s, end) == CHAR_NEW_LINE && rt_ch(s, end + 1) != CHAR_SPACE &&
                rt_ch(s, end + 1) != CHAR_NEW_LINE && !rt_is_page_end(rt_code(s, end + 1));
        if (joins && rt_ends_sentence(s, i, end) && rt_width(s, i, end, layout) <= layout->margin_width &&
            rt_page_row(s, i) < layout->page_lines - 1) {
            /* Keep the sentence on its line rather than run it into the next one, as the PAL release does */
            i = end + 1;
            continue;
        }
        if (pull) {
            int start = rt_pull_back(s, i, end, limit, layout);

            if (start != i) {
                i = start;
                continue;
            }
        }

        for (j = i; j < end; j++) {
            width += rt_tok_width(s, j, layout);
            if (width > limit) {
                break;
            }
            if (rt_ch(s, j) == CHAR_SPACE && j > i + rt_lead_spaces(s, i, end)) {
                brk = j;
            }
        }
        if (brk < 0) {
            return FALSE;
        }

        if (joins) {
            /* Continue the sentence on the next line: the overflow goes in front of it. */
            rt_set_ch(s, brk, CHAR_NEW_LINE);
            rt_set_ch(s, end, CHAR_SPACE);
        } else if (layout->page_lines == 0 || rt_page_lines(s, i) < layout->page_lines) {
            rt_set_ch(s, brk, CHAR_NEW_LINE);
        } else {
            return FALSE;
        }
        i = brk + 1;
    }
    return TRUE;
}

static void rt_copy(RtSeq* dst, const RtSeq* src) {
    memcpy(dst->t, src->t, src->n * sizeof(RtTok));
    dst->n = src->n;
    dst->overflow = src->overflow;
    dst->changed = src->changed;
    dst->hidden_n = 0;
}

/* ---- Entry point ----------------------------------------------------------------------------------------------- */

static int rt_parse(RtSeq* s, const u8* text, int len) {
    int pre = 0;
    int i = 0;

    s->n = 0;
    s->overflow = FALSE;
    s->changed = FALSE;
    s->hidden_n = 0;
    while (i < len) {
        int size = mFont_CodeSize_get((u8*)&text[i]);
        RtTok* tok = &s->t[s->n];

        if (size < 1 || i + size > len || pre + size > RT_TOKEN_BYTES || s->n >= RT_MAX_TOKENS) {
            return FALSE;
        }
        memcpy(&tok->b[pre], &text[i], size);
        i += size;
        if (size >= 2 && tok->b[pre] == CHAR_CONTROL_CODE && tok->b[pre + 1] < mFont_CONT_CODE_NUM &&
            !rt_is_string_code(tok->b[pre + 1]) && !rt_is_page_end(tok->b[pre + 1])) {
            pre += size; /* a hidden code: kept with the next token */
            continue;
        }
        tok->n = (u8)(pre + size);
        tok->pre = (u8)pre;
        tok->mod = FALSE;
        s->n++;
        pre = 0;
    }
    if (pre > 0) {
        if (s->n >= RT_MAX_TOKENS) {
            return FALSE;
        }
        s->t[s->n].n = (u8)pre;
        s->t[s->n].pre = (u8)pre;
        s->t[s->n].mod = FALSE;
        s->n++;
    }
    return TRUE;
}

static RtSeq* rt_next(RtSeq* cur) {
    RtSeq* next = (cur == &s_seq[0]) ? &s_seq[1] : &s_seq[0];

    rt_flush_hidden(cur);
    next->n = 0;
    next->overflow = cur->overflow;
    next->changed = cur->changed;
    next->hidden_n = 0;
    return next;
}

int pc_region_text_apply(u8* text, int len, int buf_size, int flags, const PCRegionTextLayout* layout) {
    static int old_widths[RT_MAX_LINES];
    RtSeq* cur = &s_seq[0];
    RtSeq* next;
    int old_lines;
    int size = 0;
    int i;

    if (flags == 0 || text == NULL || len <= 0 || layout == NULL || !rt_parse(cur, text, len)) {
        return len;
    }
    old_lines = rt_line_widths(cur, old_widths, layout);

    if (flags & PC_REGION_TEXT_24H) {
        next = rt_next(cur);
        rt_pass_time(cur, next);
        cur = next;
    }
    if (flags & PC_REGION_TEXT_DATES) {
        next = rt_next(cur);
        rt_pass_dates(cur, next, layout);
        cur = next;
    }
    if (flags & PC_REGION_TEXT_NUMBERS) {
        next = rt_next(cur);
        rt_pass_numbers(cur, next);
        cur = next;
    }
    if (flags & PC_REGION_TEXT_METRIC) {
        next = rt_next(cur);
        rt_pass_metric(cur, next);
        cur = next;
    }
    rt_flush_hidden(cur);
    if (!cur->changed || cur->overflow || old_lines < 0) {
        return len;
    }

    if (rt_count_lines(cur) == old_lines) {
        next = rt_next(cur);
        rt_recenter(cur, next, old_widths, layout);
        rt_flush_hidden(next);
        cur = next;
    }
    if (layout->line_width > 0) {
        /* Lines may be as wide as the widest line of the US text */
        RtSeq* backup = (cur == &s_seq[0]) ? &s_seq[1] : &s_seq[0];
        int limit = layout->line_width;

        for (i = 0; i < old_lines; i++) {
            if (old_widths[i] > limit) {
                limit = old_widths[i];
            }
        }
        rt_copy(backup, cur);
        if (!rt_wrap(cur, limit, FALSE, layout)) {
            rt_copy(cur, backup);
            if (!rt_wrap(cur, limit, TRUE, layout)) {
                /* Keep the line breaks and let the line run wider, as the PAL release does */
                cur = backup;
            }
        }
    }

    for (i = 0; i < cur->n; i++) {
        size += cur->t[i].n;
    }
    if (cur->overflow || size > buf_size) {
        return len;
    }
    for (i = 0; i < cur->n; i++) {
        memcpy(text, cur->t[i].b, cur->t[i].n);
        text += cur->t[i].n;
    }
    return size;
}
