"""Windows process-tree accounting and optional, device-wide V100 telemetry."""

import ctypes as ct
import msvcrt
import os
from pathlib import Path
from statistics import fmean
import subprocess
import time

import pywintypes
import win32api
import win32con
import win32event
import win32job as jobs
import win32process as proc


def mib(value):
    return round(value / 1048576, 3)


def check(code):
    if code:
        raise OSError("NVML error", code)


class V100:
    """Use the installed driver directly. Avoid sampling a different accelerator."""

    def __init__(self):
        self.lib = None
        self.device = None
        self.name = None
        self.reason = "nvml_unavailable"
        try:
            for dll in (
                Path(os.environ["SystemRoot"]) / "System32/nvml.dll",
                Path(os.environ["ProgramFiles"]) / "NVIDIA Corporation/NVSMI/nvml.dll",
            ):
                if dll.is_file():
                    lib = ct.WinDLL(str(dll))
                    break
            else:
                return
            check(lib.nvmlInit_v2())
            self.lib = lib
            count = ct.c_uint()
            check(lib.nvmlDeviceGetCount_v2(ct.byref(count)))
            matches = []
            for index in range(count.value):
                dev = ct.c_void_p()
                name = ct.create_string_buffer(128)
                check(lib.nvmlDeviceGetHandleByIndex_v2(index, ct.byref(dev)))
                check(lib.nvmlDeviceGetName(dev, name, len(name)))
                if b"V100" in name.value:
                    matches.append((dev, name.value.decode("ascii")))
            if len(matches) == 1:
                self.device, self.name = matches[0]
                self.reason = None
            else:
                self.reason = "ambiguous_v100" if matches else "no_v100"
        except (AttributeError, OSError, KeyError, UnicodeError):
            self.reason = "nvml_init_failed"

    def read(self):
        if self.device is None:
            return None, None
        # nvmlUtilization_t = gpu, memory. nvmlMemory_t = total, free, used.
        util = (ct.c_uint * 2)()
        mem = (ct.c_ulonglong * 3)()
        try:
            u = self.lib.nvmlDeviceGetUtilizationRates(self.device, ct.byref(util))
            v = self.lib.nvmlDeviceGetMemoryInfo(self.device, ct.byref(mem))
            return util[0] if u == 0 else None, mib(mem[2]) if v == 0 else None
        except (AttributeError, OSError):
            return None, None

    def close(self):
        if self.lib:
            self.lib.nvmlShutdown()


def resident(job):
    total = 0
    for pid in jobs.QueryInformationJobObject(job, jobs.JobObjectBasicProcessIdList):
        try:
            handle = win32api.OpenProcess(
                win32con.PROCESS_QUERY_INFORMATION | win32con.PROCESS_VM_READ, False, pid
            )
            try:
                total += proc.GetProcessMemoryInfo(handle)["WorkingSetSize"]
            finally:
                handle.Close()
        except pywintypes.error:  # A child can exit between enumeration and query.
            return None
    return mib(total) if total else None


def account(job):
    return jobs.QueryInformationJobObject(job, jobs.JobObjectBasicAccountingInformation)


def execute(command, folder, env, gpu, period_ms=100, timeout=3600):
    """Include process creation and all descendants, excluding setup and output checks."""
    job = jobs.CreateJobObject(None, "")
    process = thread = None
    try:
        limits = jobs.QueryInformationJobObject(job, jobs.JobObjectExtendedLimitInformation)
        limits["BasicLimitInformation"]["LimitFlags"] |= jobs.JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        jobs.SetInformationJobObject(job, jobs.JobObjectExtendedLimitInformation, limits)
        samples = []
        before = gpu.read()
        with open(os.devnull, "rb") as stdin, (folder / "solver.log").open("xb") as log:
            si = proc.STARTUPINFO()
            si.dwFlags = proc.STARTF_USESTDHANDLES
            si.hStdInput = msvcrt.get_osfhandle(stdin.fileno())
            si.hStdOutput = si.hStdError = msvcrt.get_osfhandle(log.fileno())
            for handle in (si.hStdInput, si.hStdOutput):
                os.set_handle_inheritable(int(handle), True)
            flags = (
                win32con.CREATE_SUSPENDED | win32con.CREATE_NO_WINDOW | win32con.CREATE_UNICODE_ENVIRONMENT
            )
            start = time.perf_counter()
            process, thread, _, _ = proc.CreateProcess(
                str(command[0]),
                subprocess.list2cmdline(command),
                None,
                None,
                True,
                flags,
                env,
                str(folder),
                si,
            )
            try:
                jobs.AssignProcessToJobObject(job, process)
            except BaseException:
                proc.TerminateProcess(process, 1)
                raise
            proc.ResumeThread(thread)
            timed_out = False
            ended = False
            while True:
                now = time.perf_counter()
                if now - start >= timeout and not timed_out:
                    timed_out = True
                    jobs.TerminateJobObject(job, 1460)
                if ended and not account(job)["ActiveProcesses"]:
                    break
                u, v = gpu.read()
                samples.append([round(now - start, 6), resident(job), u, v])
                # Wait on the entry process so its exit isn't quantized in 100 ms units.
                if ended:
                    time.sleep(0.001)
                else:
                    ended = win32event.WaitForSingleObject(process, period_ms) == win32event.WAIT_OBJECT_0
            seconds = now - start
        stats = account(job)
        peak = jobs.QueryInformationJobObject(job, jobs.JobObjectExtendedLimitInformation)[
            "PeakJobMemoryUsed"
        ]
        user = stats["TotalUserTime"] / 1e7
        kernel = stats["TotalKernelTime"] / 1e7
        rss, util, vram = [[s[i] for s in samples if s[i] is not None] for i in (1, 2, 3)]
        info = dict(
            seconds=round(seconds, 6),
            exit_code=proc.GetExitCodeProcess(process),
            timed_out=timed_out,
            processes=stats["TotalProcesses"],
            cpu_seconds=round(user + kernel, 7),
            cpu_user_seconds=user,
            cpu_kernel_seconds=kernel,
            cpu_mean_cores=round((user + kernel) / seconds, 4),
            peak_commit_mib=mib(peak),
            peak_rss_mib=max(rss, default=None),
            samples=len(samples),
            rss_samples=len(rss),
            period_ms=period_ms,
            gpu=dict(
                source="NVML" if gpu.device else None,
                device=gpu.name,
                reason=gpu.reason,
                before_pct=before[0],
                before_mib=before[1],
                utilization_samples=len(util),
                vram_samples=len(vram),
                peak_pct=max(util, default=None),
                mean_pct=round(fmean(util), 3) if util else None,
                peak_mib=max(vram, default=None),
            ),
        )
        return info, dict(
            columns=["seconds", "tree_rss_mib", "device_gpu_pct", "device_vram_mib"], rows=samples
        )
    finally:
        for handle in (thread, process, job):
            if handle is not None:
                handle.Close()
