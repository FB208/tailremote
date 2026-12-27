#ifdef TAILREMOTE_HAS_PIPEWIRE
#include "capture/tr_capture_pipewire_internal.h"
#include <spa/param/video/format-utils.h>
#include <spa/pod/filter.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

void test_hdr_negotiation(void) {
    const uint32_t keys[] = {SPA_FORMAT_VIDEO_colorPrimaries, SPA_FORMAT_VIDEO_transferFunction,
        SPA_FORMAT_VIDEO_colorMatrix, SPA_FORMAT_VIDEO_colorRange};
    const uint32_t values[] = {SPA_VIDEO_COLOR_PRIMARIES_BT2020, TR_SPA_VIDEO_TRANSFER_SMPTE2084,
        SPA_VIDEO_COLOR_MATRIX_BT2020, SPA_VIDEO_COLOR_RANGE_16_235};
    for (unsigned fixed = 0; fixed < 2; fixed++) {
        for (unsigned omitted = 0; omitted <= 5; omitted++) {
            uint8_t producer_buf[1024], consumer_buf[8192], result_buf[4096];
            struct spa_pod_builder producer = SPA_POD_BUILDER_INIT(producer_buf, sizeof(producer_buf));
            struct spa_pod_builder consumer = SPA_POD_BUILDER_INIT(consumer_buf, sizeof(consumer_buf));
            struct spa_pod_frame object;
            struct spa_rectangle size = SPA_RECTANGLE(1920, 1080);
            struct spa_fraction fps = SPA_FRACTION(30, 1);
            spa_pod_builder_push_object(&producer, &object, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
            spa_pod_builder_add(&producer,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(3,
                    SPA_VIDEO_FORMAT_P010_10LE, SPA_VIDEO_FORMAT_P010_10LE, SPA_VIDEO_FORMAT_BGRA),
                SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size),
                SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&fps), 0);
            for (unsigned i = 0; i < 4; i++) {
                if (omitted == 0 || omitted == i + 1) continue;
                spa_pod_builder_prop(&producer, keys[i], 0);
                spa_pod_builder_id(&producer, values[i]);
            }
            const struct spa_pod *offer = spa_pod_builder_pop(&producer, &object);
            const struct spa_pod *params[8];
            uint32_t count = tr_pw_build_hdr_params(&consumer, params, 30, false, fixed != 0, 0,
                SPA_VIDEO_FORMAT_P010_10LE, &size, &fps, 0, 0, true);
            bool matched = false;
            for (uint32_t i = 0; i < count; i++) {
                struct spa_pod_builder result = SPA_POD_BUILDER_INIT(result_buf, sizeof(result_buf));
                struct spa_pod *filtered = NULL;
                if (spa_pod_filter(&result, &filtered, offer, params[i]) < 0) continue;
                CHECK(spa_pod_fixate(filtered) == 0);
                struct spa_video_info_raw info = {0};
                CHECK(spa_format_video_raw_parse(filtered, &info) >= 0);
                bool hdr = info.format == SPA_VIDEO_FORMAT_P010_10LE &&
                    info.color_primaries == SPA_VIDEO_COLOR_PRIMARIES_BT2020 &&
                    (uint32_t)info.transfer_function == TR_SPA_VIDEO_TRANSFER_SMPTE2084 &&
                    info.color_matrix == SPA_VIDEO_COLOR_MATRIX_BT2020 &&
                    info.color_range == SPA_VIDEO_COLOR_RANGE_16_235;
                CHECK(hdr == (omitted == 5));
                CHECK(hdr || info.format == SPA_VIDEO_FORMAT_BGRA);
                matched = true;
                break;
            }
            CHECK(matched);
        }
    }
    puts("test_hdr_negotiation: 12 SPA negotiation contracts passed");
}
#endif
