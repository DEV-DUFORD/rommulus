#include <nds/dma.h>
#include <nds/ndstypes.h>
#include <stddef.h>

void dmaSetParams(uint8_t channel, const void *src, void *dest, uint32_t ctrl)
{
    DMA_SRC(channel) = (uint32_t)src;
    DMA_DEST(channel) = (uint32_t)dest;
    DMA_CR(channel) = ctrl;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    u8 *d = (u8 *)dst;
    while (n--) *d++ = (u8)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *pa = (const u8 *)a;
    const u8 *pb = (const u8 *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        ++pa;
        ++pb;
    }
    return 0;
}
