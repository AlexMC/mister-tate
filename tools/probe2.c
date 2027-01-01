// Cab measurements: which scaler buffer holds the finished frame, memory speeds, output vsync interrupt.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <arm_neon.h>
#define B 0x800000
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}
static int cmp(const void*a,const void*b){double x=*(double*)a,y=*(double*)b;return x<y?-1:x>y;}
static double med(double*v,int n){qsort(v,n,sizeof*v,cmp);return v[n/2];}
static uint32_t sum(const volatile uint8_t*p,int n){uint32_t s=0;for(int i=0;i<n;i+=16){const volatile uint32_t*q=(const volatile uint32_t*)(p+i);s=s*31+q[0]+q[1]*7+q[2]*13+q[3]*17;}return s;}
int main(void){ setvbuf(stdout,0,_IONBF,0); alarm(40);
  int fd=open("/dev/mem",O_RDWR|O_SYNC); uint8_t*m=mmap(0,3*B,PROT_READ,MAP_SHARED,fd,0x20000000), *o=mmap(0,0x400000,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0x22800000);
  if(m==MAP_FAILED||o==MAP_FAILED){perror("map");return 1;}
  int hd=m[2]<<8|m[3],w=m[6]<<8|m[7],h=m[8]<<8|m[9],s=m[10]<<8|m[11]; printf("%dx%d stride %d\n",w,h,s);
  // after a header change in buffer b: which buffers change over the next 12 ms?
  int chg[3]={0},n=0; int last[3]; for(int b=0;b<3;b++)last[b]=((volatile uint8_t*)m)[b*B+5]>>5;
  for(int k=0;k<40;){ int b=-1; while(b<0){for(int i=0;i<3;i++){int c=((volatile uint8_t*)m)[i*B+5]>>5;if(c!=last[i]){last[i]=c;b=i;}}}
    int rows[3]={h/8,h/4,h/2}; uint32_t a[3][3],z; usleep(300); for(int i=0;i<3;i++)for(int r=0;r<3;r++)a[i][r]=sum(m+((b+i)%3)*B+hd+rows[r]*s,w*3/16*16);
    usleep(11000); for(int i=0;i<3;i++){int c=0;for(int r=0;r<3;r++){z=sum(m+((b+i)%3)*B+hd+rows[r]*s,w*3/16*16);c|=z!=a[i][r];}chg[i]+=c;} k++; n++; for(int i=0;i<3;i++)last[i]=((volatile uint8_t*)m)[i*B+5]>>5; }
  printf("header changed in b: content changes afterwards in b %d, b+1 %d, b+2 %d of %d\n",chg[0],chg[1],chg[2],n);
  static uint8_t c[512*1024] __attribute__((aligned(64))); double v[60];
  for(int i=0;i<60;i++){double t=now();for(int y=0;y<h;y++){const uint8_t*q=m+hd+y*s;uint8_t*d=c+y*s;for(int x=0;x<w*3;x+=64){uint8x16x4_t a=vld1q_u8_x4(q+x);vst1q_u8_x4(d+x,a);}}v[i]=now()-t;usleep(2000);} printf("read %d KB: %.2f ms\n",w*3*h/1024,med(v,60));
  for(int i=0;i<60;i++){double t=now();for(int y=0;y<h;y++){const uint8_t*q=m+hd+y*s;uint8_t*d=c+y*s;asm volatile("mov r3,%2\n1: vldmia %0!,{d0-d7}\n vstmia %1!,{d0-d7}\n subs r3,r3,#64\n bgt 1b":"+r"(q),"+r"(d):"r"(w*3):"r3","cc","memory","d0","d1","d2","d3","d4","d5","d6","d7");}v[i]=now()-t;usleep(2000);} printf("read vldm: %.2f ms\n",med(v,60));
  for(int i=0;i<60;i++){double t=now();for(int y=0;y<224;y++)for(int x=0;x<1024;x+=64){vst1q_u8_x4(o+y*2048+x,vld1q_u8_x4(c+x));}v[i]=now()-t;usleep(2000);} printf("write 224 KB uncached: %.2f ms\n",med(v,60));
  int f=open("/dev/fb0",O_RDWR); struct fb_fix_screeninfo x; struct fb_var_screeninfo vr; if(f>=0&&!ioctl(f,FBIOGET_FSCREENINFO,&x)&&!ioctl(f,FBIOGET_VSCREENINFO,&vr)){printf("fb0 %s smem %lx len %u  %ux%u stride %u\n",x.id,x.smem_start,x.smem_len,vr.xres,vr.yres,x.line_length);
    if(x.smem_len>=224*1024){uint8_t*g=mmap(0,x.smem_len,PROT_READ|PROT_WRITE,MAP_SHARED,f,0); if(g!=MAP_FAILED){for(int i=0;i<60;i++){double t=now();for(int k=0;k<224*1024;k+=64)vst1q_u8_x4(g+k,vld1q_u8_x4(c+(k&1023)));v[i]=now()-t;usleep(2000);}printf("write 224 KB through fb0: %.2f ms\n",med(v,60));}}
    uint32_t zero=0; double p=0; puts("waiting for vsync"); alarm(6); int k=0; for(int i=0;i<200;i++){if(ioctl(f,FBIO_WAITFORVSYNC,&zero)){perror("waitvsync");break;}double t=now();if(p&&k<60)v[k++]=t-p;p=t;} if(k){double lo=1e9,hi=0;for(int i=0;i<k;i++){if(v[i]<lo)lo=v[i];if(v[i]>hi)hi=v[i];}printf("vsync irq spacing %.3f ms (%.3f..%.3f)\n",med(v,k),lo,hi);} }
  return 0;}
