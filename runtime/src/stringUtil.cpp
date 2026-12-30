#include "runtime/src/stringUtil.h"


usize stringLength(const char *pText)
{
    return stringLengthBounded(pText, SIZE_MAX);
}

usize stringLengthBounded(const char *pText, usize maxLength)
{
    if (pText == nullptr)
    {
        return 0u;
    }

    usize length = 0u;
    while ((length < maxLength) && (pText[length] != '\0'))
    {
        length += 1u;
    }
    return length;
}

bool stringEquals(const char *pA, const char *pB)
{
    if ((pA == nullptr) || (pB == nullptr))
    {
        return false;
    }

    usize index = 0u;
    while ((pA[index] != '\0') && (pA[index] == pB[index]))
    {
        index += 1u;
    }
    return pA[index] == pB[index];
}

bool stringEndsWith(const char *pText, const char *pSuffix)
{
    const usize textLength = stringLength(pText);
    const usize suffixLength = stringLength(pSuffix);
    return (textLength >= suffixLength) && stringEquals(pText + (textLength - suffixLength), pSuffix);
}

void stringCopyBounded(char *pDst, u32 dstCapacity, const char *pSrc)
{
    if ((pDst == nullptr) || (dstCapacity == 0u))
    {
        return;
    }

    const usize length = stringLengthBounded(pSrc, dstCapacity - 1u);
    for (usize i = 0u; i < length; i += 1u)
    {
        pDst[i] = pSrc[i];
    }
    pDst[length] = '\0';
}

bool stringConcatBounded(char *pDst, u32 dstCapacity, const char *pA, const char *pB)
{
    if ((pDst == nullptr) || (dstCapacity == 0u))
    {
        return false;
    }

    stringCopyBounded(pDst, dstCapacity, pA);
    const u32 lengthA = static_cast<u32>(stringLength(pDst));
    stringCopyBounded(pDst + lengthA, dstCapacity - lengthA, pB);
    return (stringLength(pA) + stringLength(pB)) < dstCapacity;
}

bool stringReplaceEnding(char *pDst, u32 dstCapacity, const char *pText, const char *pEnding, const char *pNewEnding)
{
    if (!stringEndsWith(pText, pEnding))
    {
        return false;
    }

    const usize keptLength = stringLength(pText) - stringLength(pEnding);
    if ((pDst == nullptr) || ((keptLength + stringLength(pNewEnding)) >= dstCapacity))
    {
        return false;
    }
    stringCopyBounded(pDst, static_cast<u32>(keptLength) + 1u, pText);
    stringCopyBounded(pDst + keptLength, dstCapacity - static_cast<u32>(keptLength), pNewEnding);
    return true;
}
