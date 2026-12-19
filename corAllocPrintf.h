//
// FILE            corAllocPrintf.h
//
// AUTHOR          Ken Zangelin
//
// Copyright 2026 Seamware
//
// SPDX-License-Identifier: Apache-2.0
//

#ifndef CORALLOC_CORALLOCPRINTF_H_
#define CORALLOC_CORALLOCPRINTF_H_

#include "corAlloc/CorAllocStruct.h"    // CorAlloc



// -----------------------------------------------------------------------------
//
// corAllocPrintf - printf-formatted text in a buffer of exactly its size, from kaP
//
// The text is measured first, so it is never cut and nothing is written past the buffer, however long the
// arguments. NULL when kaP or format is NULL, on an encoding error, and when kaP cannot give that much.
//
extern char* corAllocPrintf(CorAlloc* kaP, const char* format, ...) __attribute__((format(printf, 2, 3)));

#endif  // CORALLOC_CORALLOCPRINTF_H_
