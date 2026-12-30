#pragma once

#include "shared/baseTypes.h"


[[nodiscard]] usize stringLength(const char *pText);
[[nodiscard]] usize stringLengthBounded(const char *pText, usize maxLength);
[[nodiscard]] bool stringEquals(const char *pA, const char *pB);
[[nodiscard]] bool stringEndsWith(const char *pText, const char *pSuffix);
// Copies the text with its ending replaced, which it must have. Returns false if the result was truncated.
bool stringReplaceEnding(char *pDst, u32 dstCapacity, const char *pText, const char *pEnding, const char *pNewEnding);
void stringCopyBounded(char *pDst, u32 dstCapacity, const char *pSrc);
// Returns false if the result was truncated.
bool stringConcatBounded(char *pDst, u32 dstCapacity, const char *pA, const char *pB);
