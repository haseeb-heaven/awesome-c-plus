/*
 * sysmon_wasm.c — WebAssembly entry for sysmon (apps/sysmon).
 *
 * Includes the same lowered sysmon.cp the native build compiles (probe + TUI +
 * main). The standard terminal-harness exports (main -> cp_main, run through
 * shim_run) still work, so `sysmon --once`, `--ansi-dump` and `--test` run in
 * web/term.js unchanged. On top of that this wrapper exposes a small frame
 * API so the page's live view (web/sysmon.js) can drive the real TUI at a
 * steady cadence and send keystrokes into handle_key():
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
    SmCanvas cv;
    SmCell *front;
    int front_n;
    SmBuf out;
    SysSnapshot snap;
    MonState mon;
    bool running;
    bool open;
} SysmonTui;

static SysmonTui g_tui;

__attribute__((export_name("cp_tui_open"))) int cp_tui_open(int w, int h) {
    if (g_tui.open) {
        if (g_tui.front) free(g_tui.front);
        sm_buf_free(&g_tui.out);
        sm_canvas_free(&g_tui.cv);
        g_tui.front = (SmCell *)0;
        g_tui.front_n = 0;
        g_tui.out.data = (uint8_t *)0;
        g_tui.cv.cells = (SmCell *)0;
        g_tui.open = false;
    }
    if (w < 40) w = 40;
    if (w > 160) w = 160;
    if (h < 16) h = 16;
    if (h > 60) h = 60;
    sm_canvas_alloc(&g_tui.cv, w, h);
    if (g_tui.cv.cells == (SmCell *)0) return 0;
    g_tui.front = (SmCell *)malloc(sizeof(SmCell) * (size_t)(w * h));
    g_tui.front_n = g_tui.front != (SmCell *)0 ? w * h : 0;
    if (g_tui.front != (SmCell *)0) sm_invalidate_front(g_tui.front, g_tui.front_n);
    sm_buf_init(&g_tui.out);
    new_snapshot(&g_tui.snap);
    g_tui.mon.sort_mode = SORT_MEM;
    g_tui.mon.theme_idx = 0;
    g_tui.mon.paused = false;
    g_tui.mon.rate_ms = 1000;
    g_tui.mon.last_poll_ms = sm_now_ms();
    g_tui.mon.sel = 0;
    g_tui.mon.top = 0;
    g_tui.running = true;
    g_tui.open = true;
    return 1;
}

__attribute__((export_name("cp_tui_frame"))) int cp_tui_frame(int dt_ms) {
    (void)dt_ms;
    if (!g_tui.open) return 0;
    int64_t now = sm_now_ms();
    if (!g_tui.mon.paused && (now - g_tui.mon.last_poll_ms >= g_tui.mon.rate_ms)) {
        sample_system(&g_tui.snap, g_tui.mon.sort_mode);
        g_tui.mon.last_poll_ms = now;
    }
    SmTheme th = get_mon_theme(g_tui.mon.theme_idx);
    sm_canvas_clear(&g_tui.cv, sm_style(th.fg, th.bg));
    draw_sysmon(&g_tui.snap, &g_tui.mon, &g_tui.cv);
    g_tui.out.count = 0;
    if (g_tui.front != (SmCell *)0) {
        /* the page re-renders each frame from the emitted ANSI, so emit every cell */
        sm_invalidate_front(g_tui.front, g_tui.front_n);
        sm_present(&g_tui.out, &g_tui.cv, g_tui.front, g_tui.front_n);
        if (g_tui.out.count > 0) fwrite(g_tui.out.data, 1, g_tui.out.count, stdout);
    }
    return (int)g_tui.out.count;
}

__attribute__((export_name("cp_tui_key"))) int cp_tui_key(int key) {
    if (!g_tui.open) return 0;
    handle_key(&g_tui.snap, &g_tui.mon, key, &g_tui.running, sm_now_ms());
    return g_tui.running ? 1 : 0;
}

__attribute__((export_name("cp_tui_close"))) void cp_tui_close(void) {
    if (!g_tui.open) return;
    if (g_tui.front) free(g_tui.front);
    g_tui.front = (SmCell *)0;
    g_tui.front_n = 0;
    sm_buf_free(&g_tui.out);
    sm_canvas_free(&g_tui.cv);
    g_tui.open = false;
}
