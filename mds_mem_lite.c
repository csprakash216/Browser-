/*
 * File   : mds_mem_lite.c
 * Purpose: Minimal MDS partition allocator + debug + statistics report, ONE file.
 *          Reference design: eINTR MDS Memory v4.
 *
 *  - One partition = one fixed heap: mmap region (guard page each side) or a static buffer.
 *  - Small blocks (<= 1024 B): 12 size classes x 16 shards. Each shard = mutex + free list +
 *    its own counters. A thread always uses "its" shard, so 20 threads rarely wait.
 *    Empty shard -> steal a whole list from another shard (trylock) -> else carve 64 KiB.
 *  - Big blocks (> 1024 B): TLSF (two-level segregated fit), O(1), boundary tags,
 *    immediate merge of free neighbours. One mutex.
 *  - Free validates range, alignment, header magic (XOR own address) before any change:
 *    INVALID_POINTER / DOUBLE_FREE / CORRUPTED are counted and logged, heap untouched.
 *  - No malloc/free, no goto, never two locks held at once (deadlock-free by design).
 *
 *  Debug build (-DMDS_LITE_DEBUG=1):
 *    every block records caller file:line + requested size; 4-byte guard 0xFDFDFDFD after the
 *    data (overrun -> CORRUPTED with the owner's file:line); new memory filled 0xCD, freed 0xDD;
 *    report lists live blocks (leaks) with file:line.
 *  Production (default): none of that, 16-byte header, no file names in the binary.
 *
 *  Build library : gcc -std=c99 -O2 -pthread -fvisibility=hidden -c mds_mem_lite.c
 *  Self test     : gcc -std=c99 -O2 -pthread -DMDS_LITE_SELFTEST mds_mem_lite.c -o lite_test
 *  Debug test    : gcc -std=c99 -O0 -g -pthread -DMDS_LITE_DEBUG=1 -DMDS_LITE_SELFTEST ...
 *
 *  Caller rules: use the MDS_LITE_* macros; free on the partition that allocated; never call
 *  from a signal handler; stop all users before eINTR_MDS_LITE_Destroy().
 */
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

/* ================================ public part (move to a .h if wanted) ======================== */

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

typedef struct MDS_LITE_PARTITION MDS_LITE_PARTITION;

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

/* ================================ configuration =============================================== */

#define LITE_ALIGN        16U
#define LITE_SMALL_MAX    1024U               /* larger requests go to the big heap        */
#define LITE_ARENA_MIN    (4U * 1024U * 1024U) /* arenas are halved until each is >= this   */
#define LITE_CLASSES      MDS_LITE_CLASS_COUNT
#define LITE_SHARDS       16U                 /* power of two                              */
#ifndef LITE_ARENAS
# define LITE_ARENAS      4U                  /* big area split into this many TLSF heaps,
                                                 each with its own lock (power of two, 1..16).
                                                 Largest big block = big area / LITE_ARENAS. */
#endif
#define LITE_CHUNK        (64U * 1024U)       /* small slots are carved in this unit       */
#define LITE_SL_BITS      3U                  /* TLSF: 8 sub-lists per power of two        */
#define LITE_SL_COUNT     (1U << LITE_SL_BITS)
#define LITE_FL_COUNT     32U
#define LITE_REPORT_LEAKS 20U                 /* debug: live blocks listed in the report   */
#define LITE_LOG_FAILS    16U                 /* failed allocations logged, then counted only */
#define LITE_SMALL_PCT    25U                 /* default small zone share of the heap      */

#if MDS_LITE_DEBUG
# define LITE_HDR         48U                 /* + file, line, requested size, generation  */
# define LITE_GUARD       4U
# define LITE_GUARD_BYTE  0xFDU
# define LITE_FILL_NEW    0xCDU
# define LITE_FILL_FREE   0xDDU
#else
# define LITE_HDR         16U
# define LITE_GUARD       0U
#endif
#define LITE_MIN_BIG      (LITE_HDR + 48U)    /* header + free links + footer              */

#define MAGIC_ALLOC       0xA110C8EDU
#define MAGIC_FREE        0xF4EEB10CU
#define MAGIC_END         0xE4D0B10CU

#define KIND_BIG          0xFFU               /* kinds 0..11 = small class index           */
#define KIND_CHUNK        0xFEU               /* big block holding small slots             */
#define KIND_END          0xFDU

#define FLAG_FREE         ((size_t)1U)        /* big block is free                         */
#define FLAG_PREV_FREE    ((size_t)2U)        /* physical previous block is free           */
#define SIZE_MASK         (~(size_t)15U)

/* ================================ internal types ============================================= */

/* Header in front of every payload (small and big): 16 B production, 32 B debug. */
typedef union LITE_HDR_U
{
   struct
   {
      size_t   szSizeFlags;   /* big: block bytes | flags. small: slot bytes          */
      uint32_t ui32Magic;     /* MAGIC_x ^ (uint32_t)address of this header           */
      uint32_t ui32Kind;      /* class index, KIND_BIG, KIND_CHUNK or KIND_END        */
#if MDS_LITE_DEBUG
      const char *pFile;      /* allocation site                                     */
      uint32_t ui32Line;
      uint32_t ui32Request;   /* bytes the caller asked for                          */
      uint32_t ui32Gen;       /* small slots: even = stable owner, odd = changing    */
#endif
   } s;
   unsigned char aucRaw[LITE_HDR];
} LITE_HDR_T;

typedef struct LITE_FREE_LINKS                /* in the payload of a FREE big block */
{
   LITE_HDR_T *pNext;
   LITE_HDR_T *pPrev;
} LITE_FREE_LINKS;

typedef struct LITE_NODE                      /* in the payload of a free small slot */
{
   struct LITE_NODE *pNext;
} LITE_NODE;

typedef struct
{
   pthread_mutex_t stLock;
   LITE_NODE *pHead;
   unsigned long long ui64Alloc;              /* counted under stLock: no shared atomics */
   unsigned long long ui64Free;
} __attribute__((aligned(64))) LITE_SHARD;    /* own cache line: no false sharing        */

/* One TLSF heap with its own lock. A thread starts in its home arena (shard % arenas). */
typedef struct
{
   pthread_mutex_t stLock;
   uint32_t ui32FlBitmap;
   uint32_t aui32SlBitmap[LITE_FL_COUNT];
   LITE_HDR_T *apFree[LITE_FL_COUNT][LITE_SL_COUNT];
   unsigned char *pBase;                      /* arena = [pBase, pBase + szSize), END header last */
   size_t szSize;
   size_t szUsed;
   size_t szPeak;
   unsigned long long ui64Alloc;
   unsigned long long ui64Free;
   unsigned long long ui64Chunks;             /* chunks lent to the small path            */
} __attribute__((aligned(64))) LITE_ARENA;

struct MDS_LITE_PARTITION
{
   char acName[32];
   unsigned char *pHeap;
   size_t szHeap;
   unsigned char *pMapBase;                   /* NULL for a static partition */
   size_t szMap;
   size_t szBig;                              /* big-block area = [pHeap, pHeap + szBig)       */
   unsigned char *pZone;                      /* small zone = [pZone, pZone + szZone)          */
   size_t szZone;
   size_t szZoneUsed;                         /* bump offset, under stZoneLock                */
   pthread_mutex_t stZoneLock;                /* held only while one chunk is carved          */
   unsigned uiArenas;                         /* arenas in use (fewer for small partitions)   */

   LITE_ARENA astArena[LITE_ARENAS];          /* big-block area */

   LITE_SHARD astShard[LITE_CLASSES][LITE_SHARDS];

   /* rare events: relaxed atomics */
   unsigned long long ui64Fail, ui64Invalid, ui64Double, ui64Corrupt;
};

static const uint32_t g_aui32ClassSize[LITE_CLASSES] =
   { 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024 };

static unsigned g_uiNextShard;
static __thread int t_i32Shard = -1;

/* ================================ small helpers ============================================== */

#define ATOMIC_INC(p)  ((void)__atomic_add_fetch((p), 1ULL, __ATOMIC_RELAXED))
#define ATOMIC_GET(p)  __atomic_load_n((p), __ATOMIC_RELAXED)

static inline uint32_t lite_magic(const LITE_HDR_T *pH, uint32_t ui32Base)
{
   return ui32Base ^ (uint32_t)(uintptr_t)pH;
}

static inline size_t lite_size(const LITE_HDR_T *pH)
{
   return pH->s.szSizeFlags & SIZE_MASK;
}

static inline LITE_HDR_T *lite_next_phys(LITE_HDR_T *pH)
{
   return (LITE_HDR_T *)((unsigned char *)pH + lite_size(pH));
}

static inline int lite_shard(void)
{
   if (t_i32Shard < 0)
   {
      t_i32Shard = (int)(__atomic_fetch_add(&g_uiNextShard, 1U, __ATOMIC_RELAXED) & (LITE_SHARDS - 1U));
   }
   return t_i32Shard;
}

static inline int lite_class(size_t szSize)
{
   int i32Class = 0;
   while (g_aui32ClassSize[i32Class] < szSize)
   {
      i32Class++;
   }
   return i32Class;
}

static inline unsigned lite_fls(size_t szValue)
{
   return (unsigned)(sizeof(unsigned long) * 8U - 1U) - (unsigned)__builtin_clzl((unsigned long)szValue);
}

static const char *lite_where(const char *pFile, int i32Line, char *pBuf, size_t szBuf)
{
   if (pFile == NULL)
   {
      snprintf(pBuf, szBuf, "(no location: production build)");
   }
   else
   {
      snprintf(pBuf, szBuf, "%s:%d", pFile, i32Line);
   }
   return pBuf;
}

#if MDS_LITE_DEBUG
/* Debug: stamp owner, guard and fill on a fresh block. */
static void lite_debug_stamp(LITE_HDR_T *pH, size_t szReq, const char *pFile, int i32Line)
{
   unsigned char *pData = (unsigned char *)(pH + 1);
   pH->s.ui32Line = (uint32_t)i32Line;
   pH->s.ui32Request = (uint32_t)szReq;
   memset(pData, LITE_FILL_NEW, szReq);
   memset(pData + szReq, LITE_GUARD_BYTE, LITE_GUARD);
   __atomic_store_n(&pH->s.pFile, pFile, __ATOMIC_RELEASE);   /* checker trusts guard after this */
   if (pH->s.ui32Kind < LITE_CLASSES)
   {
      /* seqlock: odd while free / being stamped, even once the new owner is complete */
      __atomic_store_n(&pH->s.ui32Gen, (__atomic_load_n(&pH->s.ui32Gen, __ATOMIC_RELAXED) | 1U) + 1U,
                       __ATOMIC_RELEASE);
   }
}

/* Debug: 1 when the guard after the data is intact. */
static int lite_debug_guard_ok(const LITE_HDR_T *pH)
{
   const unsigned char *pG = (const unsigned char *)(pH + 1) + pH->s.ui32Request;
   unsigned uiI;
   int i32Ok = 1;
   for (uiI = 0U; uiI < LITE_GUARD; uiI++)
   {
      if (pG[uiI] != LITE_GUARD_BYTE)
      {
         i32Ok = 0;
      }
   }
   return i32Ok;
}
#endif

/* ================================ big heap: TLSF ============================================= */

static void tlsf_mapping(size_t szSize, unsigned *puiFl, unsigned *puiSl)
{
   unsigned uiFl = lite_fls(szSize);
   *puiFl = uiFl;
   *puiSl = (unsigned)(szSize >> (uiFl - LITE_SL_BITS)) - LITE_SL_COUNT;
}

static void tlsf_insert(LITE_ARENA *pA, LITE_HDR_T *pH)
{
   unsigned uiFl, uiSl;
   LITE_FREE_LINKS *pL = (LITE_FREE_LINKS *)(pH + 1);
   LITE_HDR_T *pHead;

   tlsf_mapping(lite_size(pH), &uiFl, &uiSl);
   pHead = pA->apFree[uiFl][uiSl];
   pL->pNext = pHead;
   pL->pPrev = NULL;
   if (pHead != NULL)
   {
      ((LITE_FREE_LINKS *)(pHead + 1))->pPrev = pH;
   }
   pA->apFree[uiFl][uiSl] = pH;
   pA->ui32FlBitmap |= 1U << uiFl;
   pA->aui32SlBitmap[uiFl] |= 1U << uiSl;
}

static void tlsf_remove(LITE_ARENA *pA, LITE_HDR_T *pH)
{
   unsigned uiFl, uiSl;
   LITE_FREE_LINKS *pL = (LITE_FREE_LINKS *)(pH + 1);

   tlsf_mapping(lite_size(pH), &uiFl, &uiSl);
   if (pL->pPrev != NULL)
   {
      ((LITE_FREE_LINKS *)(pL->pPrev + 1))->pNext = pL->pNext;
   }
   else
   {
      pA->apFree[uiFl][uiSl] = pL->pNext;
   }
   if (pL->pNext != NULL)
   {
      ((LITE_FREE_LINKS *)(pL->pNext + 1))->pPrev = pL->pPrev;
   }
   if (pA->apFree[uiFl][uiSl] == NULL)
   {
      pA->aui32SlBitmap[uiFl] &= ~(1U << uiSl);
      if (pA->aui32SlBitmap[uiFl] == 0U)
      {
         pA->ui32FlBitmap &= ~(1U << uiFl);
      }
   }
}

/* Header FREE, footer = size (last word), next block gets PREV_FREE. */
static void tlsf_mark_free(LITE_HDR_T *pH, size_t szSize)
{
   LITE_HDR_T *pNext;
   pH->s.szSizeFlags = szSize | FLAG_FREE | (pH->s.szSizeFlags & FLAG_PREV_FREE);
   pH->s.ui32Magic = lite_magic(pH, MAGIC_FREE);
   pH->s.ui32Kind = KIND_BIG;
   pNext = lite_next_phys(pH);
   *((size_t *)pNext - 1) = szSize;
   pNext->s.szSizeFlags |= FLAG_PREV_FREE;
}

/* Good fit: request rounded up to its class, so any block found fits. O(1). */
static LITE_HDR_T *tlsf_find(LITE_ARENA *pA, size_t szNeed)
{
   unsigned uiFl, uiSl;
   uint32_t ui32Map;
   size_t szRound = szNeed + ((size_t)1U << (lite_fls(szNeed) - LITE_SL_BITS)) - 1U;
   LITE_HDR_T *pFound = NULL;

   tlsf_mapping(szRound, &uiFl, &uiSl);
   if (uiFl < LITE_FL_COUNT)
   {
      ui32Map = pA->aui32SlBitmap[uiFl] & (~0U << uiSl);
      if (ui32Map == 0U)
      {
         uint32_t ui32FlMap = (uiFl + 1U < 32U) ? (pA->ui32FlBitmap & (~0U << (uiFl + 1U))) : 0U;
         if (ui32FlMap != 0U)
         {
            uiFl = (unsigned)__builtin_ctz(ui32FlMap);
            ui32Map = pA->aui32SlBitmap[uiFl];
         }
      }
      if (ui32Map != 0U)
      {
         uiSl = (unsigned)__builtin_ctz(ui32Map);
         pFound = pA->apFree[uiFl][uiSl];
      }
   }
   return pFound;
}

/* Takes a big block from one arena; caller holds that arena's lock. */
static LITE_HDR_T *arena_take(LITE_ARENA *pA, size_t szNeed, uint32_t ui32Kind)
{
   LITE_HDR_T *pH = tlsf_find(pA, szNeed);
   if (pH != NULL)
   {
      size_t szBlock = lite_size(pH);

      tlsf_remove(pA, pH);
      if (szBlock - szNeed >= LITE_MIN_BIG)                /* split, tail stays free */
      {
         LITE_HDR_T *pTail = (LITE_HDR_T *)((unsigned char *)pH + szNeed);
         pTail->s.szSizeFlags = 0U;
         tlsf_mark_free(pTail, szBlock - szNeed);
         tlsf_insert(pA, pTail);
         szBlock = szNeed;
      }
      pH->s.szSizeFlags = szBlock | (pH->s.szSizeFlags & FLAG_PREV_FREE);
      pH->s.ui32Magic = lite_magic(pH, MAGIC_ALLOC);
      pH->s.ui32Kind = ui32Kind;
#if MDS_LITE_DEBUG
      pH->s.pFile = NULL;                                  /* owner stamped by the caller */
#endif
      lite_next_phys(pH)->s.szSizeFlags &= ~FLAG_PREV_FREE;
      pA->szUsed += szBlock;
      if (pA->szUsed > pA->szPeak)
      {
         pA->szPeak = pA->szUsed;
      }
      if (ui32Kind == KIND_CHUNK)
      {
         pA->ui64Chunks++;
      }
      else
      {
         pA->ui64Alloc++;
      }
   }
   return pH;
}

/* Allocates a big block of szNeed bytes (header included). Caller holds NO lock.
   Home arena first; when it has no fit, the other arenas one after another (one lock at a time). */
static LITE_HDR_T *big_alloc(MDS_LITE_PARTITION *pP, size_t szNeed, uint32_t ui32Kind)
{
   LITE_HDR_T *pH = NULL;
   unsigned uiHome = (unsigned)lite_shard() % pP->uiArenas;
   unsigned uiI;

   for (uiI = 0U; uiI < pP->uiArenas && pH == NULL; uiI++)
   {
      LITE_ARENA *pA = &pP->astArena[(uiHome + uiI) % pP->uiArenas];
      pthread_mutex_lock(&pA->stLock);
      pH = arena_take(pA, szNeed, ui32Kind);
      pthread_mutex_unlock(&pA->stLock);
   }
   return pH;
}

/* Arena that owns a header address (NULL if outside the big area). */
static LITE_ARENA *lite_arena_of(MDS_LITE_PARTITION *pP, const LITE_HDR_T *pH)
{
   LITE_ARENA *pFound = NULL;
   unsigned uiI;
   for (uiI = 0U; uiI < pP->uiArenas; uiI++)
   {
      LITE_ARENA *pA = &pP->astArena[uiI];
      if ((const unsigned char *)pH >= pA->pBase && (const unsigned char *)pH < pA->pBase + pA->szSize)
      {
         pFound = pA;
      }
   }
   return pFound;
}

/* Releases a big block; everything is validated under the lock before anything changes. */
static int big_free(MDS_LITE_PARTITION *pP, LITE_HDR_T *pH, char *pWhy, size_t szWhy)
{
   int i32Result = MDS_LITE_OK;
   LITE_ARENA *pA = lite_arena_of(pP, pH);

   if (pA == NULL)
   {
      snprintf(pWhy, szWhy, "big block header outside the big-block area");
      return MDS_LITE_ERR_INVALID_POINTER;
   }
   pthread_mutex_lock(&pA->stLock);
   if (pH->s.ui32Magic == lite_magic(pH, MAGIC_FREE))
   {
      i32Result = MDS_LITE_ERR_DOUBLE_FREE;
   }
   else if (pH->s.ui32Magic != lite_magic(pH, MAGIC_ALLOC) || pH->s.ui32Kind != KIND_BIG ||
            lite_size(pH) < LITE_MIN_BIG ||
            (unsigned char *)pH + lite_size(pH) > pA->pBase + pA->szSize - LITE_HDR)
   {
      i32Result = MDS_LITE_ERR_CORRUPTED;
      snprintf(pWhy, szWhy, "own header damaged (size_flags 0x%lx magic 0x%08x)",
               (unsigned long)pH->s.szSizeFlags, pH->s.ui32Magic);
   }
   else
   {
      size_t szBlock = lite_size(pH);
      LITE_HDR_T *pNext = lite_next_phys(pH);
      LITE_HDR_T *pPrev = NULL;

      if (pNext->s.ui32Magic != lite_magic(pNext, MAGIC_ALLOC) &&
          pNext->s.ui32Magic != lite_magic(pNext, MAGIC_FREE) &&
          pNext->s.ui32Magic != lite_magic(pNext, MAGIC_END))
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pWhy, szWhy, "next header %p overwritten: this block overran its end", (void *)pNext);
      }
#if MDS_LITE_DEBUG
      else if (lite_debug_guard_ok(pH) == 0)
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pWhy, szWhy, "guard after %u data bytes overwritten", pH->s.ui32Request);
      }
#endif
      else if ((pH->s.szSizeFlags & FLAG_PREV_FREE) != 0U)
      {
         size_t szPrev = *((size_t *)pH - 1);
         pPrev = (LITE_HDR_T *)((unsigned char *)pH - szPrev);
         if ((unsigned char *)pPrev < pA->pBase || pPrev->s.ui32Magic != lite_magic(pPrev, MAGIC_FREE) ||
             lite_size(pPrev) != szPrev)
         {
            i32Result = MDS_LITE_ERR_CORRUPTED;
            snprintf(pWhy, szWhy, "previous free block footer damaged (footer %lu)", (unsigned long)szPrev);
         }
      }

      if (i32Result == MDS_LITE_OK)
      {
         pA->szUsed -= szBlock;
         pA->ui64Free++;
#if MDS_LITE_DEBUG
         memset(pH + 1, LITE_FILL_FREE, szBlock - LITE_HDR - sizeof(size_t));
#endif
         if ((pNext->s.szSizeFlags & FLAG_FREE) != 0U)       /* merge forward */
         {
            tlsf_remove(pA, pNext);
            szBlock += lite_size(pNext);
         }
         if (pPrev != NULL)                                  /* merge backward */
         {
            tlsf_remove(pA, pPrev);
            szBlock += lite_size(pPrev);
            pH = pPrev;
         }
         tlsf_mark_free(pH, szBlock);
         tlsf_insert(pA, pH);
      }
   }
   pthread_mutex_unlock(&pA->stLock);
   return i32Result;
}

/* ================================ small path ================================================ */

/* Builds the slot list of a new chunk. Called with the lock that owns the chunk held,
   so a health check never sees a half-built chunk. */
static LITE_NODE *carve_slots(LITE_HDR_T *pChunk, int i32Class)
{
   LITE_NODE *pList = NULL;
   size_t szSlot = LITE_HDR + g_aui32ClassSize[i32Class];
   unsigned char *pCur = (unsigned char *)(pChunk + 1);
   unsigned char *pEnd = (unsigned char *)pChunk + lite_size(pChunk);

   while (pCur + szSlot <= pEnd)
   {
      LITE_HDR_T *pS = (LITE_HDR_T *)pCur;
      LITE_NODE *pN = (LITE_NODE *)(pS + 1);
      memset(pS, 0, LITE_HDR);
      pS->s.szSizeFlags = szSlot;
      pS->s.ui32Kind = (uint32_t)i32Class;
      pS->s.ui32Magic = lite_magic(pS, MAGIC_FREE);
#if MDS_LITE_DEBUG
      pS->s.ui32Gen = 1U;                                  /* odd: no stable owner yet */
#endif
      pN->pNext = pList;
      pList = pN;
      pCur += szSlot;
   }
   return pList;
}

/* New 64 KiB chunk for a class: small zone first (bump), else borrowed from an arena. */
static LITE_NODE *small_carve(MDS_LITE_PARTITION *pP, int i32Class)
{
   LITE_NODE *pList = NULL;
   unsigned uiHome = (unsigned)lite_shard() % pP->uiArenas;
   unsigned uiI;

   pthread_mutex_lock(&pP->stZoneLock);
   if (pP->szZoneUsed + LITE_CHUNK <= pP->szZone)
   {
      LITE_HDR_T *pChunk = (LITE_HDR_T *)(pP->pZone + pP->szZoneUsed);
      memset(pChunk, 0, LITE_HDR);
      pChunk->s.szSizeFlags = LITE_CHUNK;
      pChunk->s.ui32Kind = KIND_CHUNK;
      pChunk->s.ui32Magic = lite_magic(pChunk, MAGIC_ALLOC);
      pList = carve_slots(pChunk, i32Class);
      pP->szZoneUsed += LITE_CHUNK;                          /* published when ready */
   }
   pthread_mutex_unlock(&pP->stZoneLock);

   for (uiI = 0U; uiI < pP->uiArenas && pList == NULL; uiI++)
   {
      LITE_ARENA *pA = &pP->astArena[(uiHome + uiI) % pP->uiArenas];
      LITE_HDR_T *pChunk;
      pthread_mutex_lock(&pA->stLock);
      pChunk = arena_take(pA, LITE_CHUNK, KIND_CHUNK);
      if (pChunk != NULL)
      {
         pList = carve_slots(pChunk, i32Class);
      }
      pthread_mutex_unlock(&pA->stLock);
   }
   return pList;
}

static LITE_HDR_T *small_alloc(MDS_LITE_PARTITION *pP, int i32Class)
{
   int i32Me = lite_shard();
   LITE_SHARD *pS = &pP->astShard[i32Class][i32Me];
   LITE_NODE *pN;

   /* fast path: own shard, one lock, counter under the same lock */
   pthread_mutex_lock(&pS->stLock);
   pN = pS->pHead;
   if (pN != NULL)
   {
      __atomic_store_n(&pS->pHead, pN->pNext, __ATOMIC_RELAXED);   /* atomic: peeked by stealers */
      pS->ui64Alloc++;
   }
   pthread_mutex_unlock(&pS->stLock);

   if (pN == NULL)
   {
      unsigned uiI;
      LITE_NODE *pRest;

      /* slow path 1: steal a whole list from another shard (trylock, never waits) */
      for (uiI = 1U; uiI < LITE_SHARDS && pN == NULL; uiI++)
      {
         LITE_SHARD *pO = &pP->astShard[i32Class][((unsigned)i32Me + uiI) & (LITE_SHARDS - 1U)];
         if (__atomic_load_n(&pO->pHead, __ATOMIC_RELAXED) != NULL && pthread_mutex_trylock(&pO->stLock) == 0)
         {
            pN = pO->pHead;
            __atomic_store_n(&pO->pHead, (LITE_NODE *)NULL, __ATOMIC_RELAXED);
            pthread_mutex_unlock(&pO->stLock);
         }
      }
      /* slow path 2: new 64 KiB chunk from the big heap */
      if (pN == NULL)
      {
         pN = small_carve(pP, i32Class);
      }
      /* keep the first node, give the rest to our shard, count the allocation */
      if (pN != NULL)
      {
         LITE_NODE *pTail;
         pRest = pN->pNext;
         pTail = pRest;
         while (pTail != NULL && pTail->pNext != NULL)
         {
            pTail = pTail->pNext;
         }
         pthread_mutex_lock(&pS->stLock);
         if (pRest != NULL)
         {
            pTail->pNext = pS->pHead;
            __atomic_store_n(&pS->pHead, pRest, __ATOMIC_RELAXED);
         }
         pS->ui64Alloc++;
         pthread_mutex_unlock(&pS->stLock);
      }
   }

   if (pN == NULL)
   {
      return NULL;
   }
   __atomic_store_n(&((LITE_HDR_T *)pN - 1)->s.ui32Magic, lite_magic((LITE_HDR_T *)pN - 1, MAGIC_ALLOC),
                    __ATOMIC_RELAXED);
   return (LITE_HDR_T *)pN - 1;
}

static int small_free(MDS_LITE_PARTITION *pP, LITE_HDR_T *pH, int i32Class, char *pWhy, size_t szWhy)
{
   int i32Result = MDS_LITE_OK;
   uint32_t ui32Expect = lite_magic(pH, MAGIC_ALLOC);

   if (pH->s.szSizeFlags != LITE_HDR + g_aui32ClassSize[i32Class])
   {
      snprintf(pWhy, szWhy, "slot header damaged (slot size 0x%lx)", (unsigned long)pH->s.szSizeFlags);
      return MDS_LITE_ERR_CORRUPTED;
   }
#if MDS_LITE_DEBUG
   if (pH->s.ui32Magic == ui32Expect && lite_debug_guard_ok(pH) == 0)
   {
      snprintf(pWhy, szWhy, "guard after %u data bytes overwritten", pH->s.ui32Request);
      return MDS_LITE_ERR_CORRUPTED;
   }
#endif
   /* atomic ALLOC -> FREE: two threads freeing the same pointer cannot both win */
   if (__atomic_compare_exchange_n(&pH->s.ui32Magic, &ui32Expect, lite_magic(pH, MAGIC_FREE), 0,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) == 0)
   {
      if (ui32Expect == lite_magic(pH, MAGIC_FREE))
      {
         i32Result = MDS_LITE_ERR_DOUBLE_FREE;
      }
      else
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pWhy, szWhy, "slot magic 0x%08x (header overwritten)", ui32Expect);
      }
   }
   else
   {
      LITE_SHARD *pS = &pP->astShard[i32Class][lite_shard()];
      LITE_NODE *pN = (LITE_NODE *)(pH + 1);
#if MDS_LITE_DEBUG
      __atomic_store_n(&pH->s.ui32Gen, __atomic_load_n(&pH->s.ui32Gen, __ATOMIC_RELAXED) | 1U, __ATOMIC_RELAXED);
      __atomic_thread_fence(__ATOMIC_RELEASE);             /* gen odd becomes visible before the fill */
      __atomic_store_n(&pH->s.pFile, (const char *)NULL, __ATOMIC_RELAXED);
      memset(pN, LITE_FILL_FREE, g_aui32ClassSize[i32Class]);
#endif
      pthread_mutex_lock(&pS->stLock);
      pN->pNext = pS->pHead;
      __atomic_store_n(&pS->pHead, pN, __ATOMIC_RELAXED);
      pS->ui64Free++;
      pthread_mutex_unlock(&pS->stLock);
   }
   return i32Result;
}

/* ================================ public functions ========================================== */

MDS_LITE_API const char *eINTR_MDS_LITE_ResultName(int i32Result)
{
   static const char *const apNames[] =
      { "OK", "ARGUMENT", "MAP_FAILED", "EXHAUSTED", "INVALID_POINTER", "DOUBLE_FREE", "CORRUPTED" };
   return (i32Result >= 0 && i32Result <= (int)MDS_LITE_ERR_CORRUPTED) ? apNames[i32Result] : "UNKNOWN";
}

MDS_LITE_API int eINTR_MDS_LITE_Create(MDS_LITE_PARTITION *pP, const char *pName, size_t szHeapBytes,
                                       uint32_t ui32SmallPct, void *pStatic, int i32Prefault)
{
   size_t szPage = (size_t)sysconf(_SC_PAGESIZE);
   unsigned uiC, uiS;

   if (pP == NULL || pName == NULL || szHeapBytes < LITE_CHUNK * 2U || ui32SmallPct > 90U)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   memset(pP, 0, sizeof(*pP));
   strncpy(pP->acName, pName, sizeof(pP->acName) - 1U);
   szHeapBytes &= ~(size_t)(LITE_ALIGN - 1U);

   if (pStatic != NULL)
   {
      if (((uintptr_t)pStatic & (LITE_ALIGN - 1U)) != 0U)
      {
         return MDS_LITE_ERR_ARGUMENT;
      }
      pP->pHeap = (unsigned char *)pStatic;
   }
   else
   {
      size_t szRound = (szHeapBytes + szPage - 1U) & ~(szPage - 1U);
      void *pMap = mmap(NULL, szRound + 2U * szPage, PROT_NONE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
      if (pMap == MAP_FAILED)
      {
         return MDS_LITE_ERR_MAP;
      }
      pP->pMapBase = (unsigned char *)pMap;
      pP->szMap = szRound + 2U * szPage;
      pP->pHeap = pP->pMapBase + szPage;                       /* guard page before and after */
      if (mprotect(pP->pHeap, szRound, PROT_READ | PROT_WRITE) != 0)
      {
         munmap(pMap, pP->szMap);
         return MDS_LITE_ERR_MAP;
      }
      if (i32Prefault != 0)
      {
         size_t szOff;
         for (szOff = 0U; szOff < szRound; szOff += szPage)
         {
            pP->pHeap[szOff] = 0U;
         }
      }
   }
   pP->szHeap = szHeapBytes;
   if (ui32SmallPct == 0U)
   {
      ui32SmallPct = LITE_SMALL_PCT;
   }
   /* layout: [ big-block area (TLSF) ... END ][ small zone: 64 KiB chunks, bump allocated ] */
   pP->szZone = ((szHeapBytes / 100U) * ui32SmallPct) & ~(size_t)(LITE_CHUNK - 1U);
   pP->szBig = szHeapBytes - pP->szZone;
   pP->pZone = pP->pHeap + pP->szBig;

   /* arenas: halve the count until each arena is >= LITE_ARENA_MIN (small partitions: 1) */
   pP->uiArenas = LITE_ARENAS;
   while (pP->uiArenas > 1U && pP->szBig / pP->uiArenas < LITE_ARENA_MIN)
   {
      pP->uiArenas >>= 1U;
   }
   for (uiS = 0U; uiS < pP->uiArenas; uiS++)
   {
      LITE_ARENA *pA = &pP->astArena[uiS];
      size_t szPer = (pP->szBig / pP->uiArenas) & ~(size_t)(LITE_ALIGN - 1U);
      LITE_HDR_T *pFirst;
      LITE_HDR_T *pEnd;

      pthread_mutex_init(&pA->stLock, NULL);
      pA->pBase = pP->pHeap + (size_t)uiS * szPer;
      pA->szSize = (uiS + 1U == pP->uiArenas) ? pP->szBig - (size_t)uiS * szPer : szPer;
      /* one free block over the arena + END header at its tail */
      pFirst = (LITE_HDR_T *)pA->pBase;
      pEnd = (LITE_HDR_T *)(pA->pBase + pA->szSize - LITE_HDR);
      memset(pEnd, 0, LITE_HDR);
      pEnd->s.ui32Kind = KIND_END;
      pEnd->s.ui32Magic = lite_magic(pEnd, MAGIC_END);
      memset(pFirst, 0, LITE_HDR);
      tlsf_mark_free(pFirst, pA->szSize - LITE_HDR);
      tlsf_insert(pA, pFirst);
   }
   pthread_mutex_init(&pP->stZoneLock, NULL);
   for (uiC = 0U; uiC < LITE_CLASSES; uiC++)
   {
      for (uiS = 0U; uiS < LITE_SHARDS; uiS++)
      {
         pthread_mutex_init(&pP->astShard[uiC][uiS].stLock, NULL);
      }
   }
   return MDS_LITE_OK;
}

MDS_LITE_API int eINTR_MDS_LITE_Destroy(MDS_LITE_PARTITION *pP)
{
   unsigned uiC, uiS;
   MDS_LITE_STATS stSt;

   if (pP == NULL || pP->pHeap == NULL)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   (void)eINTR_MDS_LITE_GetStats(pP, &stSt);
   if (stSt.ui64LiveCount != 0U)
   {
      fprintf(stderr, "[MDS_LITE] %s: destroy with %llu live blocks (leak)\n", pP->acName, stSt.ui64LiveCount);
#if MDS_LITE_DEBUG
      (void)eINTR_MDS_LITE_PrintReport(pP, stderr);              /* lists them with file:line */
#endif
   }
   for (uiC = 0U; uiC < LITE_CLASSES; uiC++)
   {
      for (uiS = 0U; uiS < LITE_SHARDS; uiS++)
      {
         pthread_mutex_destroy(&pP->astShard[uiC][uiS].stLock);
      }
   }
   for (uiS = 0U; uiS < pP->uiArenas; uiS++)
   {
      pthread_mutex_destroy(&pP->astArena[uiS].stLock);
   }
   pthread_mutex_destroy(&pP->stZoneLock);
   if (pP->pMapBase != NULL)
   {
      munmap(pP->pMapBase, pP->szMap);
   }
   pP->pHeap = NULL;
   return MDS_LITE_OK;
}

MDS_LITE_API void *eINTR_MDS_LITE_Alloc(MDS_LITE_PARTITION *pP, size_t szSize, const char *pFile, int i32Line)
{
   LITE_HDR_T *pH = NULL;
   size_t szInner = szSize + LITE_GUARD;

   if (pP == NULL || pP->pHeap == NULL)
   {
      return NULL;
   }
   if (szSize != 0U && szSize < pP->szHeap)
   {
      if (szInner <= LITE_SMALL_MAX)
      {
         pH = small_alloc(pP, lite_class(szInner));
      }
      else
      {
         size_t szNeed = (szInner + LITE_HDR + LITE_ALIGN - 1U) & ~(size_t)(LITE_ALIGN - 1U);
         pH = big_alloc(pP, szNeed, KIND_BIG);
      }
   }
   if (pH == NULL)
   {
      char acWhere[160];
      if (__atomic_add_fetch(&pP->ui64Fail, 1ULL, __ATOMIC_RELAXED) <= LITE_LOG_FAILS)
      {
         fprintf(stderr, "[MDS_LITE] %s: alloc %lu bytes failed (%s) at %s%s\n", pP->acName,
                 (unsigned long)szSize, szSize == 0U ? "size 0" : "partition exhausted",
                 lite_where(pFile, i32Line, acWhere, sizeof(acWhere)),
                 pP->ui64Fail == LITE_LOG_FAILS ? " (further failures only counted)" : "");
      }
      return NULL;
   }
#if MDS_LITE_DEBUG
   lite_debug_stamp(pH, szSize, pFile, i32Line);
#else
   (void)pFile;
   (void)i32Line;
#endif
   return pH + 1;
}

/* Inside the heap and aligned -> header address, else NULL. */
static LITE_HDR_T *lite_header(MDS_LITE_PARTITION *pP, void *pMem)
{
   unsigned char *pB = (unsigned char *)pMem;
   LITE_HDR_T *pH = NULL;
   if (pB >= pP->pHeap + LITE_HDR && pB < pP->pHeap + pP->szHeap && ((uintptr_t)pB & (LITE_ALIGN - 1U)) == 0U)
   {
      pH = (LITE_HDR_T *)pB - 1;
   }
   return pH;
}

MDS_LITE_API int eINTR_MDS_LITE_Free(MDS_LITE_PARTITION *pP, void *pMem, const char *pFile, int i32Line)
{
   int i32Result;
   LITE_HDR_T *pH;
   char acWhy[192] = "";

   if (pP == NULL || pP->pHeap == NULL)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   if (pMem == NULL)
   {
      return MDS_LITE_OK;
   }
   pH = lite_header(pP, pMem);
   if (pH == NULL)
   {
      i32Result = MDS_LITE_ERR_INVALID_POINTER;
      snprintf(acWhy, sizeof(acWhy), "outside heap %p..%p or misaligned", (void *)pP->pHeap,
               (void *)(pP->pHeap + pP->szHeap));
   }
   else
   {
      uint32_t ui32Kind = __atomic_load_n(&pH->s.ui32Kind, __ATOMIC_RELAXED);
      uint32_t ui32Magic = __atomic_load_n(&pH->s.ui32Magic, __ATOMIC_RELAXED);
      if (ui32Magic != lite_magic(pH, MAGIC_ALLOC) && ui32Magic != lite_magic(pH, MAGIC_FREE))
      {
         i32Result = MDS_LITE_ERR_INVALID_POINTER;
         snprintf(acWhy, sizeof(acWhy), "no block header here (interior pointer or header overwritten)");
      }
      else if (ui32Kind < LITE_CLASSES)
      {
         i32Result = small_free(pP, pH, (int)ui32Kind, acWhy, sizeof(acWhy));
      }
      else if (ui32Kind == KIND_BIG)
      {
         i32Result = big_free(pP, pH, acWhy, sizeof(acWhy));
      }
      else
      {
         i32Result = MDS_LITE_ERR_INVALID_POINTER;
         snprintf(acWhy, sizeof(acWhy), "not the start of a block (interior pointer?)");
      }
   }

   if (i32Result != MDS_LITE_OK)
   {
      char acWhere[160];
      ATOMIC_INC(i32Result == MDS_LITE_ERR_DOUBLE_FREE ? &pP->ui64Double :
                 i32Result == MDS_LITE_ERR_CORRUPTED   ? &pP->ui64Corrupt : &pP->ui64Invalid);
      fprintf(stderr, "[MDS_LITE] %s: free(%p) refused: %s %s, called at %s\n", pP->acName, pMem,
              eINTR_MDS_LITE_ResultName(i32Result), acWhy, lite_where(pFile, i32Line, acWhere, sizeof(acWhere)));
#if MDS_LITE_DEBUG
      if (pH != NULL && i32Result != MDS_LITE_ERR_INVALID_POINTER && pH->s.pFile != NULL)
      {
         fprintf(stderr, "[MDS_LITE] %s:   block was allocated at %s:%u (%u bytes)\n", pP->acName,
                 pH->s.pFile, pH->s.ui32Line, pH->s.ui32Request);
      }
#endif
   }
   return i32Result;
}

MDS_LITE_API void *eINTR_MDS_LITE_Realloc(MDS_LITE_PARTITION *pP, void *pOld, size_t szSize,
                                          const char *pFile, int i32Line)
{
   LITE_HDR_T *pH;
   size_t szOldData;
   void *pNew;

   if (pOld == NULL)
   {
      return eINTR_MDS_LITE_Alloc(pP, szSize, pFile, i32Line);
   }
   if (pP == NULL || pP->pHeap == NULL || szSize == 0U)
   {
      return NULL;
   }
   pH = lite_header(pP, pOld);
   if (pH == NULL || __atomic_load_n(&pH->s.ui32Magic, __ATOMIC_RELAXED) != lite_magic(pH, MAGIC_ALLOC))
   {
      ATOMIC_INC(&pP->ui64Invalid);
      fprintf(stderr, "[MDS_LITE] %s: realloc(%p) refused: not a live block\n", pP->acName, pOld);
      return NULL;
   }
#if MDS_LITE_DEBUG
   szOldData = pH->s.ui32Request;                  /* debug: always move, keeps guard exact */
#else
   szOldData = lite_size(pH) - LITE_HDR;
   if (szSize <= szOldData && (pH->s.ui32Kind < LITE_CLASSES || szOldData - szSize < 4096U))
   {
      return pOld;                                 /* still fits: no move */
   }
#endif
   pNew = eINTR_MDS_LITE_Alloc(pP, szSize, pFile, i32Line);
   if (pNew != NULL)
   {
      memcpy(pNew, pOld, szSize < szOldData ? szSize : szOldData);
      (void)eINTR_MDS_LITE_Free(pP, pOld, pFile, i32Line);
   }
   return pNew;                                    /* NULL: old block still valid */
}

/* Snapshot: shard counters taken one lock at a time, big heap walked under its lock. */
MDS_LITE_API int eINTR_MDS_LITE_GetStats(MDS_LITE_PARTITION *pP, MDS_LITE_STATS *pSt)
{
   unsigned uiC, uiS, uiFl, uiSl, uiA;
   unsigned long long ui64SmallAlloc = 0U, ui64SmallFree = 0U, ui64SumLargest = 0U;

   if (pP == NULL || pP->pHeap == NULL || pSt == NULL)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   memset(pSt, 0, sizeof(*pSt));
   for (uiC = 0U; uiC < LITE_CLASSES; uiC++)
   {
      unsigned long long ui64A = 0U, ui64F = 0U;
      for (uiS = 0U; uiS < LITE_SHARDS; uiS++)
      {
         LITE_SHARD *pS = &pP->astShard[uiC][uiS];
         pthread_mutex_lock(&pS->stLock);
         ui64A += pS->ui64Alloc;
         ui64F += pS->ui64Free;
         pthread_mutex_unlock(&pS->stLock);
      }
      pSt->aui64ClassLive[uiC] = (ui64A > ui64F) ? ui64A - ui64F : 0U;  /* snapshot skew safe */
      ui64SmallAlloc += ui64A;
      ui64SmallFree += ui64F;
   }

   pthread_mutex_lock(&pP->stZoneLock);
   pSt->ui64SmallZoneBytes = pP->szZone;
   pSt->ui64SmallZoneUsed = pP->szZoneUsed;
   pthread_mutex_unlock(&pP->stZoneLock);
   pSt->ui64AllocCount = ui64SmallAlloc;
   pSt->ui64FreeCount = ui64SmallFree;
   pSt->ui64ChunkCount = pSt->ui64SmallZoneUsed / LITE_CHUNK;
   for (uiA = 0U; uiA < pP->uiArenas; uiA++)
   {
      LITE_ARENA *pA = &pP->astArena[uiA];
      size_t szArenaLargest = 0U;
      pthread_mutex_lock(&pA->stLock);
      pSt->ui64AllocCount += pA->ui64Alloc;
      pSt->ui64FreeCount += pA->ui64Free;
      pSt->ui64BigUsedBytes += pA->szUsed;
      pSt->ui64BigPeakBytes += pA->szPeak;               /* sum of arena peaks (upper bound) */
      pSt->ui64ChunkCount += pA->ui64Chunks;
      for (uiFl = 0U; uiFl < LITE_FL_COUNT; uiFl++)
      {
         for (uiSl = 0U; uiSl < LITE_SL_COUNT; uiSl++)
         {
            LITE_HDR_T *pF = pA->apFree[uiFl][uiSl];
            while (pF != NULL)
            {
               size_t szF = lite_size(pF);
               pSt->ui64FreeBytes += szF;
               pSt->ui64FreeBlockCount++;
               if (szF > szArenaLargest)
               {
                  szArenaLargest = szF;
               }
               pF = ((LITE_FREE_LINKS *)(pF + 1))->pNext;
            }
         }
      }
      pthread_mutex_unlock(&pA->stLock);
      ui64SumLargest += szArenaLargest;
      if (szArenaLargest > pSt->ui64LargestFreeBlock)
      {
         pSt->ui64LargestFreeBlock = szArenaLargest;
      }
   }

   pSt->ui64LiveCount = (pSt->ui64AllocCount > pSt->ui64FreeCount) ? pSt->ui64AllocCount - pSt->ui64FreeCount : 0U;
   pSt->ui64FailCount = ATOMIC_GET(&pP->ui64Fail);
   pSt->ui64InvalidFreeCount = ATOMIC_GET(&pP->ui64Invalid);
   pSt->ui64DoubleFreeCount = ATOMIC_GET(&pP->ui64Double);
   pSt->ui64CorruptCount = ATOMIC_GET(&pP->ui64Corrupt);
   pSt->ui64HeapBytes = pP->szHeap;
   pSt->ui32HeapUsePercent = (uint32_t)((pSt->ui64BigUsedBytes + pSt->ui64SmallZoneUsed) * 100U / pSt->ui64HeapBytes);
   pSt->ui32FragmentationPercent = (pSt->ui64FreeBytes == 0U) ? 0U :
      (uint32_t)(100U - ui64SumLargest * 100U / pSt->ui64FreeBytes);   /* per arena: 0 = no holes */
   return MDS_LITE_OK;
}

/* Checks every slot of one chunk. Returns MDS_LITE_OK or CORRUPTED with the reason. */
static int lite_check_chunk(LITE_HDR_T *pChunk, char *pReason, size_t szReason)
{
   int i32Result = MDS_LITE_OK;
   unsigned char *pCur = (unsigned char *)(pChunk + 1);
   unsigned char *pStop = (unsigned char *)pChunk + lite_size(pChunk);
   size_t szSlot = ((LITE_HDR_T *)pCur)->s.szSizeFlags;
   unsigned char *pLast = NULL;

   if (szSlot < LITE_HDR + 16U || szSlot > LITE_HDR + LITE_SMALL_MAX)
   {
      snprintf(pReason, szReason, "chunk %p: first slot header damaged (slot size 0x%lx)",
               (void *)pChunk, (unsigned long)szSlot);
      return MDS_LITE_ERR_CORRUPTED;
   }
   while (pCur + szSlot <= pStop && i32Result == MDS_LITE_OK)
   {
      LITE_HDR_T *pS = (LITE_HDR_T *)pCur;
      uint32_t ui32M = __atomic_load_n(&pS->s.ui32Magic, __ATOMIC_RELAXED);
      if ((ui32M != lite_magic(pS, MAGIC_ALLOC) && ui32M != lite_magic(pS, MAGIC_FREE)) ||
          pS->s.szSizeFlags != szSlot)
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pReason, szReason, "small slot %p (payload %p, %lu-byte class) damaged: size 0x%lx magic "
                  "0x%08x; previous slot payload %p may have overrun into it", (void *)pS, (void *)(pS + 1),
                  (unsigned long)(szSlot - LITE_HDR), (unsigned long)pS->s.szSizeFlags, ui32M,
                  (void *)(pLast ? pLast + LITE_HDR : NULL));
      }
#if MDS_LITE_DEBUG
      else if (ui32M == lite_magic(pS, MAGIC_ALLOC))
      {
         /* seqlock read: trust the guard only if the owner did not change while we looked */
         uint32_t ui32G1 = __atomic_load_n(&pS->s.ui32Gen, __ATOMIC_ACQUIRE);
         const char *pF = pS->s.pFile;
         uint32_t ui32Line = pS->s.ui32Line;
         uint32_t ui32Req = pS->s.ui32Request;
         int i32GuardOk = (ui32Req <= szSlot - LITE_HDR - LITE_GUARD) ? lite_debug_guard_ok(pS) : 0;
         __atomic_thread_fence(__ATOMIC_ACQUIRE);
         if ((ui32G1 & 1U) == 0U && ui32G1 == __atomic_load_n(&pS->s.ui32Gen, __ATOMIC_RELAXED) &&
             __atomic_load_n(&pS->s.ui32Magic, __ATOMIC_RELAXED) == ui32M && i32GuardOk == 0)
         {
            i32Result = MDS_LITE_ERR_CORRUPTED;
            snprintf(pReason, szReason, "small block payload %p overran its %u bytes (allocated at %s:%u)",
                     (void *)(pS + 1), ui32Req, pF ? pF : "?", ui32Line);
         }
      }
#endif
      pLast = pCur;
      pCur += szSlot;
   }
   return i32Result;
}

/* Health check: walks every big block, every chunk and every slot, under the big lock.
   MDS_LITE_OK ("OK") or MDS_LITE_ERR_CORRUPTED with the damaged address and the likely culprit.
   Small slots are read with atomic loads; run it from a monitor thread at any time. */
MDS_LITE_API int eINTR_MDS_LITE_Check(MDS_LITE_PARTITION *pP, char *pReason, size_t szReason)
{
   int i32Result = MDS_LITE_OK;
   LITE_HDR_T *pH;
   LITE_HDR_T *pPrevBlock = NULL;
   LITE_HDR_T *pEnd;
   size_t szOff, szUsed;
   unsigned uiA;
   char acTmp[8];

   if (pReason == NULL || szReason == 0U)
   {
      pReason = acTmp;
      szReason = sizeof(acTmp);
   }
   if (pP == NULL || pP->pHeap == NULL)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   /* 1. big-block area: physical walk of every arena, under that arena's lock */
   for (uiA = 0U; uiA < pP->uiArenas && i32Result == MDS_LITE_OK; uiA++)
   {
      LITE_ARENA *pA = &pP->astArena[uiA];
      pthread_mutex_lock(&pA->stLock);
      pPrevBlock = NULL;
      pH = (LITE_HDR_T *)pA->pBase;
      pEnd = (LITE_HDR_T *)(pA->pBase + pA->szSize - LITE_HDR);
      while (pH < pEnd && i32Result == MDS_LITE_OK)
      {
         int i32Alloc = (pH->s.ui32Magic == lite_magic(pH, MAGIC_ALLOC));
         int i32Free = (pH->s.ui32Magic == lite_magic(pH, MAGIC_FREE));
         if ((i32Alloc == 0 && i32Free == 0) || lite_size(pH) < LITE_MIN_BIG ||
             (unsigned char *)lite_next_phys(pH) > (unsigned char *)pEnd)
         {
            i32Result = MDS_LITE_ERR_CORRUPTED;
            snprintf(pReason, szReason, "arena %u: big header %p (payload %p) damaged: size_flags 0x%lx magic "
                     "0x%08x; previous block payload %p may have overrun into it", uiA, (void *)pH, (void *)(pH + 1),
                     (unsigned long)pH->s.szSizeFlags, pH->s.ui32Magic, (void *)(pPrevBlock ? pPrevBlock + 1 : NULL));
         }
#if MDS_LITE_DEBUG
         else if (i32Alloc != 0 && pH->s.ui32Kind == KIND_BIG &&
                  __atomic_load_n(&pH->s.pFile, __ATOMIC_ACQUIRE) != NULL && lite_debug_guard_ok(pH) == 0)
         {
            i32Result = MDS_LITE_ERR_CORRUPTED;
            snprintf(pReason, szReason, "big block payload %p overran its %u bytes (allocated at %s:%u)",
                     (void *)(pH + 1), pH->s.ui32Request, pH->s.pFile, pH->s.ui32Line);
         }
#endif
         else if (i32Alloc != 0 && pH->s.ui32Kind == KIND_CHUNK)
         {
            i32Result = lite_check_chunk(pH, pReason, szReason);
         }
         pPrevBlock = pH;
         if (i32Result == MDS_LITE_OK)
         {
            pH = lite_next_phys(pH);
         }
      }
      if (i32Result == MDS_LITE_OK && pH != pEnd)
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pReason, szReason, "arena %u: END header %p not reached (walk stopped at %p)", uiA,
                  (void *)pEnd, (void *)pH);
      }
      pthread_mutex_unlock(&pA->stLock);
   }

   /* 2. small zone: chunks one after another (only fully built chunks are published) */
   pthread_mutex_lock(&pP->stZoneLock);
   szUsed = pP->szZoneUsed;
   pthread_mutex_unlock(&pP->stZoneLock);
   for (szOff = 0U; szOff + LITE_CHUNK <= szUsed && i32Result == MDS_LITE_OK; szOff += LITE_CHUNK)
   {
      LITE_HDR_T *pC = (LITE_HDR_T *)(pP->pZone + szOff);
      if (pC->s.ui32Magic != lite_magic(pC, MAGIC_ALLOC) || pC->s.ui32Kind != KIND_CHUNK)
      {
         i32Result = MDS_LITE_ERR_CORRUPTED;
         snprintf(pReason, szReason, "small-zone chunk header %p damaged (magic 0x%08x); last slot of the "
                  "previous chunk may have overrun into it", (void *)pC, pC->s.ui32Magic);
      }
      else
      {
         i32Result = lite_check_chunk(pC, pReason, szReason);
      }
   }
   if (i32Result == MDS_LITE_OK)
   {
      snprintf(pReason, szReason, "OK");
   }
   return i32Result;
}

#if MDS_LITE_DEBUG
/* Debug: prints live slots of one chunk; returns the new shown count. */
static unsigned lite_print_chunk(LITE_HDR_T *pChunk, FILE *pOut, unsigned uiShown)
{
   unsigned char *pCur = (unsigned char *)(pChunk + 1);
   unsigned char *pStop = (unsigned char *)pChunk + lite_size(pChunk);
   size_t szSlot = ((LITE_HDR_T *)pCur)->s.szSizeFlags;
   while (szSlot >= LITE_HDR + 16U && pCur + szSlot <= pStop && uiShown < LITE_REPORT_LEAKS)
   {
      LITE_HDR_T *pS = (LITE_HDR_T *)pCur;
      if (__atomic_load_n(&pS->s.ui32Magic, __ATOMIC_RELAXED) == lite_magic(pS, MAGIC_ALLOC))
      {
         fprintf(pOut, "   live  %p  %8u B  %s:%u\n", (void *)(pS + 1), pS->s.ui32Request,
                 pS->s.pFile ? pS->s.pFile : "?", pS->s.ui32Line);
         uiShown++;
      }
      pCur += szSlot;
   }
   return uiShown;
}

/* Debug: prints live blocks (leak candidates) with their allocation site. */
static void lite_print_live(MDS_LITE_PARTITION *pP, FILE *pOut)
{
   unsigned uiShown = 0U;
   LITE_HDR_T *pH;
   LITE_HDR_T *pEnd;
   size_t szOff;
   size_t szUsed;
   unsigned uiA;

   for (uiA = 0U; uiA < pP->uiArenas; uiA++)
   {
      LITE_ARENA *pA = &pP->astArena[uiA];
      pthread_mutex_lock(&pA->stLock);
      pH = (LITE_HDR_T *)pA->pBase;
      pEnd = (LITE_HDR_T *)(pA->pBase + pA->szSize - LITE_HDR);
      while (pH < pEnd && lite_size(pH) >= LITE_MIN_BIG && uiShown < LITE_REPORT_LEAKS)
      {
         if (pH->s.ui32Magic == lite_magic(pH, MAGIC_ALLOC) && pH->s.ui32Kind == KIND_BIG)
         {
            fprintf(pOut, "   live  %p  %8u B  %s:%u\n", (void *)(pH + 1), pH->s.ui32Request,
                    pH->s.pFile ? pH->s.pFile : "?", pH->s.ui32Line);
            uiShown++;
         }
         else if (pH->s.ui32Magic == lite_magic(pH, MAGIC_ALLOC) && pH->s.ui32Kind == KIND_CHUNK)
         {
            uiShown = lite_print_chunk(pH, pOut, uiShown);
         }
         pH = lite_next_phys(pH);
      }
      pthread_mutex_unlock(&pA->stLock);
   }
   pthread_mutex_lock(&pP->stZoneLock);
   szUsed = pP->szZoneUsed;
   pthread_mutex_unlock(&pP->stZoneLock);
   for (szOff = 0U; szOff + LITE_CHUNK <= szUsed && uiShown < LITE_REPORT_LEAKS; szOff += LITE_CHUNK)
   {
      uiShown = lite_print_chunk((LITE_HDR_T *)(pP->pZone + szOff), pOut, uiShown);
   }
   if (uiShown == LITE_REPORT_LEAKS)
   {
      fprintf(pOut, "   ... (first %u shown)\n", LITE_REPORT_LEAKS);
   }
}
#endif

/* Full report: status OK/KO + reason, memory, calls, errors, per-class live, debug live list. */
MDS_LITE_API int eINTR_MDS_LITE_PrintReport(MDS_LITE_PARTITION *pP, FILE *pOut)
{
   MDS_LITE_STATS stSt;
   char acReason[384];
   int i32Health;
   unsigned uiC;

   if (pOut == NULL)
   {
      pOut = stderr;
   }
   if (eINTR_MDS_LITE_GetStats(pP, &stSt) != MDS_LITE_OK)
   {
      return MDS_LITE_ERR_ARGUMENT;
   }
   i32Health = eINTR_MDS_LITE_Check(pP, acReason, sizeof(acReason));
   if (i32Health == MDS_LITE_OK &&
       (stSt.ui64InvalidFreeCount | stSt.ui64DoubleFreeCount | stSt.ui64CorruptCount) != 0U)
   {
      i32Health = MDS_LITE_ERR_CORRUPTED;
      snprintf(acReason, sizeof(acReason), "heap structure intact, but caller errors were caught: "
               "%llu invalid free, %llu double free, %llu corrupted (see the [MDS_LITE] free lines)",
               stSt.ui64InvalidFreeCount, stSt.ui64DoubleFreeCount, stSt.ui64CorruptCount);
   }

   fprintf(pOut, "[MDS_LITE] ===== partition '%s' (%s build) =====\n", pP->acName,
           MDS_LITE_DEBUG ? "debug" : "production");
   fprintf(pOut, " status   : %s%s%s\n", i32Health == MDS_LITE_OK ? "OK" : "KO",
           i32Health == MDS_LITE_OK ? "" : " - REASON: ", i32Health == MDS_LITE_OK ? "" : acReason);
   fprintf(pOut, " memory   : heap %.1f MiB, in use %u %%\n", stSt.ui64HeapBytes / 1048576.0, stSt.ui32HeapUsePercent);
   fprintf(pOut, " big area : %.2f MiB in %u arenas, used %.2f MiB, peak <= %.2f MiB\n",
           (stSt.ui64HeapBytes - stSt.ui64SmallZoneBytes) / 1048576.0, pP->uiArenas,
           stSt.ui64BigUsedBytes / 1048576.0, stSt.ui64BigPeakBytes / 1048576.0);
   fprintf(pOut, " small    : zone %.2f MiB, chunks used %.2f MiB, %llu chunks of 64 KiB in total\n",
           stSt.ui64SmallZoneBytes / 1048576.0, stSt.ui64SmallZoneUsed / 1048576.0, stSt.ui64ChunkCount);
   fprintf(pOut, " free     : %.2f MiB in %llu big blocks, largest %.2f MiB, fragmentation %u %%\n",
           stSt.ui64FreeBytes / 1048576.0, stSt.ui64FreeBlockCount, stSt.ui64LargestFreeBlock / 1048576.0,
           stSt.ui32FragmentationPercent);
   fprintf(pOut, " calls    : alloc %llu, free %llu, live %llu, failed %llu\n", stSt.ui64AllocCount,
           stSt.ui64FreeCount, stSt.ui64LiveCount, stSt.ui64FailCount);
   fprintf(pOut, " errors   : invalid free %llu, double free %llu, corrupted %llu\n",
           stSt.ui64InvalidFreeCount, stSt.ui64DoubleFreeCount, stSt.ui64CorruptCount);
   fprintf(pOut, " live/cls :");
   for (uiC = 0U; uiC < LITE_CLASSES; uiC++)
   {
      fprintf(pOut, " %u:%llu", g_aui32ClassSize[uiC], stSt.aui64ClassLive[uiC]);
   }
   fprintf(pOut, "  (class bytes:live blocks)\n");
#if MDS_LITE_DEBUG
   if (stSt.ui64LiveCount != 0U)
   {
      fprintf(pOut, " live blocks (allocation site):\n");
      lite_print_live(pP, pOut);
   }
#endif
   return i32Health;
}

/* ================================ self test + 20-thread benchmark =========================== */
#ifdef MDS_LITE_SELFTEST
#include <stdlib.h>
#include <time.h>

#define T_THREADS   20
#define T_SLOTS     2048
#define T_OPS       2000000
#ifndef T_BIG_EVERY
# define T_BIG_EVERY 10U
#endif

static MDS_LITE_PARTITION g_stPart;
static int g_i32UseMalloc;
static int g_i32Errors;

static uint32_t rnd(uint32_t *pS) { *pS ^= *pS << 13; *pS ^= *pS >> 17; *pS ^= *pS << 5; return *pS; }
static void *t_alloc(size_t s) { return g_i32UseMalloc ? malloc(s) : MDS_LITE_ALLOC(&g_stPart, s); }
static void t_free(void *p) { if (g_i32UseMalloc) free(p); else (void)MDS_LITE_FREE(&g_stPart, p); }

/* each thread: 90 % small 1..1024 B, 10 % big 1..65 KiB, first/last byte checked */
static void *worker(void *pArg)
{
   static __thread void *ap[T_SLOTS];
   static __thread uint32_t asz[T_SLOTS];
   uint32_t uiSeed = (uint32_t)(uintptr_t)pArg * 2654435761U + 1U;
   int i;
   for (i = 0; i < T_SLOTS; i++) ap[i] = NULL;
   for (i = 0; i < T_OPS; i++)
   {
      uint32_t k = rnd(&uiSeed) % T_SLOTS;
      if (ap[k] != NULL)
      {
         if (((unsigned char *)ap[k])[0] != (unsigned char)k || ((unsigned char *)ap[k])[asz[k] - 1U] != (unsigned char)k)
         {
            __atomic_add_fetch(&g_i32Errors, 1, __ATOMIC_RELAXED);
         }
         t_free(ap[k]);
         ap[k] = NULL;
      }
      else
      {
         uint32_t r = rnd(&uiSeed);
         uint32_t s = (T_BIG_EVERY != 0 && r % T_BIG_EVERY == 0U) ? 1025U + (r >> 8) % (64U * 1024U) : 1U + (r >> 8) % 1024U;
         ap[k] = t_alloc(s);
         if (ap[k] != NULL)
         {
            asz[k] = s;
            ((unsigned char *)ap[k])[0] = (unsigned char)k;
            ((unsigned char *)ap[k])[s - 1U] = (unsigned char)k;
         }
      }
   }
   for (i = 0; i < T_SLOTS; i++) t_free(ap[i]);
   return NULL;
}

/* monitor: health check + stats every 20 ms while the workers run; any KO is a failure */
static int g_i32Stop, g_i32MonitorKo, g_i32MonitorChecks;
static void *monitor(void *pArg)
{
   char acReason[384];
   MDS_LITE_STATS stSt;
   (void)pArg;
   while (__atomic_load_n(&g_i32Stop, __ATOMIC_ACQUIRE) == 0)
   {
      if (eINTR_MDS_LITE_Check(&g_stPart, acReason, sizeof(acReason)) != MDS_LITE_OK)
      {
         g_i32MonitorKo++;
         printf("monitor KO: %s\n", acReason);
      }
      (void)eINTR_MDS_LITE_GetStats(&g_stPart, &stSt);
      g_i32MonitorChecks++;
      usleep(20000);
   }
   return NULL;
}

static double run(int i32Malloc)
{
   pthread_t at[T_THREADS];
   pthread_t stMon;
   struct timespec a, b;
   long i;
   g_i32UseMalloc = i32Malloc;
   clock_gettime(CLOCK_MONOTONIC, &a);
   __atomic_store_n(&g_i32Stop, 0, __ATOMIC_RELEASE);
   if (i32Malloc == 0) pthread_create(&stMon, NULL, monitor, NULL);
   for (i = 0; i < T_THREADS; i++) pthread_create(&at[i], NULL, worker, (void *)(i + 1));
   for (i = 0; i < T_THREADS; i++) pthread_join(at[i], NULL);
   clock_gettime(CLOCK_MONOTONIC, &b);
   __atomic_store_n(&g_i32Stop, 1, __ATOMIC_RELEASE);
   if (i32Malloc == 0) pthread_join(stMon, NULL);
   return ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / ((double)T_THREADS * T_OPS);
}

#define EXPECT(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); i32Fail = 1; } } while (0)

int main(void)
{
   char acReason[384];
   MDS_LITE_STATS st;
   int x = 0, i32Fail = 0;
   static unsigned char aucStatic[256 * 1024] __attribute__((aligned(16)));
   MDS_LITE_PARTITION stSmall;
   void *p, *q, *r;
   double dLite, dMalloc;

   /* functional checks */
   EXPECT(eINTR_MDS_LITE_Create(&g_stPart, "mds-test", 200U << 20, 0U, NULL, 0) == MDS_LITE_OK);
   p = MDS_LITE_ALLOC(&g_stPart, 100);
   q = MDS_LITE_ALLOC(&g_stPart, 100000);
   r = MDS_LITE_ALLOC(&g_stPart, 40);
   EXPECT(p != NULL && q != NULL && r != NULL);
   EXPECT(MDS_LITE_FREE(&g_stPart, &x) == MDS_LITE_ERR_INVALID_POINTER);
   EXPECT(MDS_LITE_FREE(&g_stPart, (char *)q + 16) == MDS_LITE_ERR_INVALID_POINTER);
   EXPECT(MDS_LITE_FREE(&g_stPart, p) == MDS_LITE_OK);
   EXPECT(MDS_LITE_FREE(&g_stPart, p) == MDS_LITE_ERR_DOUBLE_FREE);
   p = MDS_LITE_REALLOC(&g_stPart, r, 5000);                 /* small -> big, content kept */
   EXPECT(p != NULL);
   printf("\n--- report: leak of 2 blocks + caller errors (expect KO) ---\n");
   EXPECT(eINTR_MDS_LITE_PrintReport(&g_stPart, stdout) == MDS_LITE_ERR_CORRUPTED);
   memset((char *)q + 100000, 0x41, 64);                     /* overrun into the next header */
   EXPECT(eINTR_MDS_LITE_Check(&g_stPart, acReason, sizeof(acReason)) == MDS_LITE_ERR_CORRUPTED);
   printf("\ncheck after overrun: %s\n", acReason);
   EXPECT(MDS_LITE_FREE(&g_stPart, q) == MDS_LITE_ERR_CORRUPTED);
   eINTR_MDS_LITE_Destroy(&g_stPart);

   /* static partition: exhaustion -> NULL, partition stays usable */
   EXPECT(eINTR_MDS_LITE_Create(&stSmall, "mds-static", sizeof(aucStatic), 0U, aucStatic, 0) == MDS_LITE_OK);
   p = MDS_LITE_ALLOC(&stSmall, 300U * 1024U);
   q = MDS_LITE_ALLOC(&stSmall, 100U * 1024U);
   EXPECT(p == NULL && q != NULL);
   EXPECT(MDS_LITE_FREE(&stSmall, q) == MDS_LITE_OK);
   EXPECT(eINTR_MDS_LITE_Check(&stSmall, acReason, sizeof(acReason)) == MDS_LITE_OK);
   eINTR_MDS_LITE_Destroy(&stSmall);
   printf("\nfunctional checks: %s\n", i32Fail ? "FAILED" : "pass");

   /* 20-thread benchmark: lite vs glibc malloc */
   EXPECT(eINTR_MDS_LITE_Create(&g_stPart, "mds-bench", 200U << 20, 0U, NULL, 0) == MDS_LITE_OK);
   dLite = run(0);
   printf("\n--- report after 20-thread run (expect OK, live 0) ---\n");
   EXPECT(eINTR_MDS_LITE_PrintReport(&g_stPart, stdout) == MDS_LITE_OK);
   EXPECT(eINTR_MDS_LITE_GetStats(&g_stPart, &st) == MDS_LITE_OK && st.ui64LiveCount == 0U && st.ui64FailCount == 0U);
   eINTR_MDS_LITE_Destroy(&g_stPart);
   dMalloc = run(1);
   printf("\nlite  : %.1f ns/op  (20 threads, 90%% 1..1024 B, 10%% 1..65 KiB)\n", dLite);
   printf("malloc: %.1f ns/op\n", dMalloc);
   printf("monitor: %d health checks during the run, %d KO\n", g_i32MonitorChecks, g_i32MonitorKo);
   i32Fail |= (g_i32MonitorKo != 0);
   printf("content errors %d -> %s\n", g_i32Errors, (g_i32Errors || i32Fail) ? "FAILED" : "PASSED");
   return (g_i32Errors || i32Fail) ? 1 : 0;
}
#endif
