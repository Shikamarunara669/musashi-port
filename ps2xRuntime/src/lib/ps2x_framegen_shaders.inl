// Written from the tested shaders (cloud workspace fg/fg2.py).
static const char *kFgQuad = R"(#version 330
out vec2 uv; void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); uv=p; gl_Position=vec4(p*2.0-1.0,0,1);}
)";
static const char *kFgDown = R"(#version 330
in vec2 uv; out vec4 o;
uniform sampler2D a; // brightness, a quarter of the size: 4 bilinear taps
void main(){ vec2 t=1.0/vec2(textureSize(a,0)); vec3 s=vec3(0); for(int y=-1;y<=1;y+=2) for(int x=-1;x<=1;x+=2) s+=texture(a,uv+vec2(x,y)*t*1.0).rgb;
 s*=.25; o=vec4(dot(s,vec3(.3,.55,.15)),s.r-s.g,s.b-s.g,1); }
)";
static const char *kFgHalf = R"(#version 330
in vec2 uv; out vec4 o;
uniform sampler2D a; void main(){ vec2 t=.5/vec2(textureSize(a,0)); o=(texture(a,uv+t*vec2(1,1))+texture(a,uv+t*vec2(-1,1))+texture(a,uv+t*vec2(1,-1))+texture(a,uv-t))*.25; }
)";
static const char *kFgMatch = R"(#version 330
in vec2 uv; out vec4 o;
const int N=25; const vec2 P[25]=vec2[](vec2(-2.00,-2.00),vec2(-1.00,-2.00),vec2(0.00,-2.00),vec2(1.00,-2.00),vec2(2.00,-2.00),vec2(-2.00,-1.00),vec2(-1.00,-1.00),vec2(0.00,-1.00),vec2(1.00,-1.00),vec2(2.00,-1.00),vec2(-2.00,0.00),vec2(-1.00,0.00),vec2(0.00,0.00),vec2(1.00,0.00),vec2(2.00,0.00),vec2(-2.00,1.00),vec2(-1.00,1.00),vec2(0.00,1.00),vec2(1.00,1.00),vec2(2.00,1.00),vec2(-2.00,2.00),vec2(-1.00,2.00),vec2(0.00,2.00),vec2(1.00,2.00),vec2(2.00,2.00));
uniform sampler2D a,b,prev; uniform int range_; uniform int first;
vec2 T; vec3 self[N]; float cost(vec2 m){ float s=0.; for(int k=0;k<N;k++){ vec3 d=abs(self[k]-texture(b,uv+(P[k]+m)*T).rgb); s+=min(d.x+.5*(d.y+d.z),.3); } 
   vec2 e=uv+m*T; if(any(lessThan(e,vec2(0)))||any(greaterThan(e,vec2(1)))) s+=.05*float(N); return s/float(N); }
void main(){ T=1.0/vec2(textureSize(a,0)); for(int k=0;k<N;k++) self[k]=texture(a,uv+P[k]*T).rgb; vec2 best=vec2(0); float c=cost(best)-.0015;
  if(first==0){ vec2 pt=1.0/vec2(textureSize(prev,0)); vec2 seen=vec2(0);
    for(int k=0;k<9;k++){ vec2 m=texture(prev,uv+vec2(k%3-1,k/3-1)*pt*1.0).xy*2.; if(dot(m-seen,m-seen)<.01) continue; seen=m; float e=cost(m)+(k==4?-.0008:0.); if(e<c){c=e;best=m;} } }
  vec2 mid=best; for(int y=-range_;y<=range_;y++) for(int x=-range_;x<=range_;x++){ if(x==0&&y==0) continue; vec2 m=mid+vec2(x,y)*1.0; float e=cost(m)+.0006*length(vec2(x,y)); if(e<c){c=e;best=m;} }
  o=vec4(best,max(c,0.),1); }
)";
static const char *kFgMatchFine = R"(#version 330
in vec2 uv; out vec4 o;
const int N=25; const vec2 P[25]=vec2[](vec2(-2.00,-2.00),vec2(-1.00,-2.00),vec2(0.00,-2.00),vec2(1.00,-2.00),vec2(2.00,-2.00),vec2(-2.00,-1.00),vec2(-1.00,-1.00),vec2(0.00,-1.00),vec2(1.00,-1.00),vec2(2.00,-1.00),vec2(-2.00,0.00),vec2(-1.00,0.00),vec2(0.00,0.00),vec2(1.00,0.00),vec2(2.00,0.00),vec2(-2.00,1.00),vec2(-1.00,1.00),vec2(0.00,1.00),vec2(1.00,1.00),vec2(2.00,1.00),vec2(-2.00,2.00),vec2(-1.00,2.00),vec2(0.00,2.00),vec2(1.00,2.00),vec2(2.00,2.00));
uniform sampler2D a,b,prev; uniform int range_; uniform int first;
vec2 T; vec3 self[N]; float cost(vec2 m){ float s=0.; for(int k=0;k<N;k++){ vec3 d=abs(self[k]-texture(b,uv+(P[k]+m)*T).rgb); s+=min(d.x+.5*(d.y+d.z),.3); } 
   vec2 e=uv+m*T; if(any(lessThan(e,vec2(0)))||any(greaterThan(e,vec2(1)))) s+=.05*float(N); return s/float(N); }
void main(){ T=1.0/vec2(textureSize(a,0)); for(int k=0;k<N;k++) self[k]=texture(a,uv+P[k]*T).rgb; vec2 best=vec2(0); float c=cost(best)-.0015;
  if(first==0){ vec2 pt=1.0/vec2(textureSize(prev,0)); vec2 seen=vec2(0);
    for(int k=0;k<9;k++){ vec2 m=texture(prev,uv+vec2(k%3-1,k/3-1)*pt*1.0).xy*2.; if(dot(m-seen,m-seen)<.01) continue; seen=m; float e=cost(m)+(k==4?-.0008:0.); if(e<c){c=e;best=m;} } }
  vec2 mid=best; for(int y=-range_;y<=range_;y++) for(int x=-range_;x<=range_;x++){ if(x==0&&y==0) continue; vec2 m=mid+vec2(x,y)*.5; float e=cost(m)+.0006*length(vec2(x,y)); if(e<c){c=e;best=m;} }
  o=vec4(best,max(c,0.),1); }
)";
static const char *kFgMedian = R"(#version 330
in vec2 uv; out vec4 o;
uniform sampler2D a; void main(){ vec2 t=1.0/vec2(textureSize(a,0)); vec4 v[9]; for(int k=0;k<9;k++) v[k]=texture(a,uv+vec2(k%3-1,k/3-1)*t);
  float bs=1e9; for(int i=0;i<9;i++){ float s=0.; for(int j=0;j<9;j++) s+=distance(v[i].xy,v[j].xy); s*=1.+v[i].z*4.; if(s<bs){bs=s;o=v[i];} } }
)";
static const char *kFgSplatVs = R"(#version 330
uniform sampler2D flow,wide; uniform float grow; flat out vec3 mv; 
void main(){ ivec2 s=textureSize(flow,0); int i=gl_VertexID/6,k=gl_VertexID%6; ivec2 c=ivec2(i%s.x,i/s.x); vec4 f=texelFetch(flow,c,0);
  vec2 corner=vec2(k==1||k==2||k==4?1.:0.,k==2||k==4||k==5?1.:0.); vec2 q=(vec2(c)+.5+(corner-.5)*grow+f.xy*.5)/vec2(s);
  vec2 all=textureLod(wide,(vec2(c)+.5)/vec2(s),0.).xy*8.0; float other=length(f.xy-all); // moves differently from what is around it: an object or the dials
  float good=1.-clamp(f.z*12.,0.,1.); mv=f.xyz; gl_Position=vec4(q*2.-1.,1.-1.9*clamp(good*(.25+.75*clamp(other/12.,0.,1.)),0.,1.)*.999,1); 
  if(f.z>.12) gl_Position=vec4(2,2,2,1); }
)";
static const char *kFgSplatFs = R"(#version 330
flat in vec3 mv; out vec4 o; uniform float dir; void main(){ o=vec4(mv.xy*dir,mv.z,1); }
)";
static const char *kFgWarp = R"(#version 330
in vec2 uv; out vec4 o;
const vec2 OFS[5]=vec2[](vec2(0),vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1));
uniform sampler2D a,b,fa,fb; 
void main(){ vec2 fs=vec2(textureSize(fa,0)), ft=1./fs, px=1./vec2(textureSize(a,0)); vec3 A0=texture(a,uv).rgb,B0=texture(b,uv).rgb;
  vec3 r=(A0+B0)*.5; float c=dot(abs(A0-B0),vec3(1)); { for(int j=0;j<4;j++){ vec2 q=OFS[j+1]*px*3.; c+=.5*dot(abs(texture(a,uv+q).rgb-texture(b,uv+q).rgb),vec3(1)); } } vec4 fa0=texture(fa,uv),fb0=texture(fb,uv);
  // nothing moves here: the picture as it is
  float moves=max(fa0.w>.5?length(fa0.xy):0.,fb0.w>.5?length(fb0.xy):0.); if(moves<.12&&c<.6){ o=vec4(r,1); return; }
  c+=.10*clamp(moves*2.,0.,1.); bool got=false;
  for(int k=0;k<10;k++){ vec4 f= k<5?texture(fa,uv+OFS[k]*ft*1.):texture(fb,uv+OFS[k-5]*ft*1.); if(f.w<.5) continue; vec2 m=f.xy*ft; vec2 pa=uv-m*.5,pb=uv+m*.5; vec3 x=texture(a,pa).rgb,y=texture(b,pb).rgb;
    float e=dot(abs(x-y),vec3(1)); for(int j=0;j<4;j++){ vec2 q=OFS[j+1]*px*3.; e+=.5*dot(abs(texture(a,pa+q).rgb-texture(b,pb+q).rgb),vec3(1)); }
    e+= (k==0||k==5)?0.:.10; bool oa=any(lessThan(pa,vec2(0)))||any(greaterThan(pa,vec2(1))),ob=any(lessThan(pb,vec2(0)))||any(greaterThan(pb,vec2(1)));
    vec3 z= oa&&!ob?y: ob&&!oa?x:(x+y)*.5; if(oa||ob) e=min(e,.25)+.05;
    if(e<c){c=e;r=z;got=true;} }
  o=vec4(r,1); }
)";
