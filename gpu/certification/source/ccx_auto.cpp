// F edition for CalculiX 2.24. Select a supported route before dispatch.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <string_view>
#include "gpu_profile.h"
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "v100_probe.h"
namespace fs = std::filesystem;
struct Handle {
    HANDLE h = nullptr;
    explicit Handle(HANDLE value = nullptr) : h(value) {}
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
static std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'\"') result.append(slashes * 2 + 1, L'\\');
        else result.append(slashes, L'\\');
        result += ch;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result += L'\"';
    return result;
}
static std::string upper(std::string value) {
    for (char& ch : value) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return value;
}
static std::string trim(std::string value) {
    auto white = [](unsigned char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; };
    while (!value.empty() && white(static_cast<unsigned char>(value.back()))) value.pop_back();
    size_t begin = 0;
    while (begin < value.size() && white(static_cast<unsigned char>(value[begin]))) ++begin;
    return value.substr(begin);
}
static std::string compact(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](char ch) { return ch == ' ' || ch == '\t'; }), value.end());
    return upper(value);
}
static std::wstring decode_path(const std::string& value, UINT codepage) {
    const DWORD flags = codepage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    int count = MultiByteToWideChar(codepage, flags, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (!count) return {};
    std::wstring result(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(codepage, flags, value.data(), static_cast<int>(value.size()), result.data(), count);
    return result;
}
static std::wstring path_key(const fs::path& path) {
    std::wstring value = fs::weakly_canonical(path).wstring();
    for (wchar_t& ch : value) ch = static_cast<wchar_t>(towupper(ch));
    return value;
}

struct Scan {
    bool static_found = false, top_wrapper_static = false, in_step = false, step_static = false;
    bool eligible = true;
    unsigned steps = 0, files = 0;
    size_t nodes = 0;
    bool explicit_nodes=true;
    std::string reason = "static_pardiso";
    std::set<std::wstring> active;
    void decline(const char* value) { if (eligible) reason = value; eligible = false; }
    static bool unsupported(const std::string& keyword) {
        static const std::set<std::string> procedures = {
            "*DYNAMIC", "*FREQUENCY", "*BUCKLE", "*COMPLEXFREQUENCY", "*HEATTRANSFER",
            "*STEADYSTATEDYNAMICS", "*MODALDYNAMIC", "*COUPLEDTEMPERATURE-DISPLACEMENT",
            "*UNCOUPLEDTEMPERATURE-DISPLACEMENT", "*VISCO", "*ELECTROMAGNETICS",
            "*SENSITIVITY", "*SUBSTRUCTUREGENERATE"
        };
        // calinput.f recognizes procedure names by prefix, so fail closed for
        // the same prefixes even if a malformed suffix appears in the card.
        for (const auto& procedure : procedures) if (keyword.rfind(procedure, 0) == 0) return true;
        return false;
    }
    void file(const fs::path& path, unsigned depth) {
        if (depth > 9 || ++files > 4096) { decline("include_depth_or_count"); return; }
        std::error_code error;
        if (!fs::is_regular_file(path, error)) { decline(depth ? "include_missing" : "input_missing"); return; }
        const std::wstring key = path_key(path);
        if (!active.insert(key).second) { decline("include_cycle"); return; }
        std::ifstream input(path, std::ios::binary);
        if (!input) { decline(depth ? "include_unreadable" : "input_unreadable"); active.erase(key); return; }
        std::string raw;
        bool first = true, in_nodes = false;
        while (std::getline(input, raw)) {
            // A UTF-8 BOM is readable here, but the unchanged GPU wrapper does not
            // strip it before checking the first physical line.
            bool bom = first && raw.rfind("\xEF\xBB\xBF", 0) == 0;
            // No string copy or keyword processing for numeric mesh records.
            if(!bom){
                const auto pos=raw.find_first_not_of(" \t\r\n\f\v");
                if(pos==std::string::npos){first=false;continue;}
                if(raw[pos]!='*'){if(in_nodes)++nodes;first=false;continue;}
            }
            std::string line = trim(bom ? raw.substr(3) : raw);
            first = false;
            if (line.empty() || line[0] != '*' || line.rfind("**", 0) == 0) continue;
            const size_t comma = line.find(',');
            const std::string keyword = compact(line.substr(0, comma));
            in_nodes=keyword=="*NODE";
            if(keyword=="*NGEN"||keyword=="*NFILL"||keyword=="*NCOPY"||keyword=="*INCLUDE")explicit_nodes=false;
            if (keyword == "*INCLUDE") {
                const size_t equal = line.find('=');
                if (equal == std::string::npos) { decline("include_syntax"); continue; }
                const std::string parameter = compact(line.substr(comma == std::string::npos ? 0 : comma + 1,
                    equal - (comma == std::string::npos ? 0 : comma + 1)));
                if (parameter != "INPUT") { decline("include_syntax"); continue; }
                std::string filename = trim(line.substr(equal + 1));
                if (!filename.empty() && filename.front() == '"') {
                    const size_t close = filename.find('"', 1);
                    if (close == std::string::npos || !trim(filename.substr(close + 1)).empty()) {
                        decline("include_syntax"); continue;
                    }
                    filename = filename.substr(1, close - 1);
                } else if (filename.find(',') != std::string::npos || filename.find('"') != std::string::npos) {
                    decline("include_syntax"); continue;
                }
                if (filename.empty()) { decline("include_syntax"); continue; }
                // CalculiX readinput.c opens INCLUDE relative to the process CWD,
                // not to the including file. Do not invent parent-relative lookup.
                fs::path included = decode_path(filename, CP_UTF8);
                if (included.empty() || !fs::is_regular_file(included, error)) {
                    fs::path ansi = decode_path(filename, CP_ACP);
                    if (!ansi.empty() && fs::is_regular_file(ansi, error)) included = ansi;
                }
                // The inherited ccx reader strips whitespace even inside quotes.
                // Preserve the deck and decline unsupported input syntax.
                if (filename.find_first_of(" \t") != std::string::npos) decline("include_filename_whitespace");
                file(included, depth + 1);
                continue;
            }
            if (unsupported(keyword)) { decline("unsupported_procedure"); continue; }
            // Decline restart and matrix export.
            if (keyword == "*RESTART" || keyword == "*MATRIXGENERATE" || keyword == "*MATRIXOUTPUT") {
                decline("native_solver_file_format"); continue;
            }
            if (keyword == "*STEP") {
                if (in_step) decline("nested_step");
                in_step = true; step_static = false; ++steps;
            } else if (keyword == "*ENDSTEP") {
                if (!in_step || !step_static) decline("step_without_static");
                in_step = false;
            } else if (keyword == "*STATIC") {
                if (!in_step || step_static) decline("static_step_structure");
                static_found = true; step_static = true;
                unsigned solver_count = 0;
                bool pardiso = false;
                if (comma != std::string::npos) {
                    size_t begin = comma + 1;
                    for (;;) {
                        const size_t end = line.find(',', begin);
                        const std::string option = compact(line.substr(begin, end == std::string::npos ? end : end - begin));
                        if (option.rfind("SOLVER=", 0) == 0) {
                            ++solver_count;
                            pardiso = option == "SOLVER=PARDISO";
                        }
                        if (end == std::string::npos) break;
                        begin = end + 1;
                    }
                }
                if (!pardiso || solver_count != 1) decline("static_solver_not_pardiso");
                // Match the existing wrapper's physical top-level acceptance.
                const std::string physical = upper(raw);
                if (!depth && physical.rfind("*STATIC", 0) != 0) decline("gpu_wrapper_static_format");
                if (!depth && physical.rfind("*STATIC", 0) == 0 && physical.find("PARDISO") != std::string::npos)
                    top_wrapper_static = true;
            }
        }
        if (input.bad() || !input.eof()) decline("input_read_failed");
        active.erase(key);
    }
    void finish() {
        if (in_step) decline("unterminated_step");
        if (!steps || !static_found) decline("no_static_procedure");
        if (!top_wrapper_static) decline("gpu_wrapper_requires_top_level_static");
    }
};

struct EnvLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
};
static std::vector<wchar_t> child_environment(const fs::path& solver) {
    std::map<std::wstring, std::wstring, EnvLess> entries;
    LPWCH block = GetEnvironmentStringsW();
    if (!block) throw std::runtime_error("GetEnvironmentStringsW failed");
    for (const wchar_t* line = block; *line; line += wcslen(line) + 1) {
        std::wstring value(line);
        const size_t equal = value.find(L'=', value.front() == L'=' ? 1 : 0);
        if (equal != std::wstring::npos) entries[value.substr(0, equal)] = value.substr(equal + 1);
    }
    FreeEnvironmentStringsW(block);
    // Certificate data belongs to the newly opened analysis, never to its parent.
    entries.erase(L"CCX_CERTIFIED_CLASS");
    entries.erase(L"CCX_CERT_GRID_MAPPING");
    {
        const fs::path runtime = solver.parent_path() / L"runtime";
        entries[L"CCX_NATIVE_BRIDGE"] = (runtime / L"ccxgpu.dll").wstring();
        entries[L"CCX_ELEMENT_BRIDGE"] = (runtime / L"ccxelements.dll").wstring();
        entries[L"CCX_CONTACT_BRIDGE"] = (runtime / L"ccxcontact.dll").wstring();
        entries[L"CCX_GPU_MODE"] = L"gpu";
        auto omp = entries.find(L"OMP_NUM_THREADS");
        if (omp != entries.end() && !omp->second.empty()) {
            for (const auto* key : {L"MKL_NUM_THREADS", L"CCX_NPROC_EQUATION_SOLVER",
                L"CCX_NPROC_STIFFNESS", L"CCX_NPROC_RESULTS", L"CCX_NPROC_CFD",
                L"CCX_REDUCTION_THREADS", L"CCX_CUDSS_THREADS"}) {
                entries.try_emplace(key, omp->second);
            }
        }
        for (const auto& item : gpu_profile) entries.try_emplace(item[0], item[1]);
    }
    std::vector<wchar_t> result;
    for (const auto& entry : entries) {
        const std::wstring value = entry.first + L"=" + entry.second;
        result.insert(result.end(), value.begin(), value.end()); result.push_back(L'\0');
    }
    result.push_back(L'\0');
    return result;
}
static HANDLE inherited_standard(DWORD kind, DWORD access) {
    HANDLE original = GetStdHandle(kind), duplicate = nullptr;
    if (original && original != INVALID_HANDLE_VALUE && DuplicateHandle(GetCurrentProcess(), original,
        GetCurrentProcess(), &duplicate, 0, TRUE, DUPLICATE_SAME_ACCESS)) return duplicate;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);
}
static int launch(const fs::path& solver, int argc, wchar_t** argv) {
    std::wstring command = quote(solver.wstring());
    for (int i = 1; i < argc; ++i) command += L" " + quote(argv[i]);
    if (command.size() >= 32767) { std::cerr << "[CCX Auto] Command line too long\n"; return 212; }
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        std::cerr << "[CCX Auto] Cannot create bounded solver job: " << GetLastError() << "\n"; return 219;
    }
    Handle input(inherited_standard(STD_INPUT_HANDLE, GENERIC_READ));
    Handle output(inherited_standard(STD_OUTPUT_HANDLE, GENERIC_WRITE));
    Handle error(inherited_standard(STD_ERROR_HANDLE, GENERIC_WRITE));
    HANDLE handles[] = {input.h, output.h, error.h};
    for (HANDLE value : handles) if (!value || value == INVALID_HANDLE_VALUE) {
        std::cerr << "[CCX Auto] Cannot inherit standard streams\n"; return 215;
    }
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) return 215;
    struct AttributeCleanup { LPPROC_THREAD_ATTRIBUTE_LIST p; ~AttributeCleanup() { DeleteProcThreadAttributeList(p); } } cleanup{attributes};
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr)) return 215;
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = input.h;
    start.StartupInfo.hStdOutput = output.h;
    start.StartupInfo.hStdError = error.h;
    start.lpAttributeList = attributes;
    PROCESS_INFORMATION process{};
    const bool cpu=solver.filename()==L"ccx-auto-launch.exe";
    auto environment = cpu?std::vector<wchar_t>{}:child_environment(solver);
    if (!CreateProcessW(solver.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        cpu?nullptr:environment.data(), nullptr, &start.StartupInfo, &process)) {
        std::cerr << "[CCX Auto] CreateProcessW failed: " << GetLastError() << "\n"; return 218;
    }
    Handle process_handle(process.hProcess), thread_handle(process.hThread);
    if (!AssignProcessToJobObject(job.h, process.hProcess)) {
        std::cerr << "[CCX Auto] AssignProcessToJobObject failed: " << GetLastError() << "\n";
        TerminateProcess(process.hProcess, 217); WaitForSingleObject(process.hProcess, INFINITE); return 217;
    }
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) return 217;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0) return 214;
    DWORD code = 214;
    if (!GetExitCodeProcess(process.hProcess, &code)) return 214;
    // Closing the non-inherited job handle also terminates stray descendants after
    // normal child exit. Every failed startup path closes it before returning.
    return static_cast<int>(code);
}
int wmain(int argc, wchar_t** argv) {
    try {
        wchar_t own[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, own, 32768);
        if (!length || length >= 32768) return 213;
        const fs::path directory = fs::path(own).parent_path();
        const fs::path solver = directory / L"CCX_GPU.exe";
        Scan scan;
        std::wstring job;
        wchar_t mode[16]{};
        const DWORD mode_size = GetEnvironmentVariableW(L"CCX_GPU_MODE", mode, 16);
        const bool cpu_mode = mode_size > 0 && mode_size < 16 && _wcsicmp(mode, L"cpu") == 0;
        const bool auto_mode = mode_size == 0 || (mode_size < 16 && _wcsicmp(mode,L"auto") == 0);
        const bool probe = argc == 2 && (std::wstring_view(argv[1]) == L"--probe-gpu" ||
                                         std::wstring_view(argv[1]) == L"--probe-v100");
        const bool version = argc == 2 && std::wstring_view(argv[1]) == L"-v";
        if (!cpu_mode && !auto_mode && (mode_size >= 16 || _wcsicmp(mode, L"gpu") != 0)) {
            scan.decline("unrecognized_mode");
        } else if (argc == 2 && argv[1][0] && argv[1][0] != L'-') {
            job = argv[1];
        } else if (argc == 3 && std::wstring_view(argv[1]) == L"-i" && argv[2][0] && argv[2][0] != L'-') {
            job = argv[2];
        } else if (version || probe) {
            scan.reason = "information_request";
        } else {
            scan.decline("unrecognized_command_line");
        }
        // Route only before a job starts. Never retry a failed or partial solve.
        const auto cpu = directory.parent_path() / L"solver" / L"ccx-auto-launch.exe";
        auto launch_cpu = [&](const std::string& reason) {
            if (!fs::is_regular_file(cpu) || fs::equivalent(cpu,own)) {
                std::cerr << "[CCX Auto] Missing or recursive sibling CPU solver\n"; return 221;
            }
            std::cerr << "[CCX Auto] backend=CPU reason=" << reason << " nodes=" << scan.nodes << "\n" << std::flush;
            SetEnvironmentVariableW(L"CUDA_VISIBLE_DEVICES",L"-1");
            SetEnvironmentVariableW(L"PASTIX_GPU",L"0");
            SetEnvironmentVariableW(L"CCX_GPU_MODE",nullptr);
            return launch(cpu,argc,argv);
        };
        if (scan.eligible && !probe && cpu_mode) return launch_cpu("explicit_cpu");
        if (scan.eligible && !job.empty()) {
            try {
                scan.file(fs::path(job + L".inp"), 0);
                scan.finish();
            } catch (const std::exception&) { scan.decline("input_scan_failed"); }
            if (auto_mode) {
                // Only GPU eligibility decisions can switch engines. Keep malformed,
                // cyclic, missing and unreadable inputs out of either solver.
                static const std::set<std::string> cpu_reasons{
                    "unsupported_procedure", "native_solver_file_format",
                    "static_solver_not_pardiso", "gpu_wrapper_static_format",
                    "gpu_wrapper_requires_top_level_static"
                };
                if (!scan.eligible && cpu_reasons.count(scan.reason)) return launch_cpu(scan.reason);
                if (scan.eligible && scan.explicit_nodes && scan.nodes>0 && scan.nodes<=14000)
                    return launch_cpu("small_explicit_mesh");
                if (scan.eligible) {
                    const auto found=ppm_v100::probe(directory);
                    if (!found.ok()) return launch_cpu("gpu_preflight_"+found.error);
                    if (!SetEnvironmentVariableW(L"CCX_GPU_DEVICE",found.card.id.c_str())) return 220;
                }
            }
        }
        if (!scan.eligible) {
            std::cerr << "[CCX Auto] backend=none version=2.24 reason=" << scan.reason
                      << " (requires static PARDISO input)\n"; return 221;
        }
        std::error_code error;
        if (!fs::is_regular_file(solver, error) || fs::equivalent(solver, own, error)) {
            std::cerr << "[CCX Auto] Missing or recursive GPU solver\n"; return 221;
        }
        std::cerr << "[CCX Auto] backend=GPU reason=" << scan.reason << " version=2.24\n" << std::flush;
        return launch(solver, argc, argv);
    } catch (const std::exception& exception) {
        std::cerr << "[CCX Auto] Dispatch failed: " << exception.what() << "\n"; return 213;
    }
}
