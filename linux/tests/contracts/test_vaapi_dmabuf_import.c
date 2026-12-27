#include "encoder/tr_vaapi_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

#define TEST_MEM_TYPE_VA         0x00000001U
#define TEST_MEM_TYPE_KERNEL_DRM 0x10000000U

typedef struct {
    VASurfaceAttrib attribs[128];
    unsigned int    attrib_count;
    unsigned int    pass2_count_override;
    VAStatus        pass1_status;
    VAStatus        pass2_status;
    int             query_calls;
    int             create_surfaces_calls;
    int             begin_picture_calls;
    VASurfaceID     next_surface_id;
    VABufferID      next_buffer_id;
} mock_va_t;

static mock_va_t g_mock;

static void mock_reset(void) {
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.pass1_status = VA_STATUS_SUCCESS;
    g_mock.pass2_status = VA_STATUS_SUCCESS;
    g_mock.next_surface_id = 100u;
    g_mock.next_buffer_id = 200u;
}

static VAStatus mock_vaCreateConfig(VADisplay dpy, VAProfile profile, VAEntrypoint entrypoint,
                                    VAConfigAttrib *attrib_list, int num_attribs, VAConfigID *config_id) {
    (void)dpy;
    (void)profile;
    (void)entrypoint;
    (void)attrib_list;
    (void)num_attribs;
    *config_id = 11u;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaDestroyConfig(VADisplay dpy, VAConfigID config_id) {
    (void)dpy;
    (void)config_id;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaCreateContext(VADisplay dpy, VAConfigID config_id,
                                     int picture_width, int picture_height, int flag,
                                     VASurfaceID *render_targets, int num_render_targets,
                                     VAContextID *context) {
    (void)dpy;
    (void)config_id;
    (void)picture_width;
    (void)picture_height;
    (void)flag;
    (void)render_targets;
    (void)num_render_targets;
    *context = 22u;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaQuerySurfaceAttributes(VADisplay dpy, VAConfigID config,
                                              VASurfaceAttrib *attrib_list, unsigned int *num_attribs) {
    (void)dpy;
    (void)config;
    g_mock.query_calls++;
    if (!attrib_list) {
        if (g_mock.pass1_status != VA_STATUS_SUCCESS) {
            return g_mock.pass1_status;
        }
        *num_attribs = g_mock.attrib_count;
        return VA_STATUS_SUCCESS;
    }
    if (g_mock.pass2_status != VA_STATUS_SUCCESS) {
        return g_mock.pass2_status;
    }
    unsigned int to_copy = g_mock.attrib_count;
    if (to_copy > *num_attribs) {
        to_copy = *num_attribs;
    }
    if (to_copy > 0u) {
        memcpy(attrib_list, g_mock.attribs, to_copy * sizeof(VASurfaceAttrib));
    }
    *num_attribs = g_mock.pass2_count_override ? g_mock.pass2_count_override : to_copy;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaCreateSurfaces(VADisplay dpy, unsigned int format,
                                      unsigned int width, unsigned int height,
                                      VASurfaceID *surfaces, unsigned int num_surfaces,
                                      VASurfaceAttrib *attrib_list, unsigned int num_attribs) {
    (void)dpy;
    (void)format;
    (void)width;
    (void)height;
    (void)attrib_list;
    (void)num_attribs;
    g_mock.create_surfaces_calls++;
    for (unsigned int i = 0; i < num_surfaces; i++) {
        surfaces[i] = ++g_mock.next_surface_id;
    }
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaDestroySurfaces(VADisplay dpy, VASurfaceID *surfaces, int num_surfaces) {
    (void)dpy;
    (void)surfaces;
    (void)num_surfaces;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaCreateBuffer(VADisplay dpy, VAContextID context, VABufferType type,
                                    unsigned int size, unsigned int num_elements,
                                    void *data, VABufferID *buf_id) {
    (void)dpy;
    (void)context;
    (void)type;
    (void)size;
    (void)num_elements;
    (void)data;
    *buf_id = ++g_mock.next_buffer_id;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaDestroyBuffer(VADisplay dpy, VABufferID buffer_id) {
    (void)dpy;
    (void)buffer_id;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaBeginPicture(VADisplay dpy, VAContextID context, VASurfaceID render_target) {
    (void)dpy;
    (void)context;
    (void)render_target;
    g_mock.begin_picture_calls++;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaRenderPicture(VADisplay dpy, VAContextID context, VABufferID *buffers, int num_buffers) {
    (void)dpy;
    (void)context;
    (void)buffers;
    (void)num_buffers;
    return VA_STATUS_SUCCESS;
}

static VAStatus mock_vaEndPicture(VADisplay dpy, VAContextID context) {
    (void)dpy;
    (void)context;
    return VA_STATUS_SUCCESS;
}

static void init_mock_ctx(tr_vaapi_ctx_t *enc) {
    memset(enc, 0, sizeof(*enc));
    enc->dpy = (VADisplay)(uintptr_t)0x1234;
    enc->vpp_cfg_id = VA_INVALID_ID;
    enc->vpp_ctx_id = VA_INVALID_ID;
    enc->input_surface = 33u;
    enc->enc_w = 1280u;
    enc->enc_h = 720u;
    enc->aligned_w = 1280u;
    enc->aligned_h = 720u;
    for (int i = 0; i < TR_VAAPI_DMABUF_CACHE_SIZE; i++) {
        enc->dmabuf_cache[i].surface = VA_INVALID_SURFACE;
        enc->dmabuf_cache[i].fd = -1;
    }

    enc->libs.vaCreateConfig = mock_vaCreateConfig;
    enc->libs.vaDestroyConfig = mock_vaDestroyConfig;
    enc->libs.vaCreateContext = mock_vaCreateContext;
    enc->libs.vaQuerySurfaceAttributes = mock_vaQuerySurfaceAttributes;
    enc->libs.vaCreateSurfaces = mock_vaCreateSurfaces;
    enc->libs.vaDestroySurfaces = mock_vaDestroySurfaces;
    enc->libs.vaCreateBuffer = mock_vaCreateBuffer;
    enc->libs.vaDestroyBuffer = mock_vaDestroyBuffer;
    enc->libs.vaBeginPicture = mock_vaBeginPicture;
    enc->libs.vaRenderPicture = mock_vaRenderPicture;
    enc->libs.vaEndPicture = mock_vaEndPicture;
}

static tr_frame_t make_dmabuf_frame(void) {
    tr_frame_t f;
    memset(&f, 0, sizeof(f));
    f.is_dmabuf = true;
    f.dmabuf_fd = 0;
    f.dmabuf_id = 1u;
    f.width = 1280u;
    f.height = 720u;
    f.stride = 1280u * 4u;
    f.drm_format = TR_DRM_FORMAT_XRGB8888;
    return f;
}

static void set_mem_type_attrib(unsigned int idx, uint32_t mask) {
    g_mock.attribs[idx].type = VASurfaceAttribMemoryType;
    g_mock.attribs[idx].flags = VA_SURFACE_ATTRIB_GETTABLE | VA_SURFACE_ATTRIB_SETTABLE;
    g_mock.attribs[idx].value.type = VAGenericValueTypeInteger;
    g_mock.attribs[idx].value.value.i = (int32_t)mask;
}

static void test_rejects_legacy_prime_only_and_caches(void) {
    mock_reset();
    set_mem_type_attrib(0, TEST_MEM_TYPE_VA | TEST_MEM_TYPE_KERNEL_DRM | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME);
    g_mock.attrib_count = 1u;

    tr_vaapi_ctx_t enc;
    init_mock_ctx(&enc);
    tr_frame_t frame = make_dmabuf_frame();

    CHECK(!tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    g_mock.query_calls = 0;
    CHECK(tr_vaapi_import_dmabuf_via_vpp(&enc, &frame) == -1);
    CHECK(enc.vpp_ready);
    CHECK(enc.dmabuf_prime2_unsupported);
    CHECK(g_mock.query_calls == 2);
    CHECK(g_mock.create_surfaces_calls == 0);
    CHECK(g_mock.begin_picture_calls == 0);

    CHECK(tr_vaapi_import_dmabuf_via_vpp(&enc, &frame) == -1);
    CHECK(g_mock.query_calls == 2);
    CHECK(g_mock.create_surfaces_calls == 0);
    CHECK(g_mock.begin_picture_calls == 0);
}

static void test_accepts_prime2_and_runs_vpp(void) {
    mock_reset();
    set_mem_type_attrib(0, TEST_MEM_TYPE_VA | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2);
    g_mock.attrib_count = 1u;

    tr_vaapi_ctx_t enc;
    init_mock_ctx(&enc);
    tr_frame_t frame = make_dmabuf_frame();

    CHECK(tr_vaapi_import_dmabuf_via_vpp(&enc, &frame) == 0);
    CHECK(enc.vpp_ready);
    CHECK(!enc.dmabuf_prime2_unsupported);
    CHECK(g_mock.create_surfaces_calls == 1);
    CHECK(g_mock.begin_picture_calls == 1);
}

static void test_fail_open_cases(void) {
    tr_vaapi_ctx_t enc;

    mock_reset();
    init_mock_ctx(&enc);
    enc.libs.vaQuerySurfaceAttributes = NULL;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.pass1_status = 1;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.attrib_count = 1u;
    g_mock.pass2_status = 2;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.attrib_count = 0u;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.attribs[0].type = VASurfaceAttribPixelFormat;
    g_mock.attribs[0].value.type = VAGenericValueTypeInteger;
    g_mock.attribs[0].value.value.i = (int32_t)VA_FOURCC_NV12;
    g_mock.attrib_count = 1u;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));
}

static void test_multi_entry_heap_and_clamping(void) {
    tr_vaapi_ctx_t enc;

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.attrib_count = 80u;
    for (unsigned int i = 0; i < 78u; i++) {
        g_mock.attribs[i].type = VASurfaceAttribPixelFormat;
        g_mock.attribs[i].value.type = VAGenericValueTypeInteger;
        g_mock.attribs[i].value.value.i = (int32_t)VA_FOURCC_NV12;
    }
    set_mem_type_attrib(78u, TEST_MEM_TYPE_VA);
    set_mem_type_attrib(79u, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2);
    g_mock.pass2_count_override = 200u;
    CHECK(tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));

    mock_reset();
    init_mock_ctx(&enc);
    g_mock.attrib_count = 70u;
    for (unsigned int i = 0; i < 69u; i++) {
        g_mock.attribs[i].type = VASurfaceAttribPixelFormat;
        g_mock.attribs[i].value.type = VAGenericValueTypeInteger;
        g_mock.attribs[i].value.value.i = (int32_t)VA_FOURCC_NV12;
    }
    set_mem_type_attrib(69u, TEST_MEM_TYPE_VA | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME);
    g_mock.pass2_count_override = 150u;
    CHECK(!tr_vaapi_config_supports_drm_prime2(&enc.libs, enc.dpy, 11u));
}

int main(void) {
    test_rejects_legacy_prime_only_and_caches();
    test_accepts_prime2_and_runs_vpp();
    test_fail_open_cases();
    test_multi_entry_heap_and_clamping();
    printf("PASS test_vaapi_dmabuf_import\n");
    return 0;
}
