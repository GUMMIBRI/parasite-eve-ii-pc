/* Hidden-GPU integration probe using supplied synthetic native pixels.
 * Not a default CTest: needs a GPU and locally built atlas fixture. */
#include "port/backgrounds.h"
#include <psyz.h>
#include <psyz/video.h>
#include <libgpu.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void Psyz_PadsOverride(int port,char* frame,int length) {(void)port;(void)frame;(void)length;}
static unsigned short pixels[320*240],before[1024*512],after[1024*512];
int main(int argc,char** argv)
{
    if(argc!=4 && argc!=5)return 2;
    FILE* file=fopen(argv[1],"rb");
    if(!file || fread(pixels,2,320*240,file)!=320*240)return 2;
    fclose(file);
    ResetGraph(0);
    Psyz_VideoSetVsyncMode(PSYZ_VSYNC_LIMITLESS);
    Psyz_VideoSetInternalResolution(argc==5?(unsigned)atoi(argv[4]):4);
    int buffer_y=getenv("PE2_PROBE_BUFFER_Y")?atoi(getenv("PE2_PROBE_BUFFER_Y")):0;
    if(buffer_y!=0 && buffer_y!=272)return 2;
    DRAWENV draw;DISPENV display;
    SetDefDrawEnv(&draw,0,buffer_y,320,240);SetDefDispEnv(&display,0,buffer_y,320,240);
    draw.ofs[0]=160;draw.ofs[1]=120+buffer_y; /* PE2 uses centred coordinates. */
    PutDrawEnv(&draw);PutDispEnv(&display);SetDispMask(1);
    Psyz_VideoVSync(0);
    RECT rect={0,buffer_y,320,240},all={0,0,1024,512};
    LoadImage(&rect,(u_long*)pixels);DrawSync(0);
    StoreImage(&all,(u_long*)before);
    peBackgroundSetWidescreen(atoi(argv[2]));
    peBackgroundDraw(pixels,0,buffer_y,0);
    const char* movie=getenv("PE2_PROBE_MOVIE_FRAME");
    if(movie) {
        RECT patch={77,(short)(17+buffer_y),176,144};
        static unsigned short motion[176*144];
        file=fopen(movie,"rb");
        if(!file || fread(motion,sizeof(*motion),176*144,file)!=176*144)return 2;
        fclose(file);
        LoadImage(&patch,(u_long*)motion);
        DrawSync(0);
        StoreImage(&all,(u_long*)before);
        peBackgroundPresentMovie(buffer_y,77,17,176,144);
    }
    DrawSync(0);Psyz_VideoVSync(0);
    StoreImage(&all,(u_long*)after);
    unsigned differences=0;for(unsigned i=0;i<1024*512;i++)differences+=before[i]!=after[i];
    int w,h;unsigned char* rgb=Psyz_VideoAllocRenderedFrame(&w,&h);
    if(!rgb)return 3;
    file=fopen(argv[3],"wb");if(!file)return 3;
    fprintf(file,"P6\n%d %d\n255\n",w,h);fwrite(rgb,3,(size_t)w*h,file);fclose(file);free(rgb);
    printf("Native differences: %u; rendered %dx%d\n",differences,w,h);
    if(getenv("PE2_PROBE_RELOAD")) {
        const char* root=getenv("PE2_HD_BACKGROUNDS");if(!root)return 4;
        for(int step=0;step<5;step++) {
            const char* suffix[]={"disabled","reenabled","missing","restored","same-folder"};
            if(!peBackgroundConfigurePack(step==2?"/nonexistent-pe2-probe-pack":root,step!=0))return 4;
            LoadImage(&rect,(u_long*)pixels);DrawSync(0);
            peBackgroundDraw(pixels,0,buffer_y,0);DrawSync(0);Psyz_VideoVSync(0);
            StoreImage(&all,(u_long*)after);
            for(unsigned i=0;i<1024*512;i++)if(before[i]!=after[i])return 4;
            rgb=Psyz_VideoAllocRenderedFrame(&w,&h);if(!rgb)return 4;
            char path[4096];snprintf(path,sizeof path,"%s.%s.ppm",argv[3],suffix[step]);
            file=fopen(path,"wb");if(!file)return 4;
            fprintf(file,"P6\n%d %d\n255\n",w,h);fwrite(rgb,3,(size_t)w*h,file);fclose(file);free(rgb);
        }
        if(peBackgroundConfigurePack("invalid\npath",1) || peBackgroundConfigurePack("",2))return 4;
    }
    return (!atoi(argv[2]) || movie) && differences?1:0;
}
