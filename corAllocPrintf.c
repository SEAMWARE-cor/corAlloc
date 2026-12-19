//
// FILE            corAllocPrintf.c
//
// AUTHOR          Ken Zangelin
//
// Copyright 2026 Seamware
//
// SPDX-License-Identifier: Apache-2.0
//
#include <stdarg.h>                     // va_list, va_start, va_copy, va_end
#include <stdio.h>                      // vsnprintf

#include "corAlloc/CorAllocStruct.h"    // CorAlloc
#include "corAlloc/corAlloc.h"          // corAlloc
#include "corAlloc/corAllocPrintf.h"    // Own interface



// -----------------------------------------------------------------------------
//
// corAllocPrintf -
//
char* corAllocPrintf(CorAlloc* kaP, const char* format, ...)
{
  if ((kaP == NULL) || (format == NULL))
    return NULL;

  va_list ap;
  va_list ap2;

  va_start(ap, format);
  va_copy(ap2, ap);

  int   len = vsnprintf(NULL, 0, format, ap);
  char* buf = (len >= 0) ? (char*) corAlloc(kaP, len + 1) : NULL;

  if (buf != NULL)
    vsnprintf(buf, len + 1, format, ap2);

  va_end(ap2);
  va_end(ap);

  return buf;
}
