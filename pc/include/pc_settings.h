#ifndef PC_SETTINGS_H
#define PC_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int window_width;
    int window_height;
    int fullscreen;       /* 0=windowed, 1=fullscreen, 2=borderless */
    int vsync;            /* 0=off, 1=on */
    int max_fps;          /* 0=uncapped, otherwise frame limiter target */
    int preload_textures; /* 0=off (load on demand), 1=on (load all at startup), 2=on + cache file */
    int disable_resetti;  /* 0=normal (Resetti appears on reset), 1=disable reset penalty */
    int disable_shop_visitor_req; /* 0=normal (Nookington's needs a foreign-town shopper), 1=skip requirement */
    int borderless_acres; /* 0=original acre transitions (faster, draws less), 1=continuous camera/movement */
    int nes_aspect;       /* NES emulator aspect: 0=fullscreen stretch, 1=4:3 pillarbox (default) */
    int master_volume;    /* Applied at the PC audio output, 0-100 (default 100) */
    int stick_deadzone;   /* Gamepad main stick deadzone, percent 0-40 (default 12) */
    int cstick_deadzone;  /* Gamepad C-stick deadzone, percent 0-40 (default 12) */
    int fast_text;        /* 0=normal (B latches fast text per message), 1=always fast text */
    int travel_move_out_chance; /* Percent chance the moving villager follows a traveler: 10, 50 or 100 (default) */
    int hud_at_edges;     /* 0=corner HUD stays in the centered 4:3 area, 1=anchored to widescreen edges */
    /* PAL regional settings: each is 1 only while "PAL Mode" and its own toggle are both on */
    int pal_24h_clock;    /* 24-hour clock in the HUD, menus, dialogue and letters */
    int pal_date_order;   /* day before month in the HUD, menus, dialogue and letters */
    int pal_monday_week;  /* calendar weeks start on Monday */
    int pal_event_dates;  /* Spring Cleaning on 15 March, Labor Day on 1 May */
    int pal_number_format; /* "1.000" thousands separators */
    int pal_metric_units; /* fish sizes in cm, metric units in dialogue and letters */
    int pal_bug_fixes;    /* bugs fixed in the Australian and European releases */
    int pal_tweaks;       /* small AUS/PAL changes that aren't clear bug fixes */
} PCSettings;

extern PCSettings g_pc_settings;

void pc_settings_load(void);
void pc_settings_save(void);
void pc_settings_apply(void);
void pc_settings_cycle_resolution(int* width, int* height, int dir);

#ifdef __cplusplus
}
#endif

#endif /* PC_SETTINGS_H */
