#include "ccx_contact_packet.h"
#include <cmath>
#include <cstring>
static bool face_nodes(int n){return n==3||n==4||n==6||n==8;}
extern "C" int ccx_contact_packet_valid_v1(const CCXContactPacketV1*p){
 return p&&p->abi_version==CCX_CONTACT_PACKET_ABI_V1&&face_nodes(p->nm)&&face_nodes(p->ns)&&!(p->flags&~CCX_CONTACT_PACKET_SYMMETRIZE_UPPER);
}
extern "C" int ccx_contact_packet_make_v1(CCXContactPacketV1*out,int nm,int ns,const double*shpm,const double*shps,const double*core,uint32_t flags){
 if(!out||!shpm||!shps||!core||!face_nodes(nm)||!face_nodes(ns)||(flags&~CCX_CONTACT_PACKET_SYMMETRIZE_UPPER))return 0;
 CCXContactPacketV1 p{};p.abi_version=CCX_CONTACT_PACKET_ABI_V1;p.nm=nm;p.ns=ns;p.flags=flags;
 std::memcpy(p.core,core,sizeof p.core);for(int k=0;k<nm;k++)std::memcpy(p.wm+k,shpm+7*k+3,sizeof(double));for(int k=0;k<ns;k++)std::memcpy(p.ws+k,shps+7*k+3,sizeof(double));
 *out=p;return 1;
}
extern "C" int ccx_contact_packet_finite_v1(const CCXContactPacketV1*p){
 if(!ccx_contact_packet_valid_v1(p))return 0;
 for(double v:p->core)if(!std::isfinite(v))return 0;
 for(int k=0;k<p->nm;k++)if(!std::isfinite(p->wm[k]))return 0;
 for(int k=0;k<p->ns;k++)if(!std::isfinite(p->ws[k]))return 0;
 return 1;
}
static double raw(const CCXContactPacketV1*p,int row,int col){
 const int k=row/3,l=col/3,i=row%3,j=col%3;double weight;
 if(k<p->nm){if(l<p->nm)weight=p->wm[k]*p->wm[l];else weight=(-p->ws[l-p->nm])*p->wm[k];}
 else{if(l<p->nm)weight=(-p->ws[k-p->nm])*p->wm[l];else weight=p->ws[k-p->nm]*p->ws[l-p->nm];}
 return weight*p->core[i+3*j];
}
extern "C" double ccx_contact_packet_value_v1(const CCXContactPacketV1*p,int row,int col){
 const double v=raw(p,row,col);if((p->flags&CCX_CONTACT_PACKET_SYMMETRIZE_UPPER)&&row<col)return (v+raw(p,col,row))/2.0;return v;
}
extern "C" int ccx_contact_packet_expand_v1(const CCXContactPacketV1*p,double*s){
 if(!s||!ccx_contact_packet_valid_v1(p))return 0;
 const int n=3*(p->nm+p->ns);
 const int nodes=p->nm+p->ns;
 for(int l=0;l<nodes;l++)for(int k=0;k<nodes;k++){
  double weight;
  if(k<p->nm){if(l<p->nm)weight=p->wm[k]*p->wm[l];else weight=(-p->ws[l-p->nm])*p->wm[k];}
  else{if(l<p->nm)weight=(-p->ws[k-p->nm])*p->wm[l];else weight=p->ws[k-p->nm]*p->ws[l-p->nm];}
  for(int j=0;j<3;j++)for(int i=0;i<3;i++)s[3*k+i+60*(3*l+j)]=weight*p->core[i+3*j];
 }
 if(p->flags&CCX_CONTACT_PACKET_SYMMETRIZE_UPPER)for(int col=0;col<n;col++)for(int row=0;row<col;row++)s[row+60*col]=(s[row+60*col]+s[col+60*row])/2.0;
 return 1;
}
