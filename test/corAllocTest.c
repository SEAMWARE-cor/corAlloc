//
// FILE            corAllocTest.c
//
// AUTHOR          Ken Zangelin
//
// Copyright 2026 Seamware
// SPDX-License-Identifier: Apache-2.0
//
#define _DEFAULT_SOURCE                 // usleep
#include <pthread.h>                    // pthread_create
#include <stdint.h>                     // uintptr_t
#include <string.h>                     // memset

#include "corBase/corUnitTest.h"        // COR_TEST, COR_CHECK*
#include "corBase/corMemory.h"          // corMemoryWaitSet
#include "corAlloc/corAlloc.h"
#include "corAlloc/corAllocPrintf.h"    // corAllocPrintf
#include "corAlloc/corAllocRealloc.h"   // corAllocRealloc
#include "corAlloc/version.h"           // corAllocVersion

#include "mocks.h"                      // mallocMock, callocMock


static int         errors    = 0;
static const char* errorText = NULL;

static void errorHook(CorAlloc* kaP, CorAllocStatus status, char* errorString, void* vP)
{
  (void) kaP;
  (void) vP;
  COR_CHECK_INT(status, CorAllocAllocError);
  errorText = errorString;
  ++errors;
}


static bool zeroes(const char* p, int size)
{
  for (int ix = 0; ix < size; ix++)
  {
    if (p[ix] != 0)
      return false;
  }
  return true;
}


COR_TEST(allocations)                                                   // aligned, zeroed, apart - from the caller's buffer, then from malloc's
{
  CorAlloc ka;
  char     buf[1001];
  char*    v[300];

  for (int skew = 0; skew < 8; skew++)
  {
    memset(buf, 'x', sizeof(buf));
    corAllocBufferInit(&ka, &buf[skew], 900, 512, NULL, "test");
    for (int ix = 0; ix < 300; ix++)
    {
      v[ix] = corAlloc(&ka, 1 + ix % 100);
      COR_CHECK_INT((uintptr_t) v[ix] % 8, 0);
      COR_CHECK(zeroes(v[ix], 1 + ix % 100));
      memset(v[ix], 1 + ix % 120, 1 + ix % 100);
    }
    for (int ix = 0; ix < 300; ix++)
      COR_CHECK((v[ix][0] == 1 + ix % 120) && (v[ix][ix % 100] == 1 + ix % 120));
    COR_CHECK_INT(buf[skew + 900], 'x');
    corAllocBufferReset(&ka, true);
    COR_CHECK(zeroes(&buf[skew], 900));
    COR_CHECK_INT(ka.bytesUsed, 0);
    corAllocBufferReset(&ka, false);
  }
}


COR_TEST(notZeroed)                                                     // corAllocNoZero: as it is
{
  CorAlloc ka;
  char     buf[256];

  memset(buf, 'x', sizeof(buf));
  corAllocBufferInit(&ka, buf, sizeof(buf), 512, NULL, "test");
  COR_CHECK_INT(corAllocNoZero(&ka, 16)[15], 'x');
  COR_CHECK_INT(corAlloc(&ka, 16)[15], 0);
  COR_CHECK(corAllocNoZero(&ka, 300) != NULL);                          // a chunk of malloc's
  corAllocBufferReset(&ka, false);
}


COR_TEST(bufferSmallerThanItsSkew)
{
  CorAlloc ka;
  char     buf[16];

  corAllocBufferInit(&ka, &buf[(9 - (uintptr_t) buf % 8) % 8], 2, 512, NULL, "test");
  memset(corAlloc(&ka, 8), 1, 8);
  corAllocBufferReset(&ka, false);
  corAllocBufferInit(&ka, NULL, 0, 512, NULL, "test");                  // no buffer at all
  memset(corAlloc(&ka, 8), 1, 8);
  corAllocBufferReset(&ka, true);
  memset(corAlloc(&ka, 8), 1, 8);
  corAllocBufferReset(&ka, false);
  COR_CHECK(ka.allocList == NULL);
}


COR_TEST(larger)                                                        // than a chunk: a buffer of its own, and the chunk goes on
{
  CorAlloc ka;
  char     buf[64];

  corAllocBufferInit(&ka, buf, sizeof(buf), 128, NULL, "test");
  char* aP = corAlloc(&ka, 8);
  char* bP = corAlloc(&ka, 10000);
  char* cP = corAlloc(&ka, 8);
  COR_CHECK(cP == aP + 8);
  COR_CHECK(zeroes(bP, 10000));
  memset(bP, 1, 10000);
  memset(corAlloc(&ka, 10000), 1, 10000);
  COR_CHECK_INT(ka.bytesUsed, 20016);
  corAllocBufferReset(&ka, false);
}


COR_TEST(chunksSmallerThanTheirHeader)
{
  for (int allocSize = 0; allocSize <= 40; allocSize++)
  {
    CorAlloc ka;
    char     buf[8];

    corAllocBufferInit(&ka, buf, sizeof(buf), allocSize, NULL, "test");
    for (int size = 1; size <= 40; size++)
    {
      char* p = corAlloc(&ka, size);

      if (COR_CHECK(p != NULL))
        memset(p, 1, size);
    }
    corAllocBufferReset(&ka, false);
  }
}


COR_TEST(moreThanThereIs)                                               // a size that wraps when it is rounded up
{
  CorAlloc ka;
  char     buf[64];

  corAllocBufferInit(&ka, buf, sizeof(buf), 128, errorHook, "test");
  COR_CHECK(corAlloc(&ka, ~0ULL) == NULL);
  COR_CHECK(corAlloc(&ka, ~0ULL - 7) == NULL);
  COR_CHECK(corAlloc(&ka, ~0ULL - 16) == NULL);
  COR_CHECK_INT(errors, 3);
}


#if defined(__linux__)    // mocks
static int  mallocs    = 0;
static int  mallocFrom = 0;                                             // malloc fails until this call

static void* mallocLater(size_t size)
{
  return (++mallocs < mallocFrom) ? NULL : __real_malloc(size);
}

static void* noCalloc(size_t n, size_t size)
{
  (void) n;
  (void) size;
  return NULL;
}


COR_TEST(outOfMemory)
{
  CorAlloc ka;
  char     buf[64];

  corAllocBufferInit(&ka, buf, sizeof(buf), 128, errorHook, "test");
  corAlloc(&ka, 40);                                                    // 24 bytes left, or fewer

  callocMock = noCalloc;
  COR_CHECK(corAlloc(&ka, 500) == NULL);
  callocMock = NULL;
  COR_CHECK_INT(errors, 1);
  COR_CHECK_STR(errorText, "Unable to allocate oversized buffer");

  mallocFrom = 1000000;
  mallocMock = mallocLater;
  COR_CHECK(corAlloc(&ka, 64) == NULL);
  COR_CHECK_INT(errors, 2);
  COR_CHECK_STR(errorText, "Unable to allocate buffer");
  COR_CHECK_INT(mallocs, 102);                                          // it insists

  char* p = corAlloc(&ka, 8);                                           // what was left is still there
  if (COR_CHECK(p != NULL))
    memset(p, 1, 8);

  mallocFrom = mallocs + 5;                                             // memory again, at the fifth attempt
  p = corAlloc(&ka, 64);
  if (COR_CHECK(p != NULL))
    memset(p, 1, 64);
  mallocMock = NULL;
  COR_CHECK_INT(errors, 2);

  mallocMock = NULL;
  corAllocBufferReset(&ka, false);
}



//
// With corMemoryWaitSet an allocation waits for memory: a chunk, and one with a buffer of its own
//
static int notYet;

static void* mallocNotYet(size_t size)            { return (--notYet >= 0) ? NULL : __real_malloc(size); }
static void* callocNotYet(size_t n, size_t size)  { return (--notYet >= 0) ? NULL : __real_calloc(n, size); }
static void* reallocNotYet(void* p, size_t size)  { return (--notYet >= 0) ? NULL : __real_realloc(p, size); }

COR_TEST(waitsForMemory)
{
  CorAlloc ka;
  char     buf[64];

  corAllocBufferInit(&ka, buf, sizeof(buf), 1024, NULL, "waits");
  mallocMock  = mallocNotYet;
  callocMock  = callocNotYet;
  reallocMock = reallocNotYet;
  corMemoryWaitSet(5000, 1024 * 1024, NULL);

  notYet  = 3;
  char* p = corAlloc(&ka, 500);
  COR_CHECK((p != NULL) && (p[0] == 0) && (p[499] == 0));

  notYet = 3;
  p      = corAlloc(&ka, 5000);
  COR_CHECK((p != NULL) && (p[0] == 0) && (p[4999] == 0));

  notYet = 1;                                                           // larger than what is waited for
  COR_CHECK(corAlloc(&ka, 2 * 1024 * 1024) == NULL);

  corMemoryWaitSet(0, 0, NULL);
  mallocMock  = NULL;
  callocMock  = NULL;
  reallocMock = NULL;
  corAllocBufferReset(&ka, false);
}


COR_TEST(noHook)
{
  CorAlloc ka;
  char     buf[8];

  corAllocBufferInit(&ka, buf, sizeof(buf), 64, NULL, "test");
  callocMock = noCalloc;
  COR_CHECK(corAlloc(&ka, 500) == NULL);
  COR_CHECK(corAllocRealloc(&ka, buf, 8, 500) == NULL);
  COR_CHECK(corAllocStrdup(&ka, "a string longer than one chunk of this allocator, which has only sixty-four bytes") == NULL);
  COR_CHECK(corAllocPrintf(&ka, "%200d", 1) == NULL);
}
#endif  // mocks


COR_TEST(resetTwice)
{
  CorAlloc ka;
  char     buf[8];

  corAllocBufferInit(&ka, buf, sizeof(buf), 64, NULL, "test");
  memset(corAlloc(&ka, 500), 1, 500);
  corAllocBufferReset(&ka, false);
  corAllocBufferReset(&ka, false);                                      // nothing is freed twice

  char* p = corAlloc(&ka, 24);                                          // and an allocation after it is not from freed memory
  if (COR_CHECK(p != NULL))
    memset(p, 1, 24);
  corAllocBufferReset(&ka, false);
}


COR_TEST(noAllocator)
{
  COR_CHECK(corAlloc(NULL, 8) == NULL);
  COR_CHECK(corAllocNoZero(NULL, 8) == NULL);
  COR_CHECK(corAllocStrdup(NULL, "a") == NULL);
  COR_CHECK(corAllocPrintf(NULL, "a") == NULL);
  COR_CHECK(corAllocRealloc(NULL, NULL, 0, 8) == NULL);
  corAllocBufferInit(NULL, NULL, 0, 0, NULL, "test");
  corAllocBufferReset(NULL, true);
  corAllocThreadSafe(NULL);
}


COR_TEST(strings)
{
  CorAlloc ka;
  char     buf[256];

  corAllocBufferInit(&ka, buf, sizeof(buf), 512, NULL, "test");
  COR_CHECK_STR(corAllocStrdup(&ka, "a string"), "a string");
  COR_CHECK_STR(corAllocStrdup(&ka, ""), "");
  COR_CHECK_STR(corAllocStrdup(&ka, NULL), NULL);
  COR_CHECK_STR(corAllocPrintf(&ka, "%s-%d", "a", 12), "a-12");
  COR_CHECK_STR(corAllocPrintf(&ka, NULL), NULL);

  char* p = corAllocRealloc(&ka, (char*) "abcdef", 7, 100);
  COR_CHECK_STR(p, "abcdef");
  COR_CHECK_INT(p[99], 0);
  COR_CHECK_INT(memcmp(corAllocRealloc(&ka, p, 100, 3), "abc", 3), 0);
  COR_CHECK(corAllocRealloc(&ka, NULL, 0, 8) != NULL);
  corAllocBufferReset(&ka, false);
}


static CorAlloc shared;
static char*    sharedV[8][2000];

static void* threadAlloc(void* arg)
{
  long no = (long) arg;

  for (int ix = 0; ix < 2000; ix++)
  {
    sharedV[no][ix]  = (ix % 2 == 0) ? corAlloc(&shared, 24) : corAllocNoZero(&shared, 24);
    memset(sharedV[no][ix], (int) no + 1, 24);
  }
  return NULL;
}


COR_TEST(threads)                                                       // corAllocThreadSafe: no two get the same bytes
{
  pthread_t tidV[8];

  corAllocBufferInit(&shared, NULL, 0, 1024, NULL, "test");
  corAllocThreadSafe(&shared);
  for (long no = 0; no < 8; no++)
    pthread_create(&tidV[no], NULL, threadAlloc, (void*) no);
  for (int no = 0; no < 8; no++)
    pthread_join(tidV[no], NULL);

  int wrong = 0;
  for (int no = 0; no < 8; no++)
  {
    for (int ix = 0; ix < 2000; ix++)
      wrong += (sharedV[no][ix][0] != no + 1) || (sharedV[no][ix][23] != no + 1);
  }
  COR_CHECK_INT(wrong, 0);
  COR_CHECK_INT(shared.bytesUsed, 8 * 2000 * 24);
  corAllocBufferReset(&shared, false);
}


COR_TEST(statusTexts)
{
  COR_CHECK_STR(corAllocStatus(CorAllocOk), "OK");
  COR_CHECK_STR(corAllocStatus(CorAllocLogComponentError), "Error registering log component");
  COR_CHECK_STR(corAllocStatus(CorAllocAllocError), "Alloc Error");
  COR_CHECK_STR(corAllocStatus(CorAllocBufSizeTooSmall), "Buf Size Too Small");
  COR_CHECK_STR(corAllocStatus(CorAllocAlreadyInitialized), "Already Initialized");
  COR_CHECK_STR(corAllocStatus((CorAllocStatus) 77), "Unknown CorAllocStatus");
  COR_CHECK_STR(corAllocVersion, CORALLOC_VERSION);
}
