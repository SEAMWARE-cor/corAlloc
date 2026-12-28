//
// FILE            corAllocMemTest.c
//
// AUTHOR          Ken Zangelin
//
// Copyright 2026 Seamware
// SPDX-License-Identifier: Apache-2.0
//
#define _DEFAULT_SOURCE                 // usleep
#include <errno.h>                      // EINVAL
#include <pthread.h>                    // pthread_create
#include <string.h>                     // memset
#include <unistd.h>                     // usleep

#include "corBase/corUnitTest.h"        // COR_TEST, COR_CHECK*
#include "corAlloc/corAllocMem.h"

#include "mocks.h"                      // mallocMock, callocMock, reallocMock, pthread_cond_timedwaitMock


static CorAllocMemStats stats(void)
{
  CorAllocMemStats s;

  corAllocMemStatsGet(&s);
  return s;
}


COR_TEST(counted)
{
  corAllocMemInit(0, 80);

  char* a = corAllocMemAlloc(100);
  char* b = corAllocMemCalloc(10, 5);
  COR_CHECK_INT(b[49], 0);
  a = corAllocMemRealloc(a, 100, 300);
  a = corAllocMemRealloc(a, 300, 200);
  char* c = corAllocMemRealloc(NULL, 0, 10);
  char* s = corAllocMemStrdup("a string");
  char* n = corAllocMemStrndup("a string", 3);
  char* m = corAllocMemStrndup("a string", 30);

  COR_CHECK_STR(s, "a string");
  COR_CHECK_STR(n, "a s");
  COR_CHECK_STR(m, "a string");
  COR_CHECK_INT(stats().allocated, 200 + 50 + 10 + 9 + 4 + 9);
  COR_CHECK_INT(stats().highWaterMark, 350);
  COR_CHECK_INT(stats().totalFreed, 100);
  COR_CHECK_INT(stats().allocCalls, 6);

  COR_CHECK(corAllocMemRealloc(a, 200, 0) == NULL);
  corAllocMemFree(b, 50);
  corAllocMemFree(c, 10);
  corAllocMemFree(s, 9);
  corAllocMemFree(n, 4);
  corAllocMemFree(m, 9);
  COR_CHECK_INT(stats().allocated, 0);
  COR_CHECK_INT(stats().freeCalls, 6);

  corAllocMemFree(corAllocMemAlloc(10), 20);                            // the caller's size is wrong: never below zero
  COR_CHECK_INT(stats().allocated, 0);
}


COR_TEST(nothing)
{
  COR_CHECK(corAllocMemAlloc(0) == NULL);
  COR_CHECK(corAllocMemCalloc(0, 8) == NULL);
  COR_CHECK(corAllocMemStrdup(NULL) == NULL);
  COR_CHECK(corAllocMemStrndup(NULL, 1) == NULL);
  corAllocMemFree(NULL, 1);
  corAllocMemStatsGet(NULL);
  COR_CHECK_INT(stats().freeCalls, 0);
}


COR_TEST(tooMany)                                                       // n * size wraps
{
  COR_CHECK(corAllocMemCalloc((size_t) 1 << 63, 2) == NULL);
  COR_CHECK(corAllocMemCalloc(((size_t) 1 << 63) + 1, 2) == NULL);
  COR_CHECK_INT(stats().allocated, 0);
}


COR_TEST(theLimit)
{
  corAllocMemInit(100, 80);
  corAllocMemWaitTimeoutSet(0);

  char* a = corAllocMemAlloc(60);
  COR_CHECK(corAllocMemAvailable(40) == true);
  COR_CHECK(corAllocMemAvailable(41) == false);
  COR_CHECK(corAllocMemAvailable(~(size_t) 0) == false);
  COR_CHECK(corAllocMemAlloc(41) == NULL);
  COR_CHECK(corAllocMemAlloc(~(size_t) 0) == NULL);
  COR_CHECK(corAllocMemCalloc(41, 1) == NULL);
  COR_CHECK(corAllocMemRealloc(a, 60, 101) == NULL);
  COR_CHECK(corAllocMemStrndup("a string of more than forty bytes, all of them", 45) == NULL);
  COR_CHECK_INT(stats().allocated, 60);

  corAllocMemLimitSet(200);
  a = corAllocMemRealloc(a, 60, 101);
  COR_CHECK(a != NULL);
  COR_CHECK_INT(stats().limit, 200);
  corAllocMemLimitSet(0);
  COR_CHECK(corAllocMemAvailable(1 << 30) == true);
  corAllocMemFree(a, 101);
}


COR_TEST(waitInVain)
{
  corAllocMemInit(100, 80);
  char* a = corAllocMemAlloc(100);

  corAllocMemWaitTimeoutSet(1);
  COR_CHECK(corAllocMemAlloc(1) == NULL);
  corAllocMemWaitTimeoutSet(999);                                       // nearly always into the next second
  COR_CHECK(corAllocMemAlloc(1) == NULL);
  COR_CHECK_INT(stats().waitCount, 2);
  corAllocMemFree(a, 100);
}


#if defined(__linux__)    // mocks
static int waitError(pthread_cond_t* condP, pthread_mutex_t* mutexP, const struct timespec* tsP)
{
  (void) condP;
  (void) mutexP;
  (void) tsP;
  return EINVAL;
}


COR_TEST(waitFails)
{
  corAllocMemInit(100, 80);
  char* a = corAllocMemAlloc(100);

  pthread_cond_timedwaitMock = waitError;
  COR_CHECK(corAllocMemAlloc(1) == NULL);
  corAllocMemFree(a, 100);
}
#endif  // mocks


static void* waiter(void* arg)
{
  size_t size = (size_t) arg;
  char*  p    = corAllocMemAlloc(size);

  corAllocMemFree(p, size);
  return p;
}


COR_TEST(waitForRoom)                                                   // room for the second waiter, not for the first: the second gets it
{
  pthread_t bigTid;
  pthread_t smallTid;
  void*     bigP;
  void*     smallP;

  corAllocMemInit(100, 80);
  corAllocMemWaitTimeoutSet(1000);

  char* a = corAllocMemAlloc(50);
  char* b = corAllocMemAlloc(50);

  pthread_create(&bigTid, NULL, waiter, (void*) 90);
  while (stats().waitCount < 1)
    usleep(1000);
  pthread_create(&smallTid, NULL, waiter, (void*) 20);
  while (stats().waitCount < 2)
    usleep(1000);
  usleep(10000);

  corAllocMemFree(a, 50);
  pthread_join(smallTid, &smallP);
  COR_CHECK(smallP != NULL);

  corAllocMemFree(corAllocMemRealloc(b, 50, 5), 5);                     // and now the first
  pthread_join(bigTid, &bigP);
  COR_CHECK(bigP != NULL);
}


#if defined(__linux__)    // mocks
static void* noMalloc(size_t size)            { (void) size; return NULL; }
static void* noCalloc(size_t n, size_t size)  { (void) n; (void) size; return NULL; }
static void* noRealloc(void* p, size_t size)  { (void) p; (void) size; return NULL; }

COR_TEST(outOfMemory)
{
  char* a = corAllocMemAlloc(10);

  mallocMock  = noMalloc;
  callocMock  = noCalloc;
  reallocMock = noRealloc;
  COR_CHECK(corAllocMemAlloc(10) == NULL);
  COR_CHECK(corAllocMemCalloc(1, 10) == NULL);
  COR_CHECK(corAllocMemRealloc(a, 10, 20) == NULL);
  COR_CHECK(corAllocMemStrdup("a") == NULL);
  COR_CHECK_INT(stats().allocated, 10);
  corAllocMemFree(a, 10);
}
#endif  // mocks
