#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <memory>
#include "job_certificate.h"
#include "mortar_order_auto.h"
#include "v100_probe.h"
static std::wstring quote(const std::wstring& value){
    std::wstring r=L"\"";size_t slashes=0;
    for(wchar_t ch:value){if(ch==L'\\'){++slashes;continue;}if(ch==L'\"'){r.append(slashes*2+1,L'\\');r+=ch;}else{r.append(slashes,L'\\');r+=ch;}slashes=0;}
    r.append(slashes*2,L'\\');r+=L'\"';return r;
}
static void set_default(const wchar_t* key,const std::wstring& value){if(GetEnvironmentVariableW(key,nullptr,0)==0)SetEnvironmentVariableW(key,value.c_str());}
static std::wstring value_of(const wchar_t* key) {
    DWORD n=GetEnvironmentVariableW(key,nullptr,0);
    if(!n)return {};
    std::vector<wchar_t> data(n);
    DWORD length=GetEnvironmentVariableW(key,data.data(),n);
    return length&&length<n?std::wstring(data.data(),length):std::wstring{};
}
static bool child_setting(const wchar_t* key,const wchar_t* value) {
    return SetEnvironmentVariableW(key,value)!=0||(!value&&GetLastError()==ERROR_ENVVAR_NOT_FOUND);
}
static bool select_certificate(const ccx_cert::JobCertificate& proof) {
    const auto request=value_of(L"CCX_CAPACITY_CERTIFIED_SPD");
    if(!child_setting(L"CCX_V100_AUTO_SYMMETRIC",nullptr))return false;
    if(!proof.certified()){
        if(request.empty() && !child_setting(L"CCX_V100_AUTO_SYMMETRIC",L"1"))return false;
        return child_setting(L"CCX_CAPACITY_CERTIFIED_SPD",L"0");
    }
    if(request==L"0")return true;
    const auto mode=value_of(L"CCX_CAPACITY_MODE");
    if(!mode.empty()&&mode!=L"auto"&&mode!=L"normal"&&mode!=L"fixed75"&&mode!=L"adaptive")return true;
    if(!request.empty()&&request!=L"1")return true;
    if(mode.empty()&&!child_setting(L"CCX_CAPACITY_MODE",L"auto"))return false;
    if(proof.checked_hex()) {
        const auto order=value_of(L"CCX_V100_ORDER");
        // Keep tiny jobs and manual/experimental policies on the legacy path.
        if(proof.equations()<100000 || (!order.empty()&&order!=L"default"&&order!=L"nd") ||
           value_of(L"CCX_LARGE_HEX")==L"0" || value_of(L"CCX_V100_RECYCLE")==L"1" ||
           !value_of(L"CCX_V100_CAPTURE_DIR").empty() ||
           (!mode.empty()&&mode!=L"auto")||!proof.grid_name().empty())
            return child_setting(L"CCX_CAPACITY_CERTIFIED_SPD",L"0");
        if(!child_setting(L"CCX_LARGE_HEX_N",std::to_wstring(proof.equations()).c_str()))return false;
    }
    if(proof.steps()==1&&proof.equations()>0 &&
       !child_setting(L"CCX_SINGLE_LINEAR_N",std::to_wstring(proof.equations()).c_str()))return false;
    const wchar_t* kind=proof.grid_name().empty()?L"elastic_spd":L"cartesian_c3d8";
    return child_setting(L"CCX_CAPACITY_CERTIFIED_SPD",L"1")
        &&child_setting(L"CCX_CERTIFIED_CLASS",kind)
        &&(proof.grid_name().empty()||child_setting(L"CCX_CERT_GRID_MAPPING",proof.grid_name().c_str()));
}
struct ScopedHandle {
    HANDLE value;
    explicit ScopedHandle(HANDLE handle):value(handle){}
    ~ScopedHandle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    ScopedHandle(const ScopedHandle&)=delete;
    ScopedHandle& operator=(const ScopedHandle&)=delete;
};
int wmain(int argc,wchar_t** argv){
    if(!child_setting(L"CCX_LARGE_HEX_N",nullptr)||!child_setting(L"CCX_SINGLE_LINEAR_N",nullptr))return 220;
    if(!child_setting(L"CCX_CERTIFIED_CLASS",nullptr)||!child_setting(L"CCX_CERT_GRID_MAPPING",nullptr))return 220;
    std::unique_ptr<ccx_cert::JobCertificate> proof;
    wchar_t own[32768]{};GetModuleFileNameW(nullptr,own,32768);std::filesystem::path package=std::filesystem::path(own).parent_path();
    const auto solver_path = ppm_v100::mkl_directory(package);
    const auto mkl = solver_path / L"mkl_rt.2.dll";
    if (!std::filesystem::is_regular_file(mkl)) {
        std::cerr << "[CCX GPU] Cannot find MKL in sibling solver directory\n";
        return 221;
    }
    const bool info=argc==2 && (std::wstring_view(argv[1])==L"--probe-v100"||std::wstring_view(argv[1])==L"--probe-gpu");
    if (!info && _wcsicmp(value_of(L"CCX_GPU_MODE").c_str(),L"cpu")==0) {
        std::cerr<<"[CCX GPU] CPU mode is disabled in this GPU launcher\n"; return 221;
    }
    std::filesystem::path cuda_path;
    auto core=package/L"runtime"/L"ccx_gpu_core.exe";
    {
        const auto found=ppm_v100::probe(package);
        if(!found.ok()){
            std::cout<<"ERROR "<<found.error<<"\n"<<std::flush;
            std::cerr<<"[CCX GPU] Preflight failed. Check NVIDIA CUDA prerequisites.\n";
            return 221;
        }
        if(info){std::cout<<"OK "<<found.card.label()<<"\n";return 0;}
        if(!child_setting(L"CUDA_VISIBLE_DEVICES",found.card.id.c_str()))return 220;
        cuda_path=found.cuda;
        std::cout<<"[CCX GPU] selected="<<found.card.label()<<" (one device exposed to solver)\n"<<std::flush;
        for(const auto& item:{std::pair{L"CCX_NATIVE_BRIDGE",L"ccxgpu.dll"},std::pair{L"CCX_CONTACT_BRIDGE",L"ccxcontact.dll"},
                              std::pair{L"CCX_ELEMENT_BRIDGE",L"ccxelements.dll"}})
            set_default(item.first,(package/L"runtime"/item.second).wstring());
    }
    SetEnvironmentVariableW(L"CCX_USE_CUDSS",L"1");
    SetEnvironmentVariableW(L"CCX_CPU_MKL",mkl.c_str());
    SetEnvironmentVariableW(L"PASTIX_GPU",L"0");SetEnvironmentVariableW(L"PASTIX_MIXED_PRECISION",L"0");
    set_default(L"CCX_CUDSS_MT",L"1");set_default(L"CCX_CUDSS_THREADS",L"8");set_default(L"OMP_NUM_THREADS",L"8");set_default(L"MKL_NUM_THREADS",L"8");set_default(L"CCX_NPROC_EQUATION_SOLVER",L"8");set_default(L"CCX_NPROC_RESULTS",L"8");set_default(L"CCX_GPU_HYBRID",L"0");
    set_default(L"OPENBLAS_NUM_THREADS",L"1");
    std::wstring job;
    for(int i=1;i<argc;++i){if(std::wstring(argv[i])==L"-i"&&i+1<argc)job=argv[++i];else if(argv[i][0]!=L'-'&&job.empty())job=argv[i];}
    if(!job.empty()){
        auto inp=std::filesystem::path(job+L".inp");
        // Keep the input's actual file object open during log validation. Do not
        // share deletion, so an ordinary rename/replacement cannot change it.
        ScopedHandle input_handle(CreateFileW(inp.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(input_handle.value==INVALID_HANDLE_VALUE){std::cerr<<"[CCX GPU] Cannot open input for safe log validation. Input unchanged.\n";return 220;}
        std::ifstream f(inp);std::string line;bool static_found=false,unsupported=false;
        wchar_t auto_flag[4]{}, order_value[16]{};
        DWORD auto_length=GetEnvironmentVariableW(L"CCX_MORTAR_ORDER_AUTO",auto_flag,4);
        DWORD order_length=GetEnvironmentVariableW(L"CCX_V100_ORDER",order_value,16);
        bool auto_mortar=ccx_mortar_auto::eligible(true,
            auto_length<4?std::wstring_view(auto_flag):std::wstring_view(),
            order_length<16?std::wstring_view(order_value):std::wstring_view(L"explicit"));
        ccx_mortar_auto::Scanner contact_order;
        if(!f.is_open()){std::cerr<<"[CCX GPU] Cannot read analysis input. Input unchanged.\n";return 220;}
        while(std::getline(f,line)){if(auto_mortar)contact_order.line(line);if(line.empty()||line.front()!='*')continue;std::transform(line.begin(),line.end(),line.begin(),[](unsigned char ch){return char(std::toupper(ch));});
            if(line.rfind("*STATIC",0)==0){static_found=true;if(line.find("PARDISO")==std::string::npos)unsupported=true;}
            for(auto keyword:{"*DYNAMIC","*FREQUENCY","*BUCKLE","*COMPLEX FREQUENCY","*HEAT TRANSFER","*STEADY STATE DYNAMICS","*MODAL DYNAMIC"})if(line.rfind(keyword,0)==0)unsupported=true;
        }
        if(f.bad()||!f.eof()){std::cerr<<"[CCX GPU] Failed while reading analysis input. Input unchanged.\n";return 220;}
        if(!static_found||unsupported){std::cerr<<"[CCX GPU] This build requires *STATIC,SOLVER=PARDISO. Only static analysis is enabled. Input unchanged.\n";return 220;}
        contact_order.finish();
        if(auto_mortar&&contact_order.has_include())
            std::cerr<<"[CCX GPU] Mortar order auto inspects the top-level input only; *INCLUDE files are not expanded. Set CCX_V100_ORDER=btf explicitly for included MORTAR cards.\n";
        if(auto_mortar&&contact_order.has_mortar()){
            if(!SetEnvironmentVariableW(L"CCX_V100_ORDER",L"btf")){
                std::cerr<<"[CCX GPU] Cannot set automatic MORTAR ordering. Input unchanged.\n";return 220;
            }
            std::cout<<"[CCX GPU] ordering=btf reason=top_level_contact_pair_type_mortar\n"<<std::flush;
        }
        set_default(L"CCX_GPU_LOG",job+L".gpu.jsonl");
        // A new run must never display GPU success events left by an earlier run.
        DWORD log_size=GetEnvironmentVariableW(L"CCX_GPU_LOG",nullptr,0);std::vector<wchar_t> log_path(log_size+1);
        DWORD log_length=GetEnvironmentVariableW(L"CCX_GPU_LOG",log_path.data(),DWORD(log_path.size()));
        if(!log_size||!log_length||log_length>=log_path.size()){std::cerr<<"[CCX GPU] Cannot read GPU log path safely. Input unchanged.\n";return 220;}
        // OPEN_ALWAYS never truncates an existing file. Compare the resolved
        // objects (including hard links/reparse targets) before any write, then
        // retain this exact handle for truncation to avoid reopening by name.
        ScopedHandle log_file(CreateFileW(log_path.data(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(log_file.value==INVALID_HANDLE_VALUE){std::cerr<<"[CCX GPU] Cannot open GPU log for safe identity validation. Input unchanged.\n";return 220;}
        BY_HANDLE_FILE_INFORMATION input_info{},log_info{};
        if(!GetFileInformationByHandle(input_handle.value,&input_info)||!GetFileInformationByHandle(log_file.value,&log_info)){
            std::cerr<<"[CCX GPU] Cannot verify input/log file identities. Input unchanged.\n";return 220;
        }
        if(input_info.dwVolumeSerialNumber==log_info.dwVolumeSerialNumber&&input_info.nFileIndexHigh==log_info.nFileIndexHigh&&input_info.nFileIndexLow==log_info.nFileIndexLow){
            std::cerr<<"[CCX GPU] GPU log resolves to the analysis input; refusing to overwrite it. Input unchanged.\n";return 220;
        }
        LARGE_INTEGER beginning{};
        if(!SetFilePointerEx(log_file.value,beginning,nullptr,FILE_BEGIN)||!SetEndOfFile(log_file.value)){
            std::cerr<<"[CCX GPU] Cannot initialize the verified GPU log\n";return 216;
        }
        std::string marker="{\"event\":\"job_started\",\"ccx_version\":\"2.24\",\"target\":\"NVIDIA\",\"n\":0,\"nnz\":0,\"seconds\":0,\"backward_error\":-1,\"launcher_pid\":"+std::to_string(GetCurrentProcessId())+"}\n";
        DWORD written=0;BOOL logged=WriteFile(log_file.value,marker.data(),DWORD(marker.size()),&written,nullptr);
        if(!logged||written!=marker.size()){std::cerr<<"[CCX GPU] Cannot write GPU run marker\n";return 216;}
        proof=std::make_unique<ccx_cert::JobCertificate>(inp);
        if(!select_certificate(*proof)){std::cerr<<"[CCX GPU] Cannot prepare the job-specific solver settings\n";return 220;}
        // Set only process-local defaults. The selected DLL still checks the
        // actual matrix, device identity, memory and original FP64 residual.
        std::wstring engine=value_of(L"CCX_GPU_ENGINE");
        if(engine.empty())engine=value_of(L"CCX_RTX_ENGINE");
        if(engine.empty()||engine==L"auto"){
            if(proof->certified() && proof->equations()>0 && proof->equations()<90000)engine=L"fp64";
            else if(proof->checked_hex() && proof->equations()>=700000 && (proof->elongation()>=3.0 || proof->concentration()>=0.80))engine=L"gmres";
            else engine=L"ir";
        }
        if(engine!=L"fp64"&&engine!=L"ir"&&engine!=L"gmres")return 221;
        if(!child_setting(L"CCX_RTX_ENGINE",engine.c_str()))return 221;
        if(engine!=L"fp64"){
            set_default(L"CCX_V100_ITERATIVE",L"off");
            set_default(L"CCX_MIX_IR_STEPS",L"24");
            if(engine==L"gmres"){
                if(!child_setting(L"CCX_MIX_SOLVER",L"fgmres"))return 221;
                set_default(L"CCX_MIX_GM_SECONDS",L"50");
            }
            if(!proof->certified() && value_of(L"CCX_V100_RECYCLE")!=L"1"){
                set_default(L"CCX_V100_LDLT",L"1");
                set_default(L"CCX_RTX_ND12_FIRST",L"1");
            }
        }
        std::cout<<"[CCX GPU] engine="<<(engine==L"ir"?"ir":engine==L"fp64"?"fp64":"gmres")
                 <<" concentration="<<proof->concentration()<<" elongation="<<proof->elongation()<<"\n"<<std::flush;
        std::cout<<"[CCX GPU] certificate="<<proof->classification()<<" reason="<<proof->reason()
            <<" element_nodes="<<proof->element_nodes()<<" stable_equations="<<proof->equations()
            <<" steps="<<proof->steps()<<" curved_tets="<<proof->curved_elements()
            <<" checked_hex="<<proof->checked_hex()<<" direct_spd="<<(value_of(L"CCX_CAPACITY_CERTIFIED_SPD")==L"1")
            <<"\n"<<std::flush;
    }
    DWORD needed=GetEnvironmentVariableW(L"PATH",nullptr,0);std::vector<wchar_t> old_path(needed+1);GetEnvironmentVariableW(L"PATH",old_path.data(),DWORD(old_path.size()));
    std::wstring path=(package/L"runtime").wstring()+L";"+cuda_path.wstring()+L";"+solver_path.wstring()+L";"+old_path.data();SetEnvironmentVariableW(L"PATH",path.c_str());
    std::wstring command=quote(core.wstring());for(int i=1;i<argc;++i)command+=L" "+quote(argv[i]);
    HANDLE job_handle=CreateJobObjectW(nullptr,nullptr);JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!job_handle||!SetInformationJobObject(job_handle,JobObjectExtendedLimitInformation,&limits,sizeof(limits))){std::cerr<<"[CCX GPU] Cannot create bounded solver job\n";if(job_handle)CloseHandle(job_handle);return 219;}
    STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);si.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);si.hStdError=GetStdHandle(STD_ERROR_HANDLE);PROCESS_INFORMATION pi{};
    std::cout<<"[CCX GPU] backend="<<"NVIDIA / original FP64 residual / exact CSR cache version=2.24"<<"\n"<<std::flush;
    if(!CreateProcessW(core.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi)){std::cerr<<"[CCX GPU] CreateProcess failed: "<<GetLastError()<<"\n";CloseHandle(job_handle);return 218;}
    if(!AssignProcessToJobObject(job_handle,pi.hProcess)){TerminateProcess(pi.hProcess,217);CloseHandle(pi.hThread);CloseHandle(pi.hProcess);CloseHandle(job_handle);return 217;}
    if(ResumeThread(pi.hThread)==DWORD(-1)){
        TerminateJobObject(job_handle,217);CloseHandle(pi.hThread);CloseHandle(pi.hProcess);CloseHandle(job_handle);return 217;
    }
    CloseHandle(pi.hThread);
    DWORD code=214;
    if(WaitForSingleObject(pi.hProcess,INFINITE)!=WAIT_OBJECT_0||!GetExitCodeProcess(pi.hProcess,&code))code=214;
    CloseHandle(pi.hProcess);CloseHandle(job_handle);return int(code);
}
