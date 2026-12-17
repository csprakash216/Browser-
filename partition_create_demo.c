/*
 * File: partition_create_demo.c
 *
 * Purpose:
 *    Every way to create an eINTR MDS Memory v4 partition, step by step:
 *       1. mmap LAZY      - RAM is taken only when blocks are written (default)
 *       2. mmap PREFAULT  - all pages committed at creation (fail early, flat latency)
 *       3. STATIC         - caller buffer (.bss), no mmap (small / early-boot partitions)
 *       4. exact bytes    - szHeapSizeBytes instead of MiB
 *       5. size table     - 10, 20, 60, 100, 200 MiB
 *       6. OOM hook       - reclaim callback + maximum allocation size
 *    Each partition is used (alloc / free), health-checked and destroyed.
 *
 * Build (inside mds_memory_v4):
 *    make
 *    cc -std=c99 -D_GNU_SOURCE -O2 -Iinclude examples/partition_create_demo.c \
 *       build/release/libeintr_mds_mem.a -pthread -o partition_create_demo
 */
#include "eintr_mds_mem.h"
#include <stdio.h>
#include <string.h>

#define DEMO_STATIC_HEAP_BYTES (64U * 1024U)  /* heap of the STATIC partition, bytes */
#define DEMO_STATIC_SLACK      (4U * 1024U)   /* room for end marker + alignment, bytes */
#define DEMO_EXACT_HEAP_BYTES  (300U * 1024U) /* heap of the exact-size partition, bytes */
#define DEMO_MAX_ALLOCATION    (2U * 1024U * 1024U)

/* .bss buffer for the STATIC partition: 8-byte aligned via unsigned long long elements */
static unsigned long long g_aui64StaticBuffer[(DEMO_STATIC_HEAP_BYTES + DEMO_STATIC_SLACK) /
                                              sizeof(unsigned long long)];

/* application cache the reclaim hook may drop */
static void *g_pEpgCache = NULL;

/*
 * Function: demo_reclaim
 * Purpose: called WITHOUT any lock when an allocation found the partition full;
 *          frees memory, then the allocator retries the request once.
 */
static void demo_reclaim(INTR_MDS_MEM_PARTITION *pPartition, size_t szRequestedSize,
                         void *pContext)
{
   (void)pContext;
   (void)printf("      [reclaim] %lu bytes needed -> dropping EPG cache\n",
                (unsigned long)szRequestedSize);
   INTR_MDS_MEM_FREE_AND_NULL(pPartition, g_pEpgCache);
}

/*
 * Function: demo_use_and_check
 * Purpose: allocates a few blocks, prints the statistics and the health status, frees.
 */
static void demo_use_and_check(INTR_MDS_MEM_PARTITION *pPartition, size_t szBlockSize)
{
   INTR_MDS_MEM_HEALTH_REPORT stReport;
   void *apBlocks[4];
   uint32_t ui32Index;

   /* four blocks; each is written so a LAZY partition really takes RAM for it */
   for(ui32Index = 0U; INTR_MDS_MEM_IS_LESS_THAN(ui32Index, 4U); ui32Index++)
   {
      apBlocks[ui32Index] = INTR_MDS_MEM_ALLOC(pPartition, szBlockSize);
      if(ISNOTNULL(apBlocks[ui32Index]))
      {
         (void)memset(apBlocks[ui32Index], 0x5A, szBlockSize);
      }
   }
   /* health check: full heap walk -> STATUS OK / KO + usage line */
   if(INTR_MDS_MEM_IS_EQUAL(eINTR_MDS_MEM_HealthCheck(pPartition, &stReport), INTR_MDS_MEM_SUCCESS))
   {
      (void)printf("      heap %llu B, used %llu B (%u %%), live %llu, status %s\n",
                   stReport.stStatistics.ui64HeapSizeBytes,
                   stReport.stStatistics.ui64CurrentAllocatedBytes,
                   (unsigned int)stReport.stStatistics.ui32HeapUsePercent,
                   stReport.stStatistics.ui64ActiveAllocationCount,
                   INTR_MDS_MEM_IS_EQUAL(stReport.eStatus, INTR_MDS_MEM_HEALTH_OK) ? "OK" : "KO");
   }
   /* release: FREE_AND_NULL clears the pointer, a second call would be a harmless NULL free */
   for(ui32Index = 0U; INTR_MDS_MEM_IS_LESS_THAN(ui32Index, 4U); ui32Index++)
   {
      INTR_MDS_MEM_FREE_AND_NULL(pPartition, apBlocks[ui32Index]);
   }
}

/*
 * Function: demo_create
 * Purpose: one creation call with the common steps; returns NULL on failure (reason printed).
 */
static INTR_MDS_MEM_PARTITION *demo_create(const INTR_MDS_MEM_CONFIG *pConfig)
{
   INTR_MDS_MEM_PARTITION *pPartition = NULL;
   int i32Result = eINTR_MDS_MEM_Create(pConfig, &pPartition);

   /* creation refused: nothing was kept (no mapping, no slot) */
   if(INTR_MDS_MEM_IS_NOT_EQUAL(i32Result, INTR_MDS_MEM_SUCCESS))
   {
      (void)printf("      create '%s' failed: %s\n", pConfig->pPartitionName,
                   eINTR_MDS_MEM_ResultName(i32Result));
      return NULL;
   }
   return pPartition;
}

int main(void)
{
   static const uint32_t aui32SizesMb[] = {10U, 20U, 60U, 100U, 200U};
   INTR_MDS_MEM_CONFIG stConfig;
   INTR_MDS_MEM_PARTITION *pPartition;
   size_t szRegionBytes = 0U;
   uint32_t ui32Index;
   void *pBig;

   /* step 0: module once per process (NULL sink = messages to stderr) */
   (void)eINTR_MDS_MEM_Initialize(NULL, NULL);

   /* 1. mmap LAZY ------------------------------------------------------------------------ */
   (void)printf("1. mmap LAZY, 60 MiB\n");
   (void)eINTR_MDS_MEM_InitConfig(&stConfig);              /* defaults: LAZY, 16 MiB reserve */
   stConfig.pPartitionName = "app-lazy";
   stConfig.ui32HeapSizeMb = 60U;
   stConfig.eRegionType = INTR_MDS_MEM_REGION_MMAP_LAZY;
   pPartition = demo_create(&stConfig);
   if(ISNOTNULL(pPartition))
   {
      demo_use_and_check(pPartition, 1024U * 1024U);
      (void)eINTR_MDS_MEM_Destroy(pPartition);
   }

   /* 2. mmap PREFAULT -------------------------------------------------------------------- */
   (void)printf("2. mmap PREFAULT, 20 MiB (MemAvailable checked before any page is touched)\n");
   (void)eINTR_MDS_MEM_InitConfig(&stConfig);
   stConfig.pPartitionName = "records-prefault";
   stConfig.ui32HeapSizeMb = 20U;
   stConfig.eRegionType = INTR_MDS_MEM_REGION_MMAP_PREFAULT;
   stConfig.ui32SystemReserveMb = 32U;                      /* keep 32 MiB for the system */
   pPartition = demo_create(&stConfig);
   if(ISNOTNULL(pPartition))
   {
      demo_use_and_check(pPartition, 4096U);
      (void)eINTR_MDS_MEM_Destroy(pPartition);
   }

   /* 3. STATIC buffer ------------------------------------------------------------------------ */
   (void)eINTR_MDS_MEM_RegionBytes(DEMO_STATIC_HEAP_BYTES, &szRegionBytes);
   (void)printf("3. STATIC .bss buffer, 64 KiB heap (buffer %lu B; RegionBytes suggests %lu B)\n",
                (unsigned long)sizeof(g_aui64StaticBuffer), (unsigned long)szRegionBytes);
   (void)eINTR_MDS_MEM_InitConfig(&stConfig);
   stConfig.pPartitionName = "boot-static";
   stConfig.szHeapSizeBytes = DEMO_STATIC_HEAP_BYTES;
   stConfig.eRegionType = INTR_MDS_MEM_REGION_STATIC;
   stConfig.pStaticMemory = g_aui64StaticBuffer;          /* caller owns it, must outlive it */
   stConfig.szStaticMemorySize = sizeof(g_aui64StaticBuffer);
   pPartition = demo_create(&stConfig);
   if(ISNOTNULL(pPartition))
   {
      demo_use_and_check(pPartition, 1000U);
      (void)eINTR_MDS_MEM_Destroy(pPartition);
   }

   /* 4. exact byte size ---------------------------------------------------------------------- */
   (void)printf("4. exact size: 300 KiB heap\n");
   (void)eINTR_MDS_MEM_InitConfig(&stConfig);
   stConfig.pPartitionName = "dial-exact";
   stConfig.szHeapSizeBytes = DEMO_EXACT_HEAP_BYTES;       /* overrides ui32HeapSizeMb */
   pPartition = demo_create(&stConfig);
   if(ISNOTNULL(pPartition))
   {
      demo_use_and_check(pPartition, 32U * 1024U);
      (void)eINTR_MDS_MEM_Destroy(pPartition);
   }

   /* 5. size table ---------------------------------------------------------------------------- */
   (void)printf("5. sizes 10 / 20 / 60 / 100 / 200 MiB (LAZY)\n");
   for(ui32Index = 0U; INTR_MDS_MEM_IS_LESS_THAN(ui32Index, 5U); ui32Index++)
   {
      char acName[16];

      (void)snprintf(acName, sizeof(acName), "size-%umb", (unsigned int)aui32SizesMb[ui32Index]);
      (void)eINTR_MDS_MEM_InitConfig(&stConfig);
      stConfig.pPartitionName = acName;
      stConfig.ui32HeapSizeMb = aui32SizesMb[ui32Index];
      pPartition = demo_create(&stConfig);
      if(ISNOTNULL(pPartition))
      {
         /* each of the 4 blocks takes 20 % of the heap */
         demo_use_and_check(pPartition, (size_t)aui32SizesMb[ui32Index] * INTR_MDS_MEM_BYTES_PER_MB / 5U);
         (void)eINTR_MDS_MEM_Destroy(pPartition);
      }
   }

   /* 6. OOM hook + maximum allocation ------------------------------------------------------ */
   (void)printf("6. 8 MiB partition with reclaim hook and 2 MiB allocation limit\n");
   (void)eINTR_MDS_MEM_InitConfig(&stConfig);
   stConfig.pPartitionName = "epg-oom";
   stConfig.ui32HeapSizeMb = 8U;
   stConfig.szMaximumAllocationSize = DEMO_MAX_ALLOCATION;
   stConfig.pfnReclaim = demo_reclaim;
   pPartition = demo_create(&stConfig);
   if(ISNOTNULL(pPartition))
   {
      void *apFill[3];

      g_pEpgCache = INTR_MDS_MEM_ALLOC(pPartition, DEMO_MAX_ALLOCATION);   /* 2 MiB cache */
      for(ui32Index = 0U; INTR_MDS_MEM_IS_LESS_THAN(ui32Index, 3U); ui32Index++)
      {
         apFill[ui32Index] = INTR_MDS_MEM_ALLOC(pPartition, DEMO_MAX_ALLOCATION); /* 6 MiB more */
      }
      pBig = INTR_MDS_MEM_ALLOC(pPartition, DEMO_MAX_ALLOCATION);    /* full -> hook -> retry */
      (void)printf("      2 MiB block after reclaim: %s\n", ISNOTNULL(pBig) ? "allocated" : "NULL");
      /* allocate first, read the per-thread reason afterwards (argument order is unspecified) */
      pBig = INTR_MDS_MEM_ALLOC(pPartition, 2U * DEMO_MAX_ALLOCATION);
      (void)printf("      4 MiB request (above limit): %s (%s)\n", ISNULL(pBig) ? "refused" : "allocated",
                   eINTR_MDS_MEM_ResultName(eINTR_MDS_MEM_GetLastResult()));
      INTR_MDS_MEM_FREE_AND_NULL(pPartition, pBig);
      for(ui32Index = 0U; INTR_MDS_MEM_IS_LESS_THAN(ui32Index, 3U); ui32Index++)
      {
         INTR_MDS_MEM_FREE_AND_NULL(pPartition, apFill[ui32Index]);
      }
      (void)eINTR_MDS_MEM_Destroy(pPartition);
   }

   /* last step: destroys anything left and unmaps every region */
   (void)eINTR_MDS_MEM_Deinitialize();
   return 0;
}
