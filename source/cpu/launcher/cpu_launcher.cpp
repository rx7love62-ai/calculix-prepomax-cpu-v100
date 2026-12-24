// Windows entry point for checked, CPU-only CalculiX jobs from PrePoMax 3.0.0.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "job_certificate.h"

namespace fs = std::filesystem;
static constexpr int invalid_job = 91;
static constexpr int invalid_result = 92;

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const { return value && value != INVALID_HANDLE_VALUE; }
    void close() { if (valid()) CloseHandle(value); value = nullptr; }
};
static void win_error(const char* action) {
    const DWORD code = GetLastError();
    throw std::runtime_error(std::string(action) + " (Windows " + std::to_string(code) + ")");
}

static std::wstring quote(const std::wstring& text) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : text) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result += ch;
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    return result + L'"';
}
static std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") + 1 - first);
}
static std::string token(std::string_view text) {
    std::string result;
    for (unsigned char ch : text) {
        if (ch == ' ' || ch == '\t') continue;
        result += static_cast<char>(std::toupper(ch));
    }
    return result;
}
static std::vector<std::string_view> fields(std::string_view text) {
    std::vector<std::string_view> values;
    for (;;) {
        const auto comma = text.find(',');
        values.push_back(trim(text.substr(0, comma)));
        if (comma == text.npos) return values;
        text.remove_prefix(comma + 1);
    }
}
static bool try_number(std::string_view value, double& result) {
    std::string text(value);
    for (char& c : text) if (c == 'D' || c == 'd') c = 'e';
    char* ending = nullptr;
    result = std::strtod(text.c_str(), &ending);
    return !text.empty() && ending == text.c_str() + text.size() && std::isfinite(result);
}

#include "native_input.h"

// The checked 2.24 route handles self-contained static decks only.
struct Deck {
    std::string reason;
    std::vector<double> durations;
    int element_nodes = 0;
    NativeInput native{};
};
static Deck scan_deck(const fs::path& file) {
    static const std::array external_cards = {
        "*INCLUDE", "*SUBMODEL", "*RESTART", "*MATRIXGENERATE", "*MATRIXOUTPUT",
        "*FREQUENCY", "*BUCKLE", "*DYNAMIC", "*COMPLEXFREQUENCY", "*HEATTRANSFER",
        "*STEADYSTATEDYNAMICS", "*MODALDYNAMIC", "*COUPLEDTEMPERATURE-DISPLACEMENT",
        "*UNCOUPLEDTEMPERATURE-DISPLACEMENT", "*VISCO", "*ELECTROMAGNETICS",
        "*SENSITIVITY", "*SUBSTRUCTUREGENERATE", "*CYCLICSYMMETRYMODEL", "*FLUIDDYNAMICS"
    };
    std::vector<char> stream_buffer(256*1024);
    std::ifstream input;
    input.rdbuf()->pubsetbuf(stream_buffer.data(),static_cast<std::streamsize>(stream_buffer.size()));
    input.open(file,std::ios::binary);
    if (!input) return {"input_unavailable", {}};
    Deck deck;
    bool in_step = false, static_card = false, next_time_row = false, first = true;
    bool element_seen = false;
    std::string row;
    while (std::getline(input, row)) {
        std::string_view line = trim(row);
        if (first && line.substr(0, 3) == "\xef\xbb\xbf") line = trim(line.substr(3));
        first = false;
        if (line.empty() || line.substr(0, 2) == "**") continue;
        if (line.front() != '*') {
            deck.native.record(line,deck.native.current_width);
            if (next_time_row) {
                const auto data = fields(line);
                if (data.size() > 1 && !data[1].empty()) {
                    double time = 0;
                    if (!try_number(data[1], time) || time < 0) return {"unsupported_step_time", {}};
                    if (time > 0) deck.durations.back() = time;
                }
                next_time_row = false;
            }
            continue;
        }
        next_time_row = false;
        const auto data = fields(line);
        const auto card = token(data[0]);
        deck.native.keyword(card,data);
        for (const char* word : external_cards) {
            if (card.rfind(word, 0) == 0) return {"native_procedure_or_external_input", {}};
        }
        int explicit_pardiso = 0, solver_options = 0;
        int card_element_nodes = 0;
        for (size_t i = 1; i < data.size(); ++i) {
            const auto opt = token(data[i]);
            if (opt.rfind("INPUT=", 0) == 0 || opt.rfind("FILE=", 0) == 0 ||
                opt.rfind("GLOBALMODEL=", 0) == 0 || opt == "SUBMODEL")
                return {"external_input", {}};
            if (card == "*ELEMENT") {
                if (opt == "TYPE=SPRING2") card_element_nodes = 2;
                if (opt == "TYPE=C3D4") card_element_nodes = 4;
                if (opt == "TYPE=C3D6") card_element_nodes = 6;
                if (opt == "TYPE=C3D8") card_element_nodes = 8;
                if (opt == "TYPE=C3D10") card_element_nodes = 10;
                if (opt == "TYPE=C3D15") card_element_nodes = 15;
                if (opt == "TYPE=C3D20") card_element_nodes = 20;
            }
            if (opt.rfind("SOLVER=", 0) == 0) {
                ++solver_options;
                if (opt == "SOLVER=PARDISO") ++explicit_pardiso;
            }
        }
        if (card == "*ELEMENT") {
            deck.native.current_width=card_element_nodes;
            deck.native.widths_ok &= card_element_nodes!=0;
            if (!element_seen) deck.element_nodes = card_element_nodes;
            else if (deck.element_nodes != card_element_nodes) deck.element_nodes = 0;
            element_seen = true;
        }
        if (card == "*STEP") {
            if (in_step) return {"nested_steps", {}};
            in_step = true;
            static_card = false;
        } else if (card == "*STATIC") {
            if (!in_step || static_card || solver_options != 1 || explicit_pardiso != 1)
                return {"requires_static_pardiso", {}};
            static_card = next_time_row = true;
            deck.durations.push_back(1.0);
        } else if (card == "*ENDSTEP") {
            if (!in_step || !static_card) return {"nonstatic_step", {}};
            in_step = false;
        }
    }
    if (input.bad() || !input.eof() || in_step || deck.durations.empty())
        return {"incomplete_static_deck", {}};
    return deck;
}

struct EnvironmentLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return _wcsicmp(left.c_str(), right.c_str()) < 0;
    }
};
using Environment = std::map<std::wstring, std::wstring, EnvironmentLess>;
static Environment environment() {
    Environment values;
    auto block = GetEnvironmentStringsW();
    if (!block) win_error("Read process environment");
    for (auto current = block; *current; current += wcslen(current) + 1) {
        std::wstring entry(current);
        const auto eq = entry.find(L'=', entry.front() == L'=' ? 1 : 0);
        if (eq != entry.npos) values.emplace(entry.substr(0, eq), entry.substr(eq + 1));
    }
    FreeEnvironmentStringsW(block);
    for (auto it = values.begin(); it != values.end();) {
        if (_wcsnicmp(it->first.c_str(), L"MKL_PARDISO_OOC_", 16) == 0) it = values.erase(it);
        else ++it;
    }
    values[L"CUDA_VISIBLE_DEVICES"] = L"-1";
    values[L"PASTIX_GPU"] = L"0";
    // The packaged solver and its explicit ABI use 32-bit MKL integers.
    values.erase(L"MKL_INTERFACE_LAYER");
    values.erase(L"CCX_CPU_GRID_MAP");
    values.erase(L"CCX_CPU_SMOOTH_POLICY");
    values.erase(L"CCX_CPU_GENERAL_POLICY");
    values.erase(L"CCX_CPU_HEX_ORDER");
    values.erase(L"CCX_CPU_CONTACT_SYMMETRIC");
    values.erase(L"CCX_CPU_SHARED_SPD");
    values.erase(L"CCX_CPU_REPEAT_LOADS");
    values.erase(L"CCX_CPU_REPEATED");
    values.erase(L"CCX_CPU_LOCAL_ENABLED");
    values.erase(L"CCX_CPU_LOCAL_CONTACT");
    values.erase(L"CCX_CPU_MULTI_UPDATE");
    values.erase(L"CCX_CPU_WALL_ELASTIC");
    values.erase(L"CCX_CPU_FIRST_ORDER_EQUATIONS");
    return values;
}
static std::wstring value(const Environment& vars, const wchar_t* name) {
    auto found = vars.find(name);
    return found == vars.end() ? L"" : found->second;
}
static uint64_t positive_integer(const std::wstring& value, uint64_t limit) {
    uint64_t count = 0;
    if (value.empty()) return 0;
    for (wchar_t c : value) {
        if (c < L'0' || c > L'9') return 0;
        const auto digit = static_cast<unsigned>(c - L'0');
        if (digit > limit || count > (limit - digit) / 10) return 0;
        count = count * 10 + digit;
    }
    return count;
}
#include "native_route.h"

static void configure_threads(Environment& vars) {
    const auto profile = value(vars, L"CCX_CPU_THREAD_PROFILE");
    if (profile == L"native") return;
    if (!profile.empty() && profile != L"compact")
        throw std::runtime_error("CCX_CPU_THREAD_PROFILE must be compact or native");
    const auto requested = value(vars, L"OMP_NUM_THREADS");
    if (positive_integer(requested, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) < 4) return;
    // Restrict the default OpenMP teams and preserve the user's working
    // threads for the known independent CalculiX and MKL phases.
    for (const auto* option : {L"MKL_NUM_THREADS", L"CCX_NPROC_EQUATION_SOLVER",
                               L"CCX_NPROC_STIFFNESS", L"CCX_NPROC_RESULTS"})
        vars.try_emplace(option, requested);
    vars[L"OMP_NUM_THREADS"] = L"2";
    std::wcerr << L"[CPU] threads profile=compact OMP_NUM_THREADS=2 MKL_NUM_THREADS="
               << vars[L"MKL_NUM_THREADS"] << L" CCX_NPROC_EQUATION_SOLVER="
               << vars[L"CCX_NPROC_EQUATION_SOLVER"] << L"\n" << std::flush;
}
static std::vector<wchar_t> environment_block(const Environment& values) {
    std::vector<wchar_t> result;
    for (const auto& item : values) {
        const auto entry = item.first + L"=" + item.second;
        result.insert(result.end(), entry.begin(), entry.end());
        result.push_back(L'\0');
    }
    result.push_back(L'\0');
    return result;
}

static std::wstring stem_name(int argc, wchar_t** argv) {
    std::wstring name;
    if (argc == 2) name = argv[1];
    else if (argc == 3 && std::wstring_view(argv[1]) == L"-i") name = argv[2];
    if (name.empty() || name.front() == L'-' || name == L"." || name == L".." ||
        name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"\\/:*?\"<>|") != name.npos) return {};
    return name;
}
static bool is_plain_directory(const fs::path& directory) {
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}
// Only our own freshly-created temporary child is cleaned. Its parent can be
// selected by the caller. Directory links and mount points in the child fail closed.
class TemporaryDirectory {
public:
    explicit TemporaryDirectory(fs::path parent) : parent_(fs::canonical(std::move(parent))) {
        if (!is_plain_directory(parent_)) throw std::runtime_error("Invalid workspace parent");
        const auto suffix = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        path = parent_ / (L".prepomax-cpu-" + suffix);
        if (!fs::create_directory(path)) throw std::runtime_error("Temporary directory already exists");
    }
    ~TemporaryDirectory() {
        if (keep) return;
        try {
            const auto canonical = fs::canonical(path);
            if (canonical != path || canonical.parent_path() != parent_ ||
                !is_plain_directory(path)) return;
            for (const auto& entry : fs::recursive_directory_iterator(path)) {
                const DWORD attrs = GetFileAttributesW(entry.path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & FILE_ATTRIBUTE_REPARSE_POINT) return;
            }
            fs::remove_all(path);
        } catch (...) {
            std::cerr << "[CPU] Temporary files remain in " << path.u8string() << '\n';
        }
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    fs::path path;
    bool keep = false;
private:
    fs::path parent_;
};

static HANDLE standard_handle(DWORD which, DWORD access) {
    HANDLE original = GetStdHandle(which), copy = nullptr;
    if (original && original != INVALID_HANDLE_VALUE &&
        DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
        return copy;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);
}
struct ConsoleEvidence {
    unsigned verified = 0;
    bool finished = false;
    std::string pending;
    void read(const char* buffer, size_t length) {
        pending.append(buffer, length);
        size_t first = 0;
        for (;;) {
            const auto end = pending.find('\n', first);
            if (end == pending.npos) break;
            auto line = trim(std::string_view(pending).substr(first, end - first));
            if (line.rfind("CPU_PARDISO VERIFIED ", 0) == 0) ++verified;
            if (line == "Job finished") finished = true;
            first = end + 1;
        }
        if (first) pending.erase(0, first);
        if (pending.size() > 32768) pending.clear();
    }
};
struct LiveHistory {
    fs::path stage, work;
    std::wstring stem;
    std::array<uintmax_t, 2> sizes{};
    void refresh() {
        // The monitor reads these diagnostic tables during analysis. Make only
        // .sta and .cvg visible until the results have been accepted.
        const std::array<const wchar_t*, 2> suffixes = {L".sta", L".cvg"};
        for (size_t i = 0; i < suffixes.size(); ++i) {
            const auto source = stage / (stem + suffixes[i]);
            std::error_code error;
            const auto bytes = fs::file_size(source, error);
            if (error || bytes == sizes[i]) continue;
            const auto copy = stage / (L"live" + std::wstring(suffixes[i]));
            if (!CopyFileW(source.c_str(), copy.c_str(), FALSE)) continue;
            if (MoveFileExW(copy.c_str(), (work / (stem + suffixes[i])).c_str(), MOVEFILE_REPLACE_EXISTING))
                sizes[i] = bytes;
        }
    }
};
static DWORD run(const fs::path& binary, const fs::path* cwd, std::wstring raw_arguments,
                 const Environment& vars, ConsoleEvidence* evidence, LiveHistory* history, uint64_t commit_mib = 0) {
    auto command = quote(binary.wstring()) + std::move(raw_arguments);
    auto env = environment_block(vars);
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (commit_mib) {
        limit.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limit.ProcessMemoryLimit = static_cast<SIZE_T>(commit_mib * 1048576);
    }
    if (!job.valid() || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limit, sizeof(limit)))
        win_error("Create Job Object");

    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE reader = nullptr, writer = nullptr;
    if (evidence && (!CreatePipe(&reader, &writer, &security, 65536) ||
                     !SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0))) {
        Handle first(reader), second(writer);
        win_error("Create solver output pipe");
    }
    Handle receive(reader), send(writer);
    Handle standard_in(standard_handle(STD_INPUT_HANDLE, GENERIC_READ));
    Handle standard_out(standard_handle(STD_OUTPUT_HANDLE, GENERIC_WRITE));
    Handle standard_error(standard_handle(STD_ERROR_HANDLE, GENERIC_WRITE));
    if (!standard_in.valid() || !standard_out.valid() || !standard_error.valid())
        win_error("Open required solver streams");

    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = standard_in.value;
    start.StartupInfo.hStdOutput = evidence ? send.value : standard_out.value;
    start.StartupInfo.hStdError = evidence ? send.value : standard_error.value;
    HANDLE inherited[]{standard_in.value, start.StartupInfo.hStdOutput, standard_error.value};
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) win_error("Initialize solver descriptor");
    struct Attributes { LPPROC_THREAD_ATTRIBUTE_LIST handle; ~Attributes() { DeleteProcThreadAttributeList(handle); } } holder{attributes};
    start.lpAttributeList = attributes;
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof(inherited), nullptr, nullptr)) win_error("Set solver streams");

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                        env.data(), cwd ? cwd->c_str() : nullptr, &start.StartupInfo, &process))
        win_error("Start CalculiX");
    Handle child(process.hProcess), thread(process.hThread);
    send.close();
    if (!AssignProcessToJobObject(job.value, child.value)) {
        const auto error = GetLastError();
        TerminateProcess(child.value, invalid_job);
        WaitForSingleObject(child.value, INFINITE);
        SetLastError(error);
        win_error("Attach CalculiX to the job");
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) win_error("Resume CalculiX");

    auto stream = [&]() {
        char buffer[16384];
        DWORD available = 0, count = 0;
        while (PeekNamedPipe(receive.value, nullptr, 0, nullptr, &available, nullptr) && available) {
            const DWORD requested = std::min(available, static_cast<DWORD>(sizeof(buffer)));
            if (!ReadFile(receive.value, buffer, requested, &count, nullptr) || !count) break;
            evidence->read(buffer, count);
            DWORD written = 0;
            WriteFile(standard_out.value, buffer, count, &written, nullptr);
        }
    };
    if (evidence) {
        ULONGLONG next_progress = 0;
        for (;;) {
            stream();
            const auto now = GetTickCount64();
            if (history && now >= next_progress) {
                history->refresh();
                next_progress = now + 750;
            }
            const auto status = WaitForSingleObject(child.value, 20);
            if (status == WAIT_OBJECT_0) break;
            if (status != WAIT_TIMEOUT) win_error("Wait for CalculiX");
        }
        stream();
        if (history) history->refresh();
    } else if (WaitForSingleObject(child.value, INFINITE) != WAIT_OBJECT_0) win_error("Wait for CalculiX");
    DWORD result = 0;
    if (!GetExitCodeProcess(child.value, &result)) win_error("Read CalculiX exit code");
    return result;
}

static bool converged(const fs::path& status, const std::vector<double>& durations) {
    std::ifstream stream(status);
    std::vector<double> completed(durations.size(), 0.0);
    std::string row;
    while (std::getline(stream, row)) {
        std::istringstream fields(row);
        size_t step = 0;
        unsigned increment = 0, iterations = 0;
        std::string attempt;
        double total = 0, time = 0;
        if (!(fields >> step >> increment >> attempt >> iterations >> total >> time) ||
            step == 0 || step > durations.size() || !std::isfinite(time) ||
            attempt.find_first_not_of("0123456789") != attempt.npos) continue;
        completed[step - 1] = std::max(completed[step - 1], time);
    }
    for (size_t i = 0; i < durations.size(); ++i)
        if (std::abs(completed[i] - durations[i]) > 8e-6 * durations[i]) return false;
    return true;
}
// Contact-free converged increments can give different roundoff-only
// stresses and unstable relative error estimates. Replay on the checked
// native core without contact acceleration. Ignore separation in a trial
// Newton iteration and ignore rejected increments in the status file.
static bool contact_remained_active(const fs::path& status,const fs::path& convergence){
    std::ifstream sta(status),cvg(convergence);
    if(!sta||!cvg)return false;
    std::map<std::array<int,4>,long long> counts;
    std::string line;
    while(std::getline(cvg,line)) {
        std::istringstream fields(line);
        std::array<int,4> key{};long long active=-1;
        if(fields>>key[0]>>key[1]>>key[2]>>key[3]>>active)counts[key]=active;
    }
    bool accepted=false;
    while(std::getline(sta,line)) {
        std::istringstream fields(line);std::array<int,4> key{};
        if(!(fields>>key[0]>>key[1]>>key[2]>>key[3]))continue;
        accepted=true;
        const auto found=counts.find(key);
        if(found==counts.end()||found->second<=0)return false;
    }
    return accepted && sta.eof() && cvg.eof();
}
static bool closed_frd(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream) return false;
    const auto size = stream.tellg();
    if (size <= 0) return false;
    const auto length = std::min(std::streamoff(32), std::streamoff(size));
    stream.seekg(-length, std::ios::end);
    std::string tail(static_cast<size_t>(length), '\0');
    if (!stream.read(tail.data(), length)) return false;
    auto line = trim(tail);
    // Binary FRD may put the terminal record immediately after a row payload.
    return line.size() >= 5 && line.substr(line.size() - 5) == " 9999";
}
static void publish(TemporaryDirectory& directory, const fs::path& work, const std::wstring& stem) {
    const auto& stage = directory.path;
    // Keep original results for a failed publication, and expose .frd last.
    std::vector<fs::path> items;
    for (const auto& record : fs::directory_iterator(stage)) {
        const auto name = record.path().filename().wstring();
        if (!record.is_regular_file() || name.rfind(stem + L".", 0) != 0) continue;
        const auto ext = record.path().extension();
        if (ext == L".inp" || ext == L".frd") continue;
        items.push_back(record.path().filename());
    }
    items.push_back(stem + L".frd");
    auto previous = stage / L"previous";
    fs::create_directory(previous);
    std::vector<bool> existed;
    for (const auto& name : items) {
        const auto target = work / name;
        existed.push_back(fs::exists(target));
        if (!existed.back()) continue;
        const DWORD attributes = GetFileAttributesW(target.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
            throw std::runtime_error("Invalid publication target");
        if (!CreateHardLinkW((previous / name).c_str(), target.c_str(), nullptr))
            fs::copy_file(target, previous / name);
    }
    auto replace_file=[](const fs::path& from,const fs::path& to) {
        for(unsigned retry=0;;++retry){
            if(MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_REPLACE_EXISTING))return true;
            const auto err=GetLastError();
            if(retry==6 || (err!=ERROR_SHARING_VIOLATION && err!=ERROR_ACCESS_DENIED && err!=ERROR_LOCK_VIOLATION)){
                SetLastError(err);return false;
            }
            Sleep(10u<<retry);
        }
    };
    size_t committed = 0;
    for (const auto& name : items) {
        if (!replace_file(stage/name,work/name)) {
            const DWORD failure = GetLastError();
            while (committed) {
                --committed;
                const auto& prior = items[committed];
                const bool restored = existed[committed]
                    ? MoveFileExW((previous / prior).c_str(), (work / prior).c_str(), MOVEFILE_REPLACE_EXISTING)
                    : DeleteFileW((work / prior).c_str());
                if (!restored) {
                    directory.keep = true;
                    std::cerr << "[CPU] Previous result backup in " << previous.u8string()
                              << " for " << prior.u8string() << '\n';
                }
            }
            SetLastError(failure);
            win_error("Publish verified result");
        }
        ++committed;
    }
}

static bool certification_worth_reading(const Deck& deck, HANDLE input, const Environment& vars,
                                         const fs::path& solver, const std::wstring& mode) {
    constexpr LONGLONG min_input_bytes = 1024LL * 1024;
    const auto grid = value(vars, L"CCX_CPU_GRID");
    const auto policy = value(vars, L"CCX_CPU_SSD_MIN_READ");
    if (!grid.empty() && grid != L"on" && grid != L"off")
        throw std::runtime_error("CCX_CPU_GRID must be on or off");
    if (mode == L"incore" || policy == L"off") return false;
    if (mode == L"ssd" && policy != L"strict" && policy != L"balanced") return false;

    if (deck.element_nodes == 8) {
        if (grid == L"off") return false;
        const DWORD attributes = GetFileAttributesW((solver / L"ccx_cpu_grid.dll").c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
        if (grid == L"on") return true;
        if (value(vars,L"CCX_CPU_NATIVE") != L"off" && !deck.native.possible_grid()) {
            std::cerr << "[CPU] grid proof=legacy reason=cartesian_counts_impossible n=0\n";
            return false;
        }
    } else if ((deck.element_nodes != 4 && deck.element_nodes != 6) || !policy.empty() || mode == L"ssd") {
        return false;
    }
    LARGE_INTEGER size{};
    return GetFileSizeEx(input, &size) && size.QuadPart >= min_input_bytes;
}

int wmain(int argc, wchar_t** argv) {
    try {
        wchar_t module[32768]{};
        const DWORD chars = GetModuleFileNameW(nullptr, module, 32768);
        if (!chars || chars >= 32768) win_error("Read launcher path");
        const fs::path solver = fs::path(module).parent_path();
        const auto runtime = solver.parent_path() / L"Solver";
        auto vars = environment();
        vars[L"PATH"] = runtime.wstring() + L";" + value(vars, L"PATH");
        const auto mode = value(vars, L"CCX_CPU_PARDISO_MODE");
        const auto cap = value(vars, L"CCX_CPU_COMMIT_MIB");
        const auto commit_mib = positive_integer(cap, UINT64_MAX / 1048576);
        if (!cap.empty() && !commit_mib) throw std::runtime_error("CCX_CPU_COMMIT_MIB must be a positive integer in MiB");
        const bool explicit_limits = (commit_mib || mode == L"ssd" || !value(vars, L"CCX_CPU_PARDISO_MB").empty() ||
                                      !value(vars, L"CCX_CPU_PARDISO_ORDER").empty());
        if (!mode.empty() && mode != L"incore" && mode != L"auto" && mode != L"ssd")
            throw std::runtime_error("CCX_CPU_PARDISO_MODE must be auto, incore, or ssd");
        auto name = stem_name(argc, argv);
        const auto work = fs::canonical(fs::current_path());
        const auto input = work / (name + L".inp");
        Handle input_handle(name.empty() ? nullptr : CreateFileW(input.c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        auto deck = input_handle.valid() ? scan_deck(input) : Deck{name.empty() ? "native_arguments" : "input_unavailable", {}};
        if (!deck.reason.empty())
            throw std::runtime_error("CalculiX 2.24 native input unavailable: " + deck.reason);

        Handle lock(CreateFileW((work / (name + L".ccx-cpu.lock")).c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        if (!lock.valid()) win_error("Another run owns the job name, or the working directory is read-only");
        TemporaryDirectory stage(work);
        const auto scratch_root = value(vars, L"CCX_CPU_SCRATCH_ROOT");
        std::unique_ptr<TemporaryDirectory> external;
        auto scratch = stage.path / L"factors";
        if (!scratch_root.empty()) {
            if (!fs::path(scratch_root).is_absolute()) throw std::runtime_error("Scratch root must be absolute");
            external = std::make_unique<TemporaryDirectory>(scratch_root);
            scratch = external->path;
        } else fs::create_directory(scratch);
        vars[L"CCX_CPU_PARDISO_MODE"] = mode.empty() ? L"auto" : mode;
        vars[L"CCX_CPU_SCRATCH"] = scratch.wstring();
        if (!CreateHardLinkW((stage.path / input.filename()).c_str(), input.c_str(), nullptr))
            fs::copy_file(input, stage.path / input.filename());

        std::cerr << "[CPU] backend=checked_pardiso mode=" << fs::path(vars[L"CCX_CPU_PARDISO_MODE"]).u8string()
                  << '\n' << std::flush;
        NativeRoute route;
        const auto reason = route.choose(deck,vars,solver,commit_mib || mode==L"ssd" || !value(vars,L"CCX_CPU_PARDISO_MB").empty());
        if(!route.selected)
            throw std::runtime_error(std::string("CalculiX 2.24 native route unavailable: ") + reason);
        if(deck.element_nodes!=10 || !deck.native.contact ||
           explicit_limits || value(vars,L"CCX_CPU_GLOBAL")!=L"on")vars.erase(L"CCX_CPU_GLOBAL");
        const auto& material=deck.native;
        const bool plainElastic=!material.material_switch && !material.spring && !material.thermal_load && !material.contact && !material.surface && !material.interaction && material.supported && material.wall_elastic &&
               material.plain_records && !material.pending && material.boundary && material.section && material.ascii && !material.binary &&
               material.materials && material.materials==material.elastic_records && material.materials==material.elastic_cards &&
               deck.element_nodes>0 && material.nodes>=12000;
        // Set up symbolic reuse only for repeated equations.
        if ((deck.native.contact || deck.native.nonlinear || deck.durations.size()>1) && !explicit_limits &&
            value(vars,L"CCX_CPU_SYMBOLIC")!=L"off"){
            vars[L"CCX_CPU_REPEATED"]=L"1";
            const auto& m=deck.native;
            if(m.contact)vars[L"CCX_CPU_LOCAL_CONTACT"]=L"1";
            if(deck.durations.size()>=3 && !m.nonlinear)
                vars[L"CCX_CPU_MULTI_UPDATE"]=L"1";
            // Wide geometric changes rarely repay keeping the previous
            // numerical factors resident across a fresh assembly.
            if(value(vars,L"CCX_CPU_LOCAL")!=L"off" &&
               (!m.nonlinear || value(vars,L"CCX_CPU_LOCAL")==L"on"))
                vars[L"CCX_CPU_LOCAL_ENABLED"]=L"1";
            if(plainElastic &&
               value(vars,L"CCX_CPU_ADAPTIVE")!=L"experimental" &&
               ((!m.nonlinear && value(vars,L"CCX_CPU_SHARED")!=L"off") ||
                  value(vars,L"CCX_CPU_SHARED")==L"chol"))
                vars[L"CCX_CPU_SHARED_SPD"]=L"1";
            if(!deck.native.contact && !deck.native.nonlinear && deck.durations.size()>1)
                vars[L"CCX_CPU_REPEAT_LOADS"]=L"1";
        }
        // Only native, plain non-contact solid jobs, with original user choices preserved.
        // A private FP64 plan is bounded by the memory, input and solver gates above. "off" keeps existing routes.
        auto general=value(vars,L"CCX_CPU_GENERAL");
        if(general.empty() || general==L"auto"){
            general=L"plain3";
        }
        if(route.selected && plainElastic && material.elements>=5000 && material.widths_ok &&
           !deck.durations.empty() && !explicit_limits && (mode.empty() || mode==L"auto") &&
           value(vars,L"CCX_CPU_WALL_ELASTIC").empty() && value(vars,L"CCX_CPU_SHARED").empty() &&
           (value(vars,L"CCX_CPU_PARDISO_ORDER").empty() ||
            (deck.element_nodes==8 && material.nonlinear && value(vars,L"CCX_CPU_PARDISO_ORDER")==L"3")) &&
           value(vars,L"CCX_CPU_SYMBOLIC")!=L"off" &&
           value(vars,L"CCX_CPU_BLOCK_FP64")!=L"on" && value(vars,L"CCX_CPU_LOCAL")!=L"force" &&
           value(vars,L"CCX_CPU_LOCAL")!=L"on" && value(vars,L"CCX_CPU_ADAPTIVE")!=L"experimental" &&
           general==L"plain3")
        {
            vars[L"CCX_CPU_GENERAL_POLICY"]=general;
            // Explicit ordering was ruled out before route.choose. Only
            // preserve the automatically selected 3 for nonlinear hexes.
            if(deck.element_nodes==8 && material.nonlinear && value(vars,L"CCX_CPU_PARDISO_ORDER")==L"3")
                vars[L"CCX_CPU_HEX_ORDER"]=L"1";
            if(material.nonlinear && value(vars,L"CCX_CPU_ADAPTIVE")==L"smooth")
                vars[L"CCX_CPU_SMOOTH_POLICY"]=L"1";
        }
        // A frictionless tangent can be symmetric even in a changing contact.
        // Only a real symmetric matrix may enter the private positive-definite
        // factorization. A pivot failure destroys that attempt before retry.
        if(route.selected && material.nonlinear && material.contact && deck.element_nodes==10 &&
           material.elements>=50000 && material.nodes>=100000 && !explicit_limits &&
           (mode.empty() || mode==L"auto") && value(vars,L"CCX_CPU_GLOBAL")==L"on" &&
           value(vars,L"CCX_CPU_SYMBOLIC")!=L"off" && value(vars,L"CCX_CPU_GENERAL")!=L"off" &&
           value(vars,L"CCX_CPU_BLOCK_FP64")!=L"on" && value(vars,L"CCX_CPU_SHARED").empty() &&
           value(vars,L"CCX_CPU_LOCAL")!=L"on" && value(vars,L"CCX_CPU_LOCAL")!=L"force" &&
           value(vars,L"CCX_CPU_CONTACT_TRIAL")!=L"off"){
            vars[L"CCX_CPU_CONTACT_SYMMETRIC"]=L"1";
            if(value(vars,L"CCX_CPU_ADAPTIVE")==L"smooth")
                vars[L"CCX_CPU_SMOOTH_POLICY"]=L"1";
        }
        const auto binary = solver / L"ccx_cpu_native.exe";
        std::cerr << "[CPU] core=native version=2.24 reason=" << reason
                  << " nodes=" << deck.native.nodes << " elements=" << deck.native.elements
                  << " width=" << deck.element_nodes << " contact=" << deck.native.contact;
        if (route.selected)
            std::cerr << " reduction_threads=" << fs::path(vars[L"CCX_REDUCTION_THREADS"]).u8string()
                      << " reuse=" << (vars[L"CCX_NATIVE_CSR_CACHE"] == L"1");
        std::cerr << '\n' << std::flush;
        configure_threads(vars);
        std::unique_ptr<ccx_cert::JobCertificate> certificate;
        if (certification_worth_reading(deck, input_handle.value, vars, solver, mode)) {
            certificate = std::make_unique<ccx_cert::JobCertificate>(input);
            if (!certificate->grid_name().empty()) vars[L"CCX_CPU_GRID_MAP"] = certificate->grid_name();
            const bool first_order = certificate->classification() == "elastic_spd" &&
                (certificate->element_nodes() == 4 || certificate->element_nodes() == 6) &&
                certificate->equations() >= 100000;
            if (first_order) {
                vars[L"CCX_CPU_FIRST_ORDER_EQUATIONS"] = std::to_wstring(certificate->equations());
            }
            std::cerr << (deck.element_nodes == 8 ? "[CPU] grid proof=" : "[CPU] first-order proof=")
                      << certificate->classification()
                      << " reason=" << certificate->reason() << " n=" << certificate->equations()
                      << '\n' << std::flush;
        }
        LiveHistory history{stage.path, work, name};
        ConsoleEvidence evidence;
        const auto code = run(binary, &stage.path, L" -i " + quote(name), vars, &evidence, &history, commit_mib);
        if (code) return static_cast<int>(code);
        if (!evidence.finished || !evidence.verified ||
            !converged(stage.path / (name + L".sta"), deck.durations) ||
            !closed_frd(stage.path / (name + L".frd"))) {
            std::cerr << "[CPU] Result not published. Verified solves=" << evidence.verified
                      << " complete solver message=" << evidence.finished
                      << ". Require completed steps and a closed FRD.\n";
            return invalid_result;
        }
        if(route.selected && deck.native.contact &&
           !contact_remained_active(stage.path/(name+L".sta"),stage.path/(name+L".cvg"))) {
            std::cerr<<"[CPU] contact_policy=native_replay version=2.24 reason=separation_or_unconfirmed_increment "
                     <<"discarded_solves="<<evidence.verified<<'\n'<<std::flush;
            TemporaryDirectory replay(work);
            if(!CreateHardLinkW((replay.path/input.filename()).c_str(),input.c_str(),nullptr))
                fs::copy_file(input,replay.path/input.filename());
            // Reuse the pinned 2.24 core and its checked LP64 provider.
            // Restore the generic contact, CSR and factorization paths.
            auto settings=vars;
            for (const auto* key : {L"CCX_NEAR_FAST", L"CCX_CONTACT_PARALLEL",
                    L"CCX_CONTACT_SCRATCH_POOL", L"CCX_CONTACT_SCATTER", L"CCX_CONTACT_SPARSE_REDUCE",
                    L"CCX_LOCAL_BULK", L"CCX_LOCAL_GRAPH", L"CCX_LOCAL_ELEMENTS",
                    L"CCX_STRUCTURE_REUSE", L"CCX_NATIVE_CSR_CACHE", L"CCX_SYMMETRIC_CSR_CACHE",
                    L"CCX_NATIVE_CSR_PARALLEL", L"CCX_CPU_REPEATED", L"CCX_CPU_CONTACT_SYMMETRIC",
                    L"CCX_CPU_LOCAL_ENABLED", L"CCX_CPU_LOCAL_CONTACT", L"CCX_CPU_PACK"})
                settings[key]=L"0";
            for (const auto* key : {L"CCX_CPU_SYMBOLIC", L"CCX_CPU_ADAPTIVE", L"CCX_CPU_BLOCK_FP64",
                    L"CCX_CPU_LOCAL", L"CCX_CPU_GLOBAL", L"CCX_CPU_CONTACT_TRIAL"})
                settings[key]=L"off";
            if(scratch_root.empty()){
                const auto retry_scratch=replay.path/L"factors";
                fs::create_directory(retry_scratch);
                settings[L"CCX_CPU_SCRATCH"]=retry_scratch.wstring();
            }
            LiveHistory retry_history{replay.path,work,name};
            ConsoleEvidence retry;
            const auto rc=run(binary,&replay.path,L" -i "+quote(name),
                              settings,&retry,&retry_history,commit_mib);
            if(rc)return static_cast<int>(rc);
            if(!retry.finished||!retry.verified||!converged(replay.path/(name+L".sta"),deck.durations)||
               !closed_frd(replay.path/(name+L".frd")))return invalid_result;
            publish(replay,work,name);
            std::cerr<<"[CPU] published_core=native version=2.24 replay=1 final_solves="<<retry.verified<<'\n';
            evidence.verified+=retry.verified;
        }else publish(stage, work, name);
        std::cout << "[CPU] Verified result published. Solves=" << evidence.verified << '\n' << std::flush;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[CPU] " << error.what() << '\n' << std::flush;
        return invalid_job;
    }
}
