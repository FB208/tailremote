#include "capture/tr_cursor_hash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void put32(FILE *f, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) fputc((int)(value >> (8 * i)) & 255, f);
}

static void pixels(uint8_t *out, unsigned shape, unsigned width, unsigned stride, bool bgra) {
    memset(out, 0xee, stride * 2);
    for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < width; ++x) {
        uint8_t *p = out + stride * y + x * 4;
        p[bgra ? 2 : 0] = (uint8_t)(10 + shape + x);
        p[1] = (uint8_t)(20 + y);
        p[bgra ? 0 : 2] = 30;
        p[3] = 128;
    }
}

static void fixture(const char *path, unsigned shape) {
    FILE *f = fopen(path, "wb");
    CHECK(f);
    fwrite("Xcur", 1, 4, f); put32(f, 16); put32(f, 0x10000); put32(f, 2);
    for (unsigned i = 0; i < 2; ++i) {
        put32(f, 0xfffd0002); put32(f, i ? 48 : 24); put32(f, i ? 92 : 40);
    }
    for (unsigned i = 0; i < 2; ++i) {
        unsigned w = i ? 3 : 2;
        put32(f, 36); put32(f, 0xfffd0002); put32(f, i ? 48 : 24); put32(f, 1);
        put32(f, w); put32(f, 2); put32(f, 0); put32(f, 0); put32(f, 100);
        uint8_t data[24]; pixels(data, shape, w, w * 4, true);
        fwrite(data, 1, w * 2 * 4, f);
    }
    fclose(f);
}

static void image_file(const char *path, const uint8_t *data, unsigned w, unsigned h) {
    FILE *f = fopen(path, "wb"); CHECK(f);
    fwrite("Xcur", 1, 4, f); put32(f, 16); put32(f, 0x10000); put32(f, 1);
    put32(f, 0xfffd0002); put32(f, w); put32(f, 28);
    put32(f, 36); put32(f, 0xfffd0002); put32(f, w); put32(f, 1);
    put32(f, w); put32(f, h); put32(f, 0); put32(f, 0); put32(f, 0);
    CHECK(fwrite(data, 4, w * h, f) == w * h);
    CHECK(fclose(f) == 0);
}

static void resample(uint8_t *out, const uint8_t *in, unsigned w, unsigned h,
                     unsigned ow, unsigned oh, unsigned stride, bool nearest) {
    for (unsigned y = 0; y < oh; ++y) for (unsigned x = 0; x < ow; ++x) {
        double sx = (x + 0.5) * w / ow - 0.5, sy = (y + 0.5) * h / oh - 0.5;
        if (sx < 0) sx = 0;
        if (sy < 0) sy = 0;
        unsigned ix = (unsigned)sx, iy = (unsigned)sy;
        unsigned nx = ix + 1 < w ? ix + 1 : ix, ny = iy + 1 < h ? iy + 1 : iy;
        double fx = sx - ix, fy = sy - iy;
        for (unsigned c = 0; c < 4; ++c) {
            double a = in[(iy * w + ix) * 4 + c], b = in[(iy * w + nx) * 4 + c];
            double d = in[(ny * w + ix) * 4 + c], e = in[(ny * w + nx) * 4 + c];
            out[y * stride + x * 4 + c] = nearest ?
                in[(((unsigned)((y + 0.5) * h / oh)) * w + (unsigned)((x + 0.5) * w / ow)) * 4 + c] :
                (uint8_t)((a * (1 - fx) + b * fx) * (1 - fy) + (d * (1 - fx) + e * fx) * fy + 0.5);
        }
    }
}

static void scaled_contract(const char *path) {
    tr_cursor_hash_t *table = calloc(1, sizeof(*table)); CHECK(table);
    uint8_t images[4][32 * 32 * 4] = {{0}};
    for (unsigned k = 0; k < 4; ++k) {
        for (unsigned y = 3; y < 29; ++y) for (unsigned x = 3; x < 29; ++x) {
            bool ink = k == 0 ? ((x >= 14 && x <= 17) || ((y < 6 || y > 25) && x > 9 && x < 23)) :
                k == 1 ? ((x > 11 && x < 16 && y < 23) || (y > 14 && x > 8 && x < 24)) :
                k == 2 ? ((y >= 14 && y <= 17) || (x < 10 && abs((int)y - 16) < 11 - (int)x) ||
                          (x > 22 && abs((int)y - 16) < (int)x - 21)) :
                         ((x >= 14 && x <= 17) || (y < 10 && abs((int)x - 16) < 11 - (int)y) ||
                          (y > 22 && abs((int)x - 16) < (int)y - 21));
            if (!ink) continue;
            uint8_t *p = images[k] + (y * 32 + x) * 4;
            p[0] = p[1] = p[2] = 180; p[3] = 255;
        }
        image_file(path, images[k], 32, 32);
        CHECK(tr_cursor_hash_file(table, path, (uint8_t)(k + 2)));
    }
    for (unsigned k = 0; k < 4; ++k) for (unsigned scale = 4; scale <= 8; ++scale) {
        unsigned size = 32 * scale / 4, stride = size * 4 + 12;
        uint8_t out[64 * (64 * 4 + 12)];
        for (unsigned nearest = 0; nearest < 2; ++nearest) {
            memset(out, 0xee, sizeof(out));
            resample(out, images[k], 32, 32, size, size, stride, nearest != 0);
            unsigned actual = tr_cursor_bitmap_match(table, out, sizeof(out), size, size, stride, true, false, NULL);
            if (actual != k + 2) fprintf(stderr, "synthetic %u scale %u nearest %u got %u\n", k, scale, nearest, actual);
            CHECK(actual == k + 2);
        }
    }
    uint8_t empty[64] = {0};
    CHECK(tr_cursor_bitmap_match(table, empty, sizeof(empty), 4, 4, 16, true, false, NULL) == 1);
    uint8_t bgrx_white[4] = {255, 255, 255, 0};
    uint64_t bgrx_hash = 0;
    CHECK(tr_cursor_bitmap_match(table, bgrx_white, sizeof(bgrx_white), 1, 1, 4, true, true, &bgrx_hash) == 0);
    CHECK(bgrx_hash != 0);
    memset(empty, 255, sizeof(empty));
    CHECK(tr_cursor_bitmap_match(table, empty, sizeof(empty), 4, 4, 16, true, false, NULL) == 0);
    free(table);
}

static void theme_contract(const char *root) {
    const char *files[] = {"xterm", "hand2", "sb_h_double_arrow", "sb_v_double_arrow",
        "nwse-resize", "nesw-resize", "fleur", "watch", "progress",
        "cross", "not-allowed", "grab", "grabbing"};
    tr_cursor_hash_t *table = calloc(1, sizeof(*table)); CHECK(table);
    char path[4096];
    for (unsigned k = 0; k < 13; ++k) {
        snprintf(path, sizeof(path), "%s/%s", root, files[k]);
        CHECK(tr_cursor_hash_file(table, path, (uint8_t)(k + 2)));
    }
    unsigned checks = 0;
    for (unsigned k = 0; k < 13; ++k) {
        snprintf(path, sizeof(path), "%s/%s", root, files[k]);
        FILE *f = fopen(path, "rb"); CHECK(f);
        CHECK(fseek(f, 0, SEEK_END) == 0); long len = ftell(f); CHECK(len > 0);
        rewind(f); uint8_t *data = malloc((size_t)len); CHECK(data);
        CHECK(fread(data, 1, (size_t)len, f) == (size_t)len); fclose(f);
        #define LE(p) ((unsigned)(p)[0] | (unsigned)(p)[1] << 8 | (unsigned)(p)[2] << 16 | (unsigned)(p)[3] << 24)
        unsigned toc = LE(data + 4), count = LE(data + 12);
        for (unsigned i = 0; i < count; ++i) {
            const uint8_t *entry = data + toc + i * 12;
            if (LE(entry) != 0xfffd0002u) continue;
            const uint8_t *chunk = data + LE(entry + 8);
            unsigned w = LE(chunk + 16), h = LE(chunk + 20);
            if (w != 24 && w != 32) continue;
            const uint8_t *in = chunk + LE(chunk);
            for (unsigned scale = 5; scale <= 7; ++scale) {
                unsigned ow = w * scale / 4, oh = h * scale / 4, stride = ow * 4 + 12;
                uint8_t *out = malloc(stride * oh); CHECK(out);
                resample(out, in, w, h, ow, oh, stride, false);
                unsigned actual = tr_cursor_bitmap_match(table, out, stride * oh, ow, oh, stride, true, false, NULL);
                if (actual != k + 2) fprintf(stderr, "%s frame %u scale %u/4: got %u expected %u\n", path, i, scale, actual, k + 2);
                CHECK(actual == k + 2); ++checks; free(out);
            }
        }
        free(data);
        #undef LE
    }
    CHECK(checks > 0); printf("theme resampling: %u checks passed\n", checks);
    free(table);
}

int main(int argc, char **argv) {
    char temp[] = "/tmp/tr-cursor-hash-XXXXXX";
    CHECK(mkdtemp(temp));
    char theme[1024], cursors[1024], path[1200], alias[1200];
    snprintf(theme, sizeof(theme), "%s/Synthetic", temp); CHECK(mkdir(theme, 0700) == 0);
    snprintf(cursors, sizeof(cursors), "%s/Synthetic/cursors", temp); CHECK(mkdir(cursors, 0700) == 0);
    const char *expected[] = {"default", "none", "text", "pointer", "ew-resize", "ns-resize",
        "nwse-resize", "nesw-resize", "move", "wait", "progress", "crosshair", "not-allowed", "grab", "grabbing"};
    const char *aliases[] = {"left_ptr", "none", "xterm", "hand2", "sb_h_double_arrow", "sb_v_double_arrow",
        "top_left_corner", "top_right_corner", "fleur", "watch", "left_ptr_watch", "cross", "crossed_circle", "openhand", "closedhand"};
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        CHECK(!strcmp(expected[shape], tr_cursor_shape_name((uint8_t)shape)));
        snprintf(path, sizeof(path), "%s/image-%u", cursors, shape); fixture(path, shape);
        snprintf(alias, sizeof(alias), "%s/%s", cursors, aliases[shape]);
        CHECK(symlink(path, alias) == 0);
    }
    tr_cursor_hash_t *table = calloc(1, sizeof(*table)); CHECK(table);
    tr_cursor_theme_t settings = {0};
    snprintf(settings.theme, sizeof(settings.theme), "Synthetic");
    snprintf(settings.paths, sizeof(settings.paths), "%s", temp); settings.size = 24;
    tr_cursor_hash_load(table, &settings);
    char child[1024], index[1200];
    snprintf(child, sizeof(child), "%s/Child", temp); CHECK(mkdir(child, 0700) == 0);
    snprintf(index, sizeof(index), "%s/index.theme", child);
    FILE *inherit = fopen(index, "w"); CHECK(inherit);
    fputs("[Icon Theme]\nInherits=Synthetic\n", inherit); fclose(inherit);
    snprintf(settings.theme, sizeof(settings.theme), "Child");
    tr_cursor_hash_load(table, &settings);
    unlink(index); rmdir(child);
    CHECK(setenv("XCURSOR_THEME", "Synthetic", 1) == 0);
    CHECK(setenv("XCURSOR_PATH", temp, 1) == 0);
    CHECK(setenv("XCURSOR_SIZE", "48", 1) == 0);
    tr_cursor_theme_settings(&settings);
    CHECK(!strcmp(settings.theme, "Synthetic") && settings.size == 48);
    CHECK(!strcmp(settings.paths, temp));
    setenv("XCURSOR_THEME", "Changed", 1);
    tr_cursor_theme_settings(&settings);
    CHECK(!strcmp(settings.theme, "Changed"));
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        for (unsigned w = 2; w <= 3; ++w) {
            uint8_t rgba[40], bgra[24]; pixels(rgba, shape, w, 20, false); pixels(bgra, shape, w, w * 4, true);
            uint64_t hash = tr_cursor_bitmap_hash(rgba, sizeof(rgba), w, 2, 20, false);
            CHECK(hash == tr_cursor_bitmap_hash(bgra, w * 8, w, 2, w * 4, true));
            CHECK(tr_cursor_hash_lookup(table, hash) == shape);
            for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < w; ++x)
                for (unsigned c = 0; c < 3; ++c) {
                    uint8_t *v = rgba + y * 20 + x * 4 + c;
                    *v = (uint8_t)((*v * 255u + 64u) / 128u);
                }
            CHECK(tr_cursor_hash_lookup(table, tr_cursor_bitmap_hash(rgba, sizeof(rgba), w, 2, 20, false)) == shape);
        }
    }
    CHECK(tr_cursor_hash_lookup(table, UINT64_C(123456789)) == 0);
    CHECK(tr_cursor_bitmap_hash((const uint8_t *)"x", 1, 2, 2, 8, false) == 0);
    free(table);

    table = calloc(1, sizeof(*table)); CHECK(table);
    snprintf(path, sizeof(path), "%s/truncated", temp);
    char original[1200]; snprintf(original, sizeof(original), "%s/image-3", cursors);
    FILE *f = fopen(original, "rb"); CHECK(f); uint8_t file[152];
    size_t length = fread(file, 1, sizeof(file), f); fclose(f); CHECK(length == sizeof(file));
    for (size_t size = 0; size < length; ++size) {
        f = fopen(path, "wb"); CHECK(f); fwrite(file, 1, size, f); fclose(f);
        CHECK(!tr_cursor_hash_file(table, path, 3));
    }
    for (size_t i = 0; i < length; ++i) {
        uint8_t old = file[i]; file[i] = 255;
        f = fopen(path, "wb"); CHECK(f); fwrite(file, 1, length, f); fclose(f);
        (void)tr_cursor_hash_file(table, path, 3); file[i] = old;
    }
    free(table);
    scaled_contract(path);
    unlink(path);
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        snprintf(path, sizeof(path), "%s/image-%u", cursors, shape); unlink(path);
        snprintf(alias, sizeof(alias), "%s/%s", cursors, aliases[shape]); unlink(alias);
    }
    rmdir(cursors); rmdir(theme); rmdir(temp);
    if (argc > 1) theme_contract(argv[1]);
    puts("test_cursor_hash: all checks passed");
    return 0;
}
