/*
 * wk_config.h
 *
 * WebKit (WTF) style feature macros + assertions for C / C++ code.
 * Modeled on WTF/wtf/Platform.h and WTF/wtf/Assertions.h, trimmed for
 * embedded middleware (STB / HbbTV ports) that shares code with WebKit.
 *
 * Usage:
 *   #if ENABLE(HBBTV)  ... #endif
 *   #if USE(GSTREAMER) ... #endif
 *   ASSERT(ptr);
 *   RELEASE_ASSERT(size <= MAX);
 *
 * Build flags:
 *   -DNDEBUG            -> ASSERT() compiled out (release)
 *   -DASSERT_ENABLED=1  -> force ASSERT() on even in release
 *   -DENABLE_HBBTV=1    -> turn a feature on from the build system
 */

#ifndef WK_CONFIG_H
#define WK_CONFIG_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* 1. Feature-test macros (WebKit style)                               */
/* ------------------------------------------------------------------ */
/*
 * WebKit original:
 *   #define ENABLE(F) (defined ENABLE_##F && ENABLE_##F)
 * "defined" inside a macro is undefined behaviour in C and clang warns
 * (-Wexpansion-to-defined). Undefined names already evaluate to 0 in #if,
 * so this simpler form behaves the same and is portable.
 */
#define PLATFORM(F) (WK_PLATFORM_##F)
#define OS(F)       (WK_OS_##F)
#define CPU(F)      (WK_CPU_##F)
#define COMPILER(F) (WK_COMPILER_##F)
#define HAVE(F)     (HAVE_##F)
#define USE(F)      (USE_##F)
#define ENABLE(F)   (ENABLE_##F)

/* ---- Compiler ---- */
#if defined(__clang__)
#define WK_COMPILER_CLANG 1
#elif defined(__GNUC__)
#define WK_COMPILER_GCC 1
#endif

/* ---- OS ---- */
#if defined(__linux__)
#define WK_OS_LINUX 1
#endif
#if defined(_WIN32)
#define WK_OS_WINDOWS 1
#endif

/* ---- CPU ---- */
#if defined(__aarch64__)
#define WK_CPU_ARM64 1
#elif defined(__arm__)
#define WK_CPU_ARM 1
#elif defined(__mips__)
#define WK_CPU_MIPS 1
#elif defined(__x86_64__)
#define WK_CPU_X86_64 1
#endif

/* ---- Platform (your port) ---- */
#ifndef WK_PLATFORM_STB
#define WK_PLATFORM_STB 1
#endif

/* ---- Libraries / backends ---- */
#ifndef USE_GSTREAMER
#define USE_GSTREAMER 1
#endif
#ifndef USE_CURL
#define USE_CURL 1
#endif

/* ---- Features (default values; override with -DENABLE_X=0/1) ---- */
#ifndef ENABLE_HBBTV
#define ENABLE_HBBTV 1
#endif
#ifndef ENABLE_OIPF
#define ENABLE_OIPF 1
#endif
#ifndef ENABLE_DIAL
#define ENABLE_DIAL 0
#endif
#ifndef ENABLE_VIDEO
#define ENABLE_VIDEO 1
#endif
#ifndef ENABLE_MEDIA_SOURCE
#define ENABLE_MEDIA_SOURCE 1
#endif
#ifndef ENABLE_ENCRYPTED_MEDIA
#define ENABLE_ENCRYPTED_MEDIA 0
#endif
#ifndef ENABLE_SHARED_MEMORY_IPC
#define ENABLE_SHARED_MEMORY_IPC 1
#endif

/* Feature dependency checks: fail the build, not the device */
#if ENABLE(OIPF) && !ENABLE(HBBTV)
#error "ENABLE_OIPF requires ENABLE_HBBTV"
#endif
#if ENABLE(MEDIA_SOURCE) && !ENABLE(VIDEO)
#error "ENABLE_MEDIA_SOURCE requires ENABLE_VIDEO"
#endif

/* ------------------------------------------------------------------ */
/* 2. Compiler helpers                                                 */
/* ------------------------------------------------------------------ */
#if COMPILER(GCC) || COMPILER(CLANG)
#define LIKELY(x)          __builtin_expect(!!(x), 1)
#define UNLIKELY(x)        __builtin_expect(!!(x), 0)
#define NO_RETURN          __attribute__((__noreturn__))
#define ALWAYS_INLINE      inline __attribute__((__always_inline__))
#define NEVER_INLINE       __attribute__((__noinline__))
#define WK_PRINTF(f, a)    __attribute__((__format__(printf, f, a)))
#else
#define LIKELY(x)          (x)
#define UNLIKELY(x)        (x)
#define NO_RETURN
#define ALWAYS_INLINE      inline
#define NEVER_INLINE
#define WK_PRINTF(f, a)
#endif

#define UNUSED_PARAM(x)    ((void)(x))
#define UNUSED_VARIABLE(x) ((void)(x))
#define WK_ARRAY_SIZE(a)   (sizeof(a) / sizeof((a)[0]))

/* ------------------------------------------------------------------ */
/* 3. Compile-time assertions                                          */
/* ------------------------------------------------------------------ */
#if defined(__cplusplus)
#define STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
/* C89/C99 fallback: negative array size on failure */
#define WK_CAT_(a, b) a##b
#define WK_CAT(a, b)  WK_CAT_(a, b)
#define STATIC_ASSERT(cond, msg) \
    typedef char WK_CAT(static_assert_line_, __LINE__)[(cond) ? 1 : -1]
#endif

/* ------------------------------------------------------------------ */
/* 4. Runtime assertions (WTF/Assertions.h style)                      */
/* ------------------------------------------------------------------ */
#ifndef ASSERT_ENABLED
#ifdef NDEBUG
#define ASSERT_ENABLED 0
#else
#define ASSERT_ENABLED 1
#endif
#endif

#ifndef LOG_DISABLED
#define LOG_DISABLED (!ASSERT_ENABLED)
#endif

/* CRASH(): deterministic crash so the core dump points at the caller */
#if COMPILER(GCC) || COMPILER(CLANG)
#define CRASH() do { fflush(stderr); __builtin_trap(); } while (0)
#else
#define CRASH() do { fflush(stderr); abort(); } while (0)
#endif

static inline void WKReportAssertionFailure(const char* file, int line,
                                            const char* func,
                                            const char* expr)
{
    fprintf(stderr, "ASSERTION FAILED: %s\n%s(%d) : %s\n",
            expr, file, line, func);
}

static inline void WKReportAssertionFailureWithMessage(const char* file,
                                                       int line,
                                                       const char* func,
                                                       const char* expr,
                                                       const char* msg)
{
    fprintf(stderr, "ASSERTION FAILED: %s\n%s(%d) : %s\nMessage: %s\n",
            expr, file, line, func, msg);
}

#if ASSERT_ENABLED

#define ASSERT(assertion) do {                                              \
        if (UNLIKELY(!(assertion))) {                                       \
            WKReportAssertionFailure(__FILE__, __LINE__, __func__,          \
                                     #assertion);                           \
            CRASH();                                                        \
        }                                                                   \
    } while (0)

#define ASSERT_WITH_MESSAGE(assertion, msg) do {                            \
        if (UNLIKELY(!(assertion))) {                                       \
            WKReportAssertionFailureWithMessage(__FILE__, __LINE__,         \
                                                __func__, #assertion, msg); \
            CRASH();                                                        \
        }                                                                   \
    } while (0)

#define ASSERT_NOT_REACHED() do {                                           \
        WKReportAssertionFailure(__FILE__, __LINE__, __func__,              \
                                 "ASSERT_NOT_REACHED");                     \
        CRASH();                                                            \
    } while (0)

#define ASSERT_UNUSED(var, assertion) ASSERT(assertion)

/* Debug-only code block: ASSERT_ONLY(int count = 0;) */
#define ASSERT_ONLY(...) __VA_ARGS__

#else /* !ASSERT_ENABLED */

#define ASSERT(assertion)                   ((void)0)
#define ASSERT_WITH_MESSAGE(assertion, msg) ((void)0)
#define ASSERT_NOT_REACHED()                ((void)0)
#define ASSERT_UNUSED(var, assertion)       ((void)(var))
#define ASSERT_ONLY(...)

#endif /* ASSERT_ENABLED */

/* RELEASE_ASSERT: always on, even with NDEBUG. Use for security /
 * memory-safety checks (bounds, shared-memory headers, IPC input). */
#define RELEASE_ASSERT(assertion) do {                                      \
        if (UNLIKELY(!(assertion))) {                                       \
            WKReportAssertionFailure(__FILE__, __LINE__, __func__,          \
                                     #assertion);                           \
            CRASH();                                                        \
        }                                                                   \
    } while (0)

#define RELEASE_ASSERT_WITH_MESSAGE(assertion, msg) do {                    \
        if (UNLIKELY(!(assertion))) {                                       \
            WKReportAssertionFailureWithMessage(__FILE__, __LINE__,         \
                                                __func__, #assertion, msg); \
            CRASH();                                                        \
        }                                                                   \
    } while (0)

#define RELEASE_ASSERT_NOT_REACHED() do {                                   \
        WKReportAssertionFailure(__FILE__, __LINE__, __func__,              \
                                 "RELEASE_ASSERT_NOT_REACHED");             \
        CRASH();                                                            \
    } while (0)

/* ------------------------------------------------------------------ */
/* 5. Logging (compiled out in release)                                */
/* ------------------------------------------------------------------ */
#if LOG_DISABLED
#define WK_LOG(channel, fmt, ...)   ((void)0)
#else
#define WK_LOG(channel, fmt, ...) \
    fprintf(stderr, "[" #channel "] %s:%d: " fmt "\n", \
            __func__, __LINE__, ##__VA_ARGS__)
#endif

/* Always-on error log */
#define WK_LOG_ERROR(fmt, ...) \
    fprintf(stderr, "ERROR %s(%d) %s: " fmt "\n", \
            __FILE__, __LINE__, __func__, ##__VA_ARGS__)

/* ------------------------------------------------------------------ */
/* 6. Shared-memory / cross-process pointer helpers                    */
/*    (middleware <-> WebProcess)                                      */
/* ------------------------------------------------------------------ */
#if ENABLE(SHARED_MEMORY_IPC)

#define WK_IS_ALIGNED(p, a) ((((uintptr_t)(p)) & ((uintptr_t)(a) - 1u)) == 0u)

/* Check a pointer lies fully inside a mapped region before using it */
#define WK_PTR_IN_REGION(p, sz, base, region_sz)                          \
    ((uintptr_t)(p) >= (uintptr_t)(base) &&                                \
     (uintptr_t)(sz) <= (uintptr_t)(region_sz) &&                          \
     ((uintptr_t)(p) - (uintptr_t)(base)) <= ((uintptr_t)(region_sz) - (uintptr_t)(sz)))

/* Validate a shared struct that starts with a uint32_t magic field */
#define RELEASE_ASSERT_SHARED_STRUCT(p, type, magic_val, base, region_sz) \
    do {                                                                   \
        RELEASE_ASSERT((p) != NULL);                                       \
        RELEASE_ASSERT(WK_IS_ALIGNED((p), _Alignof(type)));                \
        RELEASE_ASSERT(WK_PTR_IN_REGION((p), sizeof(type),                 \
                                        (base), (region_sz)));             \
        RELEASE_ASSERT(((const type*)(p))->magic == (magic_val));          \
    } while (0)

#endif /* ENABLE(SHARED_MEMORY_IPC) */

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* WK_CONFIG_H */
