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
