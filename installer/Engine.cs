// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Reflection;
using System.Diagnostics;
using System.Windows.Forms;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Text.RegularExpressions;
using System.Collections.Generic;
using System.Management;
using System.Net;
using System.Security.Cryptography;
using System.Web.Script.Serialization;
using System.Threading;
using System.Runtime.InteropServices;
using Microsoft.Win32;
[assembly: AssemblyTitle("PrePoMax High Speed Patch")]
[assembly: AssemblyProduct("Independent CalculiX solver setup")]
[assembly: AssemblyVersion("1.2.0.0")]
[assembly: AssemblyFileVersion("1.2.0.0")]
internal static class Engine {
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("kernel32.dll")] static extern bool GetPhysicallyInstalledSystemMemory(out ulong kb);
    [StructLayout(LayoutKind.Sequential)]
    struct MemoryStatus {
        public uint length, load;
        public ulong total, free, page, pageFree, virtualMemory, virtualFree, extended;
    }
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool GlobalMemoryStatusEx(ref MemoryStatus m);
    static readonly string Local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    static readonly string Preferences = Path.Combine(Local,"CCX-Patch","paths.txt");
    static readonly string Smi = Path.Combine(Environment.SystemDirectory,"nvidia-smi.exe");
    static readonly Encoding Utf = new UTF8Encoding(false);
    static readonly JavaScriptSerializer Json = new JavaScriptSerializer();
    static volatile bool cancelled;
    static volatile Process running;
    static volatile HttpWebRequest active;
    static bool batch;
    static string Read(string name) {
        using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
        using (var r = new StreamReader(s,Utf)) return r.ReadToEnd();
    }
    static string Hash(string file) {
        using(var s=File.OpenRead(file)) using(var h=SHA256.Create())
            return BitConverter.ToString(h.ComputeHash(s)).Replace("-","").ToLowerInvariant();
    }
    static string Quote(string p) {
        if (p.IndexOf('"')>=0 || p.Contains("\n") || p.Contains("\r")) throw new ArgumentException("Invalid file path.");
        return "\""+p.TrimEnd('\\')+"\"";
    }
    static string Capture(string exe,string args) {
        if(!File.Exists(exe)) return "";
        var ps=new ProcessStartInfo(exe,args){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,WorkingDirectory=Environment.SystemDirectory};
        try { using(var p=Process.Start(ps)) {
            if(!p.WaitForExit(5500)) {p.Kill();return "";}
            return p.ExitCode==0 ? p.StandardOutput.ReadToEnd().Trim() : "";
        }} catch { return ""; }
    }
    static string Hardware(out bool gpu) {
        string cpu=Convert.ToString(Registry.GetValue(@"HKEY_LOCAL_MACHINE\HARDWARE\DESCRIPTION\System\CentralProcessor\0","ProcessorNameString","CPU")).Trim();
        ulong kb; string ram=GetPhysicallyInstalledSystemMemory(out kb) ? (kb/1048576.0).ToString("0.#")+" GiB RAM" : "Memory size unavailable";
        var m=new MemoryStatus();m.length=(uint)Marshal.SizeOf(m);
        if(GlobalMemoryStatusEx(ref m))
            ram=(m.total/1073741824.0).ToString("0.#")+" GiB RAM ("+(m.free/1073741824.0).ToString("0.#")+" free)";
        string devices=Capture(Smi,"--query-gpu=name,memory.total --format=csv,noheader").Replace("\r","").Replace("\n","   /   ");
        gpu=Regex.IsMatch(devices,@"\bV100\b",RegexOptions.IgnoreCase);
        if(devices.Length==0) {
            try { var names=new List<string>(); using(var q=new ManagementObjectSearcher("select Name from Win32_VideoController"))
                    foreach(ManagementObject o in q.Get()) names.Add(Convert.ToString(o["Name"]));
                devices=String.Join(" / ",names.ToArray());
            } catch {}
            if (devices.Length==0) devices="No compatible GPU detected";
            devices+="   (CPU only)";
        }
        return cpu+"   |   "+Environment.ProcessorCount+" logical processors   |   "+ram+"\r\n"+devices;
    }
    public static void Details() {
        MessageBox.Show(Read("Info.txt"),"PrePoMax High Speed Patch 1.2.0",MessageBoxButtons.OK,MessageBoxIcon.Information);
    }
    static string Install(string work) {
        string key=File.ReadAllText(Path.Combine(work,"active.txt")).Trim();
        if(!Regex.IsMatch(key,"^[0-9a-f]{12}$")) throw new InvalidDataException("Invalid workspace.");
        return Path.Combine(work,"runs",key);
    }
    public static bool Ready(string work,bool gpu) {
        try {
            if(!Path.IsPathRooted(work) || !File.Exists(Path.Combine(work,"active.txt"))) return false;
            string d=Install(work), app=Path.Combine(d,"app");
            return File.Exists(Path.Combine(d,"verified.txt")) && File.Exists(Path.Combine(app,"PrePoMax.exe"))
                && File.Exists(Path.Combine(app,gpu?"patch-v100.bin":"patch-cpu.bin"))
                && File.Exists(Path.Combine(app,gpu?@"SolverV100\CCX_Auto.exe":@"SolverCPU\CCX_CPU.exe"));
        } catch { return false; }
    }
    static void CheckStock(string stock) {
        foreach(var entry in Json.Deserialize<Dictionary<string,string>>(Read("base.json"))) {
            string path=Path.Combine(stock,entry.Key);
            if (!File.Exists(path)||Hash(path)!=entry.Value)
                throw new InvalidDataException("Expected the tested Windows PrePoMax 3.0.0 distribution. Missing or different file: "+entry.Key+". Choose an unmodified folder.");
        }
        if(Directory.Exists(Path.Combine(stock,"SolverCPU")) || Directory.Exists(Path.Combine(stock,"SolverV100")) || File.Exists(Path.Combine(stock,"solver-copy.json")))
            throw new InvalidDataException("Select the original folder, not an already patched copy.");
    }
    public static void Launch(string work,bool gpu) {
        if(!Ready(work,gpu)) throw new InvalidOperationException("No matching verified setup in this workspace.");
        string root=Install(work),app=Path.Combine(root,"app");
        CheckFiles(app,Json.Deserialize<Dictionary<string,string>>(Read("base.json")));
        CheckFiles(app,Json.Deserialize<Dictionary<string,string>>(File.ReadAllText(Path.Combine(app,"solver-copy.json"))));
        string profile=Path.Combine(app,gpu?"patch-v100.bin":"patch-cpu.bin");
        var psi=new ProcessStartInfo(Path.Combine(app,"PrePoMax.exe"),"--settings "+Quote(profile)+" --noSettingsSave"){UseShellExecute=false,WorkingDirectory=app};
        var keys=new List<string>();
        foreach(string key in psi.EnvironmentVariables.Keys)
            if(key.StartsWith("CCX_",StringComparison.OrdinalIgnoreCase) || key=="CUDA_VISIBLE_DEVICES" || key=="PASTIX_GPU")keys.Add(key);
        foreach(string key in keys)psi.EnvironmentVariables.Remove(key);
        if(gpu) {
            psi.EnvironmentVariables["CUDA_PATH_V12_9"]=File.ReadAllText(Path.Combine(root,"cuda.txt")).Trim();
            psi.EnvironmentVariables["CCX_GPU_MODE"]="auto";
        } else {
            psi.EnvironmentVariables["CUDA_VISIBLE_DEVICES"]="-1";
            psi.EnvironmentVariables["CCX_GPU_MODE"]="cpu";
            psi.EnvironmentVariables["CCX_CPU_GLOBAL"]="on";
            psi.EnvironmentVariables["CCX_CPU_ADAPTIVE"]="auto";
            psi.EnvironmentVariables["CCX_CPU_CONTACT_TRIAL"]="off";
            psi.EnvironmentVariables["CCX_CPU_BLOCK_FP64"]="off";
        }
        Process.Start(psi);
    }
    static void CheckFiles(string folder, Dictionary<string,string> values) {
        foreach(var v in values) {
            string file=Path.GetFullPath(Path.Combine(folder,v.Key));
            if(!file.StartsWith(Path.GetFullPath(folder)+"\\",StringComparison.OrdinalIgnoreCase) || Hash(file)!=v.Value)
                throw new IOException("Changed or invalid installation file: "+v.Key);
        }
    }
    public static void Cancel() {
        cancelled=true;
        var a=active;if(a!=null)a.Abort();
        var p=running;
        if(p!=null && !p.HasExited)
            using(var stop=Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory,"taskkill.exe"),"/T /F /PID "+p.Id){UseShellExecute=false,CreateNoWindow=true}))stop.WaitForExit(5000);
    }
    static void CheckCancel(){if(cancelled)throw new OperationCanceledException();}
    static string Runtime(string root,string run,Action<string> log) {
        var spec=Json.Deserialize<Dictionary<string,string[]>>(Read("lock.json"))["python"];
        string url=spec[0], sha=spec[1], cache=Path.Combine(root,"cache");
        Directory.CreateDirectory(cache);
        string archive=Path.Combine(cache,Path.GetFileName(new Uri(url).AbsolutePath));
        if(!File.Exists(archive)) {
            string part=Path.Combine(run,"python.part");
            log("Downloading private Python runtime from python.org (12 MiB)...");
            ServicePointManager.SecurityProtocol=SecurityProtocolType.Tls12;
            var request=(HttpWebRequest)WebRequest.Create(url);
            request.Timeout=180000;request.ReadWriteTimeout=180000;request.UserAgent="PrePoMaxHighSpeed/1.2.0";
            active=request;
            try {
                using(var response=(HttpWebResponse)request.GetResponse())
                using(var input=response.GetResponseStream())
                using(var output=new FileStream(part,FileMode.CreateNew,FileAccess.Write)) {
                    if(response.ResponseUri.Scheme!="https")throw new IOException("HTTPS required.");
                    byte[] block=new byte[65536]; int n;
                    while((n=input.Read(block,0,block.Length))>0){
                        CheckCancel();output.Write(block,0,n);
                        if(output.Length>24000000)throw new IOException("Unexpected Python archive size.");
                    }
                }
            } finally {active=null;}
            if(Hash(part)!=sha)throw new IOException("Python download checksum failed.");
            File.Move(part,archive);
        }
        if(Hash(archive)!=sha)throw new IOException("Invalid Python archive. Move this file aside and retry: "+archive);
        string folder=Path.Combine(run,"py");
        ZipFile.ExtractToDirectory(archive,folder);
        File.AppendAllText(Path.Combine(folder,"python314._pth"),"\r\n..\\src\\tools\r\n",Utf);
        return Path.Combine(folder,"python.exe");
    }
    static bool NeedTools() {
        string vs=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),@"Microsoft Visual Studio\Installer\vswhere.exe");
        return Capture(vs,"-version \"[17.0,18.0)\" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath").Length==0;
    }
    static string Full(string path) {
        if(!Regex.IsMatch(path,@"^[a-zA-Z]:[\\/]"))throw new ArgumentException("Choose an absolute local folder.");
        string full=Path.GetFullPath(path).TrimEnd('\\');
        if(full.Length<4)throw new ArgumentException("Choose a folder below the drive root.");
        return full;
    }
    public static string Run(string stock,string work,bool gpu,string model,Action<string> log) {
        cancelled=false;
        work=Full(work); bool setup=String.IsNullOrEmpty(model);
        if(work.Length>88 || work.IndexOfAny("%!;\r\n".ToCharArray())>=0)
            throw new ArgumentException("Choose a shorter workspace (up to 88 characters) without !, % or semicolons.");
        bool permit=false;
        if(setup) {
            stock=Full(stock);
            if((work+"\\").StartsWith(stock+"\\",StringComparison.OrdinalIgnoreCase) || (stock+"\\").StartsWith(work+"\\",StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("Choose a separate workspace outside the original application.");
            log("Verifying the original application and solver...");
            CheckStock(stock);
            if(NeedTools()){
                if(batch || MessageBox.Show("This PC needs Visual Studio 2022 C++ Build Tools with the Windows SDK. Allow Microsoft's installer to install the recommended C++ workload for this computer? Several GB of downloads, administrator approval and a restart may be needed. Review Microsoft's license terms before continuing.\r\n\r\nhttps://visualstudio.microsoft.com/license-terms/","Microsoft Build Tools",MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)!=DialogResult.Yes)
                    throw new InvalidOperationException("VS 2022 C++ Build Tools are required. Setup has not installed them.");
                permit=true;
            }
        } else if(!Ready(work,gpu))throw new InvalidOperationException("Select an installed workspace first.");
        CheckCancel();
        Directory.CreateDirectory(work);
        var drive = new DriveInfo(Path.GetPathRoot(work));
        if(drive.AvailableFreeSpace < (setup?(gpu?12L:4L):2L)*1073741824L)throw new IOException("Insufficient free workspace. Choose another local drive.");
        string id=Guid.NewGuid().ToString("N").Substring(0,12);
        string run=Path.Combine(work,"runs",id);
        Directory.CreateDirectory(run);
        string logPath=Path.Combine(run,"setup.log"), result=Path.Combine(run,"report");
        log("Log: "+logPath);
        using(var gate=new FileStream(Path.Combine(work,"workspace.lock"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None))
        using(var file=new StreamWriter(logPath,false,Utf)){
            file.AutoFlush=true;
            Action<string> note=delegate(string line) {
                if(String.IsNullOrEmpty(line))return;
                lock(file) {
                    file.WriteLine(line);
                    if(line.StartsWith("{\"event\": \"compile_progress\"")) {
                        var m=Regex.Match(line,"\"completed\": (\\d+), \"total\": (\\d+)");
                        if(m.Success){log("Compiled "+m.Groups[1].Value+" of "+m.Groups[2].Value+" files.");return;}
                    }
                    if(line.Contains("warning C4819") || line.Contains("warning C4324") || line.Contains("???") || line.Contains("nvcc warning"))return;
                    log(line.Length>340?line.Substring(0,340)+"...":line);
                }
            };
            string python=Runtime(work,run,note);
            bool card;
            File.WriteAllText(Path.Combine(run,"hardware.txt"),Hardware(out card),Utf);
            foreach(string asset in new[]{"setup.py","bench.py","lock.json"})File.WriteAllText(Path.Combine(run,asset),Read(asset),Utf);
            string args="-X utf8 -B -u setup.py "+(setup?"--stock "+Quote(stock):"--previous "+Path.GetFileName(Install(work))+" --model "+Quote(model));
            if(gpu)args+=" --gpu";if(permit)args+=" --permit-vs";
            var pi=new ProcessStartInfo(python,args){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=run,
                RedirectStandardOutput=true,RedirectStandardError=true,StandardOutputEncoding=Utf,StandardErrorEncoding=Utf};
            CheckCancel();
            using(var p=new Process()) {
                p.StartInfo=pi;
                p.OutputDataReceived+=delegate(object s,DataReceivedEventArgs a){note(a.Data);};
                p.ErrorDataReceived+=delegate(object s,DataReceivedEventArgs a){note(a.Data);};
                p.Start(); running=p;
                try {
                    p.BeginOutputReadLine(); p.BeginErrorReadLine();
                    if(cancelled)Cancel();
                    p.WaitForExit();CheckCancel();
                    if(p.ExitCode!=0 && File.Exists(Path.Combine(result,"report.html")))note("Failed comparison report: "+Path.Combine(result,"report.html"));
                    if(p.ExitCode!=0 || !File.Exists(Path.Combine(result,"summary.txt")) || !File.Exists(Path.Combine(result,"report.html")))
                        throw new InvalidOperationException("Verification did not finish successfully. See "+logPath);
                } finally {running=null;}
            }
            if(setup) {
                File.WriteAllText(Path.Combine(run,"verified.txt"),"1.2.0",Utf);
                string current=Path.Combine(work,"active.txt"), next=Path.Combine(run,"activate.tmp");
                File.WriteAllText(next,id,Utf);
                if(File.Exists(current))File.Replace(next,current,null);else File.Move(next,current);
                if(!batch)try {
                    Directory.CreateDirectory(Path.GetDirectoryName(Preferences));
                    File.WriteAllLines(Preferences,new[]{stock,work},Utf);
                } catch(Exception) {note("Unable to remember the workspace. Select it again on the next launch.");}
            }
        }
        // The embedded Python runtime was extracted into this unique session.
        // Only remove that known directory once all children have exited.
        string py=Path.GetFullPath(Path.Combine(run,"py"));
        if (py==Path.GetFullPath(Path.Combine(work,"runs",id,"py")) && Directory.Exists(py) &&
                (File.GetAttributes(py) & FileAttributes.ReparsePoint)==0) {
            try { Directory.Delete(py,true); } catch(IOException) {} catch(UnauthorizedAccessException) {}
        }
        return result;
    }
    [STAThread] public static int Main(string[] args) {
        try {
            SetProcessDPIAware();
            if(args.Length>0){
                batch=true;
                if(args.Length<3 || args.Length>4 || !Regex.IsMatch(args[0],"^--(apply|Flexure|Plate|Flange|Beam|Contact)$") || (args.Length==4&&args[3]!="--gpu"))return 2;
                Run(args[1],args[2],args.Length==4,args[0]=="--apply"?"":args[0].Substring(2),delegate(string s){Console.WriteLine(s);});
                return 0;
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            string stock="",work=Path.Combine(Local,"CCX-Patch","1.2");
            if(File.Exists(Preferences)) {
                var p=File.ReadAllLines(Preferences,Utf);
                if(p.Length==2){stock=p[0];work=p[1];}
            }
            string here=AppDomain.CurrentDomain.BaseDirectory;
            if(stock=="" && File.Exists(Path.Combine(here,"PrePoMax.exe")))stock=here;
            bool gpu; string info=Hardware(out gpu);
            Application.Run(new SetupForm(stock,work,info,gpu));
            return 0;
        } catch(Exception ex) {
            if(batch)Console.Error.WriteLine(ex.Message);
            else MessageBox.Show(ex.Message,"PrePoMax patch",MessageBoxButtons.OK,MessageBoxIcon.Error);
            return 1;
        }
    }
}
