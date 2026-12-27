#include "tr_panel_internal.h"
#include "xdg-shell-client-protocol.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool load_sym(void *handle, void *dst_fn_ptr, const char *name) {
    void *sym = dlsym(handle, name);
    if (!sym) return false;
    memcpy(dst_fn_ptr, &sym, sizeof(sym));
    return true;
}

bool tr_panel_gfx_load(tr_gfx_t *g) {
    memset(g, 0, sizeof(*g));
    g->h_cairo = dlopen("libcairo.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!g->h_cairo) {
        return false;
    }

    bool ok = true;
    ok &= load_sym(g->h_cairo, &g->image_surface_create, "cairo_image_surface_create");
    ok &= load_sym(g->h_cairo, &g->image_surface_create_for_data, "cairo_image_surface_create_for_data");
    ok &= load_sym(g->h_cairo, &g->surface_destroy, "cairo_surface_destroy");
    ok &= load_sym(g->h_cairo, &g->surface_flush, "cairo_surface_flush");
    ok &= load_sym(g->h_cairo, &g->surface_write_to_png, "cairo_surface_write_to_png");
    ok &= load_sym(g->h_cairo, &g->create, "cairo_create");
    ok &= load_sym(g->h_cairo, &g->destroy, "cairo_destroy");
    ok &= load_sym(g->h_cairo, &g->save, "cairo_save");
    ok &= load_sym(g->h_cairo, &g->restore, "cairo_restore");
    ok &= load_sym(g->h_cairo, &g->scale, "cairo_scale");
    ok &= load_sym(g->h_cairo, &g->translate, "cairo_translate");
    ok &= load_sym(g->h_cairo, &g->set_source_rgba, "cairo_set_source_rgba");
    ok &= load_sym(g->h_cairo, &g->set_source_rgb, "cairo_set_source_rgb");
    ok &= load_sym(g->h_cairo, &g->pattern_create_linear, "cairo_pattern_create_linear");
    ok &= load_sym(g->h_cairo, &g->pattern_add_color_stop_rgba, "cairo_pattern_add_color_stop_rgba");
    ok &= load_sym(g->h_cairo, &g->set_source, "cairo_set_source");
    ok &= load_sym(g->h_cairo, &g->pattern_destroy, "cairo_pattern_destroy");
    ok &= load_sym(g->h_cairo, &g->set_line_width, "cairo_set_line_width");
    ok &= load_sym(g->h_cairo, &g->set_line_cap, "cairo_set_line_cap");
    ok &= load_sym(g->h_cairo, &g->set_line_join, "cairo_set_line_join");
    ok &= load_sym(g->h_cairo, &g->set_antialias, "cairo_set_antialias");
    ok &= load_sym(g->h_cairo, &g->new_path, "cairo_new_path");
    ok &= load_sym(g->h_cairo, &g->new_sub_path, "cairo_new_sub_path");
    ok &= load_sym(g->h_cairo, &g->close_path, "cairo_close_path");
    ok &= load_sym(g->h_cairo, &g->move_to, "cairo_move_to");
    ok &= load_sym(g->h_cairo, &g->line_to, "cairo_line_to");
    ok &= load_sym(g->h_cairo, &g->arc, "cairo_arc");
    ok &= load_sym(g->h_cairo, &g->rectangle, "cairo_rectangle");
    ok &= load_sym(g->h_cairo, &g->fill, "cairo_fill");
    ok &= load_sym(g->h_cairo, &g->fill_preserve, "cairo_fill_preserve");
    ok &= load_sym(g->h_cairo, &g->stroke, "cairo_stroke");
    ok &= load_sym(g->h_cairo, &g->clip, "cairo_clip");
    ok &= load_sym(g->h_cairo, &g->paint, "cairo_paint");
    ok &= load_sym(g->h_cairo, &g->select_font_face, "cairo_select_font_face");
    ok &= load_sym(g->h_cairo, &g->set_font_size, "cairo_set_font_size");
    ok &= load_sym(g->h_cairo, &g->show_text, "cairo_show_text");
    ok &= load_sym(g->h_cairo, &g->text_extents, "cairo_text_extents");
    if (!ok) {
        dlclose(g->h_cairo);
        g->h_cairo = NULL;
        return false;
    }

    /* Optional PangoCairo text rendering and ellipsis */
    g->h_pangocairo = dlopen("libpangocairo-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    g->h_pango = dlopen("libpango-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    g->h_gobject = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (g->h_pangocairo && g->h_pango && g->h_gobject) {
        bool pok = true;
        pok &= load_sym(g->h_pangocairo, &g->pango_cairo_create_layout, "pango_cairo_create_layout");
        pok &= load_sym(g->h_pangocairo, &g->pango_cairo_show_layout, "pango_cairo_show_layout");
        pok &= load_sym(g->h_pango, &g->pango_font_description_new, "pango_font_description_new");
        pok &= load_sym(g->h_pango, &g->pango_font_description_free, "pango_font_description_free");
        pok &= load_sym(g->h_pango, &g->pango_font_description_set_family, "pango_font_description_set_family");
        pok &= load_sym(g->h_pango, &g->pango_font_description_set_weight, "pango_font_description_set_weight");
        pok &= load_sym(g->h_pango, &g->pango_font_description_set_absolute_size, "pango_font_description_set_absolute_size");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_font_description, "pango_layout_set_font_description");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_text, "pango_layout_set_text");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_width, "pango_layout_set_width");
        (void)load_sym(g->h_pango, &g->pango_layout_set_wrap, "pango_layout_set_wrap");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_ellipsize, "pango_layout_set_ellipsize");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_alignment, "pango_layout_set_alignment");
        pok &= load_sym(g->h_pango, &g->pango_layout_set_single_paragraph_mode, "pango_layout_set_single_paragraph_mode");
        pok &= load_sym(g->h_pango, &g->pango_layout_get_pixel_size, "pango_layout_get_pixel_size");
        pok &= load_sym(g->h_gobject, &g->g_object_unref, "g_object_unref");
        g->has_pango = pok;
    }

    /* Optional libwayland-cursor for hand/default pointer feedback */
    g->h_wlcursor = dlopen("libwayland-cursor.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (g->h_wlcursor) {
        bool cok = true;
        cok &= load_sym(g->h_wlcursor, &g->wl_cursor_theme_load, "wl_cursor_theme_load");
        cok &= load_sym(g->h_wlcursor, &g->wl_cursor_theme_destroy, "wl_cursor_theme_destroy");
        cok &= load_sym(g->h_wlcursor, &g->wl_cursor_theme_get_cursor, "wl_cursor_theme_get_cursor");
        cok &= load_sym(g->h_wlcursor, &g->wl_cursor_image_get_buffer, "wl_cursor_image_get_buffer");
        g->has_wlcursor = cok;
    }

    return true;
}

void tr_panel_gfx_unload(tr_gfx_t *g) {
    if (g->h_wlcursor) dlclose(g->h_wlcursor);
    if (g->h_pangocairo) dlclose(g->h_pangocairo);
    if (g->h_pango) dlclose(g->h_pango);
    if (g->h_gobject) dlclose(g->h_gobject);
    if (g->h_cairo) dlclose(g->h_cairo);
    memset(g, 0, sizeof(*g));
}

int tr_panel_render_preview(const tr_panel_config_t *cfg) {
    if (!cfg || !cfg->render_preview_path || !cfg->render_preview_path[0]) {
        fprintf(stderr, "Missing output path for --render-preview\n");
        return 1;
    }

    tr_gfx_t gfx;
    if (!tr_panel_gfx_load(&gfx)) {
        fprintf(stderr, "Cannot render preview: libcairo.so.2 is not installed.\n");
        return 1;
    }

    int scale = (cfg->preview_scale >= 1 && cfg->preview_scale <= 4) ? cfg->preview_scale : 2;
    int w = TR_PANEL_DEFAULT_W;
    int h = TR_PANEL_DEFAULT_H;

    tr_omarchy_theme_t theme;
    tr_panel_load_theme(cfg->theme_path, &theme);
    if (cfg->theme_path && cfg->theme_path[0] && !theme.detected) {
        fprintf(stderr, "Warning: failed to parse theme file '%s', using default dark palette.\n",
                cfg->theme_path);
    }

    tr_palette_t pal;
    tr_panel_build_palette(&theme, &pal);

    tr_panel_state_t st;
    tr_panel_populate_preview_state(&st);
    tr_panel_apply_preview_update_sheet(&st, cfg->preview_update_sheet);
    const char *shadow_env = getenv("TAILREMOTE_PREVIEW_SHADOW");
    if (shadow_env && shadow_env[0] && shadow_env[0] != '0') {
        st.shadow_pad = TR_SHADOW_PAD;
    }

    tr_layout_t layout;
    tr_panel_compute_layout(&gfx, w, h, &st, &layout);

    int surf_w = w + 2 * st.shadow_pad;
    int surf_h = h + 2 * st.shadow_pad;
    cairo_surface_t *surf = gfx.image_surface_create(TR_CAIRO_FORMAT_ARGB32, surf_w * scale, surf_h * scale);
    if (!surf) {
        tr_panel_gfx_unload(&gfx);
        fprintf(stderr, "Failed to allocate Cairo image surface.\n");
        return 1;
    }
    cairo_t *cr = gfx.create(surf);
    if (!cr) {
        gfx.surface_destroy(surf);
        tr_panel_gfx_unload(&gfx);
        return 1;
    }

    tr_hit_t none = { TR_HIT_NONE, -1 };
    tr_panel_render(&gfx, cr, (double)scale, (double)scale, &layout, &pal, &st, 0.0, none, none, none, tr_panel_monotonic_ms(), (int64_t)time(NULL));
    gfx.surface_flush(surf);

    int status = gfx.surface_write_to_png(surf, cfg->render_preview_path);
    gfx.destroy(cr);
    gfx.surface_destroy(surf);
    tr_panel_gfx_unload(&gfx);

    if (status != TR_CAIRO_STATUS_SUCCESS) {
        fprintf(stderr, "Failed to write preview PNG to %s (cairo status=%d)\n",
                cfg->render_preview_path, status);
        return 1;
    }
    printf("Rendered %dx%d (%dx HiDPI) preview -> %s (theme: %s)\n",
           w * scale, h * scale, scale, cfg->render_preview_path,
           pal.omarchy_detected ? pal.theme_name : "TailRemote Dark");
    return 0;
}

static uint64_t fuzz_next(uint64_t *s) {
    uint64_t x = *s ? *s : 0x9e3779b97f4a7c15ULL;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    return (*s = x) * 0x2545F4914F6CDD1DULL;
}

static void fuzz_click_body_rect(tr_wl_panel_t *p, tr_rect_t r);

static void fuzz_click_rect(tr_wl_panel_t *p, tr_rect_t r) {
    if (r.w <= 0.0 || r.h <= 0.0) return;
    double pad = (double)p->state.shadow_pad;
    tr_panel_inject_pointer_motion(p, r.x + r.w * 0.5 + pad, r.y + r.h * 0.5 + pad);
    tr_panel_inject_pointer_button(p, true);
    tr_panel_inject_pointer_button(p, false);
}

static void fuzz_click_body_rect(tr_wl_panel_t *p, tr_rect_t r) {
    p->scroll_y = 0.0;
    fuzz_click_rect(p, r);
}

static void fuzz_check_body_scroll(tr_wl_panel_t *p) {
#define SCROLL_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "body scroll check failed: %s\n", #expr); abort(); } } while (0)
    const char *dir = getenv("TAILREMOTE_PANEL_SCROLL_CAPTURE");
    if (!dir || !dir[0]) return;
    tr_panel_state_t *saved = malloc(sizeof(*saved));
    SCROLL_CHECK(saved);
    *saved = p->state;
    int saved_w = p->width, saved_h = p->height;
    bool saved_sized = p->compositor_sized;
    p->compositor_sized = true;
    p->width = 460;
    p->height = 448;
    p->state.shadow_pad = 0;
    p->state.update_sheet_open = false;
    p->state.peer_count = 16;
    for (size_t i = 1; i < p->state.peer_count; ++i) p->state.peers[i] = p->state.peers[0];
    for (int mode = 0; mode < 3; ++mode) {
        p->state.share_tab = mode == 0 ? TR_TAB_TAILSCALE : TR_TAB_DIRECT;
        p->state.direct_enabled = mode == 2;
        tr_panel_update_direct_url_and_qr(&p->state);
        tr_panel_compute_layout(&p->gfx, p->width, p->height, &p->state, &p->layout);
        tr_layout_t *l = &p->layout;
        double max_sc = tr_panel_max_content_scroll(l);
        SCROLL_CHECK(max_sc > 64.0);
        tr_panel_inject_pointer_motion(p, 40.0, l->body_viewport.y + 10.0);
        p->scroll_y = 0.0;
        tr_panel_inject_pointer_axis(p, 20.0);
        SCROLL_CHECK(p->scroll_y > 43.0 && p->scroll_y < 45.0);
        tr_panel_inject_keyboard_key(p, TR_KEY_END);
        SCROLL_CHECK(p->scroll_y == max_sc);
        p->focused = (tr_hit_t){ TR_HIT_TAB_DIRECT, -1 };
        tr_panel_inject_keyboard_key(p, TR_KEY_TAB);
        SCROLL_CHECK(p->scroll_y < max_sc);
        for (int i = 0; i < 2 * (int)p->state.peer_count + 10; ++i) {
            if (p->focused.kind == TR_HIT_PEER_ACTION && p->focused.peer_index == 15) break;
            tr_panel_inject_keyboard_key(p, TR_KEY_TAB);
        }
        SCROLL_CHECK(p->focused.kind == TR_HIT_PEER_ACTION && p->focused.peer_index == 15);
        tr_rect_t focused_row = tr_panel_peer_row_rect(l, 15, p->scroll_y);
        tr_rect_t focused_btn = tr_panel_peer_action_btn_rect(&focused_row);
        SCROLL_CHECK(focused_btn.y >= l->body_viewport.y && focused_btn.y + focused_btn.h <= l->footer.y);
        p->focused = (tr_hit_t){ TR_HIT_NONE, -1 };
        tr_rect_t track, thumb;
        SCROLL_CHECK(tr_panel_scrollbar(l, 0.0, &track, &thumb));
        p->scroll_y = 0.0;
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, thumb.y + thumb.h * 0.5);
        tr_panel_inject_pointer_button(p, true);
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, track.y + track.h + 20.0);
        SCROLL_CHECK(p->scroll_y == max_sc);
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, track.y - 20.0);
        SCROLL_CHECK(p->scroll_y == 0.0);
        tr_panel_inject_pointer_button(p, false);
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, track.y + track.h);
        SCROLL_CHECK(p->scroll_y == 0.0);
        fuzz_click_rect(p, (tr_rect_t){ track.x, track.y + track.h - 2.0, track.w, 2.0 });
        SCROLL_CHECK(p->scroll_y == max_sc);
        uint32_t resize_state = XDG_TOPLEVEL_STATE_MAXIMIZED;
        struct wl_array resize_states = { sizeof(resize_state), sizeof(resize_state), &resize_state };
        tr_panel_xdg_toplevel_listener.configure(p, NULL, 460, 720, &resize_states);
        p->scroll_y = 0.0;
        SCROLL_CHECK(tr_panel_scrollbar(l, p->scroll_y, &track, &thumb));
        double grab_offset = thumb.h - 1.0;
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, thumb.y + grab_offset);
        tr_panel_inject_pointer_button(p, true);
        tr_panel_xdg_toplevel_listener.configure(p, NULL, 460, 448, &resize_states);
        SCROLL_CHECK(tr_panel_scrollbar(l, p->scroll_y, &track, &thumb));
        SCROLL_CHECK(grab_offset > thumb.h);
        double scroll_after_resize = p->scroll_y;
        tr_panel_inject_pointer_motion(p, track.x + 1.0, track.y + track.h);
        SCROLL_CHECK(p->scroll_y == scroll_after_resize);
        tr_panel_inject_pointer_button(p, false);
        tr_panel_inject_pointer_motion(p, thumb.x + 1.0, thumb.y + thumb.h * 0.5);
        tr_panel_inject_pointer_button(p, true);
        tr_panel_inject_pointer_motion(p, track.x + 1.0, track.y + track.h);
        SCROLL_CHECK(p->scroll_y == max_sc);
        tr_panel_inject_pointer_button(p, false);
        SCROLL_CHECK(setenv("TAILREMOTE_PANEL_INPUT_PHASE", "clipped", 1) == 0);
        tr_rect_t button = mode == 0 ? l->copy_btn : l->direct_toggle;
        bool direct_before = p->state.direct_enabled;
        int64_t toast_before = p->state.toast_until_ms;
        for (int y = (int)l->header.y; y < (int)(l->header.y + l->header.h); ++y) {
            p->scroll_y = button.y + button.h * 0.5 - y;
            fuzz_click_rect(p, (tr_rect_t){ button.x, y, 2.0, 1.0 });
            SCROLL_CHECK(p->state.direct_enabled == direct_before);
            SCROLL_CHECK(p->state.toast_until_ms == toast_before);
        }
        tr_rect_t row = tr_panel_peer_row_rect(l, 15, 0.0);
        tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
        p->scroll_y = btn.y + btn.h * 0.5 - (l->footer.y + 2.0);
        fuzz_click_rect(p, (tr_rect_t){ btn.x, l->footer.y + 1.5, 2.0, 1.0 });
        SCROLL_CHECK(p->state.direct_enabled == direct_before);
        SCROLL_CHECK(p->state.toast_until_ms == toast_before);
        SCROLL_CHECK(unsetenv("TAILREMOTE_PANEL_INPUT_PHASE") == 0);
        if (mode == 2) {
            for (int shift = 0; shift < 2; ++shift) {
                p->focused = (tr_hit_t){ TR_HIT_NONE, -1 };
                for (int n = 0; n < 64 && p->focused.kind != TR_HIT_DIRECT_PORT; ++n)
                    tr_panel_inject_keyboard_key(p, TR_KEY_TAB);
                SCROLL_CHECK(p->focused.kind == TR_HIT_DIRECT_PORT);
                tr_panel_inject_keyboard_key(p, TR_KEY_ENTER);
                tr_panel_inject_keyboard_key(p, TR_KEY_BACKSPACE);
                char buf[sizeof(p->state.port_buf)];
                memcpy(buf, p->state.port_buf, sizeof(buf));
                int port = p->state.direct_port;
                p->kbd_mods = shift ? 1U : 0U;
                tr_panel_inject_keyboard_key(p, TR_KEY_TAB);
                p->kbd_mods = 0;
                tr_panel_inject_keyboard_key(p, TR_KEY_1);
                tr_panel_inject_keyboard_key(p, TR_KEY_ENTER);
                SCROLL_CHECK(!p->state.port_editing && p->state.direct_port == port);
                SCROLL_CHECK(memcmp(buf, p->state.port_buf, sizeof(buf)) == 0);
                p->state.direct_enabled = true;
                tr_panel_update_direct_url_and_qr(&p->state);
                tr_panel_compute_layout(&p->gfx, p->width, p->height, &p->state, l);
            }
        }
        for (int frame = 0; frame < 5; ++frame) {
            double scroll = frame == 0 || frame == 3 ? 0.0 : frame == 1 ? 64.0 : max_sc;
            p->scroll_y = scroll;
            cairo_surface_t *surf = p->gfx.image_surface_create(TR_CAIRO_FORMAT_ARGB32, p->width, p->height);
            SCROLL_CHECK(surf);
            cairo_t *cr = p->gfx.create(surf);
            SCROLL_CHECK(cr);
            tr_hit_t none = { TR_HIT_NONE, -1 };
            tr_hit_t focus = frame == 3
                ? (tr_hit_t){ mode == 0 ? TR_HIT_COPY_BTN : TR_HIT_DIRECT_TOGGLE, -1 }
                : frame == 4 ? (tr_hit_t){ TR_HIT_PEER_ACTION, 15 } : none;
            tr_panel_render(&p->gfx, cr, 1.0, 1.0, l, &p->pal, &p->state,
                            scroll, none, none, focus, 0, (int64_t)time(NULL));
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/scroll-%d-%d.png", dir, mode, frame);
            SCROLL_CHECK(p->gfx.surface_write_to_png(surf, path) == 0);
            p->gfx.destroy(cr);
            p->gfx.surface_destroy(surf);
        }
    }
    p->state = *saved;
    free(saved);
    p->compositor_sized = saved_sized;
    p->width = saved_w;
    p->height = saved_h;
    p->scroll_y = 0.0;
    p->focused = p->hovered = p->pressed = (tr_hit_t){ TR_HIT_NONE, -1 };
    tr_panel_relayout(p);
    puts("[panel-fuzz] resize-during-drag PASS");
    puts("[panel-fuzz] body-scroll PASS");
#undef SCROLL_CHECK
}

void tr_panel_fuzz_step(tr_wl_panel_t *p, uint64_t *rng) {
    if (*rng == (p->cfg.fuzz_seed ? p->cfg.fuzz_seed : 0x5441494C52454D31ULL)) fuzz_check_body_scroll(p);
    uint64_t r = fuzz_next(rng);
    switch (r % 10U) {
    case 0:
        tr_panel_inject_pointer_motion(
            p,
            (double)(fuzz_next(rng) % (uint64_t)(p->width > 0 ? p->width : 1)),
            (double)(fuzz_next(rng) % (uint64_t)(p->height > 0 ? p->height : 1)));
        break;
    case 1:
        tr_panel_inject_pointer_motion(
            p,
            p->layout.close_btn.x + p->layout.close_btn.w * 0.5,
            p->layout.close_btn.y + p->layout.close_btn.h * 0.5);
        tr_panel_inject_pointer_button(p, true);
        tr_panel_inject_pointer_motion(p, 0.0, 0.0);
        tr_panel_inject_pointer_button(p, false);
        break;
    case 2: fuzz_click_rect(p, (r & 16U) ? p->layout.tab_direct : p->layout.tab_tailscale); break;
    case 3:
        if (p->state.share_tab != TR_TAB_DIRECT) fuzz_click_rect(p, p->layout.tab_direct);
        fuzz_click_body_rect(p, p->layout.direct_toggle);
        break;
    case 4: {
        if (p->state.share_tab != TR_TAB_DIRECT) fuzz_click_rect(p, p->layout.tab_direct);
        if (!p->state.direct_enabled) fuzz_click_body_rect(p, p->layout.direct_toggle);
        if (p->state.direct_enabled) {
            tr_rect_t t[5] = { p->layout.direct_copy, p->layout.direct_qr,
                               p->layout.direct_rotate, p->layout.direct_addr,
                               p->layout.direct_port_pill };
            uint64_t pick = fuzz_next(rng) % 5U;
            fuzz_click_body_rect(p, t[pick]);
            if (pick == 4U && p->state.port_editing) {
                tr_panel_inject_keyboard_key(p, TR_KEY_BACKSPACE);
                tr_panel_inject_keyboard_key(p, TR_KEY_1 + (uint32_t)(fuzz_next(rng) % 8U));
                tr_panel_inject_keyboard_key(p, (r & 32U) ? TR_KEY_ENTER : TR_KEY_ESC);
            }
        }
        break;
    }
    case 5:
        if (p->state.share_tab != TR_TAB_TAILSCALE) fuzz_click_rect(p, p->layout.tab_tailscale);
        fuzz_click_body_rect(p, (r & 16U) ? p->layout.copy_btn : p->layout.qr_badge);
        break;
    case 6:
        tr_panel_inject_pointer_motion(p, 40.0 + p->state.shadow_pad,
                                       p->layout.body_viewport.y + 10.0 + p->state.shadow_pad);
        tr_panel_inject_pointer_axis(
            p, ((r & 16U) ? 1.0 : -1.0) * (double)(12 + (fuzz_next(rng) % 48U)));
        break;
    case 7:
        if (p->state.peer_count > 0) {
            tr_rect_t row = tr_panel_peer_row_rect(&p->layout, (size_t)(fuzz_next(rng) % p->state.peer_count), p->scroll_y);
            if (row.y >= p->layout.body_viewport.y && row.y + row.h <= p->layout.footer.y) {
                tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
                fuzz_click_rect(p, (r & 16U) ? tr_panel_peer_name_hit_rect(&row, &btn) : btn);
            }
        }
        break;
    case 8:
        fuzz_click_rect(p, (r & 16U) ? p->layout.footer_version : p->layout.launch_login_hit);
        break;
    default: {
        uint64_t sub = fuzz_next(rng) % 3U;
        if (sub == 0) {
            tr_panel_inject_toplevel_configure(
                p,
                TR_PANEL_MIN_W + (int)(fuzz_next(rng) % (uint64_t)(TR_PANEL_MAX_W - TR_PANEL_MIN_W + 1)),
                TR_PANEL_MIN_H + (int)(fuzz_next(rng) % (uint64_t)(TR_PANEL_MAX_H - TR_PANEL_MIN_H + 1)));
        } else if (sub == 1) {
            p->kbd_mods = 0x04U;
            tr_panel_inject_keyboard_key(p, TR_KEY_C);
            p->kbd_mods = 0;
        } else {
            tr_panel_inject_keyboard_key(p, TR_KEY_F5);
        }
        break;
    }
    }
}

bool tr_panel_focus_key(tr_wl_panel_t *p, uint32_t key) {
    if (key == TR_KEY_TAB) {
        tr_hit_t hit;
        tr_rect_t rect;
        bool body;
        int count = 0, current = -1;
        while (tr_panel_focus_target(&p->layout, &p->state, count, &hit, &rect, &body)) {
            if (hit.kind == p->focused.kind && hit.peer_index == p->focused.peer_index) current = count;
            ++count;
        }
        if (count == 0) return true;
        int next = (p->kbd_mods & 1U) ? (current <= 0 ? count - 1 : current - 1) : (current + 1) % count;
        tr_panel_focus_target(&p->layout, &p->state, next, &p->focused, &rect, &body);
        if (p->focused.kind != TR_HIT_DIRECT_PORT) {
            p->state.port_editing = false;
            p->state.port_err = false;
        }
        if (body) {
            if (rect.y - p->scroll_y < p->layout.body_viewport.y)
                p->scroll_y = rect.y - p->layout.body_viewport.y;
            if (rect.y + rect.h - p->scroll_y > p->layout.footer.y)
                p->scroll_y = rect.y + rect.h - p->layout.footer.y;
        }
    } else if (key == TR_KEY_ENTER || key == TR_KEY_SPACE) {
        if (p->focused.kind == TR_HIT_NONE) return false;
        tr_hit_t hit;
        tr_rect_t rect;
        bool body;
        for (int i = 0; tr_panel_focus_target(&p->layout, &p->state, i, &hit, &rect, &body); ++i) {
            if (hit.kind == p->focused.kind && hit.peer_index == p->focused.peer_index) {
                tr_panel_handle_click(p, hit);
                break;
            }
        }
    } else if (!p->state.update_sheet_open &&
               (key == TR_KEY_HOME || key == TR_KEY_END || key == TR_KEY_PAGEUP || key == TR_KEY_PAGEDOWN)) {
        double page = p->layout.body_viewport.h * 0.9;
        if (key == TR_KEY_HOME) p->scroll_y = 0.0;
        else if (key == TR_KEY_END) p->scroll_y = tr_panel_max_content_scroll(&p->layout);
        else p->scroll_y += key == TR_KEY_PAGEUP ? -page : page;
    } else return false;
    double max_sc = tr_panel_max_content_scroll(&p->layout);
    if (p->scroll_y < 0.0) p->scroll_y = 0.0;
    if (p->scroll_y > max_sc) p->scroll_y = max_sc;
    p->hovered = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
    p->dirty = true;
    return true;
}
