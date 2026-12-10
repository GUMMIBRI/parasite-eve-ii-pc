#ifndef PORT_FOREGROUND_PACK_H
#define PORT_FOREGROUND_PACK_H
#include <stddef.h>
#include <stdint.h>
enum {PE_FOREGROUND_MAX_SOURCES=512,PE_FOREGROUND_PACK_HEADER=48,PE_FOREGROUND_PACK_ENTRY=16};
typedef struct {unsigned source_id,tpage,clut,width,height,u,v,first_cell,inset;} PeForegroundSource;
typedef struct {
    uint64_t background_key,atlas_key;
    unsigned location[4],count,cells;
    PeForegroundSource sources[PE_FOREGROUND_MAX_SOURCES];
} PeForegroundPack;
/* An optional final material extends a foreground batch beyond the native viewport. */
static inline const PeForegroundSource* peBridgeSideExtension(const PeForegroundPack* pack)
{
    if (!pack->count) return NULL;
    const PeForegroundSource* last = &pack->sources[pack->count-1];
    if (pack->background_key == UINT64_C(0xa43450f64d772510) && pack->count >= 2 &&
        last[-1].source_id == 4094 && last[-1].width == 64 && last[-1].height == 176 &&
        last->source_id == 4095 && last->width == 64 && last->height == 144) return last - 1;
    if ((pack->background_key == UINT64_C(0x7b8a7db3b9adb980) ||
         pack->background_key == UINT64_C(0x627f5a434f854acc)) && pack->count >= 2) {
        const PeForegroundSource* left = last - 1;
        if (left->source_id == 4094 && last->source_id == 4095 &&
            left->width == 64 && last->width == 64 && left->height == last->height && (left->height == 48 || left->height == 208)) return left;
    }
    if (pack->background_key == UINT64_C(0x064d6265a622547f) && pack->count>=2) {
        const PeForegroundSource* rails=last-1;
        if (rails->source_id==4094 && last->source_id==4095 &&
            rails->width==64 && rails->height==48 && last->width==64 && last->height==48) return rails;
    }
    if (pack->background_key == UINT64_C(0x1c6929d514001ea6) && pack->count >= 2) {
        const PeForegroundSource* lion = last - 1;
        if (lion->source_id == 4094 && lion->width == 64 && lion->height == 64 &&
            last->source_id == 4095 && last->width == 64 && last->height == 112) return lion;
    }
    if (pack->background_key == UINT64_C(0xb4abcf5a0da9d3e3) && last->source_id == 4095 &&
        last->width == 32 && last->height == 160) {
        if (pack->count >= 2 && last[-1].source_id == 4094 &&
            last[-1].width == 64 && last[-1].height == 64) return last - 1;
        return last;
    }
    if (pack->background_key == UINT64_C(0xb4abcf5a0da9d3e3) &&
        last->source_id == 4095 && last->width == 64 && last->height == 64) return last;
    if (last->source_id != 4095) return NULL;
    if (pack->background_key == UINT64_C(0x963487c0188714a3) && last->width == 16 && last->height == 32) return last;
    if (pack->background_key == UINT64_C(0x31daffe3cde8b021) && last->width == 32 && last->height == 80) return last;
    if (pack->background_key == UINT64_C(0x7f09934f6f240f92) && last->width == 64 && last->height == 48) return last;
    if (pack->background_key == UINT64_C(0x152c38c815e721cd) && last->width == 64 && last->height == 128) return last;
    return NULL;
}

int peForegroundParsePack(PeForegroundPack* pack,const unsigned char* bytes,size_t size,
                          uint64_t background_key,const int location[6]);
#endif
