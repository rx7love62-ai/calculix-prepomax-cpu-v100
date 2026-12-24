#pragma once
#include <cstring>
namespace ppm_v100 {
inline bool supported(const char* name,int major,int minor) {
    if (!name || major!=7 || minor!=0) return false;
    for (const char* p=name;(p=std::strstr(p,"V100"))!=nullptr;++p) {
        if (p!=name && p[-1]!=' ' && p[-1]!='-') continue;
        const char* q=p+4;
        if (*q=='S') ++q;
        if (!*q || *q==' ' || *q=='-') return true;
    }
    return false;
}
}
