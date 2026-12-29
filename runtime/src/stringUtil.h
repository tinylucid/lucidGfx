#pragma once

#include "shared/baseTypes.h"


[[nodiscard]] usize stringLength(const char *pText);
[[nodiscard]] usize stringLengthBounded(const char *pText, usize maxLength);
[[nodiscard]] bool stringEquals(const char *pA, const char *pB);
void stringCopyBounded(char *pDst, u32 dstCapacity, const char *pSrc);
