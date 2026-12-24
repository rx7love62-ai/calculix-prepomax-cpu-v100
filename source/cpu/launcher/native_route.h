// build_cpu.py embeds the two SHA-256 digests. Keep both files open without
// write/delete sharing until the solver exits, including the bridge loaded later.
#ifndef CCX_NATIVE_SHA256
#error Native solver digest missing
#endif
static constexpr auto bridge_sha256 = CCX_BRIDGE_SHA256;
static bool pin_binary(Handle& lock, const fs::path& path, std::string_view expected) {
    lock.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!lock.valid() || !GetFileInformationByHandle(lock.value, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        (!info.nFileSizeLow && !info.nFileSizeHigh)) return false;
    if (expected.empty()) return true;
    struct Sha256 {
        BCRYPT_ALG_HANDLE algorithm{};
        BCRYPT_HASH_HANDLE hash{};
        ~Sha256() {
            if (hash) BCryptDestroyHash(hash);
            if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
        }
    } ctx;
    if (expected.size() != 64 ||
        BCryptOpenAlgorithmProvider(&ctx.algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0) != 0 ||
        BCryptCreateHash(ctx.algorithm,&ctx.hash,nullptr,0,nullptr,0,0) != 0) return false;
    UCHAR block[65536], digest[32];
    DWORD count = 0;
    for (;;) {
        if (!ReadFile(lock.value,block,sizeof(block),&count,nullptr)) return false;
        if (!count) break;
        if (BCryptHashData(ctx.hash, block, count, 0) != 0) return false;
    }
    if (BCryptFinishHash(ctx.hash,digest,sizeof(digest),0) != 0) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i=0; i<sizeof(digest); ++i)
        if (std::tolower(static_cast<unsigned char>(expected[2*i])) != hex[digest[i]>>4] ||
            std::tolower(static_cast<unsigned char>(expected[2*i+1])) != hex[digest[i]&15]) return false;
    return true;
}

struct NativeRoute {
    Handle core, bridge;
    bool selected = false;
    const char* choose(const Deck& deck, Environment& vars, const fs::path& solver, bool limits) {
        const auto requested = value(vars,L"CCX_CPU_NATIVE");
        if (requested == L"off") return "disabled";
        if (!requested.empty() && requested != L"auto" && requested != L"on")
            throw std::runtime_error("CCX_CPU_NATIVE must be auto, on, or off");
        if (limits || !value(vars,L"CCX_CPU_SSD_MIN_READ").empty() ||
            !value(vars,L"CCX_CPU_PARDISO_SSD_FAST").empty()) return "capacity_or_order";
        const auto& data = deck.native;
        const bool repeated=data.nonlinear || deck.durations.size()>1;
        const bool prior_static=deck.element_nodes==8 || deck.element_nodes==10;
        const bool monitored=value(vars,L"CCX_CPU_LOCAL")!=L"off" && data.widths_ok && !data.nonlinear &&
            ((data.contact && data.surface && data.interaction && !data.spring) ||
             (!data.contact && (data.spring || data.material_switch) && deck.durations.size()>1));
        if((data.thermal_load || data.spring || data.material_switch) && !monitored)return "load_extension";
        const bool extended=monitored || (!data.contact && (repeated || !prior_static));
        if (data.pending) return "continuation";
        if (!monitored && deck.element_nodes != 8 && deck.element_nodes != 10 &&
            (!extended || (deck.element_nodes!=4 && deck.element_nodes!=6 &&
                            deck.element_nodes!=15 && deck.element_nodes!=20)))return "element_type";
        if (data.binary || !data.ascii) return "output_format";
        if (!data.supported || !data.plain_records || !data.nodes || !data.elements ||
            !data.boundary || !data.section || !data.materials || data.elastic_cards != data.materials ||
            data.elastic_records != data.materials) return "unclassified_input";
        if (data.contact) {
            if (!monitored && (deck.element_nodes != 10 || !data.nonlinear || !data.surface || !data.interaction))
                return "contact_type";
        } else if (data.interaction || (data.surface && !data.loaded_faces_only()))
            return "interaction_or_surface";
        if (extended){
            if(value(vars,L"CCX_CPU_SHARED_CORE")==L"off")return "shared_core_disabled";
        } else if (deck.durations.size() != 1) return "multiple_steps";
        const auto omp = value(vars,L"OMP_NUM_THREADS");
        const auto threads = omp.empty() ? 1 : positive_integer(omp,32);
        if (!threads) return "thread_range";

        // Only use optional caches on repeated solves, and bound the two
        // contact workspaces by the current free physical and commit capacity.
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (!GlobalMemoryStatusEx(&status)) return "memory_unknown";
        constexpr uint64_t gib = 1ULL << 30;
        const uint64_t available = std::min(status.ullAvailPhys,status.ullAvailPageFile);
        // Dispatch estimate, never overrides the provider's own memory check.
        // The per-worker part accounts for the replicated assembly vectors.
        // The independent grid certificate is checked after dispatch.
        const auto userStiff=value(vars,L"CCX_NPROC_STIFFNESS");
        const auto stiff=userStiff.empty()?threads:positive_integer(userStiff,32);
        if(!stiff || data.nodes>INT_MAX/4 || data.elements>INT_MAX/20) return "size_or_threads";
        // The assembly planes are released before the provider analyzes
        // its matrix. Never add these separate peaks. Use dense assembly
        // as a bound even if compaction is likely. These are dispatch
        // estimates, not guarantees about arbitrary factor fill-in.
        const uint64_t factorPerNode=data.contact?53500ULL:43000ULL;
        const uint64_t assemblyPerNode=data.contact ? (18000ULL+2200ULL*stiff)
                                                    : (12000ULL+1200ULL*stiff);
        // Retained L/U can overlap the next assembly. Budget both in the
        // extended path. Explicit low-memory and solver budgets take priority.
        const auto perNode=extended ?
            (std::max<uint64_t>(factorPerNode,(monitored || deck.element_nodes>=15)?80000ULL:60000ULL)
             +assemblyPerNode) : std::max(factorPerNode,assemblyPerNode);
        const uint64_t required=std::max((data.contact?8:4)*gib,
            2*gib+data.nodes*perNode);
        std::cerr<<"[CPU] dispatch available_mib="<<(available>>20)
                 <<" estimated_min_mib="<<((required+1048575)>>20)
                 <<" governing_phase="<<(extended?"combined":(factorPerNode>=assemblyPerNode?"factor":"assembly"))<<'\n';
        if(available<required)return "limited_memory";
        for(const auto *file:{L"libarpack.dll",L"libgcc_s_seh-1.dll",L"libgfortran-5.dll",
                             L"libgomp-1.dll",L"libopenblas.dll",L"libquadmath-0.dll",L"libwinpthread-1.dll"}){
            const auto att=GetFileAttributesW((solver/file).c_str());
            if(att==INVALID_FILE_ATTRIBUTES||(att&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                return "native_runtime_unavailable";
        }
        const auto workspace = std::min(8*gib,(available-2*gib)/4);
        const auto structure = std::min(gib,(available-2*gib)/16);
        const bool reuse = data.contact || repeated;
        const auto dll = solver / L"ccx_cpu.dll";
        if (!pin_binary(core,solver / L"ccx_cpu_native.exe",CCX_NATIVE_SHA256)) return "native_unavailable_or_changed";
        if (!pin_binary(bridge,dll,bridge_sha256)) return "bridge_unavailable_or_changed";

        // Never inherit GPU routing, bridge paths, profiling stop points or
        // capture hooks. Preserve the checked provider configuration and user
        // phase thread counts. configure_threads() runs after this function.
        for (auto it=vars.begin(); it!=vars.end();) {
            const auto* key = it->first.c_str();
            const bool drop = !_wcsnicmp(key,L"CCX_",4) &&
                _wcsnicmp(key,L"CCX_CPU_",8) && _wcsnicmp(key,L"CCX_NPROC_",10) &&
                _wcsicmp(key,L"CCX_MEM_LOG") && _wcsicmp(key,L"CCX_PHASE_LOG");
            if (drop || !_wcsnicmp(key,L"PASTIX_",7)) it=vars.erase(it);
            else ++it;
        }
        vars[L"CCX_NATIVE_BRIDGE"] = dll.wstring();
        if(!extended && !data.contact && !data.nonlinear && !data.interaction && !data.surface &&
           (deck.element_nodes==8 || deck.element_nodes==10)) {
            if (data.wall_elastic) vars[L"CCX_CPU_WALL_ELASTIC"]=L"1";
            else std::cerr<<"[CPU] WALL_SKIP reason=material_range\n";
        }
        vars[L"CCX_GPU_MODE"] = L"cpu";
        vars[L"CCX_USE_CUDSS"] = L"0";
        vars[L"PASTIX_GPU"] = L"0";
        vars[L"PASTIX_MIXED_PRECISION"] = L"0";
        vars[L"CUDA_VISIBLE_DEVICES"] = L"-1";
        vars[L"OPENBLAS_NUM_THREADS"] = L"1";
        vars[L"NUMEXPR_NUM_THREADS"] = L"1";
        for (const auto* key : {L"CCX_GPU_ELEMENTS", L"CCX_GPU_RESULTS", L"CCX_GPU_ASSEMBLY",
                L"CCX_GPU_ASSEMBLY_MAP", L"CCX_GPU_BULK_CONTACT", L"CCX_GPU_SYMBOLIC", L"CCX_GPU_ERROR"})
            vars[key] = L"off";
        for (const auto* key : {L"CCX_GPU_HYBRID", L"CCX_CONTACT_GPU_BATCH", L"CCX_CONTACT_GPU_PIPELINE",
                L"CCX_CONTACT_SOFT_START", L"CCX_ASSEMBLY_REUSE"}) vars[key] = L"0";
        vars[L"CCX_FAST_INPUT"] = L"1";
        vars[L"CCX_FAST_FRD"] = L"1";
        vars[L"CCX_CPU_REDUCTION_BLOCK"] = L"2048";
        vars[L"CCX_REDUCTION_THREADS"] = vars[L"CCX_CONTACT_THREADS"] = std::to_wstring(threads);
        vars[L"CCX_NATIVE_CSR_PARALLEL"] = L"1";
        for (const auto* key : {L"CCX_STRUCTURE_REUSE",L"CCX_NATIVE_CSR_CACHE",L"CCX_SYMMETRIC_CSR_CACHE"})
            vars[key] = reuse ? L"1" : L"0";
        vars[L"CCX_STRUCTURE_CACHE_BYTES"] = std::to_wstring(structure);
        for (const auto* key : {L"CCX_NEAR_FAST", L"CCX_CONTACT_PARALLEL", L"CCX_CONTACT_SCRATCH_POOL",
                L"CCX_CONTACT_SCATTER", L"CCX_CONTACT_SPARSE_REDUCE"})
            vars[key] = data.contact ? L"1" : L"0";
        vars[L"CCX_CONTACT_MAX_BYTES"] = vars[L"CCX_CONTACT_SCRATCH_MAX_BYTES"] = std::to_wstring(workspace);
        vars.try_emplace(L"CCX_CPU_PACK",L"1");
        // Symmetric CSR is built into the final arrays only, also for a single solve.
        vars[L"CCX_SYMMETRIC_CSR_CACHE"]=L"1";
        if(data.contact && data.nodes>=100000)vars[L"CCX_CONTACT_SCRATCH_POOL"]=L"0";
        // Preserve an explicit ordering request and the certified grid solver.
        if((data.contact || deck.element_nodes==8) && threads>=12 &&
           value(vars,L"CCX_CPU_PARDISO_ORDER").empty())vars[L"CCX_CPU_PARDISO_ORDER"]=L"3";
        if(monitored && data.contact && value(vars,L"CCX_CPU_BULK")!=L"off")
            vars[L"CCX_LOCAL_BULK"]=L"1";
        if(data.contact && value(vars,L"CCX_CPU_LOCAL")!=L"off" && value(vars,L"CCX_CPU_GRAPH_CACHE")!=L"off")
            vars[L"CCX_LOCAL_GRAPH"]=L"1";
        if((monitored || value(vars,L"CCX_CPU_TRACE_ELEMENTS")==L"on") &&
           value(vars,L"CCX_CPU_TRACE_ELEMENTS")!=L"off" && value(vars,L"CCX_CPU_LOCAL")!=L"off")
            vars[L"CCX_LOCAL_ELEMENTS"]=L"1";
        selected = true;
        if(monitored)return "local_static";
        if(extended)return repeated?"shared_static":"fast_static";
        return requested == L"on" ? "requested" : (data.contact ? "auto_contact" : "auto_static");
    }
};

