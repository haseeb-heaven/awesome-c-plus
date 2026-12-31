/*
 * sysmon_wasm.c — WebAssembly entry for sysmon (apps/sysmon).
 *
 * Includes the same lowered sysmon.cp the native build compiles (probe + TUI +
 * main). The standard terminal-harness exports (main -> cp_main, run through
 * shim_run) still work, so `sysmon --once`, `--ansi-dump` and `--test` run in
 * web/term.js unchanged. On top of that this wrapper exposes a small frame
 * API so the page's live view (web/sysmon.js) can drive the real TUI at a
 * steady cadence and send keystrokes into MonState_handle_key():
 *
 *   cp_tui_open(w, h)    allocate the canvas and take the first snapshot
 *   cp_tui_frame(dt_ms)  draw one ANSI frame into the captured stdout buffer
 *   cp_tui_key(key)      send a key (ASCII code or the TUI's KEY_* codes)
 *   cp_tui_close()       release the canvas
 */
#define main cp_main
#include CP_LOWERED_SOURCE
#undef main

typedef struct {
    Canvas cv;
    ScreenFront front;
    AnsiOut out;
    SysSnapshot snap;
    MonState mon;
    SysmonView view;
    Presenter presenter;
    SysClock clock;
    bool running;
    bool open;
} SysmonTui;

static SysmonTui g_tui;

void cp_tui_close(void);

__attribute__((export_name("cp_tui_open"))) int cp_tui_open(int w, int h) {
    if (g_tui.open) cp_tui_close();
    if (w < 40) w = 40;
    if (w > 160) w = 160;
    if (h < 16) h = 16;
    if (h > 60) h = 60;
    g_tui.cv = Canvas_ctor();
    Canvas_alloc(&g_tui.cv, w, h);
    g_tui.front = ScreenFront_ctor();
    int n = Canvas_width(&g_tui.cv) * Canvas_height(&g_tui.cv);
    ScreenFront_ensure(&g_tui.front, n);
    ScreenFront_invalidate(&g_tui.front);
    g_tui.out = AnsiOut_ctor();
    g_tui.snap = SysSnapshot_ctor();
    SysSnapshot_init(&g_tui.snap);
    g_tui.mon = MonState_ctor();
    g_tui.mon.last_poll_ms = 0;
    g_tui.view = SysmonView_ctor();
    g_tui.presenter = Presenter_ctor();
    g_tui.clock = SysClock_ctor();
    g_tui.mon.last_poll_ms = SysClock_now_ms(&g_tui.clock);
    g_tui.running = true;
    g_tui.open = true;
    return 1;
}

__attribute__((export_name("cp_tui_frame"))) int cp_tui_frame(int dt_ms) {
    (void)dt_ms;
    if (!g_tui.open) return 0;
    int64_t now = SysClock_now_ms(&g_tui.clock);
    if (!g_tui.mon.paused && (now - g_tui.mon.last_poll_ms >= g_tui.mon.rate_ms)) {
        SysSnapshot_sample(&g_tui.snap, g_tui.mon.sort_mode);
        g_tui.mon.last_poll_ms = now;
    }
    Theme th = Theme_ctor();
    if (g_tui.mon.theme_idx % 2 == 1) Theme_set_nord(&th);
    else Theme_set_dark(&th);
    Style bg = Style_ctor_2(th.fg, th.bg);
    Canvas_clear(&g_tui.cv, bg);
    SysmonView_draw(&g_tui.view, &g_tui.snap, &g_tui.mon, &g_tui.cv);
    AnsiOut_reset(&g_tui.out);
    /* the page re-renders each frame from the emitted ANSI, so emit every cell */
    ScreenFront_invalidate(&g_tui.front);
    Presenter_present(&g_tui.presenter, &g_tui.out, &g_tui.cv, &g_tui.front);
    size_t cnt = AnsiOut_count(&g_tui.out);
    if (cnt > 0) fwrite(AnsiOut_text(&g_tui.out), 1, cnt, stdout);
    return (int)cnt;
}

__attribute__((export_name("cp_tui_key"))) int cp_tui_key(int key) {
    if (!g_tui.open) return 0;
    MonState_handle_key(&g_tui.mon, &g_tui.snap, key, &g_tui.running,
                        SysClock_now_ms(&g_tui.clock));
    return g_tui.running ? 1 : 0;
}

__attribute__((export_name("cp_tui_close"))) void cp_tui_close(void) {
    if (!g_tui.open) return;
    ScreenFront_drop(&g_tui.front);
    AnsiOut_drop(&g_tui.out);
    Canvas_drop(&g_tui.cv);
    SysSnapshot_drop(&g_tui.snap);
    g_tui.open = false;
}
