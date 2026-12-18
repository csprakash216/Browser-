/******************************************************************************
 * File Name    : mds_curl_usage_demo.c
 * Module       : INTR_MDS_CURL usage demo (v1.4.6.10)
 * Description  : Which public function to use for which job, one function
 *                per case:
 *                  1. Initialize (default or low-bandwidth profile)
 *                  2. One URL, blocking ............ MDS_CURL_CollectionStart
 *                  3. Ten URLs, input order ......... MDS_CURL_CollectionStartMultiple
 *                  4. Ten URLs, completion order .... MDS_CURL_CollectionStartMultipleAsCompleted
 *                  5. Async: Submit, GetState, Wait / Cancel / Release
 *                  6. Property layer ................ MDS_CURL_AdapterCollectListAsCompleted
 *                  7. Conditional GET (304, no body on an unchanged EPG)
 *                  8. Several threads at the same time
 *                  9. ClearCache (soft reset) and Shutdown
 * Build        : cc -std=gnu11 -Iinclude examples/mds_curl_usage_demo.c \
 *                   -Lbuild/release -lmds_curl -lcurl -lpthread -o usage_demo
 * Run          : ./usage_demo [base URL] [lowbw]
 *                base URL defaults to http://127.0.0.1:18800 (the local
 *                test server tests/v1469_test_server.py: /fast, /slow,
 *                /gzip40, /echo). "lowbw" selects the low-bandwidth profile.
 ******************************************************************************/
#include "mds_curl.h"
#include "mds_curl_adapter.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define DEMO_URL_CAPACITY 256u
#define DEMO_BASE_CAPACITY 192u   /* base + the longest path always fits a URL buffer */
#define DEMO_BATCH_SIZE   10u
#define DEMO_THREAD_COUNT 4u

static char acDemoBaseUrl[DEMO_BASE_CAPACITY] = "http://127.0.0.1:18800";

/* Builds "<base><path>" into pcUrl. */
static const char *DemoUrl(char *pcUrl, size_t uCapacity, const char *pccPath)
{
   (void)snprintf(pcUrl, uCapacity, "%s%s", acDemoBaseUrl, pccPath);
   return pcUrl;
}

/* Prints one response the same way for every case. */
static void DemoPrintResponse(const char *pccCase, int i32Result, const MDS_CURL_CollectionResponse *pstResponse)
{
   if (NULL == pstResponse)
   {
      /* No response: the request was never accepted (bad argument, queue
         full, not initialized, shutting down, out of memory). */
      (void)printf("[%s] %s, no response\n", pccCase, MDS_CURL_ResultName(i32Result));
      return;
   }
   (void)printf("[%s] %s http=%ld body=%zu bytes type=%s retries=%u%s%s\n", pccCase, MDS_CURL_ResultName(i32Result),
      pstResponse->httpStatusCode, pstResponse->responseBodySize, pstResponse->contentType, pstResponse->retryCount,
      ('\0' != pstResponse->errorMessage[0]) ? " error=" : "", pstResponse->errorMessage);
}

/* ---------------------------------------------------------------- 1 */
/* Default configuration, or the low-bandwidth profile for a 1-2 KB/s link
   (measured in the v1.4.6.10 slow-link tests). Call once at start-up. */
static int DemoInitialize(int i32LowBandwidth)
{
   MDS_CURL_Configuration stConfiguration;

   if (0 == i32LowBandwidth)
   {
      return MDS_CURL_Initialize();
   }
   (void)MDS_CURL_ConfigurationGetDefaults(&stConfiguration);
   stConfiguration.maximumActiveTransfers = 4u;           /* split the link fewer ways          */
   stConfiguration.transferTimeoutMilliseconds = 120000u; /* let a slow but moving download end */
   stConfiguration.requestDeadlineMilliseconds = 300000u; /* deadline above the transfer timeout */
   stConfiguration.pendingTimeoutMilliseconds = 300000u;  /* needed when fewer transfers run    */
   stConfiguration.queueWaitTimeoutMilliseconds = 300000u;
   stConfiguration.connectTimeoutMilliseconds = 15000u;   /* slow DNS / TLS handshake           */
   return MDS_CURL_InitializeWithConfiguration(&stConfiguration);
}

/* ---------------------------------------------------------------- 2 */
/* One URL, blocking: the simplest call. The caller owns the response. */
static void DemoOneUrl(void)
{
   char acUrl[DEMO_URL_CAPACITY];
   MDS_CURL_CollectionRequest stRequest;
   MDS_CURL_CollectionResponse *pstResponse = NULL;
   int i32Result = 0;

   (void)memset(&stRequest, 0, sizeof(stRequest));                    /* zero = module defaults */
   stRequest.requestUrl = DemoUrl(acUrl, sizeof(acUrl), "/gzip40");
   stRequest.httpMethod = MDS_CURL_HTTP_METHOD_GET;
   stRequest.expectedContentType = MDS_CURL_CONTENT_TYPE_XML;

   i32Result = MDS_CURL_CollectionStart(&stRequest, &pstResponse);
   DemoPrintResponse("1 URL", i32Result, pstResponse);
   /* SUCCESS means the transport worked: still check the HTTP status. */
   if ((MDS_CURL_SUCCESS == i32Result) && (200 == pstResponse->httpStatusCode))
   {
      /* use pstResponse->responseBody / responseBodySize here */
   }
   MDS_CURL_CollectionResponseDestroy(pstResponse);                    /* always, NULL is fine */
}

/* ---------------------------------------------------------------- 3 */
/* Ten URLs, one blocking call, results in INPUT order. */
static void DemoTenUrlsInOrder(void)
{
   char aacUrls[DEMO_BATCH_SIZE][DEMO_URL_CAPACITY];
   MDS_CURL_CollectionRequest astRequests[DEMO_BATCH_SIZE];
   MDS_CURL_CollectionResponse *apstResponses[DEMO_BATCH_SIZE];
   int ai32Results[DEMO_BATCH_SIZE];
   size_t uIndex = 0u;
   int i32Overall = 0;

   (void)memset(astRequests, 0, sizeof(astRequests));
   for (uIndex = 0u; DEMO_BATCH_SIZE > uIndex; uIndex++)
   {
      astRequests[uIndex].requestUrl = DemoUrl(aacUrls[uIndex], DEMO_URL_CAPACITY, (0u == uIndex) ? "/slow" : "/fast");
   }
   i32Overall = MDS_CURL_CollectionStartMultiple(astRequests, DEMO_BATCH_SIZE, apstResponses, ai32Results);
   (void)printf("[10 URLs, input order] overall %s\n", MDS_CURL_ResultName(i32Overall));
   for (uIndex = 0u; DEMO_BATCH_SIZE > uIndex; uIndex++)
   {
      DemoPrintResponse(astRequests[uIndex].requestUrl, ai32Results[uIndex], apstResponses[uIndex]);
      MDS_CURL_CollectionResponseDestroy(apstResponses[uIndex]);
   }
}

/* ---------------------------------------------------------------- 4 */
/* Ten URLs, each response handed over as soon as it finishes. Runs on the
   calling thread; the callback owns the response. */
static void DemoCompletion(void *pContext, size_t uRequestIndex, int i32Result, MDS_CURL_CollectionResponse *pstResponse)
{
   char acName[64];

   (void)pContext;
   (void)snprintf(acName, sizeof(acName), "as completed #%zu", uRequestIndex);
   DemoPrintResponse(acName, i32Result, pstResponse);
   MDS_CURL_CollectionResponseDestroy(pstResponse);
}

static void DemoTenUrlsAsCompleted(void)
{
   char aacUrls[DEMO_BATCH_SIZE][DEMO_URL_CAPACITY];
   MDS_CURL_CollectionRequest astRequests[DEMO_BATCH_SIZE];
   int ai32Results[DEMO_BATCH_SIZE];
   size_t uIndex = 0u;
   int i32Overall = 0;

   (void)memset(astRequests, 0, sizeof(astRequests));
   for (uIndex = 0u; DEMO_BATCH_SIZE > uIndex; uIndex++)
   {
      astRequests[uIndex].requestUrl = DemoUrl(aacUrls[uIndex], DEMO_URL_CAPACITY, (0u == uIndex) ? "/slow" : "/fast");
   }
   /* The slow #0 is delivered last; #1..#9 do not wait for it. */
   i32Overall = MDS_CURL_CollectionStartMultipleAsCompleted(astRequests, DEMO_BATCH_SIZE, DemoCompletion, NULL, ai32Results);
   (void)printf("[10 URLs, completion order] overall %s\n", MDS_CURL_ResultName(i32Overall));
}

/* ---------------------------------------------------------------- 5 */
/* Async: Submit returns an id at once. Every accepted id needs exactly one
   CollectionWait OR CollectionRelease. */
static void DemoAsync(void)
{
   char acUrl[DEMO_URL_CAPACITY];
   MDS_CURL_CollectionRequest stRequest;
   MDS_CURL_CollectionResponse *pstResponse = NULL;
   MDS_CURL_RequestState enState = MDS_CURL_REQUEST_STATE_CREATED;
   MDS_CURL_PendingReason enReason = MDS_CURL_PENDING_REASON_NONE;
   uint64_t ui64Id = 0u;
   int i32Result = 0;

   (void)memset(&stRequest, 0, sizeof(stRequest));
   stRequest.requestUrl = DemoUrl(acUrl, sizeof(acUrl), "/slow");

   /* a) Submit, do other work, check progress, then Wait. */
   if (MDS_CURL_SUCCESS == MDS_CURL_CollectionSubmit(&stRequest, &ui64Id))
   {
      if (MDS_CURL_SUCCESS == MDS_CURL_CollectionGetState(ui64Id, &enState, &enReason))
      {
         (void)printf("[async] id %llu is %s (%s)\n", (unsigned long long)ui64Id, MDS_CURL_RequestStateName(enState),
            MDS_CURL_PendingReasonName(enReason));
      }
      i32Result = MDS_CURL_CollectionWait(ui64Id, &pstResponse);
      DemoPrintResponse("async submit + wait", i32Result, pstResponse);
      MDS_CURL_CollectionResponseDestroy(pstResponse);
      pstResponse = NULL;
   }

   /* b) Cancel from any thread (e.g. the user left the screen), then Wait:
         the result is CANCELLED. */
   if (MDS_CURL_SUCCESS == MDS_CURL_CollectionSubmit(&stRequest, &ui64Id))
   {
      (void)MDS_CURL_CollectionCancel(ui64Id);
      i32Result = MDS_CURL_CollectionWait(ui64Id, &pstResponse);
      DemoPrintResponse("async cancel + wait", i32Result, pstResponse);
      MDS_CURL_CollectionResponseDestroy(pstResponse);
      pstResponse = NULL;
   }

   /* c) Fire and forget: nobody needs the answer (a report, a ping).
         0 = let it finish, 1 = also cancel it. The module frees it. */
   if (MDS_CURL_SUCCESS == MDS_CURL_CollectionSubmit(&stRequest, &ui64Id))
   {
      (void)printf("[async release] %s\n", MDS_CURL_ResultName(MDS_CURL_CollectionRelease(ui64Id, 0)));
   }
}

/* ---------------------------------------------------------------- 6 */
/* Property layer: the module calls fillRequest / deliverResponse for each
   proprietary object; deliverResponse runs as each request finishes. */
typedef struct
{
   char acUrl[DEMO_URL_CAPACITY];
   long lHttpStatus;
   size_t uBodySize;
} DemoProperty;

static int DemoFillRequest(void *pPropertyRequest, MDS_CURL_CollectionRequest *pstRequest)
{
   pstRequest->requestUrl = ((DemoProperty *)pPropertyRequest)->acUrl;   /* request arrives zeroed */
   return 0;
}

static int DemoDeliverResponse(void *pPropertyRequest, MDS_CURL_CollectionResponse *pstResponse)
{
   DemoProperty *pstProperty = (DemoProperty *)pPropertyRequest;

   pstProperty->lHttpStatus = pstResponse->httpStatusCode;
   pstProperty->uBodySize = pstResponse->responseBodySize;
   /* Copy the body here if needed: the adapter destroys the response after this returns. */
   return 0;
}

static void DemoAdapter(void)
{
   DemoProperty astProperties[3];
   void *apProperties[3] = { &astProperties[0], &astProperties[1], &astProperties[2] };
   int ai32Results[3];
   MDS_CURL_AdapterOperations stOperations;
   size_t uIndex = 0u;
   int i32Overall = 0;

   (void)memset(astProperties, 0, sizeof(astProperties));
   (void)DemoUrl(astProperties[0].acUrl, DEMO_URL_CAPACITY, "/slow");
   (void)DemoUrl(astProperties[1].acUrl, DEMO_URL_CAPACITY, "/fast");
   (void)DemoUrl(astProperties[2].acUrl, DEMO_URL_CAPACITY, "/gzip40");
   (void)memset(&stOperations, 0, sizeof(stOperations));
   stOperations.fillRequest = DemoFillRequest;
   stOperations.deliverResponse = DemoDeliverResponse;
   /* stOperations.releaseRequest: only if fillRequest allocated something. */

   i32Overall = MDS_CURL_AdapterCollectListAsCompleted(&stOperations, apProperties, 3u, ai32Results);
   for (uIndex = 0u; 3u > uIndex; uIndex++)
   {
      (void)printf("[adapter] %s -> %s http=%ld body=%zu\n", astProperties[uIndex].acUrl, MDS_CURL_ResultName(ai32Results[uIndex]),
         astProperties[uIndex].lHttpStatus, astProperties[uIndex].uBodySize);
   }
   (void)printf("[adapter] overall %s\n", MDS_CURL_ResultName(i32Overall));
}

/* ---------------------------------------------------------------- 7 */
/* Conditional GET: send the ETag / Last-Modified of the copy you have; an
   unchanged EPG comes back as 304 with no body (saves a slow link). */
static void DemoConditionalGet(const char *pccEtag)
{
   char acUrl[DEMO_URL_CAPACITY];
   char acHeader[160];
   const char *apccHeaders[2];
   MDS_CURL_CollectionRequest stRequest;
   MDS_CURL_CollectionResponse *pstResponse = NULL;
   int i32Result = 0;

   (void)snprintf(acHeader, sizeof(acHeader), "If-None-Match: %s", pccEtag);
   apccHeaders[0] = acHeader;
   apccHeaders[1] = "Accept: application/xml";
   (void)memset(&stRequest, 0, sizeof(stRequest));
   stRequest.requestUrl = DemoUrl(acUrl, sizeof(acUrl), "/gzip40");
   stRequest.requestHeaders = apccHeaders;
   stRequest.requestHeaderCount = 2u;

   i32Result = MDS_CURL_CollectionStart(&stRequest, &pstResponse);
   DemoPrintResponse("conditional GET", i32Result, pstResponse);
   if ((MDS_CURL_SUCCESS == i32Result) && (304 == pstResponse->httpStatusCode))
   {
      /* unchanged: keep the cached copy */
   }
   MDS_CURL_CollectionResponseDestroy(pstResponse);
}

/* ---------------------------------------------------------------- 8 */
/* Any thread may call the API at the same time; no extra locking needed. */
static void *DemoWorker(void *pArgument)
{
   char acUrl[DEMO_URL_CAPACITY];
   char acName[32];
   MDS_CURL_CollectionRequest stRequest;
   MDS_CURL_CollectionResponse *pstResponse = NULL;
   int i32Result = 0;

   (void)memset(&stRequest, 0, sizeof(stRequest));
   stRequest.requestUrl = DemoUrl(acUrl, sizeof(acUrl), "/fast");
   i32Result = MDS_CURL_CollectionStart(&stRequest, &pstResponse);
   (void)snprintf(acName, sizeof(acName), "thread %zu", (size_t)pArgument);
   DemoPrintResponse(acName, i32Result, pstResponse);
   MDS_CURL_CollectionResponseDestroy(pstResponse);
   return NULL;
}

static void DemoThreads(void)
{
   pthread_t astThreads[DEMO_THREAD_COUNT];
   size_t uIndex = 0u;

   for (uIndex = 0u; DEMO_THREAD_COUNT > uIndex; uIndex++)
   {
      (void)pthread_create(&astThreads[uIndex], NULL, DemoWorker, (void *)uIndex);
   }
   for (uIndex = 0u; DEMO_THREAD_COUNT > uIndex; uIndex++)
   {
      (void)pthread_join(astThreads[uIndex], NULL);
   }
}

/* ---------------------------------------------------------------- 9 */
int main(int argc, char **argv)
{
   int i32LowBandwidth = 0;
   int i32Index = 0;

   for (i32Index = 1; i32Index < argc; i32Index++)
   {
      if (0 == strcmp(argv[i32Index], "lowbw"))
      {
         i32LowBandwidth = 1;
      }
      else
      {
         (void)snprintf(acDemoBaseUrl, sizeof(acDemoBaseUrl), "%s", argv[i32Index]);
      }
   }
   if (MDS_CURL_SUCCESS != DemoInitialize(i32LowBandwidth))
   {
      (void)printf("initialize failed\n");
      return 1;
   }
   DemoOneUrl();
   DemoTenUrlsInOrder();
   DemoTenUrlsAsCompleted();
   DemoAsync();
   DemoAdapter();
   DemoConditionalGet("\"epg-v42\"");
   DemoThreads();

   /* Soft reset (e.g. after a network or region change): cancels everything
      in flight and drops connections, DNS and TLS caches. Blocking; never
      call it from the log callback. */
   (void)printf("[clear cache] %s\n", MDS_CURL_ResultName(MDS_CURL_ClearCache()));

   MDS_CURL_Shutdown();   /* once, at exit; responses already taken stay valid */
   return 0;
}
