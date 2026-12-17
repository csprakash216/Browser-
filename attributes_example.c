/* attributes_example.c - function attributes + unused macros from wk_config.h
 *
 * gcc   -std=c11 -Wall -Wextra -Wunused attributes_example.c -o attr
 * clang -std=c11 -Wall -Wextra -Wunused attributes_example.c -o attr
 */
#include "wk_config.h"
#include <string.h>

/* ---- Attributes on declarations ---- */

/* Caller must check the return value */
WK_EXPORT WARN_UNUSED_RETURN int mds_open(const char* name) NONNULL_ARGS(1);

/* Result depends only on arguments -> compiler may cache it */
CONST_FUNCTION static int align_up(int v, int a) { return (v + a - 1) & ~(a - 1); }

/* Reads memory but no side effects */
PURE_FUNCTION static size_t safe_len(const char* s) { return s ? strlen(s) : 0; }

/* Error path: moved out of the hot code */
COLD_FUNCTION NEVER_INLINE static void report_error(const char* msg)
{
    WK_LOG_ERROR("%s", msg);
}

/* printf-style format checking */
WK_PRINTF(2, 3) static void log_channel(const char* ch, const char* fmt, ...)
{
    UNUSED_PARAMS(ch, fmt);
}

/* Old API: callers get a warning */
DEPRECATED_MSG("use mds_open() instead") UNUSED_FUNCTION static int mds_open_legacy(void) { return -1; }

/* Weak default: a board-specific .c can override it with a strong symbol */
WEAK_SYMBOL int board_get_tuner_count(void) { return 1; }

/* Helper kept for debugging, no warning if never called */
UNUSED_FUNCTION static void dump_header(void) { }

/* Runs before main() */
CONSTRUCTOR_FUNCTION static void wk_init(void) { WK_LOG(Init, "module init"); }

/* ---- Attributes on types / variables ---- */

typedef struct PACKED {
    uint8_t  type;
    uint32_t length;   /* no padding: wire / shared-memory format */
} WireHeader;
STATIC_ASSERT(sizeof(WireHeader) == 5, "packed size");

static uint8_t g_dmaBuffer[256] ALIGNED(64);

/* Kept in binary even if unreferenced (e.g. version string for `strings`) */
USED_SYMBOL static const char g_buildTag[] = "mds-1.0";

/* ---- Unused parameters / variables ---- */

/* 1. Callback signature fixed by an API, but some params unused */
static int on_event(void* ctx, int eventId, const void* data, size_t len)
{
    UNUSED_PARAMS(ctx, data, len);
    return eventId;
}

/* 2. Attribute form directly on the parameter */
static int on_key(UNUSED_ATTR void* ctx, int key) { return key; }

/* 3. Variable used only in debug (ASSERT compiled out in release) */
static void write_block(const uint8_t* buf, size_t len)
{
    size_t written = len;          /* imagine: written = hw_write(buf, len) */
    UNUSED_PARAM(buf);
    ASSERT_UNUSED(written, written == len);
}

/* 4. Param used only when a feature is enabled */
static void start_app(const char* url)
{
#if ENABLE(DIAL)
    WK_LOG(DIAL, "launch %s", url);
#endif
    UNUSED_IF_DISABLED(DIAL, url);
}

/* 5. Silence one warning for a block of legacy code */
IGNORE_WARNINGS_BEGIN("unused-parameter")
static int legacy_cb(int a, int b) { return a; }
IGNORE_WARNINGS_END

int mds_open(const char* name) { return (int)safe_len(name); }

int main(void)
{
    int fd = mds_open("mds0");
    if (fd < 0)
        report_error("open failed");

    switch (fd) {
    case 4:
        WK_LOG(Main, "len 4");
        FALLTHROUGH;
    case 5:
        WK_LOG(Main, "len 4 or 5");
        break;
    default:
        break;
    }

    UNUSED_RESULT(mds_open("ignored"));   /* intentionally ignore result */

    log_channel("Main", "aligned=%d", align_up(13, 8));
    write_block(g_dmaBuffer, sizeof(g_dmaBuffer));
    start_app("http://example/app");
    (void)on_event(NULL, 1, NULL, 0);
    (void)on_key(NULL, 2);
    (void)legacy_cb(1, 2);
    (void)board_get_tuner_count();
    (void)g_buildTag;

    printf("tuner=%d ok\n", board_get_tuner_count());
    return 0;
}
