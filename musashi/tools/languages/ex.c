#include <stdint.h>
#include <string.h>
// expands n compressed bytes (4096-byte blocks) into out (cap); returns size
long expand(const uint8_t*s,long n,uint8_t*o,long cap){long w=0;for(long k=0;k<n;k+=4096){long len=n-k<4096?n-k:4096;long nb=len*8,p=0;uint8_t ring[256]={0};uint8_t r=1;const uint8_t*b=s+k;
#define B(c) ({uint32_t v=0;for(int i=0;i<(c);i++,p++)v=v<<1|(p<nb?(b[p>>3]>>(7-(p&7))&1):0);v;})
while(p+9<=nb){if(B(1)){uint8_t c=B(8);ring[r++]=c;if(w<cap)o[w]=c;w++;}else{uint8_t f=B(8);if(!f)break;int m=B(4)+2;while(m--){uint8_t c=ring[f++];ring[r++]=c;if(w<cap)o[w]=c;w++;}}}}return w;}
