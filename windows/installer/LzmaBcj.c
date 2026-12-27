#include "LzmaBcj.h"

#define LZMA_NUM_STATES 12u
#define LZMA_NUM_POS_STATES_MAX 16u
#define LZMA_NUM_LEN_TO_POS_STATES 4u
#define LZMA_NUM_POS_SLOTS 64u
#define LZMA_START_POS_MODEL 4u
#define LZMA_END_POS_MODEL 14u
#define LZMA_NUM_FULL_DISTANCES 128u
#define LZMA_NUM_ALIGN_BITS 4u
#define LZMA_ALIGN_TABLE_SIZE (1u << LZMA_NUM_ALIGN_BITS)

#define LZMA_LEN_LOW_SIZE 8u
#define LZMA_LEN_MID_SIZE 8u
#define LZMA_LEN_HIGH_SIZE 256u
#define LZMA_LEN_CODER_SIZE (2u + LZMA_NUM_POS_STATES_MAX * (LZMA_LEN_LOW_SIZE + LZMA_LEN_MID_SIZE) + LZMA_LEN_HIGH_SIZE)

#define LZMA_PROB_IS_MATCH      0u
#define LZMA_PROB_IS_REP        (LZMA_PROB_IS_MATCH + LZMA_NUM_STATES * LZMA_NUM_POS_STATES_MAX)
#define LZMA_PROB_IS_REP_G0     (LZMA_PROB_IS_REP + LZMA_NUM_STATES)
#define LZMA_PROB_IS_REP_G1     (LZMA_PROB_IS_REP_G0 + LZMA_NUM_STATES)
#define LZMA_PROB_IS_REP_G2     (LZMA_PROB_IS_REP_G1 + LZMA_NUM_STATES)
#define LZMA_PROB_IS_REP0_LONG  (LZMA_PROB_IS_REP_G2 + LZMA_NUM_STATES)
#define LZMA_PROB_POS_SLOT      (LZMA_PROB_IS_REP0_LONG + LZMA_NUM_STATES * LZMA_NUM_POS_STATES_MAX)
#define LZMA_PROB_SPEC_POS      (LZMA_PROB_POS_SLOT + LZMA_NUM_LEN_TO_POS_STATES * LZMA_NUM_POS_SLOTS)
#define LZMA_PROB_ALIGN         (LZMA_PROB_SPEC_POS + (LZMA_NUM_FULL_DISTANCES - LZMA_END_POS_MODEL + 1u))
#define LZMA_PROB_LEN_CODER     (LZMA_PROB_ALIGN + LZMA_ALIGN_TABLE_SIZE)
#define LZMA_PROB_REP_LEN_CODER (LZMA_PROB_LEN_CODER + LZMA_LEN_CODER_SIZE)
#define LZMA_PROB_LITERAL       (LZMA_PROB_REP_LEN_CODER + LZMA_LEN_CODER_SIZE)

#define RC_BIT_MODEL_TOTAL_BITS 11u
#define RC_BIT_MODEL_TOTAL      (1u << RC_BIT_MODEL_TOTAL_BITS)
#define RC_NUM_MOVE_BITS        5u
#define RC_TOP_VALUE            0x01000000u

typedef struct RangeDecoder {
    const uint8_t *in;
    size_t pos;
    size_t end;
    uint32_t range;
    uint32_t code;
    int err;
} RangeDecoder;

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64_le(const uint8_t *p) {
    return (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
}

int TrLzmaParseHeader(const uint8_t *src, size_t srcSize, TrLzmaHeader *hdr) {
    if (!src || !hdr || srcSize < TR_LZMA_HEADER_SIZE + 5u) return 0;
    if (src[0] != 'T' || src[1] != 'R' || src[2] != 'L' || (src[3] != '1' && src[3] != '2')) return 0;

    uint8_t prop = src[4];
    if (prop >= 9u * 5u * 5u) return 0;
    uint8_t lc = (uint8_t)(prop % 9u);
    uint8_t rem = (uint8_t)(prop / 9u);
    uint8_t lp = (uint8_t)(rem % 5u);
    uint8_t pb = (uint8_t)(rem / 5u);
    if ((uint32_t)lc + (uint32_t)lp > 4u) return 0;

    uint32_t dictSize = read_u32_le(src + 5);
    if (dictSize < 4096u || dictSize > TR_LZMA_MAX_UNCOMPRESSED_SIZE) return 0;

    uint64_t uncompressedSize = read_u64_le(src + 9);
    if (uncompressedSize == 0u || uncompressedSize > TR_LZMA_MAX_UNCOMPRESSED_SIZE) return 0;

    size_t numProbs = (size_t)LZMA_PROB_LITERAL + ((size_t)768u << (lc + lp));
    hdr->lc = lc;
    hdr->lp = lp;
    hdr->pb = pb;
    hdr->dictSize = dictSize;
    hdr->uncompressedSize = uncompressedSize;
    hdr->probsBytes = numProbs * sizeof(uint16_t);
    if (src[3] == '2') {
        if (srcSize < 53u) return 0;
        uint32_t count = read_u32_le(src + 49);
        if (count > (srcSize - 53u) / 8u || count > uncompressedSize / 12u) return 0;
        size_t header = 53u + (size_t)count * 8u;
        uint64_t raw = 0, packed = header;
        for (unsigned i = 0; i < 3; ++i) {
            uint32_t n = read_u32_le(src + 17u + i * 4u);
            if (i && (n & 3u)) return 0;
            raw += n;
        }
        if (raw != uncompressedSize) return 0;
        for (unsigned i = 0; i < 4; ++i) {
            uint32_t n = read_u32_le(src + 29u + i * 4u);
            if (n < 5u) return 0;
            packed += n;
        }
        if (packed != srcSize) return 0;
        size_t end = 0;
        for (uint32_t i = 0; i < count; ++i) {
            size_t off = read_u32_le(src + 53u + i * 8u);
            uint32_t n = read_u32_le(src + 57u + i * 8u);
            if (!n || off < end || off > uncompressedSize ||
                n > (uncompressedSize - off) / 12u) return 0;
            end = off + (size_t)n * 12u;
        }
        hdr->probsBytes += (size_t)raw;
    }
    return 1;
}

static void rc_normalize(RangeDecoder *rc) {
    if (rc->range < RC_TOP_VALUE) {
        if (rc->pos >= rc->end) {
            rc->err = 1;
            return;
        }
        rc->range <<= 8;
        rc->code = (rc->code << 8) | (uint32_t)rc->in[rc->pos++];
    }
}

static uint32_t rc_bit(RangeDecoder *rc, uint16_t *prob) {
    uint32_t p = *prob;
    uint32_t bound = (rc->range >> RC_BIT_MODEL_TOTAL_BITS) * p;
    uint32_t bit;
    if (rc->code < bound) {
        rc->range = bound;
        *prob = (uint16_t)(p + ((RC_BIT_MODEL_TOTAL - p) >> RC_NUM_MOVE_BITS));
        bit = 0u;
    } else {
        rc->range -= bound;
        rc->code -= bound;
        *prob = (uint16_t)(p - (p >> RC_NUM_MOVE_BITS));
        bit = 1u;
    }
    rc_normalize(rc);
    return bit;
}

static uint32_t rc_direct_bits(RangeDecoder *rc, uint32_t numBits) {
    uint32_t res = 0u;
    for (uint32_t i = 0; i < numBits; ++i) {
        rc->range >>= 1;
        res <<= 1;
        if (rc->code >= rc->range) {
            rc->code -= rc->range;
            res |= 1u;
        }
        rc_normalize(rc);
    }
    return res;
}

static uint32_t rc_bit_tree(RangeDecoder *rc, uint16_t *probs, uint32_t numBits) {
    uint32_t m = 1u;
    for (uint32_t i = 0; i < numBits; ++i) {
        m = (m << 1) | rc_bit(rc, &probs[m]);
    }
    return m - (1u << numBits);
}

static uint32_t rc_bit_tree_rev(RangeDecoder *rc, uint16_t *probs, uint32_t numBits) {
    uint32_t m = 1u;
    uint32_t sym = 0u;
    for (uint32_t i = 0; i < numBits; ++i) {
        uint32_t bit = rc_bit(rc, &probs[m]);
        m = (m << 1) | bit;
        sym |= (bit << i);
    }
    return sym;
}

static uint32_t decode_len(RangeDecoder *rc, uint16_t *lenProbs, uint32_t posState) {
    if (rc_bit(rc, &lenProbs[0]) == 0u) {
        return rc_bit_tree(rc, &lenProbs[2u + posState * LZMA_LEN_LOW_SIZE], 3u);
    }
    if (rc_bit(rc, &lenProbs[1]) == 0u) {
        return 8u + rc_bit_tree(rc, &lenProbs[2u + LZMA_NUM_POS_STATES_MAX * LZMA_LEN_LOW_SIZE + posState * LZMA_LEN_MID_SIZE], 3u);
    }
    return 16u + rc_bit_tree(rc, &lenProbs[2u + LZMA_NUM_POS_STATES_MAX * (LZMA_LEN_LOW_SIZE + LZMA_LEN_MID_SIZE)], 8u);
}

#define TEST_86_MS_BYTE(b) ((((uint32_t)(b) + 1u) & 0xFEu) == 0u)

void TrBcjX86Decode(uint8_t *data, size_t size) {
    static const uint8_t kMaskToAllowedStatus[8] = {1, 1, 1, 0, 1, 0, 0, 0};
    static const uint8_t kMaskToBitNumber[8] = {0, 1, 2, 2, 3, 3, 3, 3};
    if (size < 5u) return;

    uint32_t mask = 0u;
    size_t pos = 0u;
    size_t prevPos = (size_t)-5;
    size_t limit = size - 4u;

    while (pos < limit) {
        if ((data[pos] & 0xFEu) != 0xE8u) {
            pos++;
            continue;
        }
        size_t prevDelta = pos - prevPos;
        if (prevDelta > 3u) {
            mask = 0u;
        } else {
            mask = (mask << (prevDelta - 1u)) & 7u;
            if (mask != 0u) {
                if (!kMaskToAllowedStatus[mask] ||
                    TEST_86_MS_BYTE(data[pos + 4u - kMaskToBitNumber[mask]])) {
                    prevPos = pos;
                    mask = ((mask << 1) | 1u) & 7u;
                    pos++;
                    continue;
                }
            }
        }
        prevPos = pos;
        if (TEST_86_MS_BYTE(data[pos + 4u])) {
            uint32_t src = read_u32_le(data + pos + 1u);
            uint32_t dest;
            for (;;) {
                dest = src - (uint32_t)(pos + 5u);
                if (mask == 0u) break;
                uint32_t idx = kMaskToBitNumber[mask];
                uint8_t b = (uint8_t)(dest >> (24u - idx * 8u));
                if (!TEST_86_MS_BYTE(b)) break;
                src = dest ^ ((1u << (32u - idx * 8u)) - 1u);
            }
            data[pos + 1u] = (uint8_t)dest;
            data[pos + 2u] = (uint8_t)(dest >> 8);
            data[pos + 3u] = (uint8_t)(dest >> 16);
            data[pos + 4u] = (uint8_t)(~(((dest >> 24) & 1u) - 1u));
            pos += 5u;
        } else {
            mask = ((mask << 1) | 1u) & 7u;
            pos++;
        }
    }
}

static int lzma_decode(const uint8_t *stream, size_t streamSize,
                       const TrLzmaHeader *header, uint8_t *outBuf,
                       void *probsBuf, int strict) {
    TrLzmaHeader hdr = *header;
    if (!outBuf || !probsBuf) return 0;
    if (streamSize < 5u || stream[0] != 0u) return 0;

    RangeDecoder rc;
    rc.in = stream;
    rc.pos = 5u;
    rc.end = streamSize;
    rc.range = 0xFFFFFFFFu;
    rc.code = ((uint32_t)stream[1] << 24)
            | ((uint32_t)stream[2] << 16)
            | ((uint32_t)stream[3] << 8)
            | (uint32_t)stream[4];
    rc.err = 0;

    uint16_t *probs = (uint16_t *)probsBuf;
    size_t numProbs = hdr.probsBytes / sizeof(uint16_t);
    for (size_t i = 0; i < numProbs; ++i) {
        probs[i] = (uint16_t)(RC_BIT_MODEL_TOTAL >> 1);
    }

    uint32_t state = 0u;
    uint32_t rep0 = 0u, rep1 = 0u, rep2 = 0u, rep3 = 0u;
    uint32_t posMask = (1u << hdr.pb) - 1u;
    uint32_t lpMask = (1u << hdr.lp) - 1u;
    size_t targetSize = (size_t)hdr.uncompressedSize;
    size_t outPos = 0u;

    int ended = 0;
    while (outPos < targetSize || strict) {
        if (rc.err) return 0;
        uint32_t posState = (uint32_t)outPos & posMask;

        if (rc_bit(&rc, &probs[LZMA_PROB_IS_MATCH + (state << 4) + posState]) == 0u) {
            uint8_t prevByte = (outPos > 0u) ? outBuf[outPos - 1u] : 0u;
            uint32_t litIdx = (((uint32_t)outPos & lpMask) << hdr.lc) + ((uint32_t)prevByte >> (8u - hdr.lc));
            uint16_t *litProbs = &probs[LZMA_PROB_LITERAL + (size_t)litIdx * 768u];
            uint32_t sym = 1u;

            if (state >= 7u) {
                size_t matchDist = (size_t)rep0 + 1u;
                if (matchDist > outPos) return 0;
                uint32_t matchByte = outBuf[outPos - matchDist];
                do {
                    uint32_t matchBit = (matchByte >> 7) & 1u;
                    matchByte <<= 1;
                    uint32_t bit = rc_bit(&rc, &litProbs[((1u + matchBit) << 8) + sym]);
                    sym = (sym << 1) | bit;
                    if (matchBit != bit) break;
                } while (sym < 0x100u);
            }
            while (sym < 0x100u) {
                sym = (sym << 1) | rc_bit(&rc, &litProbs[sym]);
            }
            if (rc.err) return 0;
            if (outPos == targetSize) return 0;
            outBuf[outPos++] = (uint8_t)sym;

            if (state < 4u) state = 0u;
            else if (state < 10u) state -= 3u;
            else state -= 6u;
        } else {
            uint32_t len;
            if (rc_bit(&rc, &probs[LZMA_PROB_IS_REP + state]) == 0u) {
                rep3 = rep2;
                rep2 = rep1;
                rep1 = rep0;
                len = decode_len(&rc, &probs[LZMA_PROB_LEN_CODER], posState) + 2u;
                state = (state < 7u) ? 7u : 10u;

                uint32_t lenToPos = (len - 2u < LZMA_NUM_LEN_TO_POS_STATES) ? (len - 2u) : (LZMA_NUM_LEN_TO_POS_STATES - 1u);
                uint32_t posSlot = rc_bit_tree(&rc, &probs[LZMA_PROB_POS_SLOT + lenToPos * LZMA_NUM_POS_SLOTS], 6u);
                if (posSlot < LZMA_START_POS_MODEL) {
                    rep0 = posSlot;
                } else {
                    uint32_t numDirectBits = (posSlot >> 1) - 1u;
                    rep0 = (2u | (posSlot & 1u)) << numDirectBits;
                    if (posSlot < LZMA_END_POS_MODEL) {
                        rep0 += rc_bit_tree_rev(&rc, &probs[LZMA_PROB_SPEC_POS + rep0 - posSlot], numDirectBits);
                    } else {
                        rep0 += rc_direct_bits(&rc, numDirectBits - LZMA_NUM_ALIGN_BITS) << LZMA_NUM_ALIGN_BITS;
                        rep0 += rc_bit_tree_rev(&rc, &probs[LZMA_PROB_ALIGN], LZMA_NUM_ALIGN_BITS);
                        if (rep0 == 0xFFFFFFFFu) {
                            ended = 1;
                            break; /* End-of-stream marker */
                        }
                    }
                }
            } else {
                if (outPos == 0u) return 0;
                if (rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G0 + state]) == 0u) {
                    if (rc_bit(&rc, &probs[LZMA_PROB_IS_REP0_LONG + (state << 4) + posState]) == 0u) {
                        if (rc.err) return 0;
                        size_t realDist = (size_t)rep0 + 1u;
                        if (realDist > outPos || realDist > (size_t)hdr.dictSize) return 0;
                        if (outPos == targetSize) return 0;
                        outBuf[outPos] = outBuf[outPos - realDist];
                        outPos++;
                        state = (state < 7u) ? 9u : 11u;
                        continue;
                    }
                } else {
                    uint32_t dist;
                    if (rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G1 + state]) == 0u) {
                        dist = rep1;
                    } else {
                        if (rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G2 + state]) == 0u) {
                            dist = rep2;
                        } else {
                            dist = rep3;
                            rep3 = rep2;
                        }
                        rep2 = rep1;
                    }
                    rep1 = rep0;
                    rep0 = dist;
                }
                len = decode_len(&rc, &probs[LZMA_PROB_REP_LEN_CODER], posState) + 2u;
                state = (state < 7u) ? 8u : 11u;
            }

            if (rc.err) return 0;
            size_t realDist = (size_t)rep0 + 1u;
            if (realDist > outPos || realDist > (size_t)hdr.dictSize) return 0;
            if ((size_t)len > targetSize - outPos) return 0;
            for (uint32_t i = 0; i < len; ++i) {
                outBuf[outPos] = outBuf[outPos - realDist];
                outPos++;
            }
        }
    }

    if (rc.err || outPos != targetSize) return 0;
    if (strict && (!ended || rc.pos != rc.end || rc.code != 0)) return 0;
    return 1;
}

static void write_u32_le(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

/* BCJ2 stream model and big endian addresses: 7-Zip, Igor Pavlov, public domain. */
static int bcj2_decode(uint8_t *out, size_t size, const uint8_t *streams[4],
                       const size_t sizes[4]) {
    uint16_t probs[258];
    size_t pos[3] = {0, 0, 0}, written = 0;
    uint8_t prev = 0;
    RangeDecoder rc;
    if (sizes[3] < 5 || streams[3][0] != 0) return 0;
    rc.in = streams[3]; rc.pos = 5; rc.end = sizes[3];
    rc.range = 0xffffffffu; rc.err = 0;
    rc.code = ((uint32_t)rc.in[1] << 24) | ((uint32_t)rc.in[2] << 16) |
              ((uint32_t)rc.in[3] << 8) | rc.in[4];
    if (rc.code == 0xffffffffu) return 0;
    for (unsigned i = 0; i < 258; ++i) probs[i] = 1024;
    while (pos[0] < sizes[0]) {
        if (written == size) return 0;
        uint8_t b = streams[0][pos[0]++];
        out[written++] = b;
        int marker = b == 0xe8 || b == 0xe9 || (prev == 0x0f && (b & 0xf0) == 0x80);
        unsigned model = b == 0xe8 ? 2u + prev : (b == 0xe9 ? 1u : 0u);
        prev = b;
        if (marker && rc_bit(&rc, &probs[model])) {
            unsigned st = b == 0xe8 ? 1u : 2u;
            if (sizes[st] - pos[st] < 4u || size - written < 4u) return 0;
            const uint8_t *p = streams[st] + pos[st];
            uint32_t v = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                         ((uint32_t)p[2] << 8) | p[3];
            v -= (uint32_t)(written + 4u);
            write_u32_le(out + written, v);
            written += 4u; pos[st] += 4u; prev = (uint8_t)(v >> 24);
        }
        if (rc.err) return 0;
    }
    return written == size && pos[1] == sizes[1] && pos[2] == sizes[2] &&
           rc.pos == rc.end && rc.code == 0;
}

int TrLzmaBcjDecode(const uint8_t *src, size_t srcSize,
                    uint8_t *outBuf, size_t outSize,
                    void *probsBuf, size_t probsBytes) {
    TrLzmaHeader hdr;
    if (!TrLzmaParseHeader(src, srcSize, &hdr) || !outBuf || !probsBuf ||
        ((uintptr_t)probsBuf & 1u) || outSize < hdr.uncompressedSize ||
        probsBytes < hdr.probsBytes) return 0;
    if (src[3] == '1') {
        if (!lzma_decode(src + 17u, srcSize - 17u, &hdr, outBuf, probsBuf, 0)) return 0;
        TrBcjX86Decode(outBuf, (size_t)hdr.uncompressedSize);
        return 1;
    }
    uint32_t count = read_u32_le(src + 49u);
    size_t offset = 53u + (size_t)count * 8u;
    uint8_t *scratch = (uint8_t *)probsBuf + hdr.probsBytes - (size_t)hdr.uncompressedSize;
    const uint8_t *streams[4];
    size_t sizes[4];
    TrLzmaHeader part = hdr;
    part.probsBytes -= (size_t)hdr.uncompressedSize;
    for (unsigned i = 0; i < 4; ++i) {
        size_t packed = read_u32_le(src + 29u + i * 4u);
        if (i < 3) {
            sizes[i] = read_u32_le(src + 17u + i * 4u);
            part.uncompressedSize = sizes[i];
            if (!lzma_decode(src + offset, packed, &part, scratch, probsBuf, 1)) return 0;
            streams[i] = scratch;
            scratch += sizes[i];
        } else {
            sizes[i] = packed;
            streams[i] = src + offset;
        }
        offset += packed;
    }
    if (!bcj2_decode(outBuf, (size_t)hdr.uncompressedSize, streams, sizes)) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *p = outBuf + read_u32_le(src + 53u + i * 8u);
        uint32_t n = read_u32_le(src + 57u + i * 8u), begin = 0, unwind = 0;
        for (uint32_t j = 0; j < n; ++j, p += 12) {
            begin += read_u32_le(p);
            uint32_t end = begin + read_u32_le(p + 4);
            unwind += read_u32_le(p + 8);
            write_u32_le(p, begin); write_u32_le(p + 4, end); write_u32_le(p + 8, unwind);
        }
    }
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < (size_t)hdr.uncompressedSize; ++i) {
        crc ^= outBuf[i];
        for (unsigned j = 0; j < 8; ++j) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return (crc ^ 0xffffffffu) == read_u32_le(src + 45u);
}
