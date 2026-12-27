#include "tr_encoder.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef TR_TEST_GBM
#include <gbm.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#endif

extern void *tr_vaapi_create(const tr_encoder_cfg_t *, tr_packet_cb, void *);
extern int tr_vaapi_encode(void *, const tr_frame_t *, bool);
extern void tr_vaapi_destroy(void *);

static void packet(const tr_encoded_pkt_t *pkt, void *data) {
    FILE *out = data;
    if (fwrite(pkt->data, 1, pkt->size, out) != pkt->size) abort();
}

int main(int argc, char **argv) {
    if (argc != 4) return 1;
    int mode = atoi(argv[1]);
    tr_encoder_cfg_t cfg = {.codec = TR_CODEC_HEVC, .hdr = mode != 0,
        .width = 512, .height = 256, .fps = 30, .bitrate_bps = 20000000};
    size_t size = 512 * 256 * (mode == 2 ? 3u : 4u);
    uint8_t *pixels = malloc(size);
    FILE *in = fopen(argv[2], "rb");
    FILE *out = fopen(argv[3], "wb");
    if (!pixels || !in || !out || fread(pixels, 1, size, in) != size) return 1;
    fclose(in);
    void *enc = tr_vaapi_create(&cfg, packet, out);
    if (!enc) { fclose(out); free(pixels); return 77; }
    tr_frame_t frame = {.width = 512, .height = 256, .stride = 512 * (mode == 2 ? 2u : 4u),
        .hdr = mode != 0, .drm_format = mode == 2 ? TR_DRM_FORMAT_P010 :
            (mode == 1 || mode == 3) ? TR_DRM_FORMAT_ABGR2101010 : TR_DRM_FORMAT_ABGR8888,
        .shm_data = pixels, .shm_size = size, .dmabuf_fd = -1};
#ifdef TR_TEST_GBM
    int fd = -1, dma_fd = -1;
    struct gbm_device *gbm = NULL;
    struct gbm_bo *bo = NULL;
    if (mode >= 3) {
        fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (fd >= 0) gbm = gbm_create_device(fd);
        if (gbm) bo = gbm_bo_create(gbm, 512, 256, frame.drm_format,
            GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
        if (!bo) return 77;
        uint32_t stride = 0;
        void *map_data = NULL;
        uint8_t *map = gbm_bo_map(bo, 0, 0, 512, 256, GBM_BO_TRANSFER_WRITE, &stride, &map_data);
        if (!map) return 77;
        for (unsigned y = 0; y < 256; y++) memcpy(map + y * stride, pixels + y * 2048, 2048);
        gbm_bo_unmap(bo, map_data);
        dma_fd = gbm_bo_get_fd(bo);
        frame.is_dmabuf = true;
        frame.dmabuf_fd = dma_fd;
        frame.dmabuf_id = 1;
        frame.stride = gbm_bo_get_stride(bo);
        frame.dmabuf_num_planes = 1;
        frame.dmabuf_plane_fds[0] = dma_fd;
        frame.dmabuf_plane_strides[0] = frame.stride;
    }
#else
    if (mode >= 3) return 77;
#endif
    int rc = 0;
    for (int i = 0; i < 6; i++) {
        frame.pts_us = i * 33333;
        if (tr_vaapi_encode(enc, &frame, i == 0)) { rc = 1; break; }
    }
    tr_vaapi_destroy(enc);
    fclose(out);
    free(pixels);
#ifdef TR_TEST_GBM
    if (dma_fd >= 0) close(dma_fd);
    if (bo) gbm_bo_destroy(bo);
    if (gbm) gbm_device_destroy(gbm);
    if (fd >= 0) close(fd);
#endif
    return rc;
}
