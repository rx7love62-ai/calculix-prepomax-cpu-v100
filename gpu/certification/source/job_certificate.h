#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <filesystem>
#include "input_certificate.h"
#pragma comment(lib, "bcrypt.lib")

namespace ccx_cert {
namespace detail {
class WinHandle {
public:
    HANDLE value=nullptr;
    WinHandle()=default;
    explicit WinHandle(HANDLE h):value(h){}
    WinHandle(const WinHandle&)=delete;
    WinHandle& operator=(const WinHandle&)=delete;
    bool valid() const {return value&&value!=INVALID_HANDLE_VALUE;}
    void reset(){if(valid())CloseHandle(value);value=nullptr;}
    ~WinHandle(){reset();}
};
struct View {
    void* data;
    explicit View(void* p):data(p){}
    View(const View&)=delete;
    View& operator=(const View&)=delete;
    ~View(){if(data)UnmapViewOfFile(data);}
};
inline std::wstring unique_mapping_name() {
    UCHAR nonce[16]{};
    require(BCryptGenRandom(nullptr,nonce,sizeof(nonce),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0,"mapping_nonce_unavailable");
    const wchar_t digits[]=L"0123456789abcdef";
    std::wstring name=L"Local\\CCXFD_"+std::to_wstring(GetCurrentProcessId())+L"_";
    for(UCHAR b:nonce){name.push_back(digits[b>>4]);name.push_back(digits[b&15]);}
    return name;
}
inline int worker_limit() {
    DWORD_PTR process=0,system=0;
    int count=0;
    if(GetProcessAffinityMask(GetCurrentProcess(),&process,&system))
        for(;process;process&=process-1)++count;
    int workers=std::max(1,std::min(8,count));
    wchar_t omp[32]{};
    DWORD nr=GetEnvironmentVariableW(L"OMP_NUM_THREADS",omp,32);
    if(nr==0)return workers;
    if(nr>=32)return 1;
    wchar_t* end=nullptr;
    long wanted=wcstol(omp,&end,10);
    if(wanted<=0||end==omp||(*end!=0&&*end!=L','))return 1;
    return int(std::min(long(workers),wanted));
}
}
class JobCertificate {
    detail::WinHandle input_,mapping_;
    std::string kind_="legacy",reason_="no_input";
    std::wstring grid_name_;
    double elongation_=1,concentration_=0;
    int equations_=0,steps_=0,element_nodes_=0,curved_elements_=0,hex_checked_=0;
    bool publish(const detail::Grid& grid) {
        if(grid.map.empty())return false;
        const std::uint64_t bytes=sizeof(GridHeader)+grid.map.size()*sizeof(int);
        std::wstring name=detail::unique_mapping_name();
        mapping_.value=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,
                DWORD(bytes>>32),DWORD(bytes),name.c_str());
        if(!mapping_.valid()||GetLastError()==ERROR_ALREADY_EXISTS){mapping_.reset();return false;}
        detail::View view(MapViewOfFile(mapping_.value,FILE_MAP_WRITE,0,0,SIZE_T(bytes)));
        if(!view.data){mapping_.reset();return false;}
        std::memcpy(view.data,&grid.header,sizeof(grid.header));
        std::memcpy(static_cast<char*>(view.data)+sizeof(grid.header),grid.map.data(),grid.map.size()*sizeof(int));
        grid_name_=std::move(name);
        return true;
    }
public:
    // Keep this object alive until the final solver child exits. The input is
    // not shared for write/delete, and the mapping disappears with its last handle.
    explicit JobCertificate(const std::filesystem::path& path) {
        try {
            input_.value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
            detail::require(input_.valid(),"exclusive_input_read_unavailable");
            LARGE_INTEGER size{};
            detail::require(GetFileSizeEx(input_.value,&size)&&size.QuadPart>0&&
                size.QuadPart<=768LL*1024*1024,"input_size_outside_checked_range");
            detail::WinHandle file_map(CreateFileMappingW(input_.value,nullptr,PAGE_READONLY,0,0,nullptr));
            detail::require(file_map.valid(),"input_mapping_unavailable");
            detail::View source(MapViewOfFile(file_map.value,FILE_MAP_READ,0,0,0));
            detail::require(source.data!=nullptr,"input_view_unavailable");
            detail::Parser parser;
            parser.geom.max_workers=detail::worker_limit();
            parser.scan({static_cast<const char*>(source.data),size_t(size.QuadPart)});
            elongation_=parser.geom.elongation;concentration_=parser.geom.shape_concentration;
            equations_=parser.same_dofs?parser.free_dofs:0;
            steps_=parser.step;element_nodes_=parser.deck.kind;curved_elements_=element_nodes_==10?parser.geom.nonaffine_count:0;
            hex_checked_=element_nodes_==8?parser.geom.nonaffine_count:0;
            if(hex_checked_)detail::require(steps_==1&&equations_>0,"hex8_requires_single_linear_step");
            kind_="elastic_spd";reason_=parser.same_dofs?"linear_elastic_constrained":"linear_elastic_step_varying_dofs";
            if(hex_checked_)reason_="hex8_bernstein_rank18";
            if(!parser.grid.map.empty()) {
                if(publish(parser.grid)){kind_="cartesian_c3d8";reason_="complete_uniform_grid_fixed_layout";}
                else reason_="grid_mapping_unavailable";
            }
        } catch(const std::exception& ex) {
            kind_="legacy";reason_=ex.what();input_.reset();mapping_.reset();
            grid_name_.clear();equations_=steps_=element_nodes_=curved_elements_=hex_checked_=0;
        }
    }
    JobCertificate(const JobCertificate&)=delete;
    JobCertificate& operator=(const JobCertificate&)=delete;
    const std::string& classification() const {return kind_;}
    const std::string& reason() const {return reason_;}
    const std::wstring& grid_name() const {return grid_name_;}
    int equations() const {return equations_;}
    int steps() const {return steps_;}
    int element_nodes() const {return element_nodes_;}
    int curved_elements() const {return curved_elements_;}
    double concentration() const {return concentration_;}
    double elongation() const {return elongation_;}
    int checked_hex() const {return hex_checked_;}
    bool certified() const {return kind_!="legacy";}
};
}
