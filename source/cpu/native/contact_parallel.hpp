#pragma once
#include <cstdint>
#include <vector>
namespace ccxcontact {
using I=int32_t;
struct View {
 I ntie,ncont,*mi;char *tieset;I *itietri,*itiefac,*ipkon,*kon;
 char *lakon;I *koncont;double *co,*vold,*cg,*straight;
 I *islavsurf,*imastop,*ipe,*ime;
};
struct Face {I tie,face,count;std::vector<double> points;};
struct Output {
 std::vector<Face> faces;std::vector<double> flat;
 double seconds=0,sort_seconds=0;uint64_t scratch_reserved=0;
 I actual_threads=1;uint64_t final_legacy_capacity=0;
};
Output integrate(View s,I cap,I requested,uint64_t budget);
}
