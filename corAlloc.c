//
// FILE            corAlloc.c
//
// AUTHOR          Ken Zangelin
//
// Copyright 2019 Ken Zangelin
//
// SPDX-License-Identifier: Apache-2.0
//
#include <stdlib.h>                     // calloc, malloc
#include <string.h>                     // memset
#include <unistd.h>                     // usleep

#include "corBase/corLibLog.h"          // COR_LIB_*
#include "corBase/corMemory.h"          // corMalloc, corCalloc
#include "corAlloc/CorAllocStatus.h"    // CorAllocStatus
#include "corAlloc/CorAllocTraceLevel.h"        // Trace Levels for corAlloc library
#include "corAlloc/corAllocHooks.h"     // CORALLOC_ERROR_HOOK
#include "corAlloc/CorAllocStruct.h"    // CorAlloc
#include "corAlloc/corAllocLib.h"       // Own Interface



// -----------------------------------------------------------------------------
//
// allocate - the allocation itself (the caller holds the mutex if kaP is thread-safe)
//
static inline char* allocate(CorAlloc* kaP, unsigned long long size, bool zero)
{
  //
  // Every allocation is a multiple of 8 bytes, so every pointer handed out is 8-aligned: the buffers
  // start 8-aligned (malloc, corAllocBufferInit) and each one advances by a multiple of 8. Without it
  // a struct allocated after an odd-sized string (a CorNode after its name) sat at an odd address -
  // undefined behaviour in C (UBSan: "member access within misaligned address"), split cache lines,
  // and on aarch64 a fault for any atomic or exclusive access to it.
  //
  // Nor is any of them within a header of 2^64 bytes: rounded up, or with the header added, that would be a small number.
  //
  if (size > ~0ULL - 7 - sizeof(CorAllocBuffer))
  {
    CORALLOC_ERROR_HOOK(kaP, CorAllocAllocError, "Unable to allocate oversized buffer", NULL);
    return NULL;
  }

  size = (size + 7) & ~7ULL;
  kaP->bytesUsed += size;

  //
  // Oversized allocations: any single item that wouldn't fit in a regular
  // chunk gets its own dedicated buffer. We still thread it through allocList
  // so corAllocBufferReset() frees it along with the normal chunks — no separate
  // tracking, no leak. Current chunk state (allocPointer/bytesLeft) is
  // intentionally left untouched, so subsequent small allocations keep
  // draining the chunk we were already on.
  //
  if (size + sizeof(CorAllocBuffer) >= kaP->allocSize)      // a sum: allocSize may be smaller than the header
  {
    unsigned long long  total = size + sizeof(CorAllocBuffer);
    CorAllocBuffer*     kabP  = (CorAllocBuffer*) corCalloc(1, total);

    if (kabP == NULL)
    {
      CORALLOC_ERROR_HOOK(kaP, CorAllocAllocError, "Unable to allocate oversized buffer", NULL);
      return NULL;
    }

    kabP->toFree = (char*) kabP;
    kabP->next   = NULL;

    if (kaP->allocList == NULL)
      kaP->allocList = kabP;
    else
      kaP->allocListTail->next = kabP;

    kaP->allocListTail = kabP;

    return (char*) (kabP + 1);  // data region starts right after the header
  }

  //
  // Take a chunk from the allocation buffer (kaP->allocPointer)
  //
  if (kaP->bytesLeft >= size)
  {
    char* start = kaP->allocPointer;  // As kaP->allocPointer is set to NEXT chunk in the next line

    kaP->allocPointer   += size;
    kaP->bytesLeft      -= size;

    if (zero == true)
      memset(start, 0, size);
    return start;
  }

  //
  // malloc, not calloc: every chunk is zeroed as it is handed out (the memset above, and the one
  // at the end of this function), so zeroing the whole buffer up front zeroed each used byte
  // TWICE - and the unused rest of it for nothing. With a 256 KiB allocSize that was 11% of all
  // the instructions of a batch create: a request touches a fraction of the buffer it grows into.
  //
  // Into allocPointer only when there is one: until then the chunk we are on, and what is left of it, stay.
  // corMalloc: a program that has called corMemoryWaitSet waits in it, and for longer than the loop below
  //
  char* chunk   = (char*) corMalloc(kaP->allocSize);
  int   retries = 0;

  while (chunk == NULL)
  {
    if (++retries > 101)
    {
      COR_LIB_E("out of memory: malloc returned NULL, 100 times");
      CORALLOC_ERROR_HOOK(kaP, CorAllocAllocError, "Unable to allocate buffer", NULL);
      return NULL;
    }

    usleep(100);
    chunk = (char*) malloc(kaP->allocSize);
  }

  kaP->allocPointer = chunk;
  kaP->bytesLeft    = kaP->allocSize;
  // COR_LIB_I("KALL: right after allocating more buffer: %d bytes left", kaP->bytesLeft);

  //
  // Save pointer to allocated buffer in kaP->allocList
  //
  // [ First, room for CorAllocBuffer is allocated in the beginning of the newly allocated buffer ]
  //
  CorAllocBuffer* newKabP = (CorAllocBuffer*) kaP->allocPointer;

  kaP->allocPointer += sizeof(CorAllocBuffer);
  kaP->bytesLeft    -= sizeof(CorAllocBuffer);

  newKabP->toFree = (char*) newKabP;
  newKabP->next   = NULL;

  if (kaP->allocList == NULL)
    kaP->allocList = newKabP;
  else
    kaP->allocListTail->next = newKabP;

  kaP->allocListTail = newKabP;
  
  char* start = kaP->allocPointer;  // As kaP->allocPointer is set to NEXT chunk in the next line

  if (zero == true)
    memset(start, 0, size);

  // Now, position the allocPointer for the next call ...
  kaP->allocPointer   += size;

  // ... and count off the size of the chunk just given away
  kaP->bytesLeft      -= size;

  // COR_LIB_I("KALL: end-of-function: returning a buf od %d bytes at %p, and bytesLeft: %d", size, start, kaP->bytesLeft);

  return start;
}



// -----------------------------------------------------------------------------
//
// corAlloc -
//
// A buffer allocator is not thread-safe, and almost never needs to be: nearly every
// one is a request's own arena, used by one thread. The exception is an allocator
// SHARED between threads - the JSON-LD context store, into which every thread that
// downloads or parses a context allocates. Without the mutex, two threads doing that
// at once (two different uncached @contexts) raced on allocPointer / bytesLeft /
// allocList: overlapping allocations and a corrupted block list. Such an allocator
// calls corAllocThreadSafe() once, after corAllocBufferInit; every other one pays a
// branch.
//
char* corAlloc(CorAlloc* kaP, unsigned long long size)
{
  if (kaP == NULL)
    return NULL;

  if (kaP->threadSafe == false)
    return allocate(kaP, size, true);

  pthread_mutex_lock(&kaP->mutex);
  char* bufP = allocate(kaP, size, true);
  pthread_mutex_unlock(&kaP->mutex);

  return bufP;
}



// -----------------------------------------------------------------------------
//
// corAllocNoZero - corAlloc for a caller that writes every byte it will read: the memory is NOT zeroed
//
// corTree's node builders set every member of the node; the memset of each node (1.4 million of them in 2000 queries of
// a 20-entity page) was 2 % of the query's instructions. An oversized allocation is zeroed all the same (calloc).
//
char* corAllocNoZero(CorAlloc* kaP, unsigned long long size)
{
  if (kaP == NULL)
    return NULL;

  if (kaP->threadSafe == false)
    return allocate(kaP, size, false);

  pthread_mutex_lock(&kaP->mutex);
  char* bufP = allocate(kaP, size, false);
  pthread_mutex_unlock(&kaP->mutex);

  return bufP;
}



// -----------------------------------------------------------------------------
//
// corAllocThreadSafe - from now on, every allocation from kaP takes kaP's mutex
//
// Call once, after corAllocBufferInit and before a second thread can reach kaP. What
// this protects is the allocator; what the allocations are used for is the caller's
// business (two threads building two different objects need nothing more).
//
void corAllocThreadSafe(CorAlloc* kaP)
{
  if (kaP == NULL)
    return;

  pthread_mutex_init(&kaP->mutex, NULL);
  kaP->threadSafe = true;
}
