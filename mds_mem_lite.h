/*
 * File   : mds_mem_lite.h
 * Purpose: Public API of the MDS partition allocator (mds_mem_lite.c).
 *          Small blocks (<= 1024 B) from sharded size classes, big blocks from TLSF arenas,
 *          validated free, health check (OK / KO with reason), statistics report.
 *
 * Build flags (use the same MDS_LITE_DEBUG value for the library and the callers):
 *    -DMDS_LITE_DEBUG=1  : caller file:line in every block and message, overrun guard,
 *                          fill patterns, leak list in the report.
 *    (default 0)         : production, no file names in the binary.
 *
 * Caller rules: use the MDS_LITE_* macros; free on the partition that allocated;
 *               never call from a signal handler; stop all users before Destroy.
 */
#ifndef MDS_MEM_LITE_H
#define MDS_MEM_LITE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MDS_LITE_DEBUG
# define MDS_LITE_DEBUG 0
#endif

#if defined(__GNUC__)
# define MDS_LITE_API     __attribute__((visibility("default")))   /* exported  */
# define MDS_LITE_PRIVATE __attribute__((visibility("hidden")))    /* internal  */
#else
# define MDS_LITE_API
# define MDS_LITE_PRIVATE
#endif

typedef enum
{
   MDS_LITE_OK = 0,
   MDS_LITE_ERR_ARGUMENT,        /* NULL / bad size / bad config      */
   MDS_LITE_ERR_MAP,             /* mmap / mprotect failed             */
   MDS_LITE_ERR_EXHAUSTED,       /* partition full                     */
   MDS_LITE_ERR_INVALID_POINTER, /* not a block of this partition      */
   MDS_LITE_ERR_DOUBLE_FREE,     /* block already free                 */
   MDS_LITE_ERR_CORRUPTED        /* header / neighbour / guard damaged */
} MDS_LITE_RESULT;

#define MDS_LITE_CLASS_COUNT 12U

typedef struct
{
   unsigned long long ui64AllocCount;      /* successful allocations              */
   unsigned long long ui64FreeCount;       /* successful frees                     */
   unsigned long long ui64LiveCount;       /* alloc - free                         */
   unsigned long long ui64FailCount;       /* allocations that returned NULL       */
   unsigned long long ui64InvalidFreeCount;
   unsigned long long ui64DoubleFreeCount;
   unsigned long long ui64CorruptCount;
   unsigned long long ui64HeapBytes;
   unsigned long long ui64BigUsedBytes;    /* big-block area in use (incl. borrowed chunks) */
   unsigned long long ui64BigPeakBytes;
   unsigned long long ui64FreeBytes;       /* in free big blocks                   */
   unsigned long long ui64FreeBlockCount;
   unsigned long long ui64LargestFreeBlock;
   unsigned long long ui64ChunkCount;      /* 64 KiB chunks given to small classes */
   unsigned long long ui64SmallZoneBytes;  /* reserved small area                  */
   unsigned long long ui64SmallZoneUsed;   /* chunks taken from it                 */
   uint32_t ui32HeapUsePercent;
   uint32_t ui32FragmentationPercent;      /* 100 - sum(largest free per arena) * 100 / free */
   unsigned long long aui64ClassLive[MDS_LITE_CLASS_COUNT];  /* live small blocks per class */
} MDS_LITE_STATS;

/* Partition control block: opaque storage owned by the caller (static or global, no malloc).
   The library checks at compile time that its internal state fits in it. */
#ifndef MDS_LITE_PARTITION_BYTES
# define MDS_LITE_PARTITION_BYTES 40960U
#endif
typedef struct MDS_LITE_PARTITION
{
   unsigned char aucOpaque[MDS_LITE_PARTITION_BYTES];
} __attribute__((aligned(64))) MDS_LITE_PARTITION;

/* Caller macros: debug builds pass file:line, production passes nothing. */
#if MDS_LITE_DEBUG
# define MDS_LITE_WHERE , __FILE__, __LINE__
#else
# define MDS_LITE_WHERE , NULL, 0
#endif
#define MDS_LITE_ALLOC(pPart, szSize)          eINTR_MDS_LITE_Alloc((pPart), (szSize) MDS_LITE_WHERE)
#define MDS_LITE_REALLOC(pPart, pOld, szSize)  eINTR_MDS_LITE_Realloc((pPart), (pOld), (szSize) MDS_LITE_WHERE)
#define MDS_LITE_FREE(pPart, pMem)             eINTR_MDS_LITE_Free((pPart), (pMem) MDS_LITE_WHERE)
#define MDS_LITE_FREE_AND_NULL(pPart, pVar)    do { (void)MDS_LITE_FREE((pPart), (pVar)); (pVar) = NULL; } while (0)

/* szHeapBytes : heap size (e.g. 60u<<20).
   ui32SmallPct: part of the heap reserved for small blocks (0 = default 25 %); small blocks
                 live there in 64 KiB chunks and never fragment the big-block area.
   pStatic     : NULL = mmap, else 16-byte aligned buffer of szHeapBytes.
   i32Prefault : 1 = touch every page now (RAM committed at start-up, no later OOM kill). */
MDS_LITE_API int   eINTR_MDS_LITE_Create(MDS_LITE_PARTITION *pPart, const char *pName, size_t szHeapBytes,
                                         uint32_t ui32SmallPct, void *pStatic, int i32Prefault);
MDS_LITE_API int   eINTR_MDS_LITE_Destroy(MDS_LITE_PARTITION *pPart);
MDS_LITE_API void *eINTR_MDS_LITE_Alloc(MDS_LITE_PARTITION *pPart, size_t szSize,
                                        const char *pFile, int i32Line);
MDS_LITE_API void *eINTR_MDS_LITE_Realloc(MDS_LITE_PARTITION *pPart, void *pOld, size_t szSize,
                                          const char *pFile, int i32Line);
MDS_LITE_API int   eINTR_MDS_LITE_Free(MDS_LITE_PARTITION *pPart, void *pMem,
                                       const char *pFile, int i32Line);
MDS_LITE_API int   eINTR_MDS_LITE_GetStats(MDS_LITE_PARTITION *pPart, MDS_LITE_STATS *pStats);
MDS_LITE_API int   eINTR_MDS_LITE_Check(MDS_LITE_PARTITION *pPart, char *pReason, size_t szReason);
MDS_LITE_API int   eINTR_MDS_LITE_PrintReport(MDS_LITE_PARTITION *pPart, FILE *pOut);
MDS_LITE_API const char *eINTR_MDS_LITE_ResultName(int i32Result);

#ifdef __cplusplus
}
#endif

#endif /* MDS_MEM_LITE_H */
