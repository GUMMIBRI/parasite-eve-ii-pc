#include "port/background_foreground.h"
#include <stdlib.h>
#include <string.h>
#include <psyz/video.h>
#include <psyz/gpu.h>
#include "port/foreground_stage.h"

typedef struct {const void* packet;unsigned source_id;int standalone;} Registration;
typedef struct {
    uintptr_t first,end;unsigned count,epoch;int valid,sorted;
    Registration entries[PE_FOREGROUND_MAX_SOURCES];
} Registry;
static Registry registries[4];
static unsigned epoch;
static Registry* registryAt(const void* pointer)
{
    uintptr_t value=(uintptr_t)pointer;
    for(unsigned i=0;i<4;i++)if(value>=registries[i].first && value<registries[i].end)return &registries[i];
    return NULL;
}
void peForegroundBeginOt(const void* first_tag,unsigned tag_count)
{
    uintptr_t first=(uintptr_t)first_tag,end=first+(size_t)tag_count*sizeof(OT_TYPE);
    if(!first || !tag_count || tag_count>65536 || end<first)return;
    Registry* selected=NULL;
    for(unsigned i=0;i<4;i++)if(first<registries[i].end && end>registries[i].first) {
        registries[i].first=registries[i].end=0;selected=&registries[i];
    }
    if(!selected)for(unsigned i=0;i<4;i++)if(!registries[i].first) {selected=&registries[i];break;}
    if(!selected) {
        selected=&registries[0];
        for(unsigned i=1;i<4;i++)if(registries[i].epoch<selected->epoch)selected=&registries[i];
    }
    selected->first=first;selected->end=end;selected->count=0;selected->valid=1;selected->sorted=0;selected->epoch=++epoch;
}
void peForegroundRegister(const void* depth_base,const void* packet,unsigned source_id)
{
    Registry* r=registryAt(depth_base);if(!r || !r->valid)return;
    if(!packet || source_id>4095 || r->count==PE_FOREGROUND_MAX_SOURCES) {r->valid=0;return;}
    r->entries[r->count++]=(Registration){packet,source_id};r->sorted=0;
}
void peForegroundRegisterStrip(const void* depth_base,const void* packet,unsigned source_id)
{
    peForegroundRegister(depth_base,packet,source_id);
    Registry* r=registryAt(depth_base);
    if(r && r->valid && r->count)r->entries[r->count-1].standalone=1;
}
static int orderRegistration(const void* a,const void* b)
{
    uintptr_t x=(uintptr_t)((const Registration*)a)->packet,y=(uintptr_t)((const Registration*)b)->packet;
    return (x>y)-(x<y);
}
static int findRegistration(const Registry* r,const void* packet)
{
    unsigned lo=0,hi=r->count;uintptr_t value=(uintptr_t)packet;
    while(lo<hi) {unsigned mid=(lo+hi)/2;uintptr_t current=(uintptr_t)r->entries[mid].packet;
        if(current==value)return (int)mid;if(current<value)lo=mid+1;else hi=mid;}
    return -1;
}
typedef struct {
    const PeForegroundSource* entry;unsigned modes,sprites;int bad,ready;
    unsigned stage_cell;int staged;
    PeGpuState state;SPRT source;PeForegroundPackets packets;
} Replacement;
typedef struct {
    Registry* registry;Replacement* replacements;
    PeForegroundStage stage;const uint16_t* vram;unsigned cells;
} Plan;
enum { MAX_STAGE_PAGES = 4 };
static unsigned char stageKnown[1024*512];
static union {uint64_t alignment;uint16_t words[64*256];} stagePixels[MAX_STAGE_PAGES],stageBackup[MAX_STAGE_PAGES];
static union {uint64_t alignment;uint16_t words[1024*512];} stageSnapshot;
static Replacement* storage;
static unsigned storage_count;
static void observeReplacement(const void* packet,unsigned offset,const uint32_t* words,unsigned count,const PeGpuState* before,void* context)
{
    (void)offset;Plan* plan=context;int index=findRegistration(plan->registry,packet);if(index<0)return;
    Replacement* p=&plan->replacements[index];if(!p->entry)return;
    unsigned code=words[0]>>24;
    if(code==0xe1) {if(p->sprites || ++p->modes>1)p->bad=1;return;}
    if(!code && (words[0]==0 || words[0]==PSYZ_MERGED_PRIM_NOP))return;
    if((code&~3u)==0x64 && count==4 && p->modes==(plan->registry->entries[index].standalone?0:1) && !p->sprites++) {
        memset(&p->source,0,sizeof p->source);setSprt(&p->source);
        memcpy(&p->source.r0,words,16);p->state=*before;
        const PeForegroundSource* e=p->entry;
        if(plan->vram && !e->inset && !before->texture_window &&
           (p->source.w%16 || p->source.h%16) && (unsigned)p->source.w==e->width && (unsigned)p->source.h==e->height &&
           (unsigned)p->source.u0==e->u && (unsigned)p->source.v0==e->v && (unsigned)p->source.clut==e->clut && !((before->draw_mode^e->tpage)&0x19f)) {
            PeForegroundSource source=*e;source.tpage=before->draw_mode&511;
            unsigned cells=((e->width+15)/16)*((e->height+15)/16);
            unsigned first=plan->cells;
            if(first%64+cells>64)first=(first+63)/64*64;
            if(first/64<MAX_STAGE_PAGES && peForegroundStageCopy(&source,plan->vram,plan->stage.known,first%64,stagePixels[first/64].words)) {
                p->staged=1;p->stage_cell=first;
                plan->cells=first+cells;
            }
        }
        return;
    }
    p->bad=1;
}
static void observe(const void* packet,unsigned offset,const uint32_t* words,unsigned count,const PeGpuState* before,void* context)
{
    Plan* plan=context;
    /* Resolve the source before this primitive invalidates its destination. */
    observeReplacement(packet,offset,words,count,before,context);
    peForegroundStageObserve(packet,offset,words,count,before,&plan->stage);
}
unsigned peForegroundSubmitOt(const void* head,const PeGpuState* initial,const PeForegroundPack* pack,unsigned render_height,int allow_staging)
{
    Registry* r=registryAt(head);
    if(!r || !r->valid || !r->count || !initial || !pack || !pack->atlas_key || !pack->count || (render_height!=240 && render_height!=256) ||
       pack->count>PE_FOREGROUND_MAX_SOURCES) {DrawOTag((OT_TYPE*)head);return 0;}
    if(!r->sorted) {qsort(r->entries,r->count,sizeof(*r->entries),orderRegistration);r->sorted=1;}
    for(unsigned i=1;i<r->count;i++)if(r->entries[i-1].packet==r->entries[i].packet) {DrawOTag((OT_TYPE*)head);return 0;}
    if(r->count>storage_count) {
        Replacement* next=realloc(storage,(size_t)r->count*sizeof(*next));
        if(!next) {DrawOTag((OT_TYPE*)head);return 0;}
        storage=next;storage_count=r->count;
    }
    for(unsigned i=0;i<r->count;i++) {
        Replacement* p=&storage[i];p->entry=NULL;p->modes=p->sprites=0;p->bad=p->ready=p->staged=0;
        for(unsigned j=0;j<pack->count;j++)if(pack->sources[j].source_id==r->entries[i].source_id) {p->entry=&pack->sources[j];break;}
    }
    PeGpuState state=*initial;Plan plan={.registry=r,.replacements=storage};
    const unsigned char* known=NULL;DISPENV display;GetDispEnv(&display);
    int needStage=0;
    for(unsigned i=0;i<pack->count;i++)if(!pack->sources[i].inset && (pack->sources[i].width%16 || pack->sources[i].height%16))needStage=1;
    if(needStage && allow_staging && Psyz_VideoGetInternalResolution()>1 && !display.isrgb24 && display.disp.x==0 &&
       display.disp.w==320 && display.disp.h==240 && (display.disp.y==0 || display.disp.y==272) &&
       (!display.screen.h || display.screen.h==240) && display.screen.y>=0 && display.screen.y<=2) {
        PeGpuState validation=*initial;
        if(!peGpuWalkOt(&validation,head,NULL,NULL)) {DrawOTag((OT_TYPE*)head);return 0;}
        /* A completed native snapshot also resolves prior GPU work. A CPU
         * upload mirror cannot establish this transfer/readback boundary. */
        RECT all={0,0,1024,512};DrawSync(0);
        if(StoreImage(&all,(u_long*)stageSnapshot.words)>=0) {
            DrawSync(0);plan.vram=stageSnapshot.words;memset(stageKnown,1,sizeof stageKnown);known=stageKnown;
        }
    }
    peForegroundStageBegin(&plan.stage,plan.vram?stageKnown:NULL);
    if(!peGpuWalkOt(&state,head,observe,&plan)) {DrawOTag((OT_TYPE*)head);return 0;}
    int stageX[MAX_STAGE_PAGES]={0},stageY[MAX_STAGE_PAGES]={0};
    unsigned stagePages=0;
    while(stagePages<MAX_STAGE_PAGES && stagePages*64<plan.cells &&
          peForegroundStageChoose(&plan.stage,known,&stageX[stagePages],&stageY[stagePages])) {
        plan.stage.occupied |= UINT32_C(1)<<((stageY[stagePages]/256)*16+stageX[stagePages]/64);
        stagePages++;
    }
    PeForegroundTile sideTiles[104];
    const PeForegroundSource* extension = peBridgeSideExtension(pack);
    unsigned ready=0,stageUsed=0;
    for(unsigned i=0;i<r->count;i++) {
        Replacement* p=&storage[i];const PeForegroundSource* e=p->entry;
        if(!e || p->bad || p->modes!=(r->entries[i].standalone?0:1) || p->sprites!=1 || p->state.texture_window || (unsigned)p->source.w!=e->width || (unsigned)p->source.h!=e->height ||
           (unsigned)p->source.u0!=e->u || (unsigned)p->source.v0!=e->v || (unsigned)p->source.clut!=e->clut || ((p->state.draw_mode^e->tpage)&0x19f))continue;
        if(e->inset && (p->source.code&2))continue;
        int partial=p->source.w%16 || p->source.h%16;
        if(partial && !e->inset && !(p->staged && p->stage_cell/64<stagePages))continue;
        RECT clip={p->state.clip_left,p->state.clip_top,p->state.clip_right-p->state.clip_left+1,p->state.clip_bottom-p->state.clip_top+1};
        if(Psyz_VideoGetWidescreen()) {
            /* Never emit the legacy partial-cell scissor: it changes native
             * framebuffer feedback. Full cells, inset tails and staged zero
             * padding preserve the original batch. */
            if(display.isrgb24 || display.disp.w!=320 || display.disp.h!=240 ||
               (display.screen.h && display.screen.h!=240) || display.screen.y<0 || display.screen.y>2)continue;
            int x=p->source.x0+p->state.offset_x;
            int oldWide=clip.x>=display.disp.x && clip.x+clip.w<=display.disp.x+320 && clip.y>=0 && clip.y+clip.h<=2*(int)render_height;
            if(oldWide && ((p->source.w%16 && (x+p->source.w)%4) ||
               (!r->entries[i].standalone && !(pack->location[0]==4 && pack->location[1]==47 && pack->location[2]==20 && e->source_id>=4000 && e->source_id<=4002) && clip.w==320 && (x<clip.x || x+p->source.w>clip.x+clip.w))))continue;
        }
        SPRT source=p->source;uint32_t mode=p->state.draw_mode;unsigned layout=e->inset;
        if(p->staged) {mode=(mode&~0x1ffu)|getTPage(2,(mode>>5)&3,stageX[p->stage_cell/64],stageY[p->stage_cell/64]);source.clut=0;layout=2;}
        if(peForegroundBuildLayout(&p->packets,&source,mode,&clip,p->state.offset_x,p->state.offset_y,pack->atlas_key,e->first_cell,layout)) {
            if(p->staged) {
                unsigned cells=((e->width+15)/16)*((e->height+15)/16);
                for(unsigned cell=0;cell<cells;cell++) {
                    p->packets.tiles[cell].sprite.u0=((p->stage_cell+cell)%4)*16;
                    p->packets.tiles[cell].sprite.v0=(((p->stage_cell+cell)%64)/4)*16;
                }
                setlen(&p->packets.restore_mode,1);p->packets.restore_mode.code[0]=p->state.draw_mode;stageUsed=1;
            }
            int deck = pack->background_key == UINT64_C(0x7f09934f6f240f92);
            int island = pack->background_key == UINT64_C(0x152c38c815e721cd);
            int landing = pack->background_key == UINT64_C(0x064d6265a622547f);
            int lionPlinth = pack->background_key == UINT64_C(0x963487c0188714a3);
            int landingFloor = landing && e->source_id == 46;
            unsigned anchor = landing ? (landingFloor ? 46u : 7u) : island ? 120u : deck ? 31u : lionPlinth ? 37u : 14u;
            int bridge = pack->background_key == UINT64_C(0x1c6929d514001ea6);
            int rightRail = bridge && e->source_id == 89;
            if (bridge) anchor = rightRail ? 89u : 48u;
            int pavilion2 = pack->background_key == UINT64_C(0x7b8a7db3b9adb980);
            int pavilion4 = pack->background_key == UINT64_C(0x627f5a434f854acc);
            int pavilionRight = (pavilion2 && e->source_id == 118) || (pavilion4 && e->source_id == 101);
            if (pavilion2 || pavilion4) anchor = pavilionRight ? e->source_id : pavilion2 ? 112u : 95u;
            int pavilionGangway = pack->background_key == UINT64_C(0xb4abcf5a0da9d3e3);
            int pavilionPost = pavilionGangway && extension && pack->sources[pack->count-1].height == 160 &&
                               e->source_id == (extension->width == 64 ? 66u : 48u);
            if (pavilionGangway) anchor = pavilionPost ? e->source_id : 45u;
            int pavilionIsland = pack->background_key == UINT64_C(0xa43450f64d772510);
            int islandBridge = pavilionIsland && e->source_id == 26;
            if (pavilionIsland) anchor = islandBridge ? 26u : 7u;
            if (extension && e->source_id == anchor && Psyz_VideoGetWidescreen()) {
                const PeForegroundSource* material = extension + (islandBridge || landingFloor || rightRail || pavilionRight || (pavilionPost && extension->width == 64));
                PeForegroundTile* tiles = sideTiles + (islandBridge ? 44 : (rightRail || (pavilionPost && extension->width == 64)) ? 16 : pavilionRight ? extension->height / 4 : landingFloor ? 12 : 0);
                /* Keep the continuation at its anchor sprite's own ordering-table
                 * depth. The material-only selector skips native VRAM. */
                unsigned last = ((e->width+15)/16)*((e->height+15)/16)-1;
                catPrim(&p->packets.tiles[last].sprite,&tiles[0].selection);
                unsigned columns=material->width/16, count=columns*(material->height/16);
                for (unsigned cell=0; cell<count; ++cell) {
                    PeForegroundTile* tile=&tiles[cell];
                    tile->selection=p->packets.tiles[0].selection;
                    tile->selection.words[0]=0xf8800000u|(material->first_cell+cell);
                    tile->sprite=p->packets.tiles[0].sprite;
                    setXY0(&tile->sprite,source.x0+((landing || island || pavilionGangway || (bridge && !rightRail)) ? -(int)material->width : source.w)+(int)(cell%columns)*16,
                           source.y0+(pavilionPost ? (e->source_id == 66 ? -56 : -96) : pavilionGangway ? -24 : bridge ? (rightRail ? -8 : 8) : landing ? (landingFloor ? -8 : -16) : island ? -8 : deck ? -40 : lionPlinth ? 12 : 16)+(int)(cell/columns)*16);
                    if (pavilionIsland) {
                        setXY0(&tile->sprite, source.x0 + (islandBridge ? 64 : -64) + (int)(cell%columns)*16,
                               source.y0 + (islandBridge ? -56 : -120) + (int)(cell/columns)*16);
                    }
                    if (pavilion2 || pavilion4) {
                        int dx = (pavilionRight ? 216 : -168) - pavilion2;
                        int dy = (pavilionRight ? -40 : -24) - pavilion2 - ((int)material->height - 48);
                        setXY0(&tile->sprite, source.x0 + dx + (int)(cell%columns)*16,
                               source.y0 + dy + (int)(cell/columns)*16);
                    }
                    catPrim(&tile->selection,&tile->sprite);
                    if (cell+1<count) catPrim(&tile->sprite,&tiles[cell+1].selection);
                    else catPrim(&tile->sprite,&p->packets.restore_mode);
                }
            }
            p->ready=1;ready++;
        }
    }
    if(!ready) {DrawOTag((OT_TYPE*)head);return 0;}
    RECT stageRect[MAX_STAGE_PAGES];
    if(stageUsed) {
        DrawSync(0);
        for(unsigned page=0;page<stagePages;page++) {
            stageRect[page]=(RECT){stageX[page],stageY[page],64,256};
            for(unsigned row=0;row<256;row++)
                memcpy(stageBackup[page].words+row*64,plan.vram+(stageY[page]+row)*1024+stageX[page],64*2);
            LoadImage(&stageRect[page],(u_long*)stagePixels[page].words);
        }
        DrawSync(0);
    }
    struct {OT_TYPE* node;u_long address;} changed[PE_FOREGROUND_MAX_SOURCES];unsigned changes=0;
    OT_TYPE *node=(OT_TYPE*)head,*previous=NULL;const void* output=head;
    for(unsigned visited=0;visited<65536;visited++) {
        OT_TYPE* next=nextPrim(node);int index=findRegistration(r,node);
        if(index>=0 && storage[index].ready) {
            Replacement* p=&storage[index];
            if(previous) {changed[changes].node=previous;changed[changes++].address=getaddr(previous);setaddr(previous,&p->packets.clip);}
            else output=&p->packets.clip;
            setaddr(&p->packets.restore,getaddr(node));previous=(OT_TYPE*)&p->packets.restore;
        } else previous=node;
        if(isendprim(node))break;node=next;
    }
    /* PsyZ psyz_addque2 calls GPU_Enqueue synchronously, copying LP64 command
     * bodies and interpolation metadata before returning; 32-bit dispatch is
     * immediate. Never restore links before this snapshot completes. */
    DrawOTag((OT_TYPE*)output);
    while(changes) {changes--;setaddr(changed[changes].node,changed[changes].address);}
    if(stageUsed) {DrawSync(0);for(unsigned page=0;page<stagePages;page++)LoadImage(&stageRect[page],(u_long*)stageBackup[page].words);DrawSync(0);}
    return ready;
}
