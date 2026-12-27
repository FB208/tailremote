#ifdef TAILREMOTE_HAS_PIPEWIRE
#include "capture/tr_capture_pipewire_internal.h"
#include <spa/buffer/buffer.h>
#include <spa/buffer/meta.h>
#include <spa/param/video/raw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static unsigned sample(const uint8_t *p) {
    uint16_t value;
    memcpy(&value, p, 2);
    return value >> 6;
}

static void check_p010_bounds(tr_capture_pw_t *pw, struct spa_buffer *buffer) {
    const uint32_t sizes[][2] = {{3, 4}, {4, 3}, {3, 3}, {32768, 4}};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        pw->width = sizes[i][0];
        pw->height = sizes[i][1];
        pw->cursor_x = (int32_t)pw->width - 1;
        pw->cursor_y = (int32_t)pw->height - 1;
        tr_frame_t frame = {.width = pw->width, .height = pw->height,
            .drm_format = TR_DRM_FORMAT_P010, .hdr = true};
        if (i < 3) CHECK(!tr_pw_hdr_cursor_apply(&pw->cursor, &frame, pw->cursor_x, pw->cursor_y));
        CHECK(!tr_pw_read_shm(pw, buffer, &frame));
        atomic_store(&pw->show_cursor, false);
        CHECK(!tr_pw_read_shm(pw, buffer, &frame));
        atomic_store(&pw->show_cursor, true);
    }
    pw->width = pw->height = 4;
    pw->cursor_x = pw->cursor_y = 3;
    for (unsigned i = 0; i < buffer->n_datas; i++) {
        struct spa_chunk *chunk = buffer->datas[i].chunk;
        struct spa_chunk saved = *chunk;
        tr_frame_t frame = {.width = 4, .height = 4, .drm_format = TR_DRM_FORMAT_P010, .hdr = true};
        chunk->stride = 6;
        CHECK(!tr_pw_read_shm(pw, buffer, &frame));
        *chunk = saved;
        chunk->size--;
        CHECK(!tr_pw_read_shm(pw, buffer, &frame));
        *chunk = saved;
        chunk->offset = buffer->datas[i].maxsize;
        CHECK(!tr_pw_read_shm(pw, buffer, &frame));
        *chunk = saved;
    }
    tr_frame_t frame = {.width = 4, .height = 4, .drm_format = TR_DRM_FORMAT_P010, .hdr = true};
    CHECK(tr_pw_read_shm(pw, buffer, &frame));
    CHECK(sample(frame.shm_data + 3 * frame.stride + 6) >= 572);
}

static void check_cursor(uint32_t format, bool planes) {
    int fd = memfd_create("hdr-cursor", MFD_CLOEXEC);
    CHECK(fd >= 0 && ftruncate(fd, 128) == 0);
    uint8_t *pixels = mmap(NULL, 128, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(pixels != MAP_FAILED);
    bool p010 = format == TR_DRM_FORMAT_P010;
    uint32_t stride = p010 ? 12 : 20;
    uint32_t uv_stride = planes ? 16 : stride;
    uint32_t uv_offset = planes ? 68 : 52;
    memset(pixels, 0, 128);
    if (p010) {
        for (unsigned y = 0; y < 4; y++) {
            for (unsigned x = 0; x < 4; x++) {
                uint16_t black = 64 << 6;
                memcpy(pixels + 4 + y * stride + x * 2, &black, 2);
            }
        }
        for (unsigned i = 0; i < uv_stride * 2; i += 2) {
            uint16_t neutral = 512 << 6;
            memcpy(pixels + uv_offset + i, &neutral, 2);
        }
    }
    uint8_t original[128];
    memcpy(original, pixels, sizeof(original));
    struct spa_chunk chunks[2] = {{.offset = 4, .size = planes ? 48 : (p010 ? 72 : 80), .stride = stride},
        {.offset = uv_offset, .size = uv_stride * 2, .stride = uv_stride}};
    struct spa_data datas[2] = {{.type = SPA_DATA_MemFd, .fd = fd, .data = pixels, .maxsize = 128, .chunk = &chunks[0]},
        {.type = SPA_DATA_MemFd, .fd = fd, .data = pixels, .maxsize = 128, .chunk = &chunks[1]}};
    struct {
        struct spa_meta_cursor cursor;
        struct spa_meta_bitmap bitmap;
        uint8_t rgba[16];
    } meta = {.cursor = {.id = 1, .position = {1, 1}, .bitmap_offset = sizeof(struct spa_meta_cursor)},
        .bitmap = {.format = SPA_VIDEO_FORMAT_RGBA, .size = {2, 2}, .stride = 8,
            .offset = sizeof(struct spa_meta_bitmap)},
        .rgba = {255,255,255,255, 0,0,0,0, 128,128,128,128, 255,0,0,255}};
    struct spa_meta cursor_meta = {.type = SPA_META_Cursor, .size = sizeof(meta), .data = &meta};
    struct spa_buffer buffer = {.n_datas = planes ? 2 : 1, .datas = datas, .n_metas = 1, .metas = &cursor_meta};
    tr_capture_pw_t pw = {.width = 4, .height = 4, .drm_format = format, .hdr = true};
    atomic_init(&pw.show_cursor, true);
    tr_pw_cursor_state_init(&pw.cursor, true);
    pw.cursor.scratch_cap = 128;
    pw.cursor.scratch = malloc(128);
    CHECK(pw.cursor.scratch);
    tr_pw_update_cursor_meta(&pw.cursor, &buffer, &pw.cursor_x, &pw.cursor_y, &pw.has_cursor_pos);
    CHECK(pw.has_cursor_pos && pw.cursor.shape_known);
    uint8_t shape = pw.cursor.shape;
    for (unsigned step = 0; step < 3; step++) {
        bool show = step != 1;
        atomic_store(&pw.show_cursor, show);
        tr_pw_cursor_state_set_visible(&pw.cursor, show);
        tr_frame_t frame = {.width = 4, .height = 4, .drm_format = format, .hdr = true};
        CHECK(tr_pw_read_shm(&pw, &buffer, &frame));
        CHECK(memcmp(pixels, original, sizeof(original)) == 0);
        CHECK(pw.cursor.shape_known && pw.cursor.shape == shape);
        if (!show) {
            CHECK(frame.shm_data == pixels + 4);
            continue;
        }
        CHECK(frame.shm_data != pixels + 4);
        if (p010) {
            CHECK(sample(frame.shm_data + stride + 2) >= 572 && sample(frame.shm_data + stride + 2) <= 574);
            CHECK(sample(frame.shm_data + stride + 4) == 64);
            unsigned half = sample(frame.shm_data + 2 * stride + 2);
            CHECK(half > 510 && half < 520);
            CHECK(frame.shm_chroma && frame.shm_chroma_stride == uv_stride);
            CHECK(sample(frame.shm_chroma) == 512);
            CHECK(sample(frame.shm_chroma + uv_stride + 4) != 512);
        } else {
            uint32_t white, transparent, half, red;
            memcpy(&white, frame.shm_data + stride + 4, 4);
            memcpy(&transparent, frame.shm_data + stride + 8, 4);
            memcpy(&half, frame.shm_data + 2 * stride + 4, 4);
            memcpy(&red, frame.shm_data + 2 * stride + 8, 4);
            CHECK((white & 1023) == 594 && ((white >> 10) & 1023) == 594 && ((white >> 20) & 1023) == 594);
            CHECK(transparent == 0);
            CHECK((half & 1023) > 520 && (half & 1023) < 525);
            CHECK((red & 1023) > ((red >> 10) & 1023) && ((red >> 10) & 1023) > ((red >> 20) & 1023));
            CHECK(memcmp(frame.shm_data, original + 4, stride) == 0);
        }
    }
    if (p010) check_p010_bounds(&pw, &buffer);
    tr_pw_cursor_state_destroy(&pw.cursor);
    CHECK(munmap(pixels, 128) == 0 && close(fd) == 0);
}

void test_hdr_cursor(void) {
    check_cursor(TR_DRM_FORMAT_ABGR2101010, false);
    check_cursor(TR_DRM_FORMAT_XBGR2101010, false);
    check_cursor(TR_DRM_FORMAT_P010, false);
    check_cursor(TR_DRM_FORMAT_P010, true);
    puts("test_hdr_cursor: HDR cursor pixels and visibility contracts passed");
}
#endif
