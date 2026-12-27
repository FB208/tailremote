#ifndef TAILREMOTE_LZMA_BCJ_H
#define TAILREMOTE_LZMA_BCJ_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TailRemote embedded payload container ("TRL1"):
 *   [0..3]   Magic "TRL1"
 *   [4]      LZMA1 properties byte (lc + lp * 9 + pb * 45)
 *   [5..8]   dictSize (uint32 LE)
 *   [9..16]  uncompressedSize (uint64 LE)
 *   [17..]   Raw LZMA1 stream (encoded with x86 BCJ pre-filter + LZMA1)
 */
/*
 * TRL2: common 17-byte prefix, then LE uint32 fields:
 * raw sizes main/call/jump (17), packed sizes main/call/jump/range (29),
 * restored CRC32 (45), pdata record count (49), offset/entry-count pairs (53).
 * Three raw LZMA1 streams follow, then the standard BCJ2 selector stream.
 * Pdata records describe nonoverlapping 12-byte entries in the decoded tar.
 */
#define TR_LZMA_HEADER_SIZE 17u
#define TR_LZMA_MAX_UNCOMPRESSED_SIZE (128u * 1024u * 1024u)

typedef struct TrLzmaHeader {
    uint8_t lc;
    uint8_t lp;
    uint8_t pb;
    uint32_t dictSize;
    uint64_t uncompressedSize;
    size_t probsBytes; /* Total aligned workspace, including TRL2 stream buffers. */
} TrLzmaHeader;

/* Parse and validate the TRL1 or TRL2 header. Returns 1 on success, 0 on error. */
int TrLzmaParseHeader(const uint8_t *src, size_t srcSize, TrLzmaHeader *hdr);

/* Apply inverse x86/x64 BCJ (E8/E9 CALL/JMP) filter in place. */
void TrBcjX86Decode(uint8_t *data, size_t size);

/*
 * Decode a TRL1 or TRL2 payload into caller-supplied outBuf.
 * - outSize must be >= hdr.uncompressedSize.
 * - probsBuf must be 2-byte aligned and probsBytes >= hdr.probsBytes.
 *   Workspace holds probability models and TRL2 decoded stream buffers.
 * Returns 1 on success (exact hdr.uncompressedSize bytes written), 0 on error.
 */
int TrLzmaBcjDecode(const uint8_t *src, size_t srcSize,
                    uint8_t *outBuf, size_t outSize,
                    void *probsBuf, size_t probsBytes);

#ifdef __cplusplus
}
#endif

#endif
