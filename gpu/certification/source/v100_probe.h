#pragma once
#include <windows.h>
#include <cuda.h>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "v100_identity.h"

namespace ppm_v100 {
namespace fs=std::filesystem;
struct Board {
    std::string name;
    std::wstring id;
    size_t memory=0;
    int visible=-1;
    int major=0, minor=0;
    std::string label() const {
        return name+" / "+std::to_string(memory>>20)+" MiB / CUDA #"+std::to_string(visible)+" / CC "+std::to_string(major)+"."+std::to_string(minor);
    }
};
struct Result {
    Board card;
    fs::path cuda;
    std::string error;
    bool ok() const {return error.empty() && !card.id.empty();}
};
inline std::wstring env(const wchar_t* key){
    DWORD n=GetEnvironmentVariableW(key,nullptr,0);
    if(!n)return {};
    std::vector<wchar_t> data(n);
    DWORD used=GetEnvironmentVariableW(key,data.data(),n);
    return used && used<n?std::wstring(data.data(),used):std::wstring();
}
inline std::wstring uuid_string(const CUuuid& id){
    const wchar_t* hex=L"0123456789abcdef";
    std::wstring out=L"GPU-";
    for(int i=0;i<16;++i){
        if(i==4||i==6||i==8||i==10)out+=L'-';
        const auto b=static_cast<unsigned char>(id.bytes[i]);
        out+=hex[b>>4];out+=hex[b&15];
    }
    return out;
}
inline void consider(Board& pick,const Board& candidate,const std::wstring& request){
    if(!request.empty() && _wcsicmp(request.c_str(),L"auto") &&
       request!=std::to_wstring(candidate.visible) && _wcsicmp(request.c_str(),candidate.id.c_str()))return;
    if(candidate.memory>pick.memory)pick=candidate;
}
template<class Fn> Fn driver_fn(HMODULE library,const char* name) {
    FARPROC address=GetProcAddress(library,name);
    Fn fn=nullptr;
    static_assert(sizeof(fn)==sizeof(address));
    std::memcpy(&fn,&address,sizeof(fn));return fn;
}
inline std::string select(Board& pick) {
    // Driver API honors CUDA_VISIBLE_DEVICES. No context or workspace allocated here.
    static HMODULE driver=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!driver)return "driver_missing";
    auto init=driver_fn<decltype(&cuInit)>(driver,"cuInit");
    auto count=driver_fn<decltype(&cuDeviceGetCount)>(driver,"cuDeviceGetCount");
    auto device=driver_fn<decltype(&cuDeviceGet)>(driver,"cuDeviceGet");
    auto name=driver_fn<decltype(&cuDeviceGetName)>(driver,"cuDeviceGetName");
    auto attribute=driver_fn<decltype(&cuDeviceGetAttribute)>(driver,"cuDeviceGetAttribute");
    auto uuid=driver_fn<decltype(&cuDeviceGetUuid_v2)>(driver,"cuDeviceGetUuid_v2");
    auto memory=driver_fn<decltype(&cuDeviceTotalMem_v2)>(driver,"cuDeviceTotalMem_v2");
    if(!init||!count||!device||!name||!attribute||!uuid||!memory)return "driver_update";
    int n=0;
    auto rc=init(0);
    if(rc==CUDA_ERROR_NO_DEVICE)return "no_supported_cuda_gpu";
    if(rc!=CUDA_SUCCESS||count(&n)!=CUDA_SUCCESS)return "driver_init_failed";
    auto request=env(L"CCX_GPU_DEVICE");
    if(request.empty())request=env(L"CCX_V100_DEVICE");
    for(int i=0;i<n;++i){
        CUdevice dev{}; char model[256]{}; int major=-1,minor=-1,mode=-1;CUuuid id{};size_t total=0;
        if(device(&dev,i)!=CUDA_SUCCESS||name(model,255,dev)!=CUDA_SUCCESS||
           attribute(&major,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR,dev)!=CUDA_SUCCESS||
           attribute(&minor,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR,dev)!=CUDA_SUCCESS||
           !supported(model,major,minor)||attribute(&mode,CU_DEVICE_ATTRIBUTE_COMPUTE_MODE,dev)!=CUDA_SUCCESS||
           mode==CU_COMPUTEMODE_PROHIBITED||uuid(&id,dev)!=CUDA_SUCCESS||memory(&total,dev)!=CUDA_SUCCESS||!total)continue;
        consider(pick,Board{model,uuid_string(id),total,i,major,minor},request);
    }
    if(pick.id.empty())return request.empty()||!_wcsicmp(request.c_str(),L"auto")?"no_supported_cuda_gpu":"device_unavailable";
    return {};
}
// Only MKL runtime libraries are loaded from a sibling folder.
inline fs::path mkl_directory(const fs::path& package){
    return package.parent_path()/L"solver";
}
inline Result probe(const fs::path& package){
    Result result;
    try {
        result.error=select(result.card);
        if(!result.error.empty())return result;
        auto path=env(L"CUDA_PATH_V12_9");
        auto pf=env(L"ProgramFiles");
        result.cuda=(path.empty()?fs::path(pf)/L"NVIDIA GPU Computing Toolkit"/L"CUDA"/L"v12.9":fs::path(path))/L"bin";
        auto files=[&result](const fs::path& root,const char* kind,std::initializer_list<const char*> list){
            for(const auto* file:list){
                std::error_code ec;
                if(!root.is_absolute()||!fs::is_regular_file(root/file,ec)){
                    result.error=std::string(kind)+" "+file;return false;
                }
            }
            return true;
        };
        wchar_t sys[MAX_PATH]{};
        if(!GetSystemDirectoryW(sys,MAX_PATH)){result.error="system_directory";return result;}
        if(!files(sys,"visual_cpp_missing",{"vcruntime140.dll","vcruntime140_1.dll","msvcp140.dll","vcomp140.dll"})||
           !files(result.cuda,"cuda_12_9_missing",{"cudart64_12.dll","cublas64_12.dll","cublasLt64_12.dll","cusparse64_12.dll",
               "nvJitLink_120_0.dll","nvrtc64_120_0.dll","nvrtc-builtins64_129.dll"})||
           !files(mkl_directory(package),"mkl_missing",{"mkl_rt.2.dll","mkl_def.2.dll","mkl_core.2.dll","mkl_intel_thread.2.dll","libiomp5md.dll"})||
           !files(package,"package_missing",{"CCX_GPU.exe","CCX_Auto.exe"})||
           !files(package/L"runtime","package_missing",{"ccx_gpu_core.exe","ccxgpu.dll","ccxgpu_inherited.dll","ccxgpu_fp64.dll","ccxgpu_gmres.dll","ccxgpu_fp64_iterative.dll",
               "ccxcontact.dll","ccxelements.dll","cudss64_1.dll","cudss_mtlayer_vcomp14064_1.dll","libarpack.dll","libgcc_s_seh-1.dll",
               "libgfortran-5.dll","libgomp-1.dll","libopenblas.dll","libquadmath-0.dll","libwinpthread-1.dll"}))return result;
    } catch(...){result.error="preflight_error";}
    return result;
}
}
