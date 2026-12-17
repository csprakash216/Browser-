/* example.c - how to use wk_config.h
 *
 * Debug:   gcc -std=c11 -Wall -Wextra example.c -o example
 * Release: gcc -std=c11 -Wall -Wextra -DNDEBUG example.c -o example
 * Feature: gcc -std=c11 -DENABLE_DIAL=1 example.c -o example
 */
#include "wk_config.h"
#include <string.h>
#include <stddef.h>

#define MDS_SHARED_MAGIC 0x4D445331u /* "MDS1" */

typedef struct {
    uint32_t magic;      /* must be first */
    uint32_t version;
    uint32_t dataOffset; /* store OFFSETS in shared memory, not raw pointers */
    uint32_t dataSize;
} MdsSharedHeader;

STATIC_ASSERT(sizeof(MdsSharedHeader) == 16, "shared ABI size changed");
STATIC_ASSERT(offsetof(MdsSharedHeader, magic) == 0, "magic must be first");

static void handleKey(int keyCode)
{
    switch (keyCode) {
    case 0x01: WK_LOG(Input, "OK key"); break;
    case 0x02: WK_LOG(Input, "BACK key"); break;
    default:   ASSERT_NOT_REACHED(); break;
    }
}

int main(void)
{
    static uint8_t region[4096] __attribute__((aligned(16)));
    MdsSharedHeader* hdr = (MdsSharedHeader*)region;

    memset(region, 0, sizeof(region));
    hdr->magic = MDS_SHARED_MAGIC;
    hdr->version = 1;
    hdr->dataOffset = sizeof(MdsSharedHeader);
    hdr->dataSize = 128;

#if ENABLE(SHARED_MEMORY_IPC)
    RELEASE_ASSERT_SHARED_STRUCT(hdr, MdsSharedHeader, MDS_SHARED_MAGIC,
                                 region, sizeof(region));
#endif

    /* Debug-only check */
    ASSERT_WITH_MESSAGE(hdr->version == 1, "unexpected header version");

    /* Always-on bounds check (security relevant) */
    RELEASE_ASSERT((uint64_t)hdr->dataOffset + hdr->dataSize <= sizeof(region));

#if ENABLE(HBBTV)
    WK_LOG(HbbTV, "HbbTV enabled, OIPF=%d", ENABLE(OIPF));
#endif

#if ENABLE(DIAL)
    WK_LOG(DIAL, "DIAL server enabled");
#endif

#if USE(GSTREAMER)
    WK_LOG(Media, "Using GStreamer backend");
#endif

    handleKey(0x01);
    printf("All checks passed\n");
    return 0;
}
